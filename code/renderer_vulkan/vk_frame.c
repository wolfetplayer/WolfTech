// vk_frame.c -- per-frame acquire/render-pass/present cycle, adapted from vkQuake3 (GPLv2-or-later); the render pass owns layout transitions, so no manual barrier is needed here.

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_cmd.h"
#include "vk_swapchain.h"
#include "glConfig.h"
#include "vk_frame.h"

// Indexed by frame slot (vk_current_frame_slot) -- paired with that slot's command buffer/fence.
static VkSemaphore sema_imageAvailable[VK_FRAMES_IN_FLIGHT];
static VkSemaphore sema_cullDone[VK_FRAMES_IN_FLIGHT];
// Indexed by swapchain image, not frame slot: present/acquire order isn't guaranteed to match submission order closely enough to reuse a frame-slot-indexed semaphore here.
static VkSemaphore sema_renderFinished[MAX_SWAPCHAIN_IMAGES];
static VkFence fence_renderFinished[VK_FRAMES_IN_FLIGHT];

static uint32_t s_frameSlot;
static qboolean s_swapchainSuboptimal;

uint32_t vk_current_frame_slot( void ) {
	return s_frameSlot;
}

void vk_create_sync_primitives( void ) {
	VkSemaphoreCreateInfo desc;
	VkFenceCreateInfo fence_desc;
	uint32_t i;

	desc.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;

	for ( i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VK_CHECK( qvkCreateSemaphore( vk.device, &desc, NULL, &sema_imageAvailable[i] ) );
		VK_CHECK( qvkCreateSemaphore( vk.device, &desc, NULL, &sema_cullDone[i] ) );
	}
	for ( i = 0; i < vk.swapchain_image_count; i++ ) {
		VK_CHECK( qvkCreateSemaphore( vk.device, &desc, NULL, &sema_renderFinished[i] ) );
	}

	fence_desc.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	fence_desc.pNext = NULL;
	fence_desc.flags = VK_FENCE_CREATE_SIGNALED_BIT;

	for ( i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VK_CHECK( qvkCreateFence( vk.device, &fence_desc, NULL, &fence_renderFinished[i] ) );
	}

	s_frameSlot = 0;
}

void vk_destroy_sync_primitives( void ) {
	uint32_t i;

	ri.Printf( PRINT_ALL, " Destroy sema_imageAvailable sema_renderFinished fence_renderFinished\n" );

	for ( i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		qvkDestroySemaphore( vk.device, sema_imageAvailable[i], NULL );
		qvkDestroySemaphore( vk.device, sema_cullDone[i], NULL );
		qvkDestroyFence( vk.device, fence_renderFinished[i], NULL );
	}
	for ( i = 0; i < vk.swapchain_image_count; i++ ) {
		qvkDestroySemaphore( vk.device, sema_renderFinished[i], NULL );
	}
}

qboolean vk_begin_frame( void ) {
	VkResult result;

	if ( vk_restart_pending() ) {
		return qfalse;
	}

	if ( vk.swapchain == VK_NULL_HANDLE ) {
		// Left this way by a previous recreate finding a zero-sized (e.g. minimized) window; retry now that a new frame is starting, without touching any sync primitives below until one exists again.
		vk_recreateSwapChain();
		if ( vk.swapchain == VK_NULL_HANDLE ) {
			return qfalse;
		}
	}

	s_frameSlot = ( s_frameSlot + 1 ) % VK_FRAMES_IN_FLIGHT;

	// Throttles the CPU to VK_FRAMES_IN_FLIGHT frames ahead of the GPU, not 1 -- only blocks once the GPU has genuinely fallen a whole cycle behind.
	if ( vk_wait_for_fence( fence_renderFinished[s_frameSlot], "frame throttle" ) != VK_SUCCESS ) {
		return qfalse;
	}

	result = qvkAcquireNextImageKHR( vk.device, vk.swapchain, UINT64_MAX,
		sema_imageAvailable[s_frameSlot], VK_NULL_HANDLE, &vk.idx_swapchain_image );

	if ( vk_check_device_lost( result, "vkAcquireNextImageKHR" ) || vk_check_surface_lost( result, "vkAcquireNextImageKHR" ) ) {
		return qfalse;
	}
	if ( result == VK_ERROR_OUT_OF_DATE_KHR ) {
		if ( vk_check_device_lost( qvkDeviceWaitIdle( vk.device ), "vkDeviceWaitIdle" ) ) {
			return qfalse;
		}
		vk_recreateSwapChain();
		return qfalse;
	}
	if ( result == VK_SUBOPTIMAL_KHR ) {
		if ( vk_swapchainSizeChanged() ) {
			s_swapchainSuboptimal = qtrue;
		}
	} else if ( result != VK_SUCCESS ) {
		ri.Printf( PRINT_ALL, "Vulkan: error %s returned by qvkAcquireNextImageKHR\n", cvtResToStr( result ) );
	}

	VK_CHECK( qvkResetFences( vk.device, 1, &fence_renderFinished[s_frameSlot] ) );

	vk.command_buffer = vk.command_buffers[s_frameSlot];
	vk.cull_command_buffer = vk.cull_command_buffers[s_frameSlot];
	vk.cull_active = qfalse;

	VkCommandBufferBeginInfo begin_info;
	begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	begin_info.pNext = NULL;
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	begin_info.pInheritanceInfo = NULL;

	VK_CHECK( qvkBeginCommandBuffer( vk.command_buffer, &begin_info ) );

	// Fresh/reused command buffer -- nothing is actually bound on it yet.
	vk_reset_bind_cache();

	return qtrue;
}

void vk_begin_render_pass( float r, float g, float b, float a ) {
	int width, height;
	R_GetWinResolution( &width, &height );

	VkClearValue clear_values[2];
	clear_values[0].color.float32[0] = r;
	clear_values[0].color.float32[1] = g;
	clear_values[0].color.float32[2] = b;
	clear_values[0].color.float32[3] = a;
	clear_values[1].depthStencil.depth = 0.0f;
	clear_values[1].depthStencil.stencil = 0;

	VkRenderPassBeginInfo begin_info;
	begin_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	begin_info.pNext = NULL;
	begin_info.renderPass = vk.render_pass;
	begin_info.framebuffer = vk.framebuffers[vk.idx_swapchain_image];
	begin_info.renderArea.offset.x = 0;
	begin_info.renderArea.offset.y = 0;
	begin_info.renderArea.extent.width = (uint32_t)width;
	begin_info.renderArea.extent.height = (uint32_t)height;
	begin_info.clearValueCount = 2;
	begin_info.pClearValues = clear_values;

	qvkCmdBeginRenderPass( vk.command_buffer, &begin_info, VK_SUBPASS_CONTENTS_INLINE );
}

void vk_end_render_pass( void ) {
	qvkCmdEndRenderPass( vk.command_buffer );
}

void vk_begin_render_pass_resume( void ) {
	int width, height;
	R_GetWinResolution( &width, &height );

	VkRenderPassBeginInfo begin_info;
	begin_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	begin_info.pNext = NULL;
	begin_info.renderPass = vk.render_pass_resume;
	begin_info.framebuffer = vk.framebuffers[vk.idx_swapchain_image];
	begin_info.renderArea.offset.x = 0;
	begin_info.renderArea.offset.y = 0;
	begin_info.renderArea.extent.width = (uint32_t)width;
	begin_info.renderArea.extent.height = (uint32_t)height;
	begin_info.clearValueCount = 0;
	begin_info.pClearValues = NULL;

	qvkCmdBeginRenderPass( vk.command_buffer, &begin_info, VK_SUBPASS_CONTENTS_INLINE );
}

void vk_clear_depth_only( void ) {
	int width, height;
	VkClearAttachment clearAttachment;
	VkClearRect clearRect;

	R_GetWinResolution( &width, &height );

	clearAttachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	clearAttachment.colorAttachment = 0; // unused for a depth-only clear
	clearAttachment.clearValue.depthStencil.depth = 0.0f;
	clearAttachment.clearValue.depthStencil.stencil = 0;

	clearRect.rect.offset.x = 0;
	clearRect.rect.offset.y = 0;
	clearRect.rect.extent.width = (uint32_t)width;
	clearRect.rect.extent.height = (uint32_t)height;
	clearRect.baseArrayLayer = 0;
	clearRect.layerCount = 1;

	qvkCmdClearAttachments( vk.command_buffer, 1, &clearAttachment, 1, &clearRect );
}

void vk_clear_stencil_only( void ) {
	int width, height;
	VkClearAttachment clearAttachment;
	VkClearRect clearRect;

	R_GetWinResolution( &width, &height );

	clearAttachment.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
	clearAttachment.colorAttachment = 0; // unused for a stencil-only clear
	clearAttachment.clearValue.depthStencil.depth = 0.0f;
	clearAttachment.clearValue.depthStencil.stencil = 0;

	clearRect.rect.offset.x = 0;
	clearRect.rect.offset.y = 0;
	clearRect.rect.extent.width = (uint32_t)width;
	clearRect.rect.extent.height = (uint32_t)height;
	clearRect.baseArrayLayer = 0;
	clearRect.layerCount = 1;

	qvkCmdClearAttachments( vk.command_buffer, 1, &clearAttachment, 1, &clearRect );
}

void vk_begin_ui_pass( void ) {
	int width, height;
	VkRenderPassBeginInfo begin_info;
	VkViewport viewport;
	VkRect2D scissor;

	R_GetWinResolution( &width, &height );

	begin_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	begin_info.pNext = NULL;
	begin_info.renderPass = vk.render_pass_2d;
	begin_info.framebuffer = vk.framebuffers_2d[vk.idx_swapchain_image];
	begin_info.renderArea.offset.x = 0;
	begin_info.renderArea.offset.y = 0;
	begin_info.renderArea.extent.width = (uint32_t)width;
	begin_info.renderArea.extent.height = (uint32_t)height;
	begin_info.clearValueCount = 0;
	begin_info.pClearValues = NULL;
	qvkCmdBeginRenderPass( vk.command_buffer, &begin_info, VK_SUBPASS_CONTENTS_INLINE );

	viewport.x = 0.0f;
	viewport.y = 0.0f;
	viewport.width = (float)width;
	viewport.height = (float)height;
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	qvkCmdSetViewport( vk.command_buffer, 0, 1, &viewport );

	scissor.offset.x = 0;
	scissor.offset.y = 0;
	scissor.extent.width = (uint32_t)width;
	scissor.extent.height = (uint32_t)height;
	qvkCmdSetScissor( vk.command_buffer, 0, 1, &scissor );
}

void vk_end_ui_pass( void ) {
	qvkCmdEndRenderPass( vk.command_buffer );
}

void vk_end_frame( void ) {
	VK_CHECK( qvkEndCommandBuffer( vk.command_buffer ) );
	if ( vk.cull_active ) {
		VK_CHECK( qvkEndCommandBuffer( vk.cull_command_buffer ) );
	}

	if ( vk_restart_pending() ) {
		return;
	}

	if ( vk.cull_active ) {
		VkSubmitInfo cull_submit_info;
		cull_submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		cull_submit_info.pNext = NULL;
		cull_submit_info.waitSemaphoreCount = 0;
		cull_submit_info.pWaitSemaphores = NULL;
		cull_submit_info.pWaitDstStageMask = NULL;
		cull_submit_info.commandBufferCount = 1;
		cull_submit_info.pCommandBuffers = &vk.cull_command_buffer;
		cull_submit_info.signalSemaphoreCount = 1;
		cull_submit_info.pSignalSemaphores = &sema_cullDone[s_frameSlot];

		VkResult cullResult = qvkQueueSubmit( vk.queue, 1, &cull_submit_info, VK_NULL_HANDLE );
		if ( vk_check_device_lost( cullResult, "vkQueueSubmit (world cull)" ) ) {
			return;
		}
		if ( cullResult != VK_SUCCESS ) {
			ri.Printf( PRINT_ALL, "Vulkan: error %s returned by qvkQueueSubmit (world cull)\n", cvtResToStr( cullResult ) );
		}
	}

	VkSemaphore wait_semaphores[2];
	VkPipelineStageFlags wait_dst_stage_mask[2];
	uint32_t wait_semaphore_count = 1;
	wait_semaphores[0] = sema_imageAvailable[s_frameSlot];
	wait_dst_stage_mask[0] = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	if ( vk.cull_active ) {
		wait_semaphores[1] = sema_cullDone[s_frameSlot];
		wait_dst_stage_mask[1] = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
		wait_semaphore_count = 2;
	}

	VkSubmitInfo submit_info;
	submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submit_info.pNext = NULL;
	submit_info.waitSemaphoreCount = wait_semaphore_count;
	submit_info.pWaitSemaphores = wait_semaphores;
	submit_info.pWaitDstStageMask = wait_dst_stage_mask;
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &vk.command_buffer;
	submit_info.signalSemaphoreCount = 1;
	submit_info.pSignalSemaphores = &sema_renderFinished[vk.idx_swapchain_image];

	VkResult submitResult = qvkQueueSubmit( vk.queue, 1, &submit_info, fence_renderFinished[s_frameSlot] );
	if ( vk_check_device_lost( submitResult, "vkQueueSubmit" ) ) {
		return;
	}
	if ( submitResult != VK_SUCCESS ) {
		ri.Printf( PRINT_ALL, "Vulkan: error %s returned by qvkQueueSubmit\n", cvtResToStr( submitResult ) );
	}
	vk.cull_active = qfalse;

	VkPresentInfoKHR present_info;
	present_info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	present_info.pNext = NULL;
	present_info.waitSemaphoreCount = 1;
	present_info.pWaitSemaphores = &sema_renderFinished[vk.idx_swapchain_image];
	present_info.swapchainCount = 1;
	present_info.pSwapchains = &vk.swapchain;
	present_info.pImageIndices = &vk.idx_swapchain_image;
	present_info.pResults = NULL;

	VkResult result = qvkQueuePresentKHR( vk.queue, &present_info );
	if ( vk_check_device_lost( result, "vkQueuePresentKHR" ) || vk_check_surface_lost( result, "vkQueuePresentKHR" ) ) {
		return;
	}
	if ( result == VK_ERROR_OUT_OF_DATE_KHR ) {
		if ( vk_check_device_lost( qvkDeviceWaitIdle( vk.device ), "vkDeviceWaitIdle" ) ) {
			return;
		}
		vk_recreateSwapChain();
		s_swapchainSuboptimal = qfalse;
		return;
	}
	if ( result == VK_SUBOPTIMAL_KHR ) {
		if ( vk_swapchainSizeChanged() ) {
			s_swapchainSuboptimal = qtrue;
		}
	}
	if ( s_swapchainSuboptimal ) {
		s_swapchainSuboptimal = qfalse;
		if ( vk_check_device_lost( qvkDeviceWaitIdle( vk.device ), "vkDeviceWaitIdle" ) ) {
			return;
		}
		vk_recreateSwapChain();
	}
}
