#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_image.h"
#include "vk_shaders.h"
#include "vk_cmd.h"
#include "vk_gamma.h"
#include "vk_bloom.h"

#define VK_BLOOM_LEVELS 4

static cvar_t *r_bloom;
static cvar_t *r_bloom_threshold;
static cvar_t *r_bloom_intensity;
static cvar_t *r_bloom_passes;

static VkRenderPass s_writePass;
static VkRenderPass s_blendPass;
static VkDescriptorSetLayout s_setLayout;
static VkPipelineLayout s_pipelineLayout;
static VkPipeline s_extractPipeline;
static VkPipeline s_downsamplePipeline;
static VkPipeline s_upsamplePipeline;
static VkPipeline s_compositePipeline;
static VkSampler s_sampler;
static VkDescriptorPool s_pool;

static VkImage s_levelImage[VK_BLOOM_LEVELS];
static VkDeviceMemory s_levelMemory[VK_BLOOM_LEVELS];
static VkImageView s_levelView[VK_BLOOM_LEVELS];
static VkFramebuffer s_levelFramebuffer[VK_BLOOM_LEVELS];
static VkDescriptorSet s_levelSet[VK_BLOOM_LEVELS];
static uint32_t s_levelWidth[VK_BLOOM_LEVELS];
static uint32_t s_levelHeight[VK_BLOOM_LEVELS];

static VkDescriptorSet s_sceneSet;
static VkFramebuffer s_sceneFramebuffer;
static uint32_t s_sceneWidth;
static uint32_t s_sceneHeight;

static qboolean s_resourcesReady;

typedef struct {
	float x, y, z, w;
} vkBloomPushConstants_t;

static void create_render_pass( VkAttachmentLoadOp loadOp, VkImageLayout initialLayout, VkRenderPass *outPass ) {
	VkAttachmentDescription attachment;
	VkAttachmentReference color_ref;
	VkSubpassDescription subpass;
	VkSubpassDependency dependency;
	VkRenderPassCreateInfo desc;

	attachment.flags = 0;
	attachment.format = vk_sceneColorFormat();
	attachment.samples = VK_SAMPLE_COUNT_1_BIT;
	attachment.loadOp = loadOp;
	attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachment.initialLayout = initialLayout;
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
	dependency.srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependency.dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
	dependency.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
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

	VK_CHECK( qvkCreateRenderPass( vk.device, &desc, NULL, outPass ) );
}

static void create_pipeline( VkShaderModule fs, VkRenderPass renderPass, qboolean additiveBlend, VkPipeline *outPipeline ) {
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
	stages[1].module = fs;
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

	blend_attachment.blendEnable = additiveBlend ? VK_TRUE : VK_FALSE;
	blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment.dstColorBlendFactor = additiveBlend ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO;
	blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
	blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	blend_attachment.dstAlphaBlendFactor = additiveBlend ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO;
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
	desc.renderPass = renderPass;
	desc.subpass = 0;
	desc.basePipelineHandle = VK_NULL_HANDLE;
	desc.basePipelineIndex = -1;

	VK_CHECK( qvkCreateGraphicsPipelines( vk.device, vk.pipeline_cache, 1, &desc, NULL, outPipeline ) );
}

void vk_bloom_init( void ) {
	VkDescriptorSetLayoutBinding binding;
	VkDescriptorSetLayoutCreateInfo setLayoutDesc;
	VkPushConstantRange push_range;
	VkPipelineLayoutCreateInfo layoutDesc;
	VkSamplerCreateInfo sampler_desc;
	VkDescriptorPoolSize poolSize;
	VkDescriptorPoolCreateInfo pool_desc;

	r_bloom = ri.Cvar_Get( "r_bloom", "0", CVAR_ARCHIVE );
	r_bloom_threshold = ri.Cvar_Get( "r_bloom_threshold", "0.6", CVAR_ARCHIVE );
	r_bloom_intensity = ri.Cvar_Get( "r_bloom_intensity", "0.5", CVAR_ARCHIVE );
	r_bloom_passes = ri.Cvar_Get( "r_bloom_passes", "3", CVAR_ARCHIVE );
	ri.Cvar_CheckRange( r_bloom_passes, 1, VK_BLOOM_LEVELS - 1, qtrue );

	s_resourcesReady = qfalse;

	create_render_pass( VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, &s_writePass );
	create_render_pass( VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, &s_blendPass );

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
	push_range.size = sizeof( vkBloomPushConstants_t );

	layoutDesc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	layoutDesc.pNext = NULL;
	layoutDesc.flags = 0;
	layoutDesc.setLayoutCount = 1;
	layoutDesc.pSetLayouts = &s_setLayout;
	layoutDesc.pushConstantRangeCount = 1;
	layoutDesc.pPushConstantRanges = &push_range;
	VK_CHECK( qvkCreatePipelineLayout( vk.device, &layoutDesc, NULL, &s_pipelineLayout ) );

	create_pipeline( vk_bloom_extract_fs, s_writePass, qfalse, &s_extractPipeline );
	create_pipeline( vk_bloom_downsample_fs, s_writePass, qfalse, &s_downsamplePipeline );
	create_pipeline( vk_bloom_upsample_fs, s_blendPass, qtrue, &s_upsamplePipeline );
	create_pipeline( vk_bloom_composite_fs, s_blendPass, qtrue, &s_compositePipeline );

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
	poolSize.descriptorCount = VK_BLOOM_LEVELS + 1;

	pool_desc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	pool_desc.pNext = NULL;
	pool_desc.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
	pool_desc.maxSets = VK_BLOOM_LEVELS + 1;
	pool_desc.poolSizeCount = 1;
	pool_desc.pPoolSizes = &poolSize;
	VK_CHECK( qvkCreateDescriptorPool( vk.device, &pool_desc, NULL, &s_pool ) );
}

void vk_bloom_shutdown( void ) {
	qvkDestroyDescriptorPool( vk.device, s_pool, NULL );
	qvkDestroySampler( vk.device, s_sampler, NULL );
	qvkDestroyPipeline( vk.device, s_compositePipeline, NULL );
	qvkDestroyPipeline( vk.device, s_upsamplePipeline, NULL );
	qvkDestroyPipeline( vk.device, s_downsamplePipeline, NULL );
	qvkDestroyPipeline( vk.device, s_extractPipeline, NULL );
	qvkDestroyPipelineLayout( vk.device, s_pipelineLayout, NULL );
	qvkDestroyDescriptorSetLayout( vk.device, s_setLayout, NULL );
	qvkDestroyRenderPass( vk.device, s_blendPass, NULL );
	qvkDestroyRenderPass( vk.device, s_writePass, NULL );
}

static void create_level_image( uint32_t width, uint32_t height, VkImage *outImage, VkDeviceMemory *outMemory, VkImageView *outView ) {
	VkImageCreateInfo image_desc;
	VkMemoryRequirements mem_reqs;
	VkMemoryAllocateInfo alloc_info;
	VkImageViewCreateInfo view_desc;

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
	image_desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	image_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	image_desc.queueFamilyIndexCount = 0;
	image_desc.pQueueFamilyIndices = NULL;
	image_desc.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VK_CHECK( qvkCreateImage( vk.device, &image_desc, NULL, outImage ) );

	qvkGetImageMemoryRequirements( vk.device, *outImage, &mem_reqs );

	alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.allocationSize = mem_reqs.size;
	alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, outMemory ) );
	VK_CHECK( qvkBindImageMemory( vk.device, *outImage, *outMemory, 0 ) );

	view_desc.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	view_desc.pNext = NULL;
	view_desc.flags = 0;
	view_desc.image = *outImage;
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
	VK_CHECK( qvkCreateImageView( vk.device, &view_desc, NULL, outView ) );
}

static void create_descriptor_set( VkImageView view, VkDescriptorSet *outSet ) {
	VkDescriptorSetAllocateInfo allocInfo;
	VkDescriptorImageInfo imageInfo;
	VkWriteDescriptorSet write;

	allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocInfo.pNext = NULL;
	allocInfo.descriptorPool = s_pool;
	allocInfo.descriptorSetCount = 1;
	allocInfo.pSetLayouts = &s_setLayout;
	VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, outSet ) );

	imageInfo.sampler = s_sampler;
	imageInfo.imageView = view;
	imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	write.pNext = NULL;
	write.dstSet = *outSet;
	write.dstBinding = 0;
	write.dstArrayElement = 0;
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	write.pImageInfo = &imageInfo;
	write.pBufferInfo = NULL;
	write.pTexelBufferView = NULL;
	qvkUpdateDescriptorSets( vk.device, 1, &write, 0, NULL );
}

static void create_framebuffer( VkImageView view, uint32_t width, uint32_t height, VkFramebuffer *outFb ) {
	VkFramebufferCreateInfo fb_desc;

	fb_desc.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
	fb_desc.pNext = NULL;
	fb_desc.flags = 0;
	fb_desc.renderPass = s_writePass;
	fb_desc.attachmentCount = 1;
	fb_desc.pAttachments = &view;
	fb_desc.width = width;
	fb_desc.height = height;
	fb_desc.layers = 1;
	VK_CHECK( qvkCreateFramebuffer( vk.device, &fb_desc, NULL, outFb ) );
}

void vk_bloom_createResources( uint32_t width, uint32_t height ) {
	uint32_t i;
	uint32_t w, h;

	s_sceneWidth = width;
	s_sceneHeight = height;

	w = width >> 1;
	h = height >> 1;
	if ( w < 1 ) w = 1;
	if ( h < 1 ) h = 1;

	for ( i = 0; i < VK_BLOOM_LEVELS; i++ ) {
		s_levelWidth[i] = w;
		s_levelHeight[i] = h;

		create_level_image( w, h, &s_levelImage[i], &s_levelMemory[i], &s_levelView[i] );
		create_framebuffer( s_levelView[i], w, h, &s_levelFramebuffer[i] );
		create_descriptor_set( s_levelView[i], &s_levelSet[i] );

		w = w >> 1;
		h = h >> 1;
		if ( w < 1 ) w = 1;
		if ( h < 1 ) h = 1;
	}

	create_descriptor_set( vk.scene_color_view, &s_sceneSet );
	create_framebuffer( vk.scene_color_view, width, height, &s_sceneFramebuffer );

	s_resourcesReady = qtrue;
}

void vk_bloom_destroyResources( void ) {
	uint32_t i;

	if ( !s_resourcesReady ) {
		return;
	}

	qvkDestroyFramebuffer( vk.device, s_sceneFramebuffer, NULL );
	qvkFreeDescriptorSets( vk.device, s_pool, 1, &s_sceneSet );

	for ( i = 0; i < VK_BLOOM_LEVELS; i++ ) {
		qvkFreeDescriptorSets( vk.device, s_pool, 1, &s_levelSet[i] );
		qvkDestroyFramebuffer( vk.device, s_levelFramebuffer[i], NULL );
		qvkDestroyImageView( vk.device, s_levelView[i], NULL );
		qvkDestroyImage( vk.device, s_levelImage[i], NULL );
		qvkFreeMemory( vk.device, s_levelMemory[i], NULL );
	}

	s_resourcesReady = qfalse;
}

static void run_pass( VkRenderPass pass, VkFramebuffer fb, uint32_t width, uint32_t height,
	VkPipeline pipeline, VkDescriptorSet set, const vkBloomPushConstants_t *push ) {
	VkRenderPassBeginInfo passInfo;
	VkViewport viewport;
	VkRect2D scissor;

	passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	passInfo.pNext = NULL;
	passInfo.renderPass = pass;
	passInfo.framebuffer = fb;
	passInfo.renderArea.offset.x = 0;
	passInfo.renderArea.offset.y = 0;
	passInfo.renderArea.extent.width = width;
	passInfo.renderArea.extent.height = height;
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
	scissor.extent.width = width;
	scissor.extent.height = height;
	qvkCmdSetScissor( vk.command_buffer, 0, 1, &scissor );

	vk_bind_pipeline_cached( pipeline );
	vk_bind_descriptor_set_cached( s_pipelineLayout, 0, set, 0, NULL );

	qvkCmdPushConstants( vk.command_buffer, s_pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( *push ), push );

	qvkCmdDraw( vk.command_buffer, 3, 1, 0, 0 );

	qvkCmdEndRenderPass( vk.command_buffer );
}

void vk_bloom_apply( void ) {
	int passes;
	int i;
	vkBloomPushConstants_t push;

	if ( !s_resourcesReady || !r_bloom->integer ) {
		return;
	}

	passes = r_bloom_passes->integer;
	if ( passes < 1 ) passes = 1;
	if ( passes > VK_BLOOM_LEVELS - 1 ) passes = VK_BLOOM_LEVELS - 1;

	push.x = 1.0f / (float)s_sceneWidth;
	push.y = 1.0f / (float)s_sceneHeight;
	push.z = r_bloom_threshold->value;
	push.w = 0.0f;
	run_pass( s_writePass, s_levelFramebuffer[0], s_levelWidth[0], s_levelHeight[0], s_extractPipeline, s_sceneSet, &push );

	for ( i = 0; i < passes; i++ ) {
		push.x = 1.0f / (float)s_levelWidth[i];
		push.y = 1.0f / (float)s_levelHeight[i];
		push.z = 0.0f;
		push.w = 0.0f;
		run_pass( s_writePass, s_levelFramebuffer[i + 1], s_levelWidth[i + 1], s_levelHeight[i + 1],
			s_downsamplePipeline, s_levelSet[i], &push );
	}

	for ( i = passes - 1; i >= 0; i-- ) {
		push.x = 1.0f / (float)s_levelWidth[i + 1];
		push.y = 1.0f / (float)s_levelHeight[i + 1];
		push.z = 0.0f;
		push.w = 0.0f;
		run_pass( s_blendPass, s_levelFramebuffer[i], s_levelWidth[i], s_levelHeight[i],
			s_upsamplePipeline, s_levelSet[i + 1], &push );
	}

	push.x = r_bloom_intensity->value;
	push.y = 0.0f;
	push.z = 0.0f;
	push.w = 0.0f;
	run_pass( s_blendPass, s_sceneFramebuffer, s_sceneWidth, s_sceneHeight, s_compositePipeline, s_levelSet[0], &push );
}
