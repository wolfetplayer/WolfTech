// nav_load.cpp -- loads navgen's .navcache files into queryable dtNavMesh/dtTileCache instances.

#include "nav_local.h"
#include "nav_public.h"
#include "../../navgen/navcache_format.h"
#include "../../navgen/navcache_hash.h"
#include "../../navgen/navgen_geom.h"
#include "../../navgen/navgen_bake.h"

#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>

// most a jump link may climb: jump apex (~46) plus the 18 unit step-up; anything higher is only a drop.
static const float NAV_OFFMESH_MAX_JUMP_UP = 64.0f;

struct NavBspSource_t {
	const unsigned char *data;
	long size;
	NavCacheHash_t hash;
};

extern "C" {
#include "../../qcommon/q_shared.h"
#include "../../qcommon/qcommon.h"
}

/*
=======================
NavLoadPassthroughCompressor

Same rationale as navgen's: an already-baked tile has nothing left to compress.
=======================
*/
struct NavLoadPassthroughCompressor : public dtTileCacheCompressor {
	virtual int maxCompressedSize( const int bufferSize ) { return bufferSize; }

	virtual dtStatus compress( const unsigned char *buffer, const int bufferSize,
							   unsigned char *compressed, const int maxCompressedSize, int *compressedSize ) {
		if ( bufferSize > maxCompressedSize ) {
			return DT_FAILURE;
		}
		memcpy( compressed, buffer, bufferSize );
		*compressedSize = bufferSize;
		return DT_SUCCESS;
	}

	virtual dtStatus decompress( const unsigned char *compressed, const int compressedSize,
								 unsigned char *buffer, const int maxBufferSize, int *bufferSize ) {
		if ( compressedSize > maxBufferSize ) {
			return DT_FAILURE;
		}
		memcpy( buffer, compressed, compressedSize );
		*bufferSize = compressedSize;
		return DT_SUCCESS;
	}
};

/*
===============
NavMeshProcess

Every walkable poly gets a nonzero flag so Detour's default query filter
accepts it. Off-mesh links (navgen_offmesh.cpp's bridged jump/step-across
connections) are baked in here: each tile build gets just the connections
whose midpoint falls inside that tile's bounds - registering a connection in
one tile is enough, since dtNavMesh::addTile resolves the far endpoint against
that tile and its direct neighbors (see connectExtOffMeshLinks), and navgen
caps connection length well inside one tile's footprint.
===============
*/
struct NavMeshProcess : public dtTileCacheMeshProcess {
	std::vector<NavCacheOffMeshConn> conns;

	// scratch for the tile currently building; process() points offMeshCon* here, outlives the call.
	std::vector<float> scratchVerts;
	std::vector<float> scratchRad;
	std::vector<unsigned short> scratchFlags;
	std::vector<unsigned char> scratchAreas;
	std::vector<unsigned char> scratchDir;
	std::vector<unsigned int> scratchUserID;

	virtual void process( dtNavMeshCreateParams *params, unsigned char *polyAreas, unsigned short *polyFlags ) {
		for ( int i = 0; i < params->polyCount; i++ ) {
			if ( polyAreas[i] != DT_TILECACHE_NULL_AREA ) {
				polyFlags[i] = 1;
			}
		}

		scratchVerts.clear(); scratchRad.clear(); scratchFlags.clear();
		scratchAreas.clear(); scratchDir.clear(); scratchUserID.clear();

		for ( size_t i = 0; i < conns.size(); i++ ) {
			const NavCacheOffMeshConn &c = conns[i];
			float midX = ( c.startPos[0] + c.endPos[0] ) * 0.5f;
			float midY = ( c.startPos[1] + c.endPos[1] ) * 0.5f;
			float midZ = ( c.startPos[2] + c.endPos[2] ) * 0.5f;
			if ( midX < params->bmin[0] || midX > params->bmax[0] ||
				 midY < params->bmin[1] || midY > params->bmax[1] ||
				 midZ < params->bmin[2] || midZ > params->bmax[2] ) {
				continue;
			}
			// navgen flags every jump link bidirectional, so a drop is also planned as an impossible climb; past a jump's reach make it one-way, high end first.
			const float *linkFrom = c.startPos;
			const float *linkTo = c.endPos;
			bool linkBidir = c.bidir != 0;
			if ( !c.isLadder && fabsf( c.endPos[1] - c.startPos[1] ) > NAV_OFFMESH_MAX_JUMP_UP ) {
				linkBidir = false;
				if ( c.endPos[1] > c.startPos[1] ) {
					linkFrom = c.endPos;
					linkTo = c.startPos;
				}
			}
			scratchVerts.push_back( linkFrom[0] ); scratchVerts.push_back( linkFrom[1] ); scratchVerts.push_back( linkFrom[2] );
			scratchVerts.push_back( linkTo[0] ); scratchVerts.push_back( linkTo[1] ); scratchVerts.push_back( linkTo[2] );
			scratchRad.push_back( c.radius );
			scratchFlags.push_back( 1 );
			scratchAreas.push_back( 0 );
			scratchDir.push_back( linkBidir ? DT_OFFMESH_CON_BIDIR : 0 );
			scratchUserID.push_back( (unsigned int)i );
		}

		if ( !scratchRad.empty() ) {
			params->offMeshConVerts = scratchVerts.data();
			params->offMeshConRad = scratchRad.data();
			params->offMeshConFlags = scratchFlags.data();
			params->offMeshConAreas = scratchAreas.data();
			params->offMeshConDir = scratchDir.data();
			params->offMeshConUserID = scratchUserID.data();
			params->offMeshConCount = (int)scratchRad.size();
		} else {
			params->offMeshConCount = 0;
		}
	}
};

/*
======================
Nav_LookupOffMeshConn
======================
*/
const NavCacheOffMeshConn *Nav_LookupOffMeshConn( NavData_t *data, unsigned int userID ) {
	if ( !data || !data->meshProcess ) {
		return NULL;
	}
	const NavMeshProcess *meshProcess = static_cast<const NavMeshProcess *>( data->meshProcess );
	if ( userID >= meshProcess->conns.size() ) {
		return NULL;
	}
	return &meshProcess->conns[userID];
}

/*
=================
Nav_AutoBakeClass

Bakes classIndex's navcache from the map's .bsp and writes it to qpath, in-process, on the calling
(main) thread. Only called when nav_autobake is set and the cached file is missing or stale - this
runs the full Recast pipeline synchronously, so it can stall a cold map load for a while on a map
that hasn't been baked yet.
=================
*/
static bool Nav_AutoBakeClass( const NavBspSource_t *bsp, const navGenClass_t *cls, const char *qpath ) {
	if ( !bsp || !bsp->data || bsp->size <= 0 ) {
		Com_Printf( "Nav_AutoBakeClass: no BSP data for class %s\n", cls->name );
		return false;
	}

	navGeom_t geom;
	memset( &geom, 0, sizeof( geom ) );
	std::vector<navLadder_t> ladders;
	bool geomOk = NavGen_LoadGeometryFromMemory( bsp->data, (int)bsp->size, &geom, &ladders ) != 0;
	if ( !geomOk ) {
		Com_Printf( "Nav_AutoBakeClass: no walkable geometry extracted for class %s\n", cls->name );
		return false;
	}

	Com_Printf( "Nav_AutoBakeClass: no matching navmesh for class %s, baking %s now (this can take a while)...\n", cls->name, qpath );

	std::vector<unsigned char> bytes;
	bool bakeOk = NavGen_BakeClassToBuffer( &geom, cls, bytes, ladders ) != 0;
	NavGen_FreeGeometry( &geom );
	if ( !bakeOk || bytes.empty() ) {
		Com_Printf( "Nav_AutoBakeClass: bake failed for class %s\n", cls->name );
		return false;
	}

	FS_WriteFile( qpath, bytes.data(), (int)bytes.size() );
	Com_Printf( "Nav_AutoBakeClass: generated %s (%d bytes)\n", qpath, (int)bytes.size() );
	return true;
}

static bool NavCacheHeaderMatches( const NavCacheHeader &header, const NavBspSource_t *bsp, NavCacheHash_t configHash ) {
	if ( header.magic != NAVCACHE_MAGIC || header.version != NAVCACHE_VERSION ||
		 header.generatorVersion != NAVCACHE_GENERATOR_VERSION ) {
		return false;
	}
	if ( !bsp || !bsp->data || bsp->size <= 0 ) {
		return false;
	}
	if ( header.bspSize != (unsigned int)bsp->size ||
		 header.bspHashLo != bsp->hash.lo || header.bspHashHi != bsp->hash.hi ) {
		return false;
	}
	return header.bakeConfigHashLo == configHash.lo && header.bakeConfigHashHi == configHash.hi;
}

/*
============
Nav_LoadClass
============
*/
static bool Nav_LoadClass( const char *mapname, int classIndex, const NavBspSource_t *bsp ) {
	const navGenClass_t *cls = &navGenClasses[classIndex];
	NavData_t *data = &navData[classIndex];
	NavCacheHash_t configHash = NavGen_BakeConfigHash( cls );

	char qpath[MAX_QPATH];
	snprintf( qpath, sizeof( qpath ), "maps/nav/%s_%s.navcache", mapname, cls->name );

	void *buf = NULL;
	long len = FS_ReadFile( qpath, &buf );

	bool needsBake = len <= 0 || !buf;
	if ( !needsBake ) {
		if ( len < (long)sizeof( NavCacheHeader ) ) {
			needsBake = true;
		} else {
			NavCacheHeader peek;
			memcpy( &peek, buf, sizeof( peek ) );
			needsBake = !NavCacheHeaderMatches( peek, bsp, configHash );
		}
	}

	if ( needsBake ) {
		if ( !Cvar_VariableIntegerValue( "nav_autobake" ) ) {
			Com_Printf( "Nav_LoadClass: %s has no matching navcache (missing, stale, or incompatible)\n", qpath );
			if ( buf ) {
				FS_FreeFile( buf );
			}
			return false;
		}
		if ( buf ) {
			FS_FreeFile( buf );
			buf = NULL;
		}
		if ( Nav_AutoBakeClass( bsp, cls, qpath ) ) {
			len = FS_ReadFile( qpath, &buf );
		}
	}

	if ( len <= 0 || !buf ) {
		Com_Printf( "Nav_LoadClass: no navcache for %s (%s)\n", cls->name, qpath );
		return false;
	}

	const byte *cursor = (const byte *)buf;
	NavCacheHeader header;
	memcpy( &header, cursor, sizeof( header ) );
	cursor += sizeof( header );

	if ( !NavCacheHeaderMatches( header, bsp, configHash ) ) {
		Com_Printf( "Nav_LoadClass: %s has an unrecognized/stale navcache for this BSP or bake config, re-run navgen\n", qpath );
		FS_FreeFile( buf );
		return false;
	}

	// off-mesh links sit right after the header (see navgen_bake.cpp); NavMeshProcess needs them before any tile builds.
	std::vector<NavCacheOffMeshConn> offMeshConns( header.numOffMeshConns );
	if ( header.numOffMeshConns > 0 ) {
		memcpy( offMeshConns.data(), cursor, sizeof( NavCacheOffMeshConn ) * header.numOffMeshConns );
		cursor += sizeof( NavCacheOffMeshConn ) * header.numOffMeshConns;
	}

	dtTileCacheParams tcparams;
	memset( &tcparams, 0, sizeof( tcparams ) );
	VectorCopy( header.orig, tcparams.orig );
	tcparams.cs = header.cellSize;
	tcparams.ch = header.cellHeight;
	tcparams.width = header.tileSize;
	tcparams.height = header.tileSize;
	tcparams.walkableHeight = header.walkableHeight;
	tcparams.walkableRadius = header.walkableRadius;
	tcparams.walkableClimb = header.walkableClimb;
	tcparams.maxSimplificationError = header.maxSimplificationError;
	tcparams.maxTiles = header.numTiles > 0 ? header.numTiles : 1;
	tcparams.maxObstacles = 128; // doors/movers/constructibles, see nav_tilecache.cpp

	data->alloc = new dtTileCacheAlloc();
	data->compressor = new NavLoadPassthroughCompressor();
	NavMeshProcess *meshProcess = new NavMeshProcess();
	meshProcess->conns = offMeshConns;
	data->meshProcess = meshProcess;

	data->cache = new dtTileCache();
	if ( dtStatusFailed( data->cache->init( &tcparams, data->alloc, data->compressor, data->meshProcess ) ) ) {
		Com_Printf( "Nav_LoadClass: dtTileCache::init failed for %s\n", cls->name );
		FS_FreeFile( buf );
		return false;
	}

	dtNavMeshParams meshParams;
	memset( &meshParams, 0, sizeof( meshParams ) );
	VectorCopy( header.orig, meshParams.orig );
	meshParams.tileWidth = header.tileSize * header.cellSize;
	meshParams.tileHeight = header.tileSize * header.cellSize;
	int tileBits = rcMin( (int)dtIlog2( dtNextPow2( (unsigned int)tcparams.maxTiles ) ), 14 );
	int polyBits = 22 - tileBits;
	meshParams.maxTiles = 1 << tileBits;
	meshParams.maxPolys = 1 << polyBits;

	data->mesh = dtAllocNavMesh();
	if ( dtStatusFailed( data->mesh->init( &meshParams ) ) ) {
		Com_Printf( "Nav_LoadClass: dtNavMesh::init failed for %s\n", cls->name );
		FS_FreeFile( buf );
		return false;
	}

	int lastTx = -1, lastTy = -1;
	bool haveLast = false;
	int addOk = 0, addFail = 0, buildOk = 0, buildFail = 0;

	for ( int i = 0; i < header.numTiles; i++ ) {
		NavCacheTileEntry entry;
		memcpy( &entry, cursor, sizeof( entry ) );
		cursor += sizeof( entry );

		unsigned char *tileData = (unsigned char *)dtAlloc( entry.dataSize, DT_ALLOC_PERM );
		memcpy( tileData, cursor, entry.dataSize );
		cursor += entry.dataSize;

		dtCompressedTileRef ref;
		if ( dtStatusFailed( data->cache->addTile( tileData, entry.dataSize, DT_COMPRESSEDTILE_FREE_DATA, &ref ) ) ) {
			dtFree( tileData );
			addFail++;
			continue;
		}
		addOk++;

		if ( haveLast && ( entry.tx != lastTx || entry.ty != lastTy ) ) {
			if ( dtStatusFailed( data->cache->buildNavMeshTilesAt( lastTx, lastTy, data->mesh ) ) ) { buildFail++; } else { buildOk++; }
		}
		lastTx = entry.tx;
		lastTy = entry.ty;
		haveLast = true;
	}
	if ( haveLast ) {
		if ( dtStatusFailed( data->cache->buildNavMeshTilesAt( lastTx, lastTy, data->mesh ) ) ) { buildFail++; } else { buildOk++; }
	}

	FS_FreeFile( buf );

	{
		int totalPolys = 0;
		int totalLinks = 0, externalLinks = 0;
		const dtNavMesh *constMesh = data->mesh;
		for ( int i = 0; i < constMesh->getMaxTiles(); i++ ) {
			const dtMeshTile *tile = constMesh->getTile( i );
			if ( tile && tile->header ) {
				totalPolys += tile->header->polyCount;
				for ( int j = 0; j < tile->header->polyCount; j++ ) {
					const dtPoly *poly = &tile->polys[j];
					unsigned int linkIdx = poly->firstLink;
					while ( linkIdx != DT_NULL_LINK ) {
						const dtLink &link = tile->links[linkIdx];
						totalLinks++;
						if ( link.side != 0xff ) {
							externalLinks++;
						}
						linkIdx = link.next;
					}
				}
			}
		}
		Com_Printf( "Nav_LoadClass: %s addTile %d/%d ok, buildNavMeshTilesAt %d/%d ok, %d polys built, %d links (%d external), %d off-mesh links loaded\n",
					cls->name, addOk, addOk + addFail, buildOk, buildOk + buildFail, totalPolys, totalLinks, externalLinks, header.numOffMeshConns );
	}

	data->query = new dtNavMeshQuery();
	if ( dtStatusFailed( data->query->init( data->mesh, 2048 ) ) ) {
		Com_Printf( "Nav_LoadClass: dtNavMeshQuery::init failed for %s\n", cls->name );
		return false;
	}

	for ( int i = 0; i < NAV_MAX_TRACKED_AGENTS; i++ ) {
		data->crowdAgentIdx[i] = -1;
		data->crowdStuckTicks[i] = 0;
	}
	data->crowd = dtAllocCrowd();
	if ( !data->crowd || !data->crowd->init( NAV_CROWD_MAX_AGENTS, cls->radius, data->mesh ) ) {
		// advisory only - straight-path steering still works without it, see Nav_MoveToGoal.
		Com_Printf( "Nav_LoadClass: dtCrowd::init failed for %s, local avoidance disabled\n", cls->name );
		if ( data->crowd ) {
			dtFreeCrowd( data->crowd );
			data->crowd = NULL;
		}
	} else {
		// standard RecastDemo sample values - a reasonable default until this needs per-class tuning.
		dtObstacleAvoidanceParams avoidance;
		memset( &avoidance, 0, sizeof( avoidance ) );
		avoidance.velBias = 0.4f;
		avoidance.weightDesVel = 2.0f;
		avoidance.weightCurVel = 0.75f;
		avoidance.weightSide = 0.75f;
		avoidance.weightToi = 2.5f;
		avoidance.horizTime = 2.5f;
		avoidance.gridSize = 33;
		avoidance.adaptiveDivs = 7;
		avoidance.adaptiveRings = 2;
		avoidance.adaptiveDepth = 5;
		data->crowd->setObstacleAvoidanceParams( 0, &avoidance );
	}

	data->loaded = true;
	Com_Printf( "Nav_LoadClass: loaded %s (%d tile layers)\n", qpath, header.numTiles );
	return true;
}

/*
===========
Nav_LoadMap
===========
*/
void Nav_LoadMap( const char *mapname ) {
	// every tracked handle points at a cache we're about to delete below.
	Nav_ClearObstacles();

	char bspPath[MAX_QPATH];
	snprintf( bspPath, sizeof( bspPath ), "maps/%s.bsp", mapname );
	void *bspBuf = NULL;
	long bspLen = FS_ReadFile( bspPath, &bspBuf );
	NavBspSource_t bsp;
	bsp.data = ( bspLen > 0 && bspBuf ) ? (const unsigned char *)bspBuf : NULL;
	bsp.size = bsp.data ? bspLen : 0;
	bsp.hash = bsp.data ? NavCache_HashBytes( bsp.data, (size_t)bspLen ) : NavCache_HashInit();
	if ( !bsp.data ) {
		Com_Printf( "Nav_LoadMap: could not read %s; navmesh caches cannot be validated\n", bspPath );
	}

	for ( int i = 0; i < NAV_MAX_CLASSES; i++ ) {
		NavData_t *data = &navData[i];
		if ( data->crowd ) {
			dtFreeCrowd( data->crowd );
		}
		delete data->query;
		delete data->mesh;
		delete data->cache;
		delete data->alloc;
		delete data->compressor;
		delete data->meshProcess;
		memset( data, 0, sizeof( *data ) );

		Nav_LoadClass( mapname, i, &bsp );
	}
	if ( bspBuf ) {
		FS_FreeFile( bspBuf );
	}
}
