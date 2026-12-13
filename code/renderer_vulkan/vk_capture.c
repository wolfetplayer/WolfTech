#include <string.h>
#include <stddef.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_shaders.h"
#include "vk_image.h"
#include "vk_pipelines.h"
#include "vk_gamma.h"
#include "vk_cmd.h"
#include "glConfig.h"
#include "vk_capture.h"

typedef struct {
	int32_t clip_plane;
	int32_t fog_enabled;
} capture_spec_data_t;

static VkRenderPass s_renderPass;
static VkPipeline s_pipeline;
static VkPipeline s_copyPipeline;

static VkSampler s_sampler;
static VkDescriptorPool s_pool;
static VkDescriptorSet s_descSet;

static VkImage s_captureImage;
static VkDeviceMemory s_captureMemory;
static VkImageView s_captureView;
static qboolean s_resourcesReady;

static VkBuffer s_vertexBuffer;
static VkDeviceMemory s_vertexMemory;

static image_t *s_fbDest;
static VkFramebuffer s_framebuffer;
static uint32_t s_fbWidth, s_fbHeight;

static void create_render_pass( void ) {
	VkAttachmentDescription attachment;
	VkAttachmentReference color_ref;
	VkSubpassDescription subpass;
	VkSubpassDependency dependency;
	VkRenderPassCreateInfo desc;

	attachment.flags = 0;
	attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
	attachment.samples = VK_SAMPLE_COUNT_1_BIT;
	attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	color_ref.attachment = 0;
	color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	subpass.flags = 0;
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.inputAttachmentCount = 0;
	subpass.pInputAttachments = NULL;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &color_ref;
	subpass.pResolveAttachments = NULL;
	subpass.pDepthStencilAttachment = NULL;
	subpass.preserveAttachmentCount = 0;
	subpass.pPreserveAttachments = NULL;

	dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
	dependency.dstSubpass = 0;
	dependency.srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependency.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	dependency.dependencyFlags = 0;

	desc.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.attachmentCount = 1;
	desc.pAttachments = &attachment;
	desc.subpassCount = 1;
	desc.pSubpasses = &subpass;
	desc.dependencyCount = 1;
	desc.pDependencies = &dependency;

	VK_CHECK( qvkCreateRenderPass( vk.device, &desc, NULL, &s_renderPass ) );
}

static void create_pipeline( VkShaderModule fs, VkPipeline *outPipeline ) {
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attribs[3];
	capture_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[2];
	VkSpecializationInfo specInfo;
	VkPipelineShaderStageCreateInfo stages[2];
	VkPipelineVertexInputStateCreateInfo vertex_input;
	VkPipelineInputAssemblyStateCreateInfo input_assembly;
	VkPipelineViewportStateCreateInfo viewport_state;
	VkPipelineRasterizationStateCreateInfo rasterization;
	VkPipelineMultisampleStateCreateInfo multisample;
	VkPipelineDepthStencilStateCreateInfo depth_stencil;
	VkPipelineColorBlendAttachmentState blend_attachment;
	VkPipelineColorBlendStateCreateInfo blend_state;
	VkDynamicState dynamic_states[2];
	VkPipelineDynamicStateCreateInfo dynamic_state;
	VkGraphicsPipelineCreateInfo desc;

	binding.binding = 0;
	binding.stride = sizeof( vk2d_vertex_t );
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	attribs[0].location = 0;
	attribs[0].binding = 0;
	attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
	attribs[0].offset = offsetof( vk2d_vertex_t, pos );
	attribs[1].location = 1;
	attribs[1].binding = 0;
	attribs[1].format = VK_FORMAT_R8G8B8A8_UNORM;
	attribs[1].offset = offsetof( vk2d_vertex_t, color );
	attribs[2].location = 2;
	attribs[2].binding = 0;
	attribs[2].format = VK_FORMAT_R32G32_SFLOAT;
	attribs[2].offset = offsetof( vk2d_vertex_t, uv );

	spec_data.clip_plane = 0;
	spec_data.fog_enabled = 0;
	spec_entries[0].constantID = 2;
	spec_entries[0].offset = offsetof( capture_spec_data_t, clip_plane );
	spec_entries[0].size = sizeof( int32_t );
	spec_entries[1].constantID = 3;
	spec_entries[1].offset = offsetof( capture_spec_data_t, fog_enabled );
	spec_entries[1].size = sizeof( int32_t );
	specInfo.mapEntryCount = 2;
	specInfo.pMapEntries = spec_entries;
	specInfo.dataSize = sizeof( spec_data );
	specInfo.pData = &spec_data;

	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].pNext = NULL;
	stages[0].flags = 0;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vk_single_texture_vs;
	stages[0].pName = "main";
	stages[0].pSpecializationInfo = &specInfo;

	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].pNext = NULL;
	stages[1].flags = 0;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = fs;
	stages[1].pName = "main";
	stages[1].pSpecializationInfo = NULL;

	vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertex_input.pNext = NULL;
	vertex_input.flags = 0;
	vertex_input.vertexBindingDescriptionCount = 1;
	vertex_input.pVertexBindingDescriptions = &binding;
	vertex_input.vertexAttributeDescriptionCount = 3;
	vertex_input.pVertexAttributeDescriptions = attribs;

	input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	input_assembly.pNext = NULL;
	input_assembly.flags = 0;
	input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	input_assembly.primitiveRestartEnable = VK_FALSE;

	viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	viewport_state.pNext = NULL;
	viewport_state.flags = 0;
	viewport_state.viewportCount = 1;
	viewport_state.pViewports = NULL;
	viewport_state.scissorCount = 1;
	viewport_state.pScissors = NULL;

	rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rasterization.pNext = NULL;
	rasterization.flags = 0;
	rasterization.depthClampEnable = VK_FALSE;
	rasterization.rasterizerDiscardEnable = VK_FALSE;
	rasterization.polygonMode = VK_POLYGON_MODE_FILL;
	rasterization.cullMode = VK_CULL_MODE_NONE;
	rasterization.frontFace = VK_FRONT_FACE_CLOCKWISE;
	rasterization.depthBiasEnable = VK_FALSE;
	rasterization.depthBiasConstantFactor = 0.0f;
	rasterization.depthBiasClamp = 0.0f;
	rasterization.depthBiasSlopeFactor = 0.0f;
	rasterization.lineWidth = 1.0f;

	multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	multisample.pNext = NULL;
	multisample.flags = 0;
	multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	multisample.sampleShadingEnable = VK_FALSE;
	multisample.minSampleShading = 1.0f;
	multisample.pSampleMask = NULL;
	multisample.alphaToCoverageEnable = VK_FALSE;
	multisample.alphaToOneEnable = VK_FALSE;

	depth_stencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	depth_stencil.pNext = NULL;
	depth_stencil.flags = 0;
	depth_stencil.depthTestEnable = VK_FALSE;
	depth_stencil.depthWriteEnable = VK_FALSE;
	depth_stencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
	depth_stencil.depthBoundsTestEnable = VK_FALSE;
	depth_stencil.stencilTestEnable = VK_FALSE;
	depth_stencil.front.failOp = VK_STENCIL_OP_KEEP;
	depth_stencil.front.passOp = VK_STENCIL_OP_KEEP;
	depth_stencil.front.depthFailOp = VK_STENCIL_OP_KEEP;
	depth_stencil.front.compareOp = VK_COMPARE_OP_ALWAYS;
	depth_stencil.front.compareMask = 0xFF;
	depth_stencil.front.writeMask = 0xFF;
	depth_stencil.front.reference = 0;
	depth_stencil.back = depth_stencil.front;
	depth_stencil.minDepthBounds = 0.0f;
	depth_stencil.maxDepthBounds = 1.0f;

	blend_attachment.blendEnable = VK_FALSE;
	blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
	blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
	blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
	blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
	blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
		VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

	blend_state.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	blend_state.pNext = NULL;
	blend_state.flags = 0;
	blend_state.logicOpEnable = VK_FALSE;
	blend_state.logicOp = VK_LOGIC_OP_COPY;
	blend_state.attachmentCount = 1;
	blend_state.pAttachments = &blend_attachment;
	blend_state.blendConstants[0] = 0.0f;
	blend_state.blendConstants[1] = 0.0f;
	blend_state.blendConstants[2] = 0.0f;
	blend_state.blendConstants[3] = 0.0f;

	dynamic_states[0] = VK_DYNAMIC_STATE_VIEWPORT;
	dynamic_states[1] = VK_DYNAMIC_STATE_SCISSOR;
	dynamic_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dynamic_state.pNext = NULL;
	dynamic_state.flags = 0;
	dynamic_state.dynamicStateCount = 2;
	dynamic_state.pDynamicStates = dynamic_states;

	desc.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.stageCount = 2;
	desc.pStages = stages;
	desc.pVertexInputState = &vertex_input;
	desc.pInputAssemblyState = &input_assembly;
	desc.pTessellationState = NULL;
	desc.pViewportState = &viewport_state;
	desc.pRasterizationState = &rasterization;
	desc.pMultisampleState = &multisample;
	desc.pDepthStencilState = &depth_stencil;
	desc.pColorBlendState = &blend_state;
	desc.pDynamicState = &dynamic_state;
	desc.layout = vk.pipeline_layout;
	desc.renderPass = s_renderPass;
	desc.subpass = 0;
	desc.basePipelineHandle = VK_NULL_HANDLE;
	desc.basePipelineIndex = -1;

	VK_CHECK( qvkCreateGraphicsPipelines( vk.device, vk.pipeline_cache, 1, &desc, NULL, outPipeline ) );
}

static void create_vertex_buffer( void ) {
	vk2d_vertex_t verts[6];
	static const float corners[4][2] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
	static const float uvs[4][2] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	int i, c;

	for ( i = 0; i < 6; i++ ) {
		c = order[i];
		verts[i].pos[0] = corners[c][0];
		verts[i].pos[1] = corners[c][1];
		verts[i].pos[2] = 0.0f;
		verts[i].color[0] = 255; verts[i].color[1] = 255; verts[i].color[2] = 255; verts[i].color[3] = 255;
		verts[i].uv[0] = uvs[c][0];
		verts[i].uv[1] = uvs[c][1];
	}

	vk_create_device_local_buffer( verts, sizeof( verts ), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &s_vertexBuffer, &s_vertexMemory );
}

void vk_capture_init( void ) {
	VkSamplerCreateInfo sampler_desc;
	VkDescriptorPoolSize poolSize;
	VkDescriptorPoolCreateInfo pool_desc;

	s_resourcesReady = qfalse;
	s_fbDest = NULL;
	s_framebuffer = VK_NULL_HANDLE;
	s_fbWidth = 0;
	s_fbHeight = 0;

	create_render_pass();
	create_pipeline( vk_luminance_fs, &s_pipeline );
	create_pipeline( vk_capture_copy_fs, &s_copyPipeline );
	create_vertex_buffer();

	sampler_desc.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	sampler_desc.pNext = NULL;
	sampler_desc.flags = 0;
	sampler_desc.magFilter = VK_FILTER_LINEAR;
	sampler_desc.minFilter = VK_FILTER_LINEAR;
	sampler_desc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sampler_desc.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sampler_desc.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sampler_desc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sampler_desc.mipLodBias = 0.0f;
	sampler_desc.anisotropyEnable = VK_FALSE;
	sampler_desc.maxAnisotropy = 1.0f;
	sampler_desc.compareEnable = VK_FALSE;
	sampler_desc.compareOp = VK_COMPARE_OP_ALWAYS;
	sampler_desc.minLod = 0.0f;
	sampler_desc.maxLod = 0.0f;
	sampler_desc.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
	sampler_desc.unnormalizedCoordinates = VK_FALSE;
	VK_CHECK( qvkCreateSampler( vk.device, &sampler_desc, NULL, &s_sampler ) );

	poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	poolSize.descriptorCount = 1;

	pool_desc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	pool_desc.pNext = NULL;
	pool_desc.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
	pool_desc.maxSets = 1;
	pool_desc.poolSizeCount = 1;
	pool_desc.pPoolSizes = &poolSize;
	VK_CHECK( qvkCreateDescriptorPool( vk.device, &pool_desc, NULL, &s_pool ) );
}

void vk_capture_shutdown( void ) {
	if ( s_framebuffer != VK_NULL_HANDLE ) {
		qvkDestroyFramebuffer( vk.device, s_framebuffer, NULL );
		s_framebuffer = VK_NULL_HANDLE;
	}
	qvkDestroyDescriptorPool( vk.device, s_pool, NULL );
	qvkDestroySampler( vk.device, s_sampler, NULL );
	qvkDestroyBuffer( vk.device, s_vertexBuffer, NULL );
	qvkFreeMemory( vk.device, s_vertexMemory, NULL );
	qvkDestroyPipeline( vk.device, s_copyPipeline, NULL );
	qvkDestroyPipeline( vk.device, s_pipeline, NULL );
	qvkDestroyRenderPass( vk.device, s_renderPass, NULL );
}

void vk_capture_createResources( uint32_t width, uint32_t height ) {
	VkImageCreateInfo image_desc;
	VkMemoryRequirements mem_reqs;
	VkMemoryAllocateInfo alloc_info;
	VkImageViewCreateInfo view_desc;
	VkDescriptorSetAllocateInfo allocInfo;
	VkDescriptorImageInfo imageInfo;
	VkWriteDescriptorSet write;

	image_desc.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_desc.pNext = NULL;
	image_desc.flags = 0;
	image_desc.imageType = VK_IMAGE_TYPE_2D;
	image_desc.format = vk_sceneColorFormat();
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
	VK_CHECK( qvkCreateImage( vk.device, &image_desc, NULL, &s_captureImage ) );

	qvkGetImageMemoryRequirements( vk.device, s_captureImage, &mem_reqs );

	alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.allocationSize = mem_reqs.size;
	alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, &s_captureMemory ) );
	VK_CHECK( qvkBindImageMemory( vk.device, s_captureImage, s_captureMemory, 0 ) );

	view_desc.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	view_desc.pNext = NULL;
	view_desc.flags = 0;
	view_desc.image = s_captureImage;
	view_desc.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view_desc.format = vk_sceneColorFormat();
	view_desc.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	view_desc.subresourceRange.baseMipLevel = 0;
	view_desc.subresourceRange.levelCount = 1;
	view_desc.subresourceRange.baseArrayLayer = 0;
	view_desc.subresourceRange.layerCount = 1;
	VK_CHECK( qvkCreateImageView( vk.device, &view_desc, NULL, &s_captureView ) );

	allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocInfo.pNext = NULL;
	allocInfo.descriptorPool = s_pool;
	allocInfo.descriptorSetCount = 1;
	allocInfo.pSetLayouts = &vk.set_layout;
	VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, &s_descSet ) );

	imageInfo.sampler = s_sampler;
	imageInfo.imageView = s_captureView;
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
}

void vk_capture_destroyResources( void ) {
	if ( !s_resourcesReady ) {
		return;
	}

	qvkFreeDescriptorSets( vk.device, s_pool, 1, &s_descSet );
	qvkDestroyImageView( vk.device, s_captureView, NULL );
	qvkDestroyImage( vk.device, s_captureImage, NULL );
	qvkFreeMemory( vk.device, s_captureMemory, NULL );

	if ( s_framebuffer != VK_NULL_HANDLE ) {
		qvkDestroyFramebuffer( vk.device, s_framebuffer, NULL );
		s_framebuffer = VK_NULL_HANDLE;
	}
	s_fbDest = NULL;

	s_resourcesReady = qfalse;
}

static void ensure_framebuffer( image_t *dest ) {
	VkFramebufferCreateInfo fb_desc;

	if ( s_fbDest == dest && s_fbWidth == (uint32_t)dest->width && s_fbHeight == (uint32_t)dest->height ) {
		return;
	}

	if ( s_framebuffer != VK_NULL_HANDLE ) {
		qvkDestroyFramebuffer( vk.device, s_framebuffer, NULL );
		s_framebuffer = VK_NULL_HANDLE;
	}

	fb_desc.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
	fb_desc.pNext = NULL;
	fb_desc.flags = 0;
	fb_desc.renderPass = s_renderPass;
	fb_desc.attachmentCount = 1;
	fb_desc.pAttachments = &dest->vk_view;
	fb_desc.width = (uint32_t)dest->width;
	fb_desc.height = (uint32_t)dest->height;
	fb_desc.layers = 1;
	VK_CHECK( qvkCreateFramebuffer( vk.device, &fb_desc, NULL, &s_framebuffer ) );

	s_fbDest = dest;
	s_fbWidth = (uint32_t)dest->width;
	s_fbHeight = (uint32_t)dest->height;
}

static void render_into_dest( image_t *dest, int x, int y, int w, int h, VkPipeline pipeline ) {
	VkImageBlit blit;
	VkViewport viewport;
	VkRect2D scissor;
	VkRenderPassBeginInfo passInfo;
	VkDeviceSize vb_offset;
	float identity[16];

	if ( !s_resourcesReady || w <= 0 || h <= 0 || dest->width <= 0 || dest->height <= 0 ) {
		return;
	}

	record_image_layout_transition( vk.command_buffer, vk.scene_color_image,
		VK_IMAGE_ASPECT_COLOR_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	record_image_layout_transition( vk.command_buffer, s_captureImage,
		VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_IMAGE_LAYOUT_UNDEFINED,
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );

	memset( &blit, 0, sizeof( blit ) );
	blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	blit.srcSubresource.layerCount = 1;
	blit.srcOffsets[0].x = x;
	blit.srcOffsets[0].y = y;
	blit.srcOffsets[1].x = x + w;
	blit.srcOffsets[1].y = y + h;
	blit.srcOffsets[1].z = 1;
	blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	blit.dstSubresource.layerCount = 1;
	blit.dstOffsets[1].x = vk.swapchain_extent.width;
	blit.dstOffsets[1].y = vk.swapchain_extent.height;
	blit.dstOffsets[1].z = 1;

	qvkCmdBlitImage( vk.command_buffer, vk.scene_color_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		s_captureImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR );

	record_image_layout_transition( vk.command_buffer, vk.scene_color_image,
		VK_IMAGE_ASPECT_COLOR_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	record_image_layout_transition( vk.command_buffer, s_captureImage,
		VK_IMAGE_ASPECT_COLOR_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );

	ensure_framebuffer( dest );

	passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	passInfo.pNext = NULL;
	passInfo.renderPass = s_renderPass;
	passInfo.framebuffer = s_framebuffer;
	passInfo.renderArea.offset.x = 0;
	passInfo.renderArea.offset.y = 0;
	passInfo.renderArea.extent.width = (uint32_t)dest->width;
	passInfo.renderArea.extent.height = (uint32_t)dest->height;
	passInfo.clearValueCount = 0;
	passInfo.pClearValues = NULL;
	qvkCmdBeginRenderPass( vk.command_buffer, &passInfo, VK_SUBPASS_CONTENTS_INLINE );

	viewport.x = 0.0f;
	viewport.y = 0.0f;
	viewport.width = (float)dest->width;
	viewport.height = (float)dest->height;
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	qvkCmdSetViewport( vk.command_buffer, 0, 1, &viewport );

	scissor.offset.x = 0;
	scissor.offset.y = 0;
	scissor.extent.width = (uint32_t)dest->width;
	scissor.extent.height = (uint32_t)dest->height;
	qvkCmdSetScissor( vk.command_buffer, 0, 1, &scissor );

	vk_bind_pipeline_cached( pipeline );
	vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, s_descSet, 0, NULL );

	memset( identity, 0, sizeof( identity ) );
	identity[0] = 1.0f; identity[5] = 1.0f; identity[10] = 1.0f; identity[15] = 1.0f;
	qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		0, sizeof( identity ), identity );

	vb_offset = 0;
	qvkCmdBindVertexBuffers( vk.command_buffer, 0, 1, &s_vertexBuffer, &vb_offset );
	qvkCmdDraw( vk.command_buffer, 6, 1, 0, 0 );

	qvkCmdEndRenderPass( vk.command_buffer );
}

void vk_capture_render_luminance( image_t *dest, int x, int y, int w, int h ) {
	render_into_dest( dest, x, y, w, h, s_pipeline );
}

void vk_capture_render_copy( image_t *dest, int x, int y, int w, int h ) {
	render_into_dest( dest, x, y, w, h, s_copyPipeline );
}
