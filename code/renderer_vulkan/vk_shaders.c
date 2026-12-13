// vk_shaders.c -- creates VkShaderModules from shaders/Compiled/*.c.

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_shaders.h"

VkShaderModule vk_single_texture_vs;
VkShaderModule vk_single_texture_fs;
VkShaderModule vk_single_texture_soft_fs;

VkShaderModule vk_world_lightmap_vs;
VkShaderModule vk_world_lightmap_fs;

VkShaderModule vk_world_static_vs;
VkShaderModule vk_world_static_clip_vs;
VkShaderModule vk_world_static_bindless_vs;
VkShaderModule vk_world_static_bindless_fs;
VkShaderModule vk_world_static_wave_vs;

VkShaderModule vk_ui_bindless_vs;
VkShaderModule vk_ui_bindless_fs;

VkShaderModule vk_multi_texture_vs;
VkShaderModule vk_multi_texture_fs;

VkShaderModule vk_single_texture_clip_vs;
VkShaderModule vk_world_lightmap_clip_vs;

VkShaderModule vk_entity_lerp_vs;
VkShaderModule vk_entity_lerp_envmap_vs;
VkShaderModule vk_entity_lerp_envmap_static_vs;
VkShaderModule vk_entity_lerp_multitex_vs;

VkShaderModule vk_entity_skin_vs;
VkShaderModule vk_entity_skin_multitex_vs;

VkShaderModule vk_entity_lerp_bindless_vs;
VkShaderModule vk_entity_skin_bindless_vs;
VkShaderModule vk_entity_skin_bindless_instanced_vs;
VkShaderModule vk_entity_bindless_fs;

VkShaderModule vk_entity_instanced_vs;

VkShaderModule vk_world_foliage_instanced_vs;

VkShaderModule vk_world_foliage_wave_vs;

VkShaderModule vk_world_dlight_vs;
VkShaderModule vk_world_dlight_wave_vs;
VkShaderModule vk_world_dlight_pixel_vs;
VkShaderModule vk_world_dlight_pixel_wave_vs;
VkShaderModule vk_world_dlight_pixel_fs;

VkShaderModule vk_world_cull_cs;

VkShaderModule vk_luminance_fs;
VkShaderModule vk_capture_copy_fs;

VkShaderModule vk_fullscreen_vs;
VkShaderModule vk_gamma_fs;

VkShaderModule vk_bloom_extract_fs;
VkShaderModule vk_bloom_downsample_fs;
VkShaderModule vk_bloom_upsample_fs;
VkShaderModule vk_bloom_composite_fs;

VkShaderModule vk_ssao_fs;
VkShaderModule vk_ssao_blur_fs;
VkShaderModule vk_ssao_composite_fs;

static void create_shader_module( const unsigned char *bytes, int count, VkShaderModule *pModule ) {
	VkShaderModuleCreateInfo desc;
	desc.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.codeSize = (size_t)count;
	desc.pCode = (const uint32_t *)bytes;
	VK_CHECK( qvkCreateShaderModule( vk.device, &desc, NULL, pModule ) );
}

void vk_loadShaderModules( void ) {
	extern unsigned char single_texture_vert_spv[];
	extern int single_texture_vert_spv_size;
	extern unsigned char single_texture_frag_spv[];
	extern int single_texture_frag_spv_size;
	extern unsigned char single_texture_soft_frag_spv[];
	extern int single_texture_soft_frag_spv_size;
	extern unsigned char world_lightmap_vert_spv[];
	extern int world_lightmap_vert_spv_size;
	extern unsigned char world_lightmap_frag_spv[];
	extern int world_lightmap_frag_spv_size;
	extern unsigned char world_static_vert_spv[];
	extern int world_static_vert_spv_size;
	extern unsigned char world_static_clip_vert_spv[];
	extern int world_static_clip_vert_spv_size;
	extern unsigned char world_static_wave_vert_spv[];
	extern int world_static_wave_vert_spv_size;
	extern unsigned char world_static_bindless_vert_spv[];
	extern int world_static_bindless_vert_spv_size;
	extern unsigned char world_static_bindless_frag_spv[];
	extern int world_static_bindless_frag_spv_size;
	extern unsigned char ui_bindless_vert_spv[];
	extern int ui_bindless_vert_spv_size;
	extern unsigned char ui_bindless_frag_spv[];
	extern int ui_bindless_frag_spv_size;
	extern unsigned char multi_texture_vert_spv[];
	extern int multi_texture_vert_spv_size;
	extern unsigned char multi_texture_frag_spv[];
	extern int multi_texture_frag_spv_size;
	extern unsigned char single_texture_clip_vert_spv[];
	extern int single_texture_clip_vert_spv_size;
	extern unsigned char world_lightmap_clip_vert_spv[];
	extern int world_lightmap_clip_vert_spv_size;
	extern unsigned char entity_lerp_vert_spv[];
	extern int entity_lerp_vert_spv_size;
	extern unsigned char entity_lerp_envmap_vert_spv[];
	extern int entity_lerp_envmap_vert_spv_size;
	extern unsigned char entity_lerp_envmap_static_vert_spv[];
	extern int entity_lerp_envmap_static_vert_spv_size;
	extern unsigned char entity_lerp_multitex_vert_spv[];
	extern int entity_lerp_multitex_vert_spv_size;
	extern unsigned char entity_skin_vert_spv[];
	extern int entity_skin_vert_spv_size;
	extern unsigned char entity_skin_multitex_vert_spv[];
	extern int entity_skin_multitex_vert_spv_size;
	extern unsigned char entity_lerp_bindless_vert_spv[];
	extern int entity_lerp_bindless_vert_spv_size;
	extern unsigned char entity_skin_bindless_vert_spv[];
	extern int entity_skin_bindless_vert_spv_size;
	extern unsigned char entity_skin_bindless_instanced_vert_spv[];
	extern int entity_skin_bindless_instanced_vert_spv_size;
	extern unsigned char entity_bindless_frag_spv[];
	extern int entity_bindless_frag_spv_size;
	extern unsigned char entity_instanced_vert_spv[];
	extern int entity_instanced_vert_spv_size;
	extern unsigned char world_foliage_instanced_vert_spv[];
	extern int world_foliage_instanced_vert_spv_size;
	extern unsigned char world_foliage_wave_vert_spv[];
	extern int world_foliage_wave_vert_spv_size;
	extern unsigned char world_dlight_vert_spv[];
	extern int world_dlight_vert_spv_size;
	extern unsigned char world_dlight_wave_vert_spv[];
	extern int world_dlight_wave_vert_spv_size;
	extern unsigned char world_dlight_pixel_vert_spv[];
	extern int world_dlight_pixel_vert_spv_size;
	extern unsigned char world_dlight_pixel_wave_vert_spv[];
	extern int world_dlight_pixel_wave_vert_spv_size;
	extern unsigned char world_dlight_pixel_frag_spv[];
	extern int world_dlight_pixel_frag_spv_size;
	extern unsigned char world_cull_comp_spv[];
	extern int world_cull_comp_spv_size;
	extern unsigned char luminance_frag_spv[];
	extern int luminance_frag_spv_size;
	extern unsigned char capture_copy_frag_spv[];
	extern int capture_copy_frag_spv_size;
	extern unsigned char fullscreen_vert_spv[];
	extern int fullscreen_vert_spv_size;
	extern unsigned char gamma_frag_spv[];
	extern int gamma_frag_spv_size;
	extern unsigned char bloom_extract_frag_spv[];
	extern int bloom_extract_frag_spv_size;
	extern unsigned char bloom_downsample_frag_spv[];
	extern int bloom_downsample_frag_spv_size;
	extern unsigned char bloom_upsample_frag_spv[];
	extern int bloom_upsample_frag_spv_size;
	extern unsigned char bloom_composite_frag_spv[];
	extern int bloom_composite_frag_spv_size;
	extern unsigned char ssao_frag_spv[];
	extern int ssao_frag_spv_size;
	extern unsigned char ssao_blur_frag_spv[];
	extern int ssao_blur_frag_spv_size;
	extern unsigned char ssao_composite_frag_spv[];
	extern int ssao_composite_frag_spv_size;

	create_shader_module( single_texture_vert_spv, single_texture_vert_spv_size, &vk_single_texture_vs );
	create_shader_module( single_texture_frag_spv, single_texture_frag_spv_size, &vk_single_texture_fs );
	create_shader_module( single_texture_soft_frag_spv, single_texture_soft_frag_spv_size, &vk_single_texture_soft_fs );
	create_shader_module( world_lightmap_vert_spv, world_lightmap_vert_spv_size, &vk_world_lightmap_vs );
	create_shader_module( world_lightmap_frag_spv, world_lightmap_frag_spv_size, &vk_world_lightmap_fs );
	create_shader_module( world_static_vert_spv, world_static_vert_spv_size, &vk_world_static_vs );
	create_shader_module( world_static_clip_vert_spv, world_static_clip_vert_spv_size, &vk_world_static_clip_vs );
	create_shader_module( world_static_wave_vert_spv, world_static_wave_vert_spv_size, &vk_world_static_wave_vs );
	create_shader_module( world_static_bindless_vert_spv, world_static_bindless_vert_spv_size, &vk_world_static_bindless_vs );
	create_shader_module( world_static_bindless_frag_spv, world_static_bindless_frag_spv_size, &vk_world_static_bindless_fs );
	create_shader_module( ui_bindless_vert_spv, ui_bindless_vert_spv_size, &vk_ui_bindless_vs );
	create_shader_module( ui_bindless_frag_spv, ui_bindless_frag_spv_size, &vk_ui_bindless_fs );
	create_shader_module( multi_texture_vert_spv, multi_texture_vert_spv_size, &vk_multi_texture_vs );
	create_shader_module( multi_texture_frag_spv, multi_texture_frag_spv_size, &vk_multi_texture_fs );
	create_shader_module( single_texture_clip_vert_spv, single_texture_clip_vert_spv_size, &vk_single_texture_clip_vs );
	create_shader_module( world_lightmap_clip_vert_spv, world_lightmap_clip_vert_spv_size, &vk_world_lightmap_clip_vs );
	create_shader_module( entity_lerp_vert_spv, entity_lerp_vert_spv_size, &vk_entity_lerp_vs );
	// Stubbed out (size 0) until compiled by hand -- see shaders/Compiled/gen_spv_c.py; vk_entity.c checks vk_entity_lerp_envmap_vs != VK_NULL_HANDLE and falls back to the CPU path until then.
	if ( entity_lerp_envmap_vert_spv_size > 0 ) {
		create_shader_module( entity_lerp_envmap_vert_spv, entity_lerp_envmap_vert_spv_size, &vk_entity_lerp_envmap_vs );
	} else {
		vk_entity_lerp_envmap_vs = VK_NULL_HANDLE;
	}
	if ( entity_lerp_envmap_static_vert_spv_size > 0 ) {
		create_shader_module( entity_lerp_envmap_static_vert_spv, entity_lerp_envmap_static_vert_spv_size, &vk_entity_lerp_envmap_static_vs );
	} else {
		vk_entity_lerp_envmap_static_vs = VK_NULL_HANDLE;
	}
	create_shader_module( entity_lerp_multitex_vert_spv, entity_lerp_multitex_vert_spv_size, &vk_entity_lerp_multitex_vs );
	create_shader_module( entity_skin_vert_spv, entity_skin_vert_spv_size, &vk_entity_skin_vs );
	create_shader_module( entity_skin_multitex_vert_spv, entity_skin_multitex_vert_spv_size, &vk_entity_skin_multitex_vs );
	create_shader_module( entity_lerp_bindless_vert_spv, entity_lerp_bindless_vert_spv_size, &vk_entity_lerp_bindless_vs );
	create_shader_module( entity_skin_bindless_vert_spv, entity_skin_bindless_vert_spv_size, &vk_entity_skin_bindless_vs );
	create_shader_module( entity_skin_bindless_instanced_vert_spv, entity_skin_bindless_instanced_vert_spv_size, &vk_entity_skin_bindless_instanced_vs );
	create_shader_module( entity_bindless_frag_spv, entity_bindless_frag_spv_size, &vk_entity_bindless_fs );
	create_shader_module( entity_instanced_vert_spv, entity_instanced_vert_spv_size, &vk_entity_instanced_vs );
	create_shader_module( world_foliage_instanced_vert_spv, world_foliage_instanced_vert_spv_size, &vk_world_foliage_instanced_vs );
	if ( world_foliage_wave_vert_spv_size > 0 ) {
		create_shader_module( world_foliage_wave_vert_spv, world_foliage_wave_vert_spv_size, &vk_world_foliage_wave_vs );
	} else {
		vk_world_foliage_wave_vs = VK_NULL_HANDLE;
	}
	create_shader_module( world_dlight_vert_spv, world_dlight_vert_spv_size, &vk_world_dlight_vs );
	create_shader_module( world_dlight_wave_vert_spv, world_dlight_wave_vert_spv_size, &vk_world_dlight_wave_vs );
	create_shader_module( world_dlight_pixel_vert_spv, world_dlight_pixel_vert_spv_size, &vk_world_dlight_pixel_vs );
	create_shader_module( world_dlight_pixel_wave_vert_spv, world_dlight_pixel_wave_vert_spv_size, &vk_world_dlight_pixel_wave_vs );
	create_shader_module( world_dlight_pixel_frag_spv, world_dlight_pixel_frag_spv_size, &vk_world_dlight_pixel_fs );
	create_shader_module( world_cull_comp_spv, world_cull_comp_spv_size, &vk_world_cull_cs );
	create_shader_module( luminance_frag_spv, luminance_frag_spv_size, &vk_luminance_fs );
	create_shader_module( capture_copy_frag_spv, capture_copy_frag_spv_size, &vk_capture_copy_fs );
	create_shader_module( fullscreen_vert_spv, fullscreen_vert_spv_size, &vk_fullscreen_vs );
	create_shader_module( gamma_frag_spv, gamma_frag_spv_size, &vk_gamma_fs );
	create_shader_module( bloom_extract_frag_spv, bloom_extract_frag_spv_size, &vk_bloom_extract_fs );
	create_shader_module( bloom_downsample_frag_spv, bloom_downsample_frag_spv_size, &vk_bloom_downsample_fs );
	create_shader_module( bloom_upsample_frag_spv, bloom_upsample_frag_spv_size, &vk_bloom_upsample_fs );
	create_shader_module( bloom_composite_frag_spv, bloom_composite_frag_spv_size, &vk_bloom_composite_fs );
	create_shader_module( ssao_frag_spv, ssao_frag_spv_size, &vk_ssao_fs );
	create_shader_module( ssao_blur_frag_spv, ssao_blur_frag_spv_size, &vk_ssao_blur_fs );
	create_shader_module( ssao_composite_frag_spv, ssao_composite_frag_spv_size, &vk_ssao_composite_fs );
}

void vk_destroyShaderModules( void ) {
	qvkDestroyShaderModule( vk.device, vk_single_texture_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_single_texture_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_single_texture_soft_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_lightmap_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_lightmap_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_static_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_static_clip_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_static_wave_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_static_bindless_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_static_bindless_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_ui_bindless_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_ui_bindless_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_multi_texture_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_multi_texture_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_single_texture_clip_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_lightmap_clip_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_lerp_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_lerp_envmap_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_lerp_envmap_static_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_lerp_multitex_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_skin_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_skin_multitex_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_lerp_bindless_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_skin_bindless_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_skin_bindless_instanced_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_bindless_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_entity_instanced_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_foliage_instanced_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_foliage_wave_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_dlight_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_dlight_wave_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_dlight_pixel_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_dlight_pixel_wave_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_dlight_pixel_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_world_cull_cs, NULL );
	qvkDestroyShaderModule( vk.device, vk_luminance_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_capture_copy_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_fullscreen_vs, NULL );
	qvkDestroyShaderModule( vk.device, vk_gamma_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_bloom_extract_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_bloom_downsample_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_bloom_upsample_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_bloom_composite_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_ssao_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_ssao_blur_fs, NULL );
	qvkDestroyShaderModule( vk.device, vk_ssao_composite_fs, NULL );
}
