// navgen_bake.h -- Recast/DetourTileCache bake pipeline for one agent class.

#ifndef __NAVGEN_BAKE_H
#define __NAVGEN_BAKE_H

#include <vector>

#include "navgen_geom.h"
#include "navgen_classes.h"
#include "navcache_hash.h"

// bakes geom for cls into <outDir>/<mapName>_<cls->name>.navcache; qfalse on failure.
int NavGen_BakeClass( const navGeom_t *geom, const navGenClass_t *cls, const char *mapName, const char *outDir,
					  const std::vector<navLadder_t> &ladders );

// same bake, serialized into memory instead of written to an OS path (e.g. for the engine's FS_WriteFile); qfalse on failure.
int NavGen_BakeClassToBuffer( const navGeom_t *geom, const navGenClass_t *cls, std::vector<unsigned char> &outBytes,
							  const std::vector<navLadder_t> &ladders );

NavCacheHash_t NavGen_BakeConfigHash( const navGenClass_t *cls );

#endif // __NAVGEN_BAKE_H
