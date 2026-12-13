// tr_scene.c -- per-frame scene state, see tr_scene.h.

#include <string.h>

#include "tr_local.h"
#include "tr_scene.h"

static refEntity_t s_entities[MAX_REFENTITIES];
static int s_numEntities;
static int s_firstSceneEntity;

static dlight_t s_dlights[MAX_SCENE_DLIGHTS];
static int s_numDlights;
static int s_firstSceneDlight;

static cvar_t *r_dynamiclight;
static cvar_t *r_dlightScale;

static scenePoly_t s_polys[MAX_SCENE_POLYS];
static int s_numPolys;
static int s_firstScenePoly;
static polyVert_t s_polyVerts[MAX_SCENE_POLY_VERTS];
static int s_numPolyVerts;

static sceneCorona_t s_coronas[MAX_SCENE_CORONAS];
static int s_numCoronas;
static int s_firstSceneCorona;

static decalProjector_t s_decalProjectors[MAX_SCENE_DECAL_PROJECTORS];
static int s_numDecalProjectors;
static int s_firstSceneDecalProjector;

void R_ClearScene( void ) {
	s_numEntities = 0;
	s_firstSceneEntity = 0;
	s_numDlights = 0;
	s_firstSceneDlight = 0;
	s_numPolys = 0;
	s_firstScenePoly = 0;
	s_numPolyVerts = 0;
	s_numCoronas = 0;
	s_firstSceneCorona = 0;
	s_numDecalProjectors = 0;
	s_firstSceneDecalProjector = 0;
}

void R_AdvanceSceneWindow( void ) {
	s_firstSceneEntity = s_numEntities;
	s_firstSceneDlight = s_numDlights;
	s_firstScenePoly = s_numPolys;
	s_firstSceneCorona = s_numCoronas;
	s_firstSceneDecalProjector = s_numDecalProjectors;
}

void R_AddRefEntityToScene( const refEntity_t *ent ) {
	// RF_THIRD_PERSON entities (the player's own body, etc.) are meant for mirrors/portals only, which we don't have.
	if ( ent->renderfx & RF_THIRD_PERSON ) {
		return;
	}
	if ( s_numEntities >= MAX_REFENTITIES ) {
		return; // dropped, same cap the opengl1 renderer enforces
	}
	s_entities[s_numEntities++] = *ent;
}

void R_AddLightToScene( const vec3_t org, float intensity, float r, float g, float b, int overdraw ) {
	dlight_t *dl;
	float scale, mul;

	if ( !r_dynamiclight ) {
		r_dynamiclight = ri.Cvar_Get( "r_dynamiclight", "1", CVAR_ARCHIVE );
		r_dlightScale = ri.Cvar_Get( "r_dlightScale", "1.0", CVAR_ARCHIVE );
	}

	if ( intensity <= 0.0f || s_numDlights >= MAX_SCENE_DLIGHTS ) {
		return;
	}

	if ( !( overdraw & REF_FORCE_DLIGHT ) && r_dynamiclight->integer != 1 ) {
		return;
	}

	scale = r_dlightScale->value;
	if ( scale <= 0.0f ) {
		return;
	}

	overdraw &= ~REF_FORCE_DLIGHT;
	overdraw &= ~REF_JUNIOR_DLIGHT;
	overdraw &= ~REF_MUZZLEFLASH_DLIGHT;
	if ( overdraw == 10 || overdraw == 11 ) {
		overdraw = 0;
	}

	dl = &s_dlights[s_numDlights++];
	VectorCopy( org, dl->origin );
	dl->radius = intensity * scale;

	mul = (float)( overdraw + 1 );
	dl->color[0] = r * mul;
	dl->color[1] = g * mul;
	dl->color[2] = b * mul;
}

// numVerts copies of the same poly, same contract as RE_AddPolyToScene's loop in the reference renderer.
void RE_AddPolysToScene( qhandle_t hShader, int numVerts, const polyVert_t *verts, int numPolys ) {
	int i;
	for ( i = 0; i < numPolys; i++ ) {
		RE_AddPolyToScene( hShader, numVerts, verts + (size_t)i * numVerts );
	}
}

void RE_AddPolyToScene( qhandle_t hShader, int numVerts, const polyVert_t *verts ) {
	scenePoly_t *poly;

	if ( !hShader || numVerts <= 0 ) {
		return;
	}
	if ( s_numPolys >= MAX_SCENE_POLYS || s_numPolyVerts + numVerts > MAX_SCENE_POLY_VERTS ) {
		return; // dropped -- out of room this frame
	}

	poly = &s_polys[s_numPolys++];
	poly->shader = hShader;
	poly->firstVert = s_numPolyVerts;
	poly->numVerts = numVerts;

	memcpy( &s_polyVerts[s_numPolyVerts], verts, (size_t)numVerts * sizeof( *verts ) );
	s_numPolyVerts += numVerts;
}

const refEntity_t *R_GetSceneEntities( int *outCount ) {
	*outCount = s_numEntities - s_firstSceneEntity;
	return &s_entities[s_firstSceneEntity];
}

const dlight_t *R_GetSceneDlights( int *outCount ) {
	*outCount = s_numDlights - s_firstSceneDlight;
	return &s_dlights[s_firstSceneDlight];
}

const scenePoly_t *R_GetScenePolys( int *outCount ) {
	*outCount = s_numPolys - s_firstScenePoly;
	return &s_polys[s_firstScenePoly];
}

const polyVert_t *R_GetScenePolyVerts( void ) {
	return s_polyVerts;
}

void R_AddCoronaToScene( const vec3_t org, float r, float g, float b, float scale, int id, int flags ) {
	sceneCorona_t *cor;

	if ( s_numCoronas >= MAX_SCENE_CORONAS ) {
		return;
	}

	cor = &s_coronas[s_numCoronas++];
	VectorCopy( org, cor->origin );
	cor->color[0] = r;
	cor->color[1] = g;
	cor->color[2] = b;
	cor->scale = scale;
	cor->id = id;
	cor->flags = flags;
}

const sceneCorona_t *R_GetSceneCoronas( int *outCount ) {
	*outCount = s_numCoronas - s_firstSceneCorona;
	return &s_coronas[s_firstSceneCorona];
}

void R_ProjectDecal( qhandle_t hShader, int orientation, const vec3_t points[4], const vec3_t projection, const byte color[4] ) {
	decalProjector_t *dp;

	if ( !hShader || s_numDecalProjectors >= MAX_SCENE_DECAL_PROJECTORS ) {
		return;
	}

	dp = &s_decalProjectors[s_numDecalProjectors++];
	dp->shader = hShader;
	dp->orientation = orientation;
	memcpy( dp->points, points, sizeof( dp->points ) );
	VectorCopy( projection, dp->projection );
	memcpy( dp->color, color, sizeof( dp->color ) );
}

const decalProjector_t *R_GetSceneDecalProjectors( int *outCount ) {
	*outCount = s_numDecalProjectors - s_firstSceneDecalProjector;
	return &s_decalProjectors[s_firstSceneDecalProjector];
}

static qboolean s_portalRenderedThisFrame;
static qboolean s_mainRenderedThisFrame;

void R_BeginFrameSkyboxOrder( void ) {
	s_portalRenderedThisFrame = qfalse;
	s_mainRenderedThisFrame = qfalse;
}

qboolean R_PortalSceneRenderedThisFrame( void ) {
	return s_portalRenderedThisFrame;
}

qboolean R_MainSceneRenderedThisFrame( void ) {
	return s_mainRenderedThisFrame;
}

void R_NotePortalSceneRendered( void ) {
	s_portalRenderedThisFrame = qtrue;
}

void R_NoteMainSceneRendered( void ) {
	s_mainRenderedThisFrame = qtrue;
}
