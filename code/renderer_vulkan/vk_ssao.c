#include <string.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_image.h"
#include "vk_gamma.h"
#include "vk_shaders.h"
#include "vk_cmd.h"
#include "vk_frame.h"
#include "vk_depth.h"
#include "vk_ssao.h"

#define VK_SSAO_IMAGES 2

typedef enum {
	VK_SSAO_BLEND_NONE,
	VK_SSAO_BLEND_MULTIPLY
} vkSsaoBlend_t;

static cvar_t *r_ssao;
static cvar_t *r_ssaoIntensity;
static cvar_t *r_ssaoRadius;

static VkRenderPass s_writePass;
static VkRenderPass s_compositePass;
static VkDescriptorSetLayout s_setLayout;
static VkPipelineLayout s_pipelineLayout;
static VkPipeline s_ssaoPipeline;
static VkPipeline s_blurPipeline;
static VkPipeline s_compositePipeline;
static VkSampler s_depthSampler;
static VkSampler s_aoSampler;
static VkDescriptorPool s_pool;

static VkImage s_aoImage[VK_SSAO_IMAGES];
static VkDeviceMemory s_aoMemory[VK_SSAO_IMAGES];
static VkImageView s_aoView[VK_SSAO_IMAGES];
static VkFramebuffer s_aoFramebuffer[VK_SSAO_IMAGES];
static VkDescriptorSet s_aoSet[VK_SSAO_IMAGES];
static VkDescriptorSet s_blurSet[VK_SSAO_IMAGES];
static VkFormat s_aoFormat;

static VkDescriptorSet s_depthSet;
static VkFramebuffer s_compositeFramebuffer;

static uint32_t s_width;
static uint32_t s_height;
static uint32_t s_sceneWidth;
static uint32_t s_sceneHeight;
static qboolean s_resourcesReady;

typedef struct {
	float linearA, linearB, projX, projY;
	float radius, intensity, invWidth, invHeight;
} vkSsaoPushConstants_t;

static qboolean scene_is_msaa( void ) {
	return ( vk.msaa_samples != VK_SAMPLE_COUNT_1_BIT ) ? qtrue : qfalse;
}

static VkFormat choose_ao_format( void ) {
	const VkFormat candidates[] = {
		VK_FORMAT_R16_UNORM,
		VK_FORMAT_R8_UNORM
	};
	const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
		VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
	int i;

	for ( i = 0; i < (int)( sizeof( candidates ) / sizeof( candidates[0] ) ); i++ ) {
		VkFormatProperties props;

		qvkGetPhysicalDeviceFormatProperties( vk.physical_device, candidates[i], &props );
		if ( ( props.optimalTilingFeatures & required ) == required ) {
			return candidates[i];
		}
	}

	return VK_FORMAT_R8_UNORM;
}

static VkImageView depth_sample_view( void ) {
	return scene_is_msaa() ? vk.resolved_depth_view : vk.depth_sample_view;
}

static void create_write_pass( void ) {
	VkAttachmentDescription attachment;
	VkAttachmentReference color_ref;
	VkSubpassDescription subpass;
	VkSubpassDependency dependency;
	VkRenderPassCreateInfo desc;

	attachment.flags = 0;
	attachment.format = s_aoFormat;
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

	VK_CHECK( qvkCreateRenderPass( vk.device, &desc, NULL, &s_writePass ) );
}

static void create_composite_pass( void ) {
	VkAttachmentDescription attachment;
	VkAttachmentReference color_ref;
	VkSubpassDescription subpass;
	VkSubpassDependency dependency;
	VkRenderPassCreateInfo desc;
	VkImageLayout scene_layout = scene_is_msaa() ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	attachment.flags = 0;
	attachment.format = vk_sceneColorFormat();
	attachment.samples = vk.msaa_samples;
	attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachment.initialLayout = scene_layout;
	attachment.finalLayout = scene_layout;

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

	VK_CHECK( qvkCreateRenderPass( vk.device, &desc, NULL, &s_compositePass ) );
}

static void create_pipeline( VkShaderModule fs, VkRenderPass renderPass, VkSampleCountFlagBits samples,
	vkSsaoBlend_t blend, VkPipeline *outPipeline ) {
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
	multisample.rasterizationSamples = samples;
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

	blend_attachment.blendEnable = ( blend == VK_SSAO_BLEND_MULTIPLY ) ? VK_TRUE : VK_FALSE;
	blend_attachment.srcColorBlendFactor = ( blend == VK_SSAO_BLEND_MULTIPLY ) ? VK_BLEND_FACTOR_DST_COLOR : VK_BLEND_FACTOR_ONE;
	blend_attachment.dstColorBlendFactor = ( blend == VK_SSAO_BLEND_MULTIPLY ) ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ZERO;
	blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
	blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
	blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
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

static void create_sampler( VkFilter filter, VkSampler *outSampler ) {
	VkSamplerCreateInfo desc;

	desc.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.magFilter = filter;
	desc.minFilter = filter;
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
	VK_CHECK( qvkCreateSampler( vk.device, &desc, NULL, outSampler ) );
}

void vk_ssao_init( void ) {
	VkDescriptorSetLayoutBinding bindings[2];
	VkDescriptorSetLayoutCreateInfo setLayoutDesc;
	VkPushConstantRange push_range;
	VkPipelineLayoutCreateInfo layoutDesc;
	VkDescriptorPoolSize poolSize;
	VkDescriptorPoolCreateInfo pool_desc;

	r_ssao = ri.Cvar_Get( "r_ssao", "0", CVAR_ARCHIVE );
	r_ssaoIntensity = ri.Cvar_Get( "r_ssaoIntensity", "0.3", CVAR_ARCHIVE );
	r_ssaoRadius = ri.Cvar_Get( "r_ssaoRadius", "48", CVAR_ARCHIVE );
	ri.Cvar_CheckRange( r_ssaoIntensity, 0.0f, 1.0f, qfalse );
	ri.Cvar_CheckRange( r_ssaoRadius, 1.0f, 512.0f, qfalse );

	s_resourcesReady = qfalse;

	ri.Printf( PRINT_ALL, " Vulkan: SSAO %s\n", vk_depthSampleAvailable() ? "supported" : "unsupported" );

	s_aoFormat = choose_ao_format();

	create_write_pass();
	create_composite_pass();

	bindings[0].binding = 0;
	bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	bindings[0].descriptorCount = 1;
	bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	bindings[0].pImmutableSamplers = NULL;

	bindings[1] = bindings[0];
	bindings[1].binding = 1;

	setLayoutDesc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	setLayoutDesc.pNext = NULL;
	setLayoutDesc.flags = 0;
	setLayoutDesc.bindingCount = 2;
	setLayoutDesc.pBindings = bindings;
	VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &setLayoutDesc, NULL, &s_setLayout ) );

	push_range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	push_range.offset = 0;
	push_range.size = sizeof( vkSsaoPushConstants_t );

	layoutDesc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	layoutDesc.pNext = NULL;
	layoutDesc.flags = 0;
	layoutDesc.setLayoutCount = 1;
	layoutDesc.pSetLayouts = &s_setLayout;
	layoutDesc.pushConstantRangeCount = 1;
	layoutDesc.pPushConstantRanges = &push_range;
	VK_CHECK( qvkCreatePipelineLayout( vk.device, &layoutDesc, NULL, &s_pipelineLayout ) );

	create_pipeline( vk_ssao_fs, s_writePass, VK_SAMPLE_COUNT_1_BIT, VK_SSAO_BLEND_NONE, &s_ssaoPipeline );
	create_pipeline( vk_ssao_blur_fs, s_writePass, VK_SAMPLE_COUNT_1_BIT, VK_SSAO_BLEND_NONE, &s_blurPipeline );
	create_pipeline( vk_ssao_composite_fs, s_compositePass, vk.msaa_samples, VK_SSAO_BLEND_MULTIPLY, &s_compositePipeline );

	create_sampler( VK_FILTER_NEAREST, &s_depthSampler );
	create_sampler( VK_FILTER_LINEAR, &s_aoSampler );

	poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	poolSize.descriptorCount = ( VK_SSAO_IMAGES * 2 + 1 ) * 2;

	pool_desc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	pool_desc.pNext = NULL;
	pool_desc.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
	pool_desc.maxSets = VK_SSAO_IMAGES * 2 + 1;
	pool_desc.poolSizeCount = 1;
	pool_desc.pPoolSizes = &poolSize;
	VK_CHECK( qvkCreateDescriptorPool( vk.device, &pool_desc, NULL, &s_pool ) );
}

void vk_ssao_shutdown( void ) {
	qvkDestroyDescriptorPool( vk.device, s_pool, NULL );
	qvkDestroySampler( vk.device, s_aoSampler, NULL );
	qvkDestroySampler( vk.device, s_depthSampler, NULL );
	qvkDestroyPipeline( vk.device, s_compositePipeline, NULL );
	qvkDestroyPipeline( vk.device, s_blurPipeline, NULL );
	qvkDestroyPipeline( vk.device, s_ssaoPipeline, NULL );
	qvkDestroyPipelineLayout( vk.device, s_pipelineLayout, NULL );
	qvkDestroyDescriptorSetLayout( vk.device, s_setLayout, NULL );
	qvkDestroyRenderPass( vk.device, s_compositePass, NULL );
	qvkDestroyRenderPass( vk.device, s_writePass, NULL );
}

static void create_ao_image( VkImage *outImage, VkDeviceMemory *outMemory, VkImageView *outView ) {
	VkImageCreateInfo image_desc;
	VkMemoryRequirements mem_reqs;
	VkMemoryAllocateInfo alloc_info;
	VkImageViewCreateInfo view_desc;

	image_desc.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_desc.pNext = NULL;
	image_desc.flags = 0;
	image_desc.imageType = VK_IMAGE_TYPE_2D;
	image_desc.format = s_aoFormat;
	image_desc.extent.width = s_width;
	image_desc.extent.height = s_height;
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
	view_desc.format = s_aoFormat;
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

static void create_descriptor_set( VkImageView view, VkSampler sampler, VkDescriptorSet *outSet ) {
	VkDescriptorSetAllocateInfo allocInfo;
	VkDescriptorImageInfo imageInfo;
	VkWriteDescriptorSet write;

	allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocInfo.pNext = NULL;
	allocInfo.descriptorPool = s_pool;
	allocInfo.descriptorSetCount = 1;
	allocInfo.pSetLayouts = &s_setLayout;
	VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, outSet ) );

	imageInfo.sampler = sampler;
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

static void create_blur_descriptor_set( VkImageView aoView, VkImageView depthView, VkDescriptorSet *outSet ) {
	VkDescriptorSetAllocateInfo allocInfo;
	VkDescriptorImageInfo imageInfo[2];
	VkWriteDescriptorSet writes[2];

	allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocInfo.pNext = NULL;
	allocInfo.descriptorPool = s_pool;
	allocInfo.descriptorSetCount = 1;
	allocInfo.pSetLayouts = &s_setLayout;
	VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, outSet ) );

	imageInfo[0].sampler = s_aoSampler;
	imageInfo[0].imageView = aoView;
	imageInfo[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	imageInfo[1].sampler = s_depthSampler;
	imageInfo[1].imageView = depthView;
	imageInfo[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[0].pNext = NULL;
	writes[0].dstSet = *outSet;
	writes[0].dstBinding = 0;
	writes[0].dstArrayElement = 0;
	writes[0].descriptorCount = 1;
	writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[0].pImageInfo = &imageInfo[0];
	writes[0].pBufferInfo = NULL;
	writes[0].pTexelBufferView = NULL;

	writes[1] = writes[0];
	writes[1].dstBinding = 1;
	writes[1].pImageInfo = &imageInfo[1];

	qvkUpdateDescriptorSets( vk.device, 2, writes, 0, NULL );
}

static void create_framebuffer( VkImageView view, uint32_t width, uint32_t height, VkRenderPass pass, VkFramebuffer *outFb ) {
	VkFramebufferCreateInfo fb_desc;

	fb_desc.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
	fb_desc.pNext = NULL;
	fb_desc.flags = 0;
	fb_desc.renderPass = pass;
	fb_desc.attachmentCount = 1;
	fb_desc.pAttachments = &view;
	fb_desc.width = width;
	fb_desc.height = height;
	fb_desc.layers = 1;
	VK_CHECK( qvkCreateFramebuffer( vk.device, &fb_desc, NULL, outFb ) );
}

void vk_ssao_createResources( uint32_t width, uint32_t height ) {
	uint32_t i;

	s_sceneWidth = width;
	s_sceneHeight = height;

	s_width = width >> 1;
	s_height = height >> 1;
	if ( s_width < 1 ) {
		s_width = 1;
	}
	if ( s_height < 1 ) {
		s_height = 1;
	}

	if ( !vk_depthSampleAvailable() ) {
		s_resourcesReady = qfalse;
		return;
	}

	for ( i = 0; i < VK_SSAO_IMAGES; i++ ) {
		create_ao_image( &s_aoImage[i], &s_aoMemory[i], &s_aoView[i] );
		create_framebuffer( s_aoView[i], s_width, s_height, s_writePass, &s_aoFramebuffer[i] );
		create_descriptor_set( s_aoView[i], s_aoSampler, &s_aoSet[i] );
		create_blur_descriptor_set( s_aoView[i], depth_sample_view(), &s_blurSet[i] );
	}

	create_descriptor_set( depth_sample_view(), s_depthSampler, &s_depthSet );
	create_framebuffer( scene_is_msaa() ? vk.msaa_color_view : vk.scene_color_view,
		width, height, s_compositePass, &s_compositeFramebuffer );

	s_resourcesReady = qtrue;
}

void vk_ssao_destroyResources( void ) {
	uint32_t i;

	if ( !s_resourcesReady ) {
		return;
	}

	qvkDestroyFramebuffer( vk.device, s_compositeFramebuffer, NULL );
	qvkFreeDescriptorSets( vk.device, s_pool, 1, &s_depthSet );

	for ( i = 0; i < VK_SSAO_IMAGES; i++ ) {
		qvkFreeDescriptorSets( vk.device, s_pool, 1, &s_blurSet[i] );
		qvkFreeDescriptorSets( vk.device, s_pool, 1, &s_aoSet[i] );
		qvkDestroyFramebuffer( vk.device, s_aoFramebuffer[i], NULL );
		qvkDestroyImageView( vk.device, s_aoView[i], NULL );
		qvkDestroyImage( vk.device, s_aoImage[i], NULL );
		qvkFreeMemory( vk.device, s_aoMemory[i], NULL );
	}

	s_resourcesReady = qfalse;
}

qboolean vk_ssao_available( void ) {
	return ( s_resourcesReady && r_ssao->integer ) ? qtrue : qfalse;
}

static void run_pass( VkRenderPass pass, VkFramebuffer fb, uint32_t width, uint32_t height,
	VkPipeline pipeline, VkDescriptorSet set, const vkSsaoPushConstants_t *push ) {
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

void vk_ssao_apply( const float projMatrix[16] ) {
	vkSsaoPushConstants_t push;
	VkImageMemoryBarrier barrier;

	if ( !vk_ssao_available() ) {
		return;
	}

	qvkCmdEndRenderPass( vk.command_buffer );

	if ( !scene_is_msaa() ) {
		memset( &barrier, 0, sizeof( barrier ) );
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = vk.depth_image;
		barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		barrier.subresourceRange.levelCount = 1;
		barrier.subresourceRange.layerCount = 1;

		qvkCmdPipelineBarrier( vk.command_buffer,
			VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier );
	}

	push.linearA = projMatrix[14];
	push.linearB = projMatrix[10];
	push.projX = projMatrix[0];
	push.projY = ( projMatrix[5] < 0.0f ) ? -projMatrix[5] : projMatrix[5];
	push.radius = r_ssaoRadius->value;
	push.intensity = r_ssaoIntensity->value;
	push.invWidth = 0.0f;
	push.invHeight = 0.0f;

	run_pass( s_writePass, s_aoFramebuffer[0], s_width, s_height, s_ssaoPipeline, s_depthSet, &push );

	push.invWidth = 1.0f / (float)s_width;
	push.invHeight = 0.0f;
	run_pass( s_writePass, s_aoFramebuffer[1], s_width, s_height, s_blurPipeline, s_blurSet[0], &push );

	push.invWidth = 0.0f;
	push.invHeight = 1.0f / (float)s_height;
	run_pass( s_writePass, s_aoFramebuffer[0], s_width, s_height, s_blurPipeline, s_blurSet[1], &push );

	push.invWidth = 0.0f;
	push.invHeight = 0.0f;
	run_pass( s_compositePass, s_compositeFramebuffer, s_sceneWidth, s_sceneHeight, s_compositePipeline, s_aoSet[0], &push );

	if ( !scene_is_msaa() ) {
		barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		qvkCmdPipelineBarrier( vk.command_buffer,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			0, 0, NULL, 0, NULL, 1, &barrier );
	}

	vk_begin_render_pass_resume();
}
