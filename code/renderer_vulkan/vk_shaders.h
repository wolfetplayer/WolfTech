// vk_shaders.h -- loads precompiled SPIR-V modules from shaders/Compiled/*.c (single_texture started from vkQuake3, GPLv2-or-later, now modified; world_lightmap is ours).

#ifndef VK_SHADERS_H_
#define VK_SHADERS_H_

void vk_loadShaderModules( void );
void vk_destroyShaderModules( void );

extern VkShaderModule vk_single_texture_vs;
extern VkShaderModule vk_single_texture_fs;
extern VkShaderModule vk_single_texture_soft_fs;

extern VkShaderModule vk_world_lightmap_vs;
extern VkShaderModule vk_world_lightmap_fs;

extern VkShaderModule vk_world_static_vs;
extern VkShaderModule vk_world_static_clip_vs;
extern VkShaderModule vk_world_static_bindless_vs;
extern VkShaderModule vk_world_static_bindless_fs;
extern VkShaderModule vk_world_static_wave_vs;

extern VkShaderModule vk_ui_bindless_vs;
extern VkShaderModule vk_ui_bindless_fs;

extern VkShaderModule vk_multi_texture_vs;
extern VkShaderModule vk_multi_texture_fs;

// Hardware-gl_ClipDistance twins, used only when vk.features.shaderClipDistance is true (vk_pipelines.c).
extern VkShaderModule vk_single_texture_clip_vs;
extern VkShaderModule vk_world_lightmap_clip_vs;

// Entity GPU vertex-lerp (MD3/MDC); pair with single_texture_fs/multi_texture_fs, no fragment-shader change needed. See vk_getPipelineEntityLerp/vk_getPipelineEntityLerpMultiTex.
extern VkShaderModule vk_entity_lerp_vs;
extern VkShaderModule vk_entity_lerp_envmap_vs; // VK_NULL_HANDLE until shaders/entity_lerp_envmap.vert is compiled -- see vk_shaders.c's vk_loadShaderModules
extern VkShaderModule vk_entity_lerp_envmap_static_vs;
extern VkShaderModule vk_entity_lerp_multitex_vs;

// Entity GPU bone-skinning (MDS/MDM); same fragment-shader reuse. See vk_getPipelineEntitySkin/vk_getPipelineEntitySkinMultiTex.
extern VkShaderModule vk_entity_skin_vs;
extern VkShaderModule vk_entity_skin_multitex_vs;

extern VkShaderModule vk_entity_lerp_bindless_vs;
extern VkShaderModule vk_entity_skin_bindless_vs;
extern VkShaderModule vk_entity_skin_bindless_instanced_vs;
extern VkShaderModule vk_entity_bindless_fs;

extern VkShaderModule vk_entity_instanced_vs;

extern VkShaderModule vk_world_foliage_instanced_vs;

extern VkShaderModule vk_world_foliage_wave_vs;

extern VkShaderModule vk_world_dlight_vs;
extern VkShaderModule vk_world_dlight_wave_vs;
extern VkShaderModule vk_world_dlight_pixel_vs;
extern VkShaderModule vk_world_dlight_pixel_wave_vs;
extern VkShaderModule vk_world_dlight_pixel_fs;

extern VkShaderModule vk_world_cull_cs;

extern VkShaderModule vk_luminance_fs;
extern VkShaderModule vk_capture_copy_fs;

extern VkShaderModule vk_fullscreen_vs;
extern VkShaderModule vk_gamma_fs;

extern VkShaderModule vk_bloom_extract_fs;
extern VkShaderModule vk_bloom_downsample_fs;
extern VkShaderModule vk_bloom_upsample_fs;
extern VkShaderModule vk_bloom_composite_fs;

extern VkShaderModule vk_ssao_fs;
extern VkShaderModule vk_ssao_blur_fs;
extern VkShaderModule vk_ssao_composite_fs;

#endif // VK_SHADERS_H_
