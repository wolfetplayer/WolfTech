// vk_init.c -- bring-up/teardown order for the Vulkan pieces, adapted from vkQuake3 (GPLv2-or-later); RE_Shutdown in tr_init.c must free all descriptors before this destroys their pool.

#include <string.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_swapchain.h"
#include "vk_cmd.h"
#include "vk_frame.h"
#include "vk_shaders.h"
#include "vk_pipelines.h"
#include "vk_depth.h"
#include "vk_soft.h"
#include "vk_capture.h"
#include "vk_gamma.h"
#include "vk_bloom.h"
#include "vk_ssao.h"
#include "vk_draw2d.h"
#include "vk_draw3d.h"
#include "vk_entity.h"
#include "vk_sky.h"
#include "vk_poly.h"
#include "vk_rail.h"
#include "vk_world.h"
#include "vk_flares.h"
#include "vk_shadows.h"
#include "vk_profile.h"
#include "glConfig.h"
#include "vk_init.h"

void vk_initialize( void ) {
	int width, height;

	vk_createWindow();

	vk_getProcAddress();

	vk_createSwapChain( vk.device, vk.surface, vk.surface_format );

	vk_create_sync_primitives();

	ri.Printf( PRINT_ALL, " Create command pool: vk.command_pool \n" );
	vk_create_command_pool( &vk.command_pool );

	ri.Printf( PRINT_ALL, " Create command buffers: vk.command_buffers \n" );
	vk_create_command_buffers( vk.command_pool, vk.command_buffers, VK_FRAMES_IN_FLIGHT );
	vk_create_command_buffers( vk.command_pool, vk.cull_command_buffers, VK_FRAMES_IN_FLIGHT );

	R_GetWinResolution( &width, &height );
	vk_createDepthResources( (uint32_t)width, (uint32_t)height );
	vk_createSceneColorImage( (uint32_t)width, (uint32_t)height );

	vk_createRenderPass();
	vk_create2DRenderPass();
	vk_createSoftRenderPass();
	vk_createResumeRenderPass();

	vk_createFrameBuffers( (uint32_t)width, (uint32_t)height );

	vk_createPipelineLayout();
	vk_createPipelineCache();
	vk_createBindlessResources();

	vk_soft_init();
	vk_soft_createResources( (uint32_t)width, (uint32_t)height );

	vk_loadShaderModules();

	vk_gamma_init();
	vk_gamma_createResources( (uint32_t)width, (uint32_t)height );

	vk_bloom_init();
	vk_bloom_createResources( (uint32_t)width, (uint32_t)height );

	vk_ssao_init();
	vk_ssao_createResources( (uint32_t)width, (uint32_t)height );

	vk_capture_init();
	vk_capture_createResources( (uint32_t)width, (uint32_t)height );

	vk_create2DPipelines();
	vk_create3DPipelines();

	vk_draw2d_init();
	vk_draw3d_init();
	vk_entity_init();
	vk_sky_init();
	vk_poly_init();
	vk_rail_init();
	vk_flares_init();
	vk_shadows_init();
	vk_profile_init();

	vk.isInitialized = VK_TRUE;
}

void vk_shutdown( void ) {
	ri.Printf( PRINT_ALL, "vk_shutdown()\n" );

	if ( vk.deviceLostFatal ) {
		ri.Printf( PRINT_WARNING, "Vulkan: skipping renderer teardown after fatal device loss\n" );
		vk.isInitialized = VK_FALSE;
		return;
	}

	if ( vk.device != VK_NULL_HANDLE ) {
		vk_check_device_lost( qvkDeviceWaitIdle( vk.device ), "vkDeviceWaitIdle" );
	}

	vk_profile_shutdown();
	vk_world_shutdown();
	vk_shadows_shutdown();
	vk_flares_shutdown();
	vk_rail_shutdown();
	vk_poly_shutdown();
	vk_sky_shutdown();
	vk_entity_shutdown();
	vk_draw3d_shutdown();
	vk_draw2d_shutdown();

	vk_destroy3DPipelines();
	vk_destroy2DPipelines();

	vk_destroyShaderModules();

	vk_soft_destroyResources();
	vk_soft_shutdown();

	vk_capture_destroyResources();
	vk_capture_shutdown();

	vk_ssao_destroyResources();
	vk_ssao_shutdown();

	vk_bloom_destroyResources();
	vk_bloom_shutdown();

	vk_gamma_destroyResources();
	vk_gamma_shutdown();

	vk_destroyBindlessResources();
	vk_destroyPipelineCache();
	vk_destroyPipelineLayout(); // frees vk.descriptor_pool

	vk_destroyFrameBuffers();

	vk_destroyRenderPass();
	vk_destroy2DRenderPass();
	vk_destroySoftRenderPass();
	vk_destroyResumeRenderPass();

	vk_destroySceneColorImage();
	vk_destroyDepthResources();

	vk_destroy_sync_primitives();

	vk_destroy_commands();

	vk_destroySwapChain();

	vk_clearProcAddress();

	ri.Printf( PRINT_ALL, " clear vk struct: vk \n" );
	memset( &vk, 0, sizeof( vk ) );

	vk.isInitialized = VK_FALSE;
}
