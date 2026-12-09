#include <string.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_pipelines.h"
#include "glConfig.h"
#include "vk_soft.h"

static cvar_t *r_softParticles;

static VkSampler s_sampler;
static VkDescriptorPool s_pool;

static VkImage s_depthImage;
static VkDeviceMemory s_depthMemory;
static VkImageView s_depthView;
static VkDescriptorSet s_descSet;
static qboolean s_resourcesReady;

extern uint32_t vk_find_memory_type( uint32_t type_bits, VkMemoryPropertyFlags properties );

void vk_soft_init( void ) {
	r_softParticles = ri.Cvar_Get( "r_softParticles", "0", CVAR_ARCHIVE );

	s_resourcesReady = qfalse;

	if ( !vk.softParticlesSupported ) {
		return;
	}

	{
		VkSamplerCreateInfo desc;
		desc.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.magFilter = VK_FILTER_NEAREST;
		desc.minFilter = VK_FILTER_NEAREST;
		desc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		desc.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		desc.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		desc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		desc.mipLodBias = 0.0f;
		desc.anisotropyEnable = VK_FALSE;
		desc.maxAnisotropy = 1.0f;
		desc.compareEnable = VK_FALSE;
		desc.compareOp = VK_COMPARE_OP_ALWAYS;
		desc.minLod = 0.0f;
		desc.maxLod = 0.0f;
		desc.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
		desc.unnormalizedCoordinates = VK_FALSE;
		VK_CHECK( qvkCreateSampler( vk.device, &desc, NULL, &s_sampler ) );
	}

	{
		VkDescriptorPoolSize poolSize;
		VkDescriptorPoolCreateInfo desc;

		poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		poolSize.descriptorCount = 1;

		desc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
		desc.maxSets = 1;
		desc.poolSizeCount = 1;
		desc.pPoolSizes = &poolSize;
		VK_CHECK( qvkCreateDescriptorPool( vk.device, &desc, NULL, &s_pool ) );
	}
}

void vk_soft_shutdown( void ) {
	if ( !vk.softParticlesSupported ) {
		return;
	}
	qvkDestroyDescriptorPool( vk.device, s_pool, NULL );
	qvkDestroySampler( vk.device, s_sampler, NULL );
}

void vk_soft_createResources( uint32_t width, uint32_t height ) {
	if ( !vk.softParticlesSupported ) {
		return;
	}

	if ( vk.depthResolveActive ) {
		VkDescriptorSetAllocateInfo allocInfo;
		VkDescriptorImageInfo imageInfo;
		VkWriteDescriptorSet write;

		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.pNext = NULL;
		allocInfo.descriptorPool = s_pool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &vk.soft_depth_set_layout;
		VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, &s_descSet ) );

		imageInfo.sampler = s_sampler;
		imageInfo.imageView = vk.resolved_depth_view;
		imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.pNext = NULL;
		write.dstSet = s_descSet;
		write.dstBinding = 0;
		write.dstArrayElement = 0;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		write.pImageInfo = &imageInfo;
		write.pBufferInfo = NULL;
		write.pTexelBufferView = NULL;
		qvkUpdateDescriptorSets( vk.device, 1, &write, 0, NULL );

		s_resourcesReady = qtrue;
		return;
	}

	{
		VkImageCreateInfo image_desc;
		image_desc.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		image_desc.pNext = NULL;
		image_desc.flags = 0;
		image_desc.imageType = VK_IMAGE_TYPE_2D;
		image_desc.format = vk.depth_format;
		image_desc.extent.width = width;
		image_desc.extent.height = height;
		image_desc.extent.depth = 1;
		image_desc.mipLevels = 1;
		image_desc.arrayLayers = 1;
		image_desc.samples = VK_SAMPLE_COUNT_1_BIT;
		image_desc.tiling = VK_IMAGE_TILING_OPTIMAL;
		image_desc.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		image_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		image_desc.queueFamilyIndexCount = 0;
		image_desc.pQueueFamilyIndices = NULL;
		image_desc.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		VK_CHECK( qvkCreateImage( vk.device, &image_desc, NULL, &s_depthImage ) );

		VkMemoryRequirements mem_reqs;
		qvkGetImageMemoryRequirements( vk.device, s_depthImage, &mem_reqs );

		VkMemoryAllocateInfo alloc_info;
		alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		alloc_info.pNext = NULL;
		alloc_info.allocationSize = mem_reqs.size;
		alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
		VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, &s_depthMemory ) );
		VK_CHECK( qvkBindImageMemory( vk.device, s_depthImage, s_depthMemory, 0 ) );

		VkImageViewCreateInfo view_desc;
		view_desc.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		view_desc.pNext = NULL;
		view_desc.flags = 0;
		view_desc.image = s_depthImage;
		view_desc.viewType = VK_IMAGE_VIEW_TYPE_2D;
		view_desc.format = vk.depth_format;
		view_desc.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
		view_desc.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
		view_desc.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
		view_desc.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
		view_desc.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		view_desc.subresourceRange.baseMipLevel = 0;
		view_desc.subresourceRange.levelCount = 1;
		view_desc.subresourceRange.baseArrayLayer = 0;
		view_desc.subresourceRange.layerCount = 1;
		VK_CHECK( qvkCreateImageView( vk.device, &view_desc, NULL, &s_depthView ) );
	}

	{
		VkDescriptorSetAllocateInfo allocInfo;
		VkDescriptorImageInfo imageInfo;
		VkWriteDescriptorSet write;

		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.pNext = NULL;
		allocInfo.descriptorPool = s_pool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &vk.soft_depth_set_layout;
		VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, &s_descSet ) );

		imageInfo.sampler = s_sampler;
		imageInfo.imageView = s_depthView;
		imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.pNext = NULL;
		write.dstSet = s_descSet;
		write.dstBinding = 0;
		write.dstArrayElement = 0;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		write.pImageInfo = &imageInfo;
		write.pBufferInfo = NULL;
		write.pTexelBufferView = NULL;
		qvkUpdateDescriptorSets( vk.device, 1, &write, 0, NULL );
	}

	s_resourcesReady = qtrue;
}

void vk_soft_destroyResources( void ) {
	if ( !vk.softParticlesSupported || !s_resourcesReady ) {
		return;
	}

	qvkFreeDescriptorSets( vk.device, s_pool, 1, &s_descSet );
	if ( !vk.depthResolveActive ) {
		qvkDestroyImageView( vk.device, s_depthView, NULL );
		qvkDestroyImage( vk.device, s_depthImage, NULL );
		qvkFreeMemory( vk.device, s_depthMemory, NULL );
	}

	s_resourcesReady = qfalse;
}

qboolean vk_soft_available( void ) {
	return ( vk.softParticlesSupported && s_resourcesReady && r_softParticles->integer != 0 ) ? qtrue : qfalse;
}

VkDescriptorSet vk_soft_getDescriptorSet( void ) {
	return s_descSet;
}

qboolean vk_soft_beginPass( void ) {
	int width, height;
	VkImageMemoryBarrier barriers[2];
	VkImageCopy region;
	VkRenderPassBeginInfo passInfo;

	if ( !vk_soft_available() ) {
		return qfalse;
	}

	qvkCmdEndRenderPass( vk.command_buffer );

	R_GetWinResolution( &width, &height );

	if ( !vk.depthResolveActive ) {

	memset( barriers, 0, sizeof( barriers ) );
	barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barriers[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	barriers[0].oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barriers[0].image = vk.depth_image;
	barriers[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
	barriers[0].subresourceRange.levelCount = 1;
	barriers[0].subresourceRange.layerCount = 1;

	barriers[1] = barriers[0];
	barriers[1].srcAccessMask = 0;
	barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barriers[1].image = s_depthImage;

	qvkCmdPipelineBarrier( vk.command_buffer,
		VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, barriers );

	memset( &region, 0, sizeof( region ) );
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	region.srcSubresource.layerCount = 1;
	region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	region.dstSubresource.layerCount = 1;
	region.extent.width = (uint32_t)width;
	region.extent.height = (uint32_t)height;
	region.extent.depth = 1;

	qvkCmdCopyImage( vk.command_buffer, vk.depth_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		s_depthImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );

	barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	barriers[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barriers[0].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	qvkCmdPipelineBarrier( vk.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		0, 0, NULL, 0, NULL, 2, barriers );

	}

	passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	passInfo.pNext = NULL;
	passInfo.renderPass = vk.render_pass_soft;
	passInfo.framebuffer = vk.framebuffers[vk.idx_swapchain_image];
	passInfo.renderArea.offset.x = 0;
	passInfo.renderArea.offset.y = 0;
	passInfo.renderArea.extent.width = (uint32_t)width;
	passInfo.renderArea.extent.height = (uint32_t)height;
	passInfo.clearValueCount = 0;
	passInfo.pClearValues = NULL;

	qvkCmdBeginRenderPass( vk.command_buffer, &passInfo, VK_SUBPASS_CONTENTS_INLINE );

	return qtrue;
}
