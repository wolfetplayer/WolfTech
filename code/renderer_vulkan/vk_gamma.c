#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_image.h"
#include "vk_shaders.h"
#include "vk_cmd.h"
#include "glConfig.h"
#include "vk_gamma.h"

static cvar_t *r_gamma;

static VkRenderPass s_renderPass;
static VkDescriptorSetLayout s_setLayout;
static VkPipelineLayout s_pipelineLayout;
static VkPipeline s_pipeline;
static VkSampler s_sampler;
static VkDescriptorPool s_pool;
static VkDescriptorSet s_descSet;
static VkFramebuffer s_framebuffers[MAX_SWAPCHAIN_IMAGES];
static qboolean s_resourcesReady;

void vk_createSceneColorImage( uint32_t width, uint32_t height ) {
	VkImageCreateInfo image_desc;
	VkMemoryRequirements mem_reqs;
	VkMemoryAllocateInfo alloc_info;
	VkImageViewCreateInfo view_desc;

	image_desc.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_desc.pNext = NULL;
	image_desc.flags = 0;
	image_desc.imageType = VK_IMAGE_TYPE_2D;
	image_desc.format = vk.surface_format.format;
	image_desc.extent.width = width;
	image_desc.extent.height = height;
	image_desc.extent.depth = 1;
	image_desc.mipLevels = 1;
	image_desc.arrayLayers = 1;
	image_desc.samples = VK_SAMPLE_COUNT_1_BIT;
	image_desc.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	image_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	image_desc.queueFamilyIndexCount = 0;
	image_desc.pQueueFamilyIndices = NULL;
	image_desc.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VK_CHECK( qvkCreateImage( vk.device, &image_desc, NULL, &vk.scene_color_image ) );

	qvkGetImageMemoryRequirements( vk.device, vk.scene_color_image, &mem_reqs );

	alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.allocationSize = mem_reqs.size;
	alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, &vk.scene_color_memory ) );
	VK_CHECK( qvkBindImageMemory( vk.device, vk.scene_color_image, vk.scene_color_memory, 0 ) );

	view_desc.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	view_desc.pNext = NULL;
	view_desc.flags = 0;
	view_desc.image = vk.scene_color_image;
	view_desc.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view_desc.format = vk.surface_format.format;
	view_desc.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	view_desc.subresourceRange.baseMipLevel = 0;
	view_desc.subresourceRange.levelCount = 1;
	view_desc.subresourceRange.baseArrayLayer = 0;
	view_desc.subresourceRange.layerCount = 1;
	VK_CHECK( qvkCreateImageView( vk.device, &view_desc, NULL, &vk.scene_color_view ) );

	if ( vk.msaa_samples != VK_SAMPLE_COUNT_1_BIT ) {
		image_desc.samples = vk.msaa_samples;
		image_desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		VK_CHECK( qvkCreateImage( vk.device, &image_desc, NULL, &vk.msaa_color_image ) );

		qvkGetImageMemoryRequirements( vk.device, vk.msaa_color_image, &mem_reqs );

		alloc_info.allocationSize = mem_reqs.size;
		alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
		VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, &vk.msaa_color_memory ) );
		VK_CHECK( qvkBindImageMemory( vk.device, vk.msaa_color_image, vk.msaa_color_memory, 0 ) );

		view_desc.image = vk.msaa_color_image;
		VK_CHECK( qvkCreateImageView( vk.device, &view_desc, NULL, &vk.msaa_color_view ) );
	} else {
		vk.msaa_color_image = VK_NULL_HANDLE;
		vk.msaa_color_memory = VK_NULL_HANDLE;
		vk.msaa_color_view = VK_NULL_HANDLE;
	}
}

void vk_destroySceneColorImage( void ) {
	if ( vk.msaa_color_view ) {
		qvkDestroyImageView( vk.device, vk.msaa_color_view, NULL );
		qvkDestroyImage( vk.device, vk.msaa_color_image, NULL );
		qvkFreeMemory( vk.device, vk.msaa_color_memory, NULL );
		vk.msaa_color_image = VK_NULL_HANDLE;
		vk.msaa_color_memory = VK_NULL_HANDLE;
		vk.msaa_color_view = VK_NULL_HANDLE;
	}

	qvkDestroyImageView( vk.device, vk.scene_color_view, NULL );
	qvkDestroyImage( vk.device, vk.scene_color_image, NULL );
	qvkFreeMemory( vk.device, vk.scene_color_memory, NULL );
}

static void create_render_pass( void ) {
	VkAttachmentDescription attachment;
	VkAttachmentReference color_ref;
	VkSubpassDescription subpass;
	VkSubpassDependency dependency;
	VkRenderPassCreateInfo desc;

	attachment.flags = 0;
	attachment.format = vk.surface_format.format;
	attachment.samples = VK_SAMPLE_COUNT_1_BIT;
	attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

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
	dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependency.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	dependency.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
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

static void create_pipeline( void ) {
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

	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].pNext = NULL;
	stages[0].flags = 0;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vk_fullscreen_vs;
	stages[0].pName = "main";
	stages[0].pSpecializationInfo = NULL;

	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].pNext = NULL;
	stages[1].flags = 0;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = vk_gamma_fs;
	stages[1].pName = "main";
	stages[1].pSpecializationInfo = NULL;

	vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertex_input.pNext = NULL;
	vertex_input.flags = 0;
	vertex_input.vertexBindingDescriptionCount = 0;
	vertex_input.pVertexBindingDescriptions = NULL;
	vertex_input.vertexAttributeDescriptionCount = 0;
	vertex_input.pVertexAttributeDescriptions = NULL;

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
	desc.layout = s_pipelineLayout;
	desc.renderPass = s_renderPass;
	desc.subpass = 0;
	desc.basePipelineHandle = VK_NULL_HANDLE;
	desc.basePipelineIndex = -1;

	VK_CHECK( qvkCreateGraphicsPipelines( vk.device, vk.pipeline_cache, 1, &desc, NULL, &s_pipeline ) );
}

void vk_gamma_init( void ) {
	VkDescriptorSetLayoutBinding binding;
	VkDescriptorSetLayoutCreateInfo setLayoutDesc;
	VkPushConstantRange push_range;
	VkPipelineLayoutCreateInfo layoutDesc;
	VkSamplerCreateInfo sampler_desc;
	VkDescriptorPoolSize poolSize;
	VkDescriptorPoolCreateInfo pool_desc;

	r_gamma = ri.Cvar_Get( "r_gamma", "1.4", CVAR_ARCHIVE );

	s_resourcesReady = qfalse;

	create_render_pass();

	binding.binding = 0;
	binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	binding.descriptorCount = 1;
	binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	binding.pImmutableSamplers = NULL;

	setLayoutDesc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	setLayoutDesc.pNext = NULL;
	setLayoutDesc.flags = 0;
	setLayoutDesc.bindingCount = 1;
	setLayoutDesc.pBindings = &binding;
	VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &setLayoutDesc, NULL, &s_setLayout ) );

	push_range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	push_range.offset = 0;
	push_range.size = sizeof( float );

	layoutDesc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	layoutDesc.pNext = NULL;
	layoutDesc.flags = 0;
	layoutDesc.setLayoutCount = 1;
	layoutDesc.pSetLayouts = &s_setLayout;
	layoutDesc.pushConstantRangeCount = 1;
	layoutDesc.pPushConstantRanges = &push_range;
	VK_CHECK( qvkCreatePipelineLayout( vk.device, &layoutDesc, NULL, &s_pipelineLayout ) );

	create_pipeline();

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

void vk_gamma_shutdown( void ) {
	qvkDestroyDescriptorPool( vk.device, s_pool, NULL );
	qvkDestroySampler( vk.device, s_sampler, NULL );
	qvkDestroyPipeline( vk.device, s_pipeline, NULL );
	qvkDestroyPipelineLayout( vk.device, s_pipelineLayout, NULL );
	qvkDestroyDescriptorSetLayout( vk.device, s_setLayout, NULL );
	qvkDestroyRenderPass( vk.device, s_renderPass, NULL );
}

void vk_gamma_createResources( uint32_t width, uint32_t height ) {
	VkDescriptorSetAllocateInfo allocInfo;
	VkDescriptorImageInfo imageInfo;
	VkWriteDescriptorSet write;
	uint32_t i;

	allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocInfo.pNext = NULL;
	allocInfo.descriptorPool = s_pool;
	allocInfo.descriptorSetCount = 1;
	allocInfo.pSetLayouts = &s_setLayout;
	VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, &s_descSet ) );

	imageInfo.sampler = s_sampler;
	imageInfo.imageView = vk.scene_color_view;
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

	for ( i = 0; i < vk.swapchain_image_count; i++ ) {
		VkFramebufferCreateInfo fb_desc;

		fb_desc.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		fb_desc.pNext = NULL;
		fb_desc.flags = 0;
		fb_desc.renderPass = s_renderPass;
		fb_desc.attachmentCount = 1;
		fb_desc.pAttachments = &vk.swapchain_image_views[i];
		fb_desc.width = width;
		fb_desc.height = height;
		fb_desc.layers = 1;
		VK_CHECK( qvkCreateFramebuffer( vk.device, &fb_desc, NULL, &s_framebuffers[i] ) );
	}

	s_resourcesReady = qtrue;
}

void vk_gamma_destroyResources( void ) {
	uint32_t i;

	if ( !s_resourcesReady ) {
		return;
	}

	for ( i = 0; i < vk.swapchain_image_count; i++ ) {
		qvkDestroyFramebuffer( vk.device, s_framebuffers[i], NULL );
	}

	qvkFreeDescriptorSets( vk.device, s_pool, 1, &s_descSet );

	s_resourcesReady = qfalse;
}

void vk_gamma_apply( void ) {
	int width, height;
	float gamma, invGamma;
	VkRenderPassBeginInfo passInfo;
	VkViewport viewport;
	VkRect2D scissor;

	if ( !s_resourcesReady ) {
		return;
	}

	R_GetWinResolution( &width, &height );

	gamma = r_gamma->value;
	if ( gamma < 0.5f ) gamma = 0.5f;
	if ( gamma > 3.0f ) gamma = 3.0f;
	invGamma = 1.0f / gamma;

	passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	passInfo.pNext = NULL;
	passInfo.renderPass = s_renderPass;
	passInfo.framebuffer = s_framebuffers[vk.idx_swapchain_image];
	passInfo.renderArea.offset.x = 0;
	passInfo.renderArea.offset.y = 0;
	passInfo.renderArea.extent.width = (uint32_t)width;
	passInfo.renderArea.extent.height = (uint32_t)height;
	passInfo.clearValueCount = 0;
	passInfo.pClearValues = NULL;
	qvkCmdBeginRenderPass( vk.command_buffer, &passInfo, VK_SUBPASS_CONTENTS_INLINE );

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

	vk_bind_pipeline_cached( s_pipeline );
	vk_bind_descriptor_set_cached( s_pipelineLayout, 0, s_descSet, 0, NULL );

	qvkCmdPushConstants( vk.command_buffer, s_pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( invGamma ), &invGamma );

	qvkCmdDraw( vk.command_buffer, 3, 1, 0, 0 );

	qvkCmdEndRenderPass( vk.command_buffer );
}
