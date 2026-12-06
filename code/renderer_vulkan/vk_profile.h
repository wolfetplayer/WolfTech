// vk_profile.h -- opt-in CPU/GPU timing for the Vulkan renderer's major per-frame passes (r_vk_profile). See vk_profile.c.

#ifndef VK_PROFILE_H_
#define VK_PROFILE_H_


typedef enum {
	VKPROF_SKY,
	VKPROF_WORLD,
	VKPROF_FOLIAGE,
	VKPROF_ENTITIES,
	VKPROF_ENTITY_BONES,
	VKPROF_ENTITY_LERP,
	VKPROF_ENTITY_STAGE_WRITE,
	VKPROF_TRANSPARENT,
	VKPROF_SHADOWS,
	VKPROF_POLY,
	VKPROF_FLARES,
	VKPROF_HUD2D,
	VKPROF_FRAME_SETUP,
	VKPROF_VIEW_SETUP,
	VKPROF_PRESENT,
	VKPROF_PRE_FRAME,
	VKPROF_BONE_CALC,
	VKPROF_WORLD_CPU_EXPAND,
	VKPROF_WORLD_DLIGHTS,
	VKPROF_SKY_BOX,
	VKPROF_SKY_CLOUDS,
	VKPROF_WORLD_DLIGHTS_GPU_BATCHES,
	VKPROF_ZONE_COUNT
} vkProfZone_t;

void vk_profile_init( void );
void vk_profile_shutdown( void );

void vk_profile_frame_begin( void );
void vk_profile_frame_end( void );
double vk_profile_last_frame_ms( void );


void vk_profile_zone_begin( vkProfZone_t zone );
void vk_profile_zone_end( vkProfZone_t zone );


void vk_profile_cpu_zone_begin( vkProfZone_t zone );
void vk_profile_cpu_zone_end( vkProfZone_t zone );


typedef enum {
	VKPROF_COUNT_ENTITIES_SUBMITTED,
	VKPROF_COUNT_WORLD_EXPAND_SURFS,
	VKPROF_COUNT_ENTITY_FULLLERP_KEYFRAME,
	VKPROF_COUNT_ENTITY_FULLLERP_SKELETAL,
	VKPROF_COUNT_ENTITY_SHADOW_POSLERP,
	VKPROF_COUNT_ENTITY_STAGE_VERTS,
	VKPROF_COUNTER_COUNT
} vkProfCounter_t;

// Adds amount into this interval's running total for counter. No-op unless r_vk_profile is nonzero.
void vk_profile_add_count( vkProfCounter_t counter, int amount );

#endif // VK_PROFILE_H_
