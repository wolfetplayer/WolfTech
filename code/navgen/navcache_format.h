// navcache_format.h -- on-disk format shared by navgen_bake.cpp (writer) and code/botlib/nav/nav_load.cpp (reader).

#ifndef __NAVCACHE_FORMAT_H
#define __NAVCACHE_FORMAT_H

static const int NAVCACHE_MAGIC = ( 'N' << 24 ) | ( 'G' << 16 ) | ( 'C' << 8 ) | '1';
static const int NAVCACHE_VERSION = 7;
static const unsigned int NAVCACHE_GENERATOR_VERSION = 1;

struct NavCacheHeader {
	int magic;
	int version;
	float cellSize;
	float cellHeight;
	float orig[3];
	int tileSize;
	int tw, th;
	int numTiles;
	// added in version 2: needed to rebuild dtTileCacheParams at load time.
	float walkableHeight;
	float walkableRadius;
	float walkableClimb;
	float maxSimplificationError;
	// added in version 3: jump/step-across links Recast can't connect as ordinary floor (see NavCacheOffMeshConn).
	int numOffMeshConns;
	unsigned int bspHashLo;
	unsigned int bspHashHi;
	unsigned int bspSize;
	unsigned int bakeConfigHashLo;
	unsigned int bakeConfigHashHi;
	unsigned int generatorVersion;
};

struct NavCacheTileEntry {
	int tx, ty, tlayer;
	int dataSize;
};

// a single bridged connection between two points not reachable as contiguous walkable floor; navmesh (Y-up) space, written right after the header.
struct NavCacheOffMeshConn {
	float startPos[3];
	float endPos[3];
	float radius;
	unsigned char bidir;
	unsigned char isLadder;  // added in version 5
	float wallNormal[3];     // added in version 6; navmesh Y-up space, only set when isLadder
};

#endif // __NAVCACHE_FORMAT_H
