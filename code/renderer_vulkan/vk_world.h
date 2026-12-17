// vk_world.h -- uploads tr_world (see tr_bsp.h) into GPU buffers and draws it, culled per surface by tr_world.c.

#ifndef VK_WORLD_H_
#define VK_WORLD_H_

#include "tr_main.h" // cullPlane_t, NUM_FRUSTUM_PLANES

// Called once after RE_LoadWorldMap finishes parsing a map; safe to call again for a new map.
void vk_world_build( void );

// Frees the current world's GPU buffers; called by vk_world_build and at renderer shutdown.
void vk_world_clear( void );
void vk_world_shutdown( void );
void vk_world_refreshSamplers( void );

// Resets the shared dynamic-buffer write cursors; call once per real frame (vk_world_draw can run more than once per frame).
void vk_world_begin_frame( void );

void vk_world_draw( const float mvp[16], const float fogPush[12] );

void vk_world_draw_transparent( const float mvp[16], const float fogPush[12] );

void vk_world_draw_foliage( const refdef_t *fd, const float mvp[16], const float fogPush[12] );

void vk_world_draw_brushmodel( const refEntity_t *ent, int bmodelIndex, const float mvp[16], const float fogPush[12],
								 const cullPlane_t frustum[NUM_FRUSTUM_PLANES], qboolean transparentPass );

// First currently-visible isPortal surface (tr_shader.h), if any: its world-space plane plus a representative point (for tr_portal.c's RT_PORTALSURFACE search).
qboolean vk_world_findVisiblePortalSurface( vec3_t outNormal, float *outDist, vec3_t outPoint );

qboolean VK_WorldCullBeginView( void );
void VK_WorldCullMarkLeaf( int leafIndex );
void VK_WorldCullDispatch( const cullPlane_t frustum[NUM_FRUSTUM_PLANES], const vec3_t viewOrigin );

#endif // VK_WORLD_H_
