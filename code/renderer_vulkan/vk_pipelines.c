// vk_pipelines.c -- render pass, framebuffers, descriptor/pipeline layouts, and the 2D/3D pipeline variants.

#include <stdlib.h>
#include <string.h>
#include <stddef.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_shaders.h"
#include "vk_pipelines.h"
#include "vk_image.h"
#include "vk_depth.h"
#include "vk_gamma.h"
#include "tr_image.h"
#include "tr_portal.h"

// Decal shaders set shader_t.polygonOffset to avoid z-fighting; defaults match code/renderer's.
static cvar_t *r_offsetFactor;
static cvar_t *r_offsetUnits;
static cvar_t *r_vkDlightMode;

static qboolean vk_softPassSupported( void ) {
	qboolean msaaSoftOk = ( vk.msaa_samples == VK_SAMPLE_COUNT_1_BIT ) ? vk.depthTransferSampledSupported : vk.depthResolveActive;
	return ( msaaSoftOk && vk.deviceProperties.limits.maxPushConstantsSize >= 160 ) ? qtrue : qfalse;
}

static void vk_createRenderPassWithDepthResolve( void ) {
	VkAttachmentDescription2 attachments[4];
	VkAttachmentReference2 color_ref, depth_ref, resolve_ref, depthResolve_ref;
	VkSubpassDescriptionDepthStencilResolve depthResolveDesc;
	VkSubpassDescription2 subpass;
	VkSubpassDependency2 dependencies[2];
	VkRenderPassCreateInfo2 desc;
	qboolean softFollows = vk_softPassSupported();

	attachments[0].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
	attachments[0].pNext = NULL;
	attachments[0].flags = 0;
	attachments[0].format = vk_sceneColorFormat();
	attachments[0].samples = vk.msaa_samples;
	attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	attachments[0].storeOp = softFollows ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	attachments[1].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
	attachments[1].pNext = NULL;
	attachments[1].flags = 0;
	attachments[1].format = vk.depth_format;
	attachments[1].samples = vk.msaa_samples;
	attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	attachments[1].storeOp = softFollows ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	attachments[2].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
	attachments[2].pNext = NULL;
	attachments[2].flags = 0;
	attachments[2].format = vk_sceneColorFormat();
	attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[2].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[2].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	attachments[3].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
	attachments[3].pNext = NULL;
	attachments[3].flags = 0;
	attachments[3].format = vk.depth_format;
	attachments[3].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[3].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[3].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[3].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[3].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[3].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[3].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	color_ref.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
	color_ref.pNext = NULL;
	color_ref.attachment = 0;
	color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	color_ref.aspectMask = 0;

	depth_ref.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
	depth_ref.pNext = NULL;
	depth_ref.attachment = 1;
	depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depth_ref.aspectMask = 0;

	resolve_ref.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
	resolve_ref.pNext = NULL;
	resolve_ref.attachment = 2;
	resolve_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	resolve_ref.aspectMask = 0;

	depthResolve_ref.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
	depthResolve_ref.pNext = NULL;
	depthResolve_ref.attachment = 3;
	depthResolve_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depthResolve_ref.aspectMask = 0;

	depthResolveDesc.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE;
	depthResolveDesc.pNext = NULL;
	// This renderer uses reverse-Z (near=1, far=0). Soft particles need the
	// nearest covered sample, so resolve depth with MAX rather than an arbitrary
	// sample. SAMPLE_ZERO produces unstable particle edges under MSAA.
	depthResolveDesc.depthResolveMode = VK_RESOLVE_MODE_MAX_BIT;
	depthResolveDesc.stencilResolveMode = VK_RESOLVE_MODE_NONE;
	depthResolveDesc.pDepthStencilResolveAttachment = &depthResolve_ref;

	subpass.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2;
	subpass.pNext = &depthResolveDesc;
	subpass.flags = 0;
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.viewMask = 0;
	subpass.inputAttachmentCount = 0;
	subpass.pInputAttachments = NULL;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &color_ref;
	subpass.pResolveAttachments = &resolve_ref;
	subpass.pDepthStencilAttachment = &depth_ref;
	subpass.preserveAttachmentCount = 0;
	subpass.pPreserveAttachments = NULL;

	dependencies[0].sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2;
	dependencies[0].pNext = NULL;
	dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[0].dstSubpass = 0;
	dependencies[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[0].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	dependencies[0].dependencyFlags = 0;
	dependencies[0].viewOffset = 0;

	dependencies[1].sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2;
	dependencies[1].pNext = NULL;
	dependencies[1].srcSubpass = 0;
	dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[1].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	dependencies[1].dependencyFlags = 0;
	dependencies[1].viewOffset = 0;

	desc.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.attachmentCount = 4;
	desc.pAttachments = attachments;
	desc.subpassCount = 1;
	desc.pSubpasses = &subpass;
	desc.dependencyCount = 2;
	desc.pDependencies = dependencies;
	desc.correlatedViewMaskCount = 0;
	desc.pCorrelatedViewMasks = NULL;

	VK_CHECK( qvkCreateRenderPass2( vk.device, &desc, NULL, &vk.render_pass ) );
}

void vk_createRenderPass( void ) {
	VkAttachmentDescription attachments[3];
	qboolean msaa = ( vk.msaa_samples != VK_SAMPLE_COUNT_1_BIT );
	qboolean softFollows = vk_softPassSupported();
	qboolean keepDepth = ( softFollows || vk_depthSampleAvailable() ) ? qtrue : qfalse;

	if ( vk.depthResolveActive ) {
		vk_createRenderPassWithDepthResolve();
		return;
	}

	attachments[0].flags = 0;
	attachments[0].format = vk_sceneColorFormat();
	attachments[0].samples = vk.msaa_samples;
	attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	attachments[0].storeOp = ( msaa && !softFollows ) ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
	attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[0].finalLayout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	attachments[1].flags = 0;
	attachments[1].format = vk.depth_format;
	attachments[1].samples = vk.msaa_samples;
	attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	attachments[1].storeOp = keepDepth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; // stencil shadow volumes (vk_shadows.c) need it cleared every frame
	attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	attachments[2].flags = 0;
	attachments[2].format = vk_sceneColorFormat();
	attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[2].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[2].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkAttachmentReference color_ref;
	color_ref.attachment = 0;
	color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	VkAttachmentReference depth_ref;
	depth_ref.attachment = 1;
	depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	VkAttachmentReference resolve_ref;
	resolve_ref.attachment = 2;
	resolve_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	VkSubpassDescription subpass;
	subpass.flags = 0;
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.inputAttachmentCount = 0;
	subpass.pInputAttachments = NULL;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &color_ref;
	subpass.pResolveAttachments = msaa ? &resolve_ref : NULL;
	subpass.pDepthStencilAttachment = &depth_ref;
	subpass.preserveAttachmentCount = 0;
	subpass.pPreserveAttachments = NULL;

	VkSubpassDependency dependencies[2];
	dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[0].dstSubpass = 0;
	dependencies[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[0].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	dependencies[0].dependencyFlags = 0;

	dependencies[1].srcSubpass = 0;
	dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[1].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	dependencies[1].dependencyFlags = 0;

	VkRenderPassCreateInfo desc;
	desc.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.attachmentCount = msaa ? 3 : 2;
	desc.pAttachments = attachments;
	desc.subpassCount = 1;
	desc.pSubpasses = &subpass;
	desc.dependencyCount = 2;
	desc.pDependencies = dependencies;

	VK_CHECK( qvkCreateRenderPass( vk.device, &desc, NULL, &vk.render_pass ) );
}

void vk_destroyRenderPass( void ) {
	qvkDestroyRenderPass( vk.device, vk.render_pass, NULL );
}

void vk_create2DRenderPass( void ) {
	VkAttachmentDescription attachment;
	VkAttachmentReference color_ref;
	VkSubpassDescription subpass;
	VkSubpassDependency dependency;
	VkRenderPassCreateInfo desc;

	attachment.flags = 0;
	attachment.format = vk.surface_format.format;
	attachment.samples = VK_SAMPLE_COUNT_1_BIT;
	attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachment.initialLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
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
	dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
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

	VK_CHECK( qvkCreateRenderPass( vk.device, &desc, NULL, &vk.render_pass_2d ) );
}

void vk_destroy2DRenderPass( void ) {
	qvkDestroyRenderPass( vk.device, vk.render_pass_2d, NULL );
}

void vk_createSoftRenderPass( void ) {
	VkAttachmentDescription attachments[4];
	qboolean msaa = ( vk.msaa_samples != VK_SAMPLE_COUNT_1_BIT );
	uint32_t preserveAttachment = 3;

	attachments[0].flags = 0;
	attachments[0].format = vk_sceneColorFormat();
	attachments[0].samples = vk.msaa_samples;
	attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachments[0].storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
	attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[0].initialLayout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	attachments[0].finalLayout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	attachments[1].flags = 0;
	attachments[1].format = vk.depth_format;
	attachments[1].samples = vk.msaa_samples;
	attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	attachments[2].flags = 0;
	attachments[2].format = vk_sceneColorFormat();
	attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[2].initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	attachments[2].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	attachments[3].flags = 0;
	attachments[3].format = vk.depth_format;
	attachments[3].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[3].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[3].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[3].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[3].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[3].initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	attachments[3].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkAttachmentReference color_ref;
	color_ref.attachment = 0;
	color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	VkAttachmentReference depth_ref;
	depth_ref.attachment = 1;
	depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	VkAttachmentReference resolve_ref;
	resolve_ref.attachment = 2;
	resolve_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	VkSubpassDescription subpass;
	subpass.flags = 0;
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.inputAttachmentCount = 0;
	subpass.pInputAttachments = NULL;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &color_ref;
	subpass.pResolveAttachments = msaa ? &resolve_ref : NULL;
	subpass.pDepthStencilAttachment = &depth_ref;
	subpass.preserveAttachmentCount = vk.depthResolveActive ? 1 : 0;
	subpass.pPreserveAttachments = vk.depthResolveActive ? &preserveAttachment : NULL;

	VkSubpassDependency dependencies[2];
	dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[0].dstSubpass = 0;
	dependencies[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[0].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	dependencies[0].dependencyFlags = 0;

	dependencies[1].srcSubpass = 0;
	dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[1].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	dependencies[1].dependencyFlags = 0;

	VkRenderPassCreateInfo desc;
	desc.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.attachmentCount = vk.depthResolveActive ? 4 : ( msaa ? 3 : 2 );
	desc.pAttachments = attachments;
	desc.subpassCount = 1;
	desc.pSubpasses = &subpass;
	desc.dependencyCount = 2;
	desc.pDependencies = dependencies;

	VK_CHECK( qvkCreateRenderPass( vk.device, &desc, NULL, &vk.render_pass_soft ) );
}

void vk_destroySoftRenderPass( void ) {
	qvkDestroyRenderPass( vk.device, vk.render_pass_soft, NULL );
}

void vk_createResumeRenderPass( void ) {
	VkAttachmentDescription attachments[4];
	VkAttachmentReference color_ref, depth_ref, resolve_ref;
	VkSubpassDescription subpass;
	VkSubpassDependency dependencies[2];
	VkRenderPassCreateInfo desc;
	qboolean msaa = ( vk.msaa_samples != VK_SAMPLE_COUNT_1_BIT );
	VkImageLayout color_layout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	uint32_t preserveAttachment = 3;
	uint32_t attachmentCount;

	attachments[0].flags = 0;
	attachments[0].format = vk_sceneColorFormat();
	attachments[0].samples = vk.msaa_samples;
	attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[0].initialLayout = color_layout;
	attachments[0].finalLayout = color_layout;

	attachments[1].flags = 0;
	attachments[1].format = vk.depth_format;
	attachments[1].samples = vk.msaa_samples;
	attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	attachments[2].flags = 0;
	attachments[2].format = vk_sceneColorFormat();
	attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[2].initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	attachments[2].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	attachments[3].flags = 0;
	attachments[3].format = vk.depth_format;
	attachments[3].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[3].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[3].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[3].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[3].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[3].initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	attachments[3].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	color_ref.attachment = 0;
	color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	depth_ref.attachment = 1;
	depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	resolve_ref.attachment = 2;
	resolve_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	subpass.flags = 0;
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.inputAttachmentCount = 0;
	subpass.pInputAttachments = NULL;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &color_ref;
	subpass.pResolveAttachments = msaa ? &resolve_ref : NULL;
	subpass.pDepthStencilAttachment = &depth_ref;
	subpass.preserveAttachmentCount = vk.depthResolveActive ? 1 : 0;
	subpass.pPreserveAttachments = vk.depthResolveActive ? &preserveAttachment : NULL;

	dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[0].dstSubpass = 0;
	dependencies[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[0].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	dependencies[0].dependencyFlags = 0;

	dependencies[1].srcSubpass = 0;
	dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[1].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	dependencies[1].dependencyFlags = 0;

	if ( vk.depthResolveActive ) {
		attachmentCount = 4;
	} else if ( msaa ) {
		attachmentCount = 3;
	} else {
		attachmentCount = 2;
	}

	desc.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.attachmentCount = attachmentCount;
	desc.pAttachments = attachments;
	desc.subpassCount = 1;
	desc.pSubpasses = &subpass;
	desc.dependencyCount = 2;
	desc.pDependencies = dependencies;

	VK_CHECK( qvkCreateRenderPass( vk.device, &desc, NULL, &vk.render_pass_resume ) );
}

void vk_destroyResumeRenderPass( void ) {
	qvkDestroyRenderPass( vk.device, vk.render_pass_resume, NULL );
}

void vk_createFrameBuffers( uint32_t width, uint32_t height ) {
	qboolean msaa = ( vk.msaa_samples != VK_SAMPLE_COUNT_1_BIT );
	uint32_t i;
	for ( i = 0; i < vk.swapchain_image_count; i++ ) {
		VkImageView attachments[4];
		uint32_t attachmentCount;
		if ( msaa ) {
			attachments[0] = vk.msaa_color_view;
			attachments[1] = vk.depth_view;
			attachments[2] = vk.scene_color_view;
			attachmentCount = 3;
			if ( vk.depthResolveActive ) {
				attachments[3] = vk.resolved_depth_view;
				attachmentCount = 4;
			}
		} else {
			attachments[0] = vk.scene_color_view;
			attachments[1] = vk.depth_view;
			attachmentCount = 2;
		}

		VkFramebufferCreateInfo desc;
		desc.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.renderPass = vk.render_pass;
		desc.attachmentCount = attachmentCount;
		desc.pAttachments = attachments;
		desc.width = width;
		desc.height = height;
		desc.layers = 1;
		VK_CHECK( qvkCreateFramebuffer( vk.device, &desc, NULL, &vk.framebuffers[i] ) );
	}

	for ( i = 0; i < vk.swapchain_image_count; i++ ) {
		VkFramebufferCreateInfo desc;
		desc.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.renderPass = vk.render_pass_2d;
		desc.attachmentCount = 1;
		desc.pAttachments = &vk.swapchain_image_views[i];
		desc.width = width;
		desc.height = height;
		desc.layers = 1;
		VK_CHECK( qvkCreateFramebuffer( vk.device, &desc, NULL, &vk.framebuffers_2d[i] ) );
	}
}

void vk_destroyFrameBuffers( void ) {
	uint32_t i;
	for ( i = 0; i < vk.swapchain_image_count; i++ ) {
		qvkDestroyFramebuffer( vk.device, vk.framebuffers[i], NULL );
		qvkDestroyFramebuffer( vk.device, vk.framebuffers_2d[i], NULL );
	}
}

#define MAX_MULTITEX_DESCRIPTORS 256
static VkDescriptorPool s_multiTexDescriptorPool;
static void vk_resetMultiTexDescriptorCache( void );

#define VK_PIPELINE_CACHE_FILE "vk_pipeline_cache.bin"
#define VK_PIPELINE_CACHE_HEADER_SIZE 32

static qboolean vk_pipelineCacheBlobValid( const byte *data, long size ) {
	uint32_t headerSize, headerVersion, vendorID, deviceID;

	if ( !data || size < VK_PIPELINE_CACHE_HEADER_SIZE ) {
		return qfalse;
	}

	memcpy( &headerSize, data, 4 );
	memcpy( &headerVersion, data + 4, 4 );
	memcpy( &vendorID, data + 8, 4 );
	memcpy( &deviceID, data + 12, 4 );

	if ( headerSize < VK_PIPELINE_CACHE_HEADER_SIZE || headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE ) {
		return qfalse;
	}
	if ( vendorID != vk.deviceProperties.vendorID || deviceID != vk.deviceProperties.deviceID ) {
		return qfalse;
	}
	if ( memcmp( data + 16, vk.deviceProperties.pipelineCacheUUID, VK_UUID_SIZE ) != 0 ) {
		return qfalse;
	}
	return qtrue;
}

void vk_createPipelineCache( void ) {
	void *data = NULL;
	long size;
	VkPipelineCacheCreateInfo desc;

	size = ri.FS_ReadFile( VK_PIPELINE_CACHE_FILE, &data );
	if ( size <= 0 ) {
		data = NULL;
		size = 0;
	} else if ( !vk_pipelineCacheBlobValid( (const byte *)data, size ) ) {
		ri.FS_FreeFile( data );
		data = NULL;
		size = 0;
	}

	desc.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
	desc.pNext = NULL;
	desc.flags = 0;
	desc.initialDataSize = (size_t)size;
	desc.pInitialData = data;
	VK_CHECK( qvkCreatePipelineCache( vk.device, &desc, NULL, &vk.pipeline_cache ) );

	if ( data ) {
		ri.FS_FreeFile( data );
	}
}

void vk_destroyPipelineCache( void ) {
	size_t size = 0;

	if ( vk.pipeline_cache == VK_NULL_HANDLE ) {
		return;
	}

	if ( qvkGetPipelineCacheData( vk.device, vk.pipeline_cache, &size, NULL ) == VK_SUCCESS && size > 0 ) {
		void *data = malloc( size );
		if ( qvkGetPipelineCacheData( vk.device, vk.pipeline_cache, &size, data ) == VK_SUCCESS ) {
			ri.FS_WriteFile( VK_PIPELINE_CACHE_FILE, data, (int)size );
		}
		free( data );
	}

	qvkDestroyPipelineCache( vk.device, vk.pipeline_cache, NULL );
	vk.pipeline_cache = VK_NULL_HANDLE;
}

uint32_t vk_bindlessSamplerIndex( qboolean mipmap, qboolean clampToEdge ) {
	return ( mipmap ? 1u : 0u ) | ( clampToEdge ? 2u : 0u );
}

static void CreateBindlessSamplers( void ) {
	int i;

	for ( i = 0; i < VK_BINDLESS_NUM_SAMPLERS; i++ ) {
		qboolean mipmap = ( i & 1 ) != 0;
		qboolean clampToEdge = ( i & 2 ) != 0;
		VkSamplerAddressMode address_mode = clampToEdge ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
		VkSamplerCreateInfo sampler_desc;

		sampler_desc.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		sampler_desc.pNext = NULL;
		sampler_desc.flags = 0;
		sampler_desc.magFilter = VK_FILTER_LINEAR;
		sampler_desc.minFilter = VK_FILTER_LINEAR;
		sampler_desc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		sampler_desc.addressModeU = address_mode;
		sampler_desc.addressModeV = address_mode;
		sampler_desc.addressModeW = address_mode;
		sampler_desc.mipLodBias = 0.0f;
		sampler_desc.maxAnisotropy = vk_getMaxAnisotropy();
		sampler_desc.anisotropyEnable = ( sampler_desc.maxAnisotropy > 1.0f ) ? VK_TRUE : VK_FALSE;
		sampler_desc.compareEnable = VK_FALSE;
		sampler_desc.compareOp = VK_COMPARE_OP_ALWAYS;
		sampler_desc.minLod = 0.0f;
		sampler_desc.maxLod = mipmap ? VK_LOD_CLAMP_NONE : 0.0f;
		sampler_desc.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
		sampler_desc.unnormalizedCoordinates = VK_FALSE;
		VK_CHECK( qvkCreateSampler( vk.device, &sampler_desc, NULL, &vk.bindless_samplers[i] ) );
	}
}

void vk_createBindlessResources( void ) {
	int i;

	if ( !vk.bindless ) {
		return;
	}

	CreateBindlessSamplers();

	{
		VkDescriptorSetLayoutBinding bindings[2];
		VkDescriptorBindingFlags bindingFlags[2];
		VkDescriptorSetLayoutBindingFlagsCreateInfo bindingFlagsInfo;
		VkDescriptorSetLayoutCreateInfo layoutInfo;

		bindings[0].binding = 0;
		bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		bindings[0].descriptorCount = VK_BINDLESS_MAX_IMAGES;
		bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		bindings[0].pImmutableSamplers = NULL;
		bindings[1].binding = 1;
		bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
		bindings[1].descriptorCount = VK_BINDLESS_NUM_SAMPLERS;
		bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		bindings[1].pImmutableSamplers = NULL;

		bindingFlags[0] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
		bindingFlags[1] = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;

		bindingFlagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
		bindingFlagsInfo.pNext = NULL;
		bindingFlagsInfo.bindingCount = 2;
		bindingFlagsInfo.pBindingFlags = bindingFlags;

		layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		layoutInfo.pNext = &bindingFlagsInfo;
		layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
		layoutInfo.bindingCount = 2;
		layoutInfo.pBindings = bindings;
		VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &layoutInfo, NULL, &vk.bindless_set_layout ) );
	}

	{
		VkDescriptorPoolSize poolSizes[2];
		VkDescriptorPoolCreateInfo poolInfo;
		VkDescriptorSetAllocateInfo allocInfo;

		poolSizes[0].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		poolSizes[0].descriptorCount = VK_BINDLESS_MAX_IMAGES;
		poolSizes[1].type = VK_DESCRIPTOR_TYPE_SAMPLER;
		poolSizes[1].descriptorCount = VK_BINDLESS_NUM_SAMPLERS;

		poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolInfo.pNext = NULL;
		poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
		poolInfo.maxSets = 1;
		poolInfo.poolSizeCount = 2;
		poolInfo.pPoolSizes = poolSizes;
		VK_CHECK( qvkCreateDescriptorPool( vk.device, &poolInfo, NULL, &vk.bindless_pool ) );

		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.pNext = NULL;
		allocInfo.descriptorPool = vk.bindless_pool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &vk.bindless_set_layout;
		VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, &vk.bindless_set ) );
	}

	{
		VkDescriptorImageInfo samplerInfo[VK_BINDLESS_NUM_SAMPLERS];
		VkWriteDescriptorSet write;

		for ( i = 0; i < VK_BINDLESS_NUM_SAMPLERS; i++ ) {
			samplerInfo[i].sampler = vk.bindless_samplers[i];
			samplerInfo[i].imageView = VK_NULL_HANDLE;
			samplerInfo[i].imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		}

		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.pNext = NULL;
		write.dstSet = vk.bindless_set;
		write.dstBinding = 1;
		write.dstArrayElement = 0;
		write.descriptorCount = VK_BINDLESS_NUM_SAMPLERS;
		write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
		write.pImageInfo = samplerInfo;
		write.pBufferInfo = NULL;
		write.pTexelBufferView = NULL;
		qvkUpdateDescriptorSets( vk.device, 1, &write, 0, NULL );
	}

	{
		VkPushConstantRange push_range;
		VkPipelineLayoutCreateInfo desc;

	push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	push_range.offset = 0;
	push_range.size = 24;

		desc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.setLayoutCount = 1;
		desc.pSetLayouts = &vk.bindless_set_layout;
		desc.pushConstantRangeCount = 1;
		desc.pPushConstantRanges = &push_range;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.ui_bindless_pipeline_layout ) );
	}

	{
		VkPushConstantRange push_range;
		VkDescriptorSetLayout skinSets[2];
		VkPipelineLayoutCreateInfo desc;

		push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		push_range.offset = 0;
		push_range.size = 128;

		desc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.setLayoutCount = 1;
		desc.pSetLayouts = &vk.bindless_set_layout;
		desc.pushConstantRangeCount = 1;
		desc.pPushConstantRanges = &push_range;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.entity_bindless_pipeline_layout ) );

		skinSets[0] = vk.bindless_set_layout;
		skinSets[1] = vk.skin_set_layout;
		desc.setLayoutCount = 2;
		desc.pSetLayouts = skinSets;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.entity_skin_bindless_pipeline_layout ) );

		{
			VkDescriptorSetLayoutBinding instBindings[2];
			VkDescriptorSetLayoutCreateInfo layoutInfo;

			instBindings[0].binding = 0;
			instBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			instBindings[0].descriptorCount = 1;
			instBindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
			instBindings[0].pImmutableSamplers = NULL;
			instBindings[1] = instBindings[0];
			instBindings[1].binding = 1;

			layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			layoutInfo.pNext = NULL;
			layoutInfo.flags = 0;
			layoutInfo.bindingCount = 2;
			layoutInfo.pBindings = instBindings;
			VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &layoutInfo, NULL, &vk.skin_instanced_set_layout ) );
		}

		skinSets[0] = vk.bindless_set_layout;
		skinSets[1] = vk.skin_instanced_set_layout;
		desc.setLayoutCount = 2;
		desc.pSetLayouts = skinSets;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.entity_skin_bindless_instanced_pipeline_layout ) );

		if ( vk.staticWorldSupported ) {
			VkDescriptorSetLayoutBinding worldInstBinding;
			VkDescriptorSetLayoutCreateInfo worldLayoutInfo;
			VkDescriptorSetLayout worldSets[2];

			worldInstBinding.binding = 0;
			worldInstBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			worldInstBinding.descriptorCount = 1;
			worldInstBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
			worldInstBinding.pImmutableSamplers = NULL;

			worldLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			worldLayoutInfo.pNext = NULL;
			worldLayoutInfo.flags = 0;
			worldLayoutInfo.bindingCount = 1;
			worldLayoutInfo.pBindings = &worldInstBinding;
			VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &worldLayoutInfo, NULL, &vk.world_static_instance_set_layout ) );

			worldSets[0] = vk.bindless_set_layout;
			worldSets[1] = vk.world_static_instance_set_layout;
			desc.setLayoutCount = 2;
			desc.pSetLayouts = worldSets;
			VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.world_static_bindless_pipeline_layout ) );
		} else {
			vk.world_static_instance_set_layout = VK_NULL_HANDLE;
			vk.world_static_bindless_pipeline_layout = VK_NULL_HANDLE;
		}
	}

	vk.bindless_num_free = VK_BINDLESS_MAX_IMAGES;
	for ( i = 0; i < VK_BINDLESS_MAX_IMAGES; i++ ) {
		vk.bindless_free[i] = VK_BINDLESS_MAX_IMAGES - 1 - i;
	}
}

void vk_destroyBindlessResources( void ) {
	int i;

	if ( !vk.bindless ) {
		return;
	}

	qvkDestroyPipelineLayout( vk.device, vk.ui_bindless_pipeline_layout, NULL );
	qvkDestroyPipelineLayout( vk.device, vk.entity_bindless_pipeline_layout, NULL );
	qvkDestroyPipelineLayout( vk.device, vk.entity_skin_bindless_pipeline_layout, NULL );
	qvkDestroyPipelineLayout( vk.device, vk.entity_skin_bindless_instanced_pipeline_layout, NULL );
	qvkDestroyDescriptorSetLayout( vk.device, vk.skin_instanced_set_layout, NULL );
	if ( vk.staticWorldSupported ) {
		qvkDestroyPipelineLayout( vk.device, vk.world_static_bindless_pipeline_layout, NULL );
		qvkDestroyDescriptorSetLayout( vk.device, vk.world_static_instance_set_layout, NULL );
	}
	qvkDestroyDescriptorPool( vk.device, vk.bindless_pool, NULL );
	qvkDestroyDescriptorSetLayout( vk.device, vk.bindless_set_layout, NULL );
	for ( i = 0; i < VK_BINDLESS_NUM_SAMPLERS; i++ ) {
		qvkDestroySampler( vk.device, vk.bindless_samplers[i], NULL );
	}
}

void vk_bindlessWriteSlot( int slot, VkImageView view ) {
	VkDescriptorImageInfo imageInfo;
	VkWriteDescriptorSet write;

	imageInfo.sampler = VK_NULL_HANDLE;
	imageInfo.imageView = view;
	imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	write.pNext = NULL;
	write.dstSet = vk.bindless_set;
	write.dstBinding = 0;
	write.dstArrayElement = (uint32_t)slot;
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
	write.pImageInfo = &imageInfo;
	write.pBufferInfo = NULL;
	write.pTexelBufferView = NULL;
	qvkUpdateDescriptorSets( vk.device, 1, &write, 0, NULL );
}

void vk_createPipelineLayout( void ) {
	r_vkDlightMode = ri.Cvar_Get( "r_vkDlightMode", "1", CVAR_ARCHIVE );

	{
		VkDescriptorPoolSize pool_size;
		pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		pool_size.descriptorCount = MAX_DRAWIMAGES;

		VkDescriptorPoolCreateInfo desc;
		desc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
		desc.maxSets = MAX_DRAWIMAGES;
		desc.poolSizeCount = 1;
		desc.pPoolSizes = &pool_size;
		VK_CHECK( qvkCreateDescriptorPool( vk.device, &desc, NULL, &vk.descriptor_pool ) );
	}

	{
		VkDescriptorSetLayoutBinding binding;
		binding.binding = 0;
		binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		binding.descriptorCount = 1;
		binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		binding.pImmutableSamplers = NULL;

		VkDescriptorSetLayoutCreateInfo desc;
		desc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.bindingCount = 1;
		desc.pBindings = &binding;
		VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &desc, NULL, &vk.set_layout ) );
	}

	{
		// binding 0 = diffuse, binding 1 = lightmap; sets are allocated from vk_world.c's own pool, not vk.descriptor_pool.
		VkDescriptorSetLayoutBinding bindings[2];
		bindings[0].binding = 0;
		bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		bindings[0].descriptorCount = 1;
		bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		bindings[0].pImmutableSamplers = NULL;
		bindings[1] = bindings[0];
		bindings[1].binding = 1;

		VkDescriptorSetLayoutCreateInfo desc;
		desc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.bindingCount = 2;
		desc.pBindings = bindings;
		VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &desc, NULL, &vk.lightmap_set_layout ) );
	}

	{
		// One UNIFORM_BUFFER_DYNAMIC binding for the MDS/MDM bone-matrix UBO -- see vk.skin_set_layout's comment; the buffer/pool/descriptor set are vk_entity.c's own.
		VkDescriptorSetLayoutBinding binding;
		binding.binding = 0;
		binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		binding.descriptorCount = 1;
		binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
		binding.pImmutableSamplers = NULL;

		VkDescriptorSetLayoutCreateInfo desc;
		desc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.bindingCount = 1;
		desc.pBindings = &binding;
		VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &desc, NULL, &vk.skin_set_layout ) );
	}

	{
		// Matches single_texture.vert's push_constant size (128 bytes): mvp, then fog's camPos/fogColor/fogParams.
		VkPushConstantRange push_range;
		VkDescriptorSetLayout skinSets[2];
		push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		push_range.offset = 0;
		push_range.size = 128;

		VkPipelineLayoutCreateInfo desc;
		desc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.setLayoutCount = 1;
		desc.pSetLayouts = &vk.set_layout;
		desc.pushConstantRangeCount = 1;
		desc.pPushConstantRanges = &push_range;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.pipeline_layout ) );

		desc.pSetLayouts = &vk.lightmap_set_layout;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.lightmap_pipeline_layout ) );

		skinSets[0] = vk.set_layout;
		skinSets[1] = vk.skin_set_layout;
		desc.setLayoutCount = 2;
		desc.pSetLayouts = skinSets;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.skin_pipeline_layout ) );

		skinSets[0] = vk.lightmap_set_layout;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.skin_lightmap_pipeline_layout ) );
	}

	vk.staticWorldSupported = vk.deviceProperties.limits.maxPushConstantsSize >= 160;
	if ( vk.staticWorldSupported ) {
		VkPushConstantRange push_range;
		VkPipelineLayoutCreateInfo desc;

		push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		push_range.offset = 0;
		push_range.size = 160;

		desc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.setLayoutCount = 1;
		desc.pSetLayouts = &vk.lightmap_set_layout;
		desc.pushConstantRangeCount = 1;
		desc.pPushConstantRanges = &push_range;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.static_lightmap_pipeline_layout ) );

		push_range.size = 160;
		desc.pSetLayouts = &vk.set_layout;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.foliage_instanced_pipeline_layout ) );

		{
			VkDescriptorSetLayoutBinding dlightBinding;
			VkDescriptorSetLayoutCreateInfo dlightLayoutInfo;
			VkDescriptorSetLayout dlightSets[2];

			dlightBinding.binding = 0;
			dlightBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
			dlightBinding.descriptorCount = 1;
			dlightBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
			dlightBinding.pImmutableSamplers = NULL;

			dlightLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			dlightLayoutInfo.pNext = NULL;
			dlightLayoutInfo.flags = 0;
			dlightLayoutInfo.bindingCount = 1;
			dlightLayoutInfo.pBindings = &dlightBinding;
			VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &dlightLayoutInfo, NULL, &vk.world_dlight_set_layout ) );

			dlightSets[0] = vk.lightmap_set_layout;
			dlightSets[1] = vk.world_dlight_set_layout;
			push_range.size = 144;
			desc.setLayoutCount = 2;
			desc.pSetLayouts = dlightSets;
			VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.world_dlight_pipeline_layout ) );

			push_range.size = 160;
			VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.world_dlight_wave_pipeline_layout ) );
		}
	} else {
		vk.static_lightmap_pipeline_layout = VK_NULL_HANDLE;
		vk.foliage_instanced_pipeline_layout = VK_NULL_HANDLE;
		vk.world_dlight_set_layout = VK_NULL_HANDLE;
		vk.world_dlight_pipeline_layout = VK_NULL_HANDLE;
		vk.world_dlight_wave_pipeline_layout = VK_NULL_HANDLE;
	}

	// Separate, independently-gated layout for GPU wind-sway foliage (waveParams adds one vec4 on
	// top of the 160-byte layout above) -- kept apart so a device that can't afford 176 bytes just
	// loses the wave path, not the whole static-world/foliage GPU path staticWorldSupported guards.
	vk.foliageWaveSupported = vk.staticWorldSupported && vk.deviceProperties.limits.maxPushConstantsSize >= 176;
	if ( vk.foliageWaveSupported ) {
		VkPushConstantRange push_range;
		VkPipelineLayoutCreateInfo desc;

		push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		push_range.offset = 0;
		push_range.size = 176;

		desc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.setLayoutCount = 1;
		desc.pSetLayouts = &vk.set_layout;
		desc.pushConstantRangeCount = 1;
		desc.pPushConstantRanges = &push_range;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.foliage_wave_pipeline_layout ) );
	} else {
		vk.foliage_wave_pipeline_layout = VK_NULL_HANDLE;
	}

	vk.staticWaveSupported = vk.staticWorldSupported && vk.deviceProperties.limits.maxPushConstantsSize >= 176;
	if ( vk.staticWaveSupported ) {
		VkPushConstantRange push_range;
		VkPipelineLayoutCreateInfo desc;

		push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		push_range.offset = 0;
		push_range.size = 176;

		desc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.setLayoutCount = 1;
		desc.pSetLayouts = &vk.lightmap_set_layout;
		desc.pushConstantRangeCount = 1;
		desc.pPushConstantRanges = &push_range;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.static_wave_pipeline_layout ) );
	} else {
		vk.static_wave_pipeline_layout = VK_NULL_HANDLE;
	}

	vk.entityEnvmapSupported = vk.deviceProperties.limits.maxPushConstantsSize >= 176;
	ri.Printf( PRINT_ALL, "...maxPushConstantsSize: %u, entity GPU envmap fast path: %s\n",
		vk.deviceProperties.limits.maxPushConstantsSize, vk.entityEnvmapSupported ? "enabled" : "disabled (needs >= 176 bytes)" );
	if ( vk.entityEnvmapSupported ) {
		VkPushConstantRange push_range;
		VkPipelineLayoutCreateInfo desc;

		push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		push_range.offset = 0;
		push_range.size = 176;

		desc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.setLayoutCount = 1;
		desc.pSetLayouts = &vk.set_layout;
		desc.pushConstantRangeCount = 1;
		desc.pPushConstantRanges = &push_range;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.entity_envmap_pipeline_layout ) );
	} else {
		vk.entity_envmap_pipeline_layout = VK_NULL_HANDLE;
	}

	vk.softParticlesSupported = vk_softPassSupported();
	ri.Printf( PRINT_ALL, " Vulkan: soft particles %s\n", vk.softParticlesSupported ? "supported" : "unsupported" );

	if ( vk.softParticlesSupported ) {
		VkDescriptorSetLayoutBinding binding;
		VkDescriptorSetLayoutCreateInfo setDesc;
		VkPushConstantRange push_range;
		VkPipelineLayoutCreateInfo desc;
		VkDescriptorSetLayout softSets[2];

		binding.binding = 0;
		binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		binding.descriptorCount = 1;
		binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		binding.pImmutableSamplers = NULL;

		setDesc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		setDesc.pNext = NULL;
		setDesc.flags = 0;
		setDesc.bindingCount = 1;
		setDesc.pBindings = &binding;
		VK_CHECK( qvkCreateDescriptorSetLayout( vk.device, &setDesc, NULL, &vk.soft_depth_set_layout ) );

		softSets[0] = vk.set_layout;
		softSets[1] = vk.soft_depth_set_layout;

		push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		push_range.offset = 0;
		push_range.size = 160;

		desc.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		desc.pNext = NULL;
		desc.flags = 0;
		desc.setLayoutCount = 2;
		desc.pSetLayouts = softSets;
		desc.pushConstantRangeCount = 1;
		desc.pPushConstantRanges = &push_range;
		VK_CHECK( qvkCreatePipelineLayout( vk.device, &desc, NULL, &vk.poly_soft_pipeline_layout ) );
	} else {
		vk.soft_depth_set_layout = VK_NULL_HANDLE;
		vk.poly_soft_pipeline_layout = VK_NULL_HANDLE;
	}

	{
		// vk_getMultiTextureDescriptor's cache allocates from this -- same 2-binding layout as the world lightmap pass.
		VkDescriptorPoolSize poolSize;
		VkDescriptorPoolCreateInfo poolDesc;

		poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		poolSize.descriptorCount = MAX_MULTITEX_DESCRIPTORS * 2;

		poolDesc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolDesc.pNext = NULL;
		poolDesc.flags = 0;
		poolDesc.maxSets = MAX_MULTITEX_DESCRIPTORS;
		poolDesc.poolSizeCount = 1;
		poolDesc.pPoolSizes = &poolSize;
		VK_CHECK( qvkCreateDescriptorPool( vk.device, &poolDesc, NULL, &s_multiTexDescriptorPool ) );
	}

	vk_resetMultiTexDescriptorCache(); // drop any sets cached against a previous (now-destroyed) pool, e.g. on vid_restart
}

void vk_destroyPipelineLayout( void ) {
	qvkDestroyDescriptorPool( vk.device, s_multiTexDescriptorPool, NULL );
	if ( vk.softParticlesSupported ) {
		qvkDestroyPipelineLayout( vk.device, vk.poly_soft_pipeline_layout, NULL );
		qvkDestroyDescriptorSetLayout( vk.device, vk.soft_depth_set_layout, NULL );
	}
	if ( vk.static_lightmap_pipeline_layout != VK_NULL_HANDLE ) {
		qvkDestroyPipelineLayout( vk.device, vk.static_lightmap_pipeline_layout, NULL );
	}
	if ( vk.foliage_instanced_pipeline_layout != VK_NULL_HANDLE ) {
		qvkDestroyPipelineLayout( vk.device, vk.foliage_instanced_pipeline_layout, NULL );
	}
	if ( vk.world_dlight_pipeline_layout != VK_NULL_HANDLE ) {
		qvkDestroyPipelineLayout( vk.device, vk.world_dlight_pipeline_layout, NULL );
		qvkDestroyDescriptorSetLayout( vk.device, vk.world_dlight_set_layout, NULL );
	}
	if ( vk.world_dlight_wave_pipeline_layout != VK_NULL_HANDLE ) {
		qvkDestroyPipelineLayout( vk.device, vk.world_dlight_wave_pipeline_layout, NULL );
	}
	if ( vk.foliage_wave_pipeline_layout != VK_NULL_HANDLE ) {
		qvkDestroyPipelineLayout( vk.device, vk.foliage_wave_pipeline_layout, NULL );
	}
	if ( vk.static_wave_pipeline_layout != VK_NULL_HANDLE ) {
		qvkDestroyPipelineLayout( vk.device, vk.static_wave_pipeline_layout, NULL );
	}
	if ( vk.entity_envmap_pipeline_layout != VK_NULL_HANDLE ) {
		qvkDestroyPipelineLayout( vk.device, vk.entity_envmap_pipeline_layout, NULL );
	}
	qvkDestroyPipelineLayout( vk.device, vk.skin_lightmap_pipeline_layout, NULL );
	qvkDestroyPipelineLayout( vk.device, vk.skin_pipeline_layout, NULL );
	qvkDestroyDescriptorSetLayout( vk.device, vk.skin_set_layout, NULL );
	qvkDestroyPipelineLayout( vk.device, vk.lightmap_pipeline_layout, NULL );
	qvkDestroyDescriptorSetLayout( vk.device, vk.lightmap_set_layout, NULL );
	qvkDestroyPipelineLayout( vk.device, vk.pipeline_layout, NULL );
	qvkDestroyDescriptorSetLayout( vk.device, vk.set_layout, NULL );
	qvkDestroyDescriptorPool( vk.device, vk.descriptor_pool, NULL );
}

typedef struct {
	int32_t alpha_test_func;
	int32_t color_op;
	int32_t clip_plane;
	int32_t fog_enabled;
	int32_t apply_gamma;
} vk2d_spec_data_t;

static qboolean s_uiPipelineTarget;

static VkRenderPass pipeline_render_pass( void ) {
	return s_uiPipelineTarget ? vk.render_pass_2d : vk.render_pass;
}

static VkSampleCountFlagBits pipeline_samples( void ) {
	return s_uiPipelineTarget ? VK_SAMPLE_COUNT_1_BIT : vk.msaa_samples;
}

static VkPipeline create_pipeline_ex_depth( VkShaderModule vs, VkShaderModule fs, VkPipelineLayout layout,
									const VkSpecializationInfo *specInfo,
									const VkVertexInputBindingDescription *binding, uint32_t numBindings,
									const VkVertexInputAttributeDescription *attribs, uint32_t numAttribs,
									VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
									VkBool32 depthTestEnable, VkCullModeFlags cullMode, VkPolygonMode polygonMode,
									VkBool32 polygonOffset, VkBool32 depthWriteEnable, VkColorComponentFlags colorWriteMask,
									VkBool32 stencilTestEnable, VkCompareOp stencilCompareOp, VkStencilOp stencilPassOp,
									VkStencilOp stencilDepthFailOp, VkCompareOp depthCompareOp ) {
	VkPipeline pipeline;

	VkPipelineShaderStageCreateInfo stages[2];
	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].pNext = NULL;
	stages[0].flags = 0;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vs;
	stages[0].pName = "main";
	stages[0].pSpecializationInfo = specInfo;

	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].pNext = NULL;
	stages[1].flags = 0;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = fs;
	stages[1].pName = "main";
	stages[1].pSpecializationInfo = specInfo;

	VkPipelineVertexInputStateCreateInfo vertex_input;
	vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertex_input.pNext = NULL;
	vertex_input.flags = 0;
	vertex_input.vertexBindingDescriptionCount = numBindings;
	vertex_input.pVertexBindingDescriptions = binding;
	vertex_input.vertexAttributeDescriptionCount = numAttribs;
	vertex_input.pVertexAttributeDescriptions = attribs;

	VkPipelineInputAssemblyStateCreateInfo input_assembly;
	input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	input_assembly.pNext = NULL;
	input_assembly.flags = 0;
	input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	input_assembly.primitiveRestartEnable = VK_FALSE;

	VkPipelineViewportStateCreateInfo viewport_state;
	viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	viewport_state.pNext = NULL;
	viewport_state.flags = 0;
	viewport_state.viewportCount = 1;
	viewport_state.pViewports = NULL;
	viewport_state.scissorCount = 1;
	viewport_state.pScissors = NULL;

	VkPipelineRasterizationStateCreateInfo rasterization;
	rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rasterization.pNext = NULL;
	rasterization.flags = 0;
	rasterization.depthClampEnable = VK_FALSE;
	rasterization.rasterizerDiscardEnable = VK_FALSE;
	rasterization.polygonMode = polygonMode;
	rasterization.cullMode = cullMode;
	rasterization.frontFace = VK_FRONT_FACE_CLOCKWISE;
	rasterization.depthBiasEnable = polygonOffset;
	rasterization.depthBiasConstantFactor = polygonOffset ? r_offsetUnits->value : 0.0f;
	rasterization.depthBiasClamp = 0.0f;
	rasterization.depthBiasSlopeFactor = polygonOffset ? r_offsetFactor->value : 0.0f;
	rasterization.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo multisample;
	multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	multisample.pNext = NULL;
	multisample.flags = 0;
	multisample.rasterizationSamples = pipeline_samples();
	multisample.sampleShadingEnable = VK_FALSE;
	multisample.minSampleShading = 1.0f;
	multisample.pSampleMask = NULL;
	multisample.alphaToCoverageEnable = VK_FALSE;
	multisample.alphaToOneEnable = VK_FALSE;

	// 2D UI shares the render pass's depth attachment but never tests/writes it.
	VkPipelineDepthStencilStateCreateInfo depth_stencil;
	depth_stencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	depth_stencil.pNext = NULL;
	depth_stencil.flags = 0;
	depth_stencil.depthTestEnable = depthTestEnable;
	depth_stencil.depthWriteEnable = depthWriteEnable;
	depth_stencil.depthCompareOp = depthTestEnable ? depthCompareOp : VK_COMPARE_OP_ALWAYS; // reverse-Z: near=1, far=0; needed so a later stage redrawing the same depth still passes
	depth_stencil.depthBoundsTestEnable = VK_FALSE;
	depth_stencil.stencilTestEnable = stencilTestEnable;
	depth_stencil.front.failOp = VK_STENCIL_OP_KEEP;
	depth_stencil.front.passOp = stencilPassOp;
	depth_stencil.front.depthFailOp = stencilDepthFailOp;
	depth_stencil.front.compareOp = stencilCompareOp;
	depth_stencil.front.compareMask = 0xFF;
	depth_stencil.front.writeMask = 0xFF;
	depth_stencil.front.reference = 0;
	depth_stencil.back = depth_stencil.front;
	depth_stencil.minDepthBounds = 0.0f;
	depth_stencil.maxDepthBounds = 1.0f;

	VkPipelineColorBlendAttachmentState blend_attachment;
	blend_attachment.blendEnable = blendEnable;
	blend_attachment.srcColorBlendFactor = srcBlend;
	blend_attachment.dstColorBlendFactor = dstBlend;
	blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
	blend_attachment.srcAlphaBlendFactor = srcBlend;
	blend_attachment.dstAlphaBlendFactor = dstBlend;
	blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
	blend_attachment.colorWriteMask = colorWriteMask;

	VkPipelineColorBlendStateCreateInfo blend_state;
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

	VkDynamicState dynamic_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dynamic_state;
	dynamic_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dynamic_state.pNext = NULL;
	dynamic_state.flags = 0;
	dynamic_state.dynamicStateCount = 2;
	dynamic_state.pDynamicStates = dynamic_states;

	VkGraphicsPipelineCreateInfo desc;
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
	desc.layout = layout;
	desc.renderPass = pipeline_render_pass();
	desc.subpass = 0;
	desc.basePipelineHandle = VK_NULL_HANDLE;
	desc.basePipelineIndex = -1;

	VK_CHECK( qvkCreateGraphicsPipelines( vk.device, vk.pipeline_cache, 1, &desc, NULL, &pipeline ) );
	return pipeline;
}

static VkPipeline create_pipeline_ex( VkShaderModule vs, VkShaderModule fs, VkPipelineLayout layout,
									const VkSpecializationInfo *specInfo,
									const VkVertexInputBindingDescription *binding, uint32_t numBindings,
									const VkVertexInputAttributeDescription *attribs, uint32_t numAttribs,
									VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
									VkBool32 depthTestEnable, VkCullModeFlags cullMode, VkPolygonMode polygonMode,
									VkBool32 polygonOffset, VkBool32 depthWriteEnable, VkColorComponentFlags colorWriteMask,
									VkBool32 stencilTestEnable, VkCompareOp stencilCompareOp, VkStencilOp stencilPassOp,
									VkStencilOp stencilDepthFailOp ) {
	return create_pipeline_ex_depth( vs, fs, layout, specInfo, binding, numBindings, attribs, numAttribs,
		blendEnable, srcBlend, dstBlend, depthTestEnable, cullMode, polygonMode, polygonOffset, depthWriteEnable,
		colorWriteMask, stencilTestEnable, stencilCompareOp, stencilPassOp, stencilDepthFailOp, VK_COMPARE_OP_GREATER_OR_EQUAL );
}

static VkPipeline create_pipeline( VkShaderModule vs, VkShaderModule fs, VkPipelineLayout layout,
									const VkSpecializationInfo *specInfo,
									const VkVertexInputBindingDescription *binding,
									const VkVertexInputAttributeDescription *attribs, uint32_t numAttribs,
									VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
									VkBool32 depthTestEnable, VkCullModeFlags cullMode ) {
	VkColorComponentFlags fullMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
									   VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	return create_pipeline_ex( vs, fs, layout, specInfo, binding, 1, attribs, numAttribs,
		blendEnable, srcBlend, dstBlend, depthTestEnable, cullMode, VK_POLYGON_MODE_FILL, VK_FALSE,
		depthTestEnable, fullMask, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );
}

// vk2d_vertex_t attribs, shared by the 2D pipelines and the (unused-for-world-now) opaque 3D one.
static void Get2DAttribs( VkVertexInputBindingDescription *binding, VkVertexInputAttributeDescription attribs[3] ) {
	binding->binding = 0;
	binding->stride = sizeof( vk2d_vertex_t );
	binding->inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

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
}

// fogEnabled selects single_texture.vert's compile-time fog branch -- on for the 3D pipeline, off for the 2D UI ones (which share the shader and must never be fogged).
// clipPlaneEnabled selects the fragment-discard fallback; hardware clip-distance pipelines bind vk_single_texture_clip_vs instead and pass qfalse here.
static void GetSpecInfo( vk2d_spec_data_t *spec_data, VkSpecializationMapEntry spec_entries[5], VkSpecializationInfo *specInfo, qboolean fogEnabled, int32_t alphaTestFunc, qboolean clipPlaneEnabled ) {
	spec_data->alpha_test_func = alphaTestFunc;
	spec_data->color_op = 0;
	spec_data->clip_plane = clipPlaneEnabled ? 1 : 0;
	spec_data->fog_enabled = fogEnabled ? 1 : 0;
	spec_data->apply_gamma = s_uiPipelineTarget ? 1 : 0;

	spec_entries[0].constantID = 0;
	spec_entries[0].offset = offsetof( vk2d_spec_data_t, alpha_test_func );
	spec_entries[0].size = sizeof( int32_t );
	spec_entries[1].constantID = 1;
	spec_entries[1].offset = offsetof( vk2d_spec_data_t, color_op );
	spec_entries[1].size = sizeof( int32_t );
	spec_entries[2].constantID = 2;
	spec_entries[2].offset = offsetof( vk2d_spec_data_t, clip_plane );
	spec_entries[2].size = sizeof( int32_t );
	spec_entries[3].constantID = 3;
	spec_entries[3].offset = offsetof( vk2d_spec_data_t, fog_enabled );
	spec_entries[3].size = sizeof( int32_t );
	spec_entries[4].constantID = 6;
	spec_entries[4].offset = offsetof( vk2d_spec_data_t, apply_gamma );
	spec_entries[4].size = sizeof( int32_t );

	specInfo->mapEntryCount = 5;
	specInfo->pMapEntries = spec_entries;
	specInfo->dataSize = sizeof( *spec_data );
	specInfo->pData = spec_data;
}

static void vk_resetPipelineCache2D( void );
static void vk_resetPipelineCache2DBindless( void );
static void GetBindlessUIAttribs( VkVertexInputBindingDescription *binding, VkVertexInputAttributeDescription attribs[4] );

void vk_create2DPipelines( void ) {
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attribs[3];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;

	Get2DAttribs( &binding, attribs );
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qfalse, 0, qfalse );

	vk.pipeline_2d_opaque = create_pipeline( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding, attribs, 3, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_FALSE, VK_CULL_MODE_NONE );
	vk.pipeline_2d_blend = create_pipeline( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding, attribs, 3, VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_FALSE, VK_CULL_MODE_NONE );

	vk_resetPipelineCache2D();

	if ( vk.bindless ) {
		VkVertexInputBindingDescription bbinding;
		VkVertexInputAttributeDescription battribs[4];

		GetBindlessUIAttribs( &bbinding, battribs );

		vk.pipeline_2d_bindless_opaque = create_pipeline( vk_ui_bindless_vs, vk_ui_bindless_fs, vk.ui_bindless_pipeline_layout, NULL,
			&bbinding, battribs, 4, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_FALSE, VK_CULL_MODE_NONE );
		vk.pipeline_2d_bindless_blend = create_pipeline( vk_ui_bindless_vs, vk_ui_bindless_fs, vk.ui_bindless_pipeline_layout, NULL,
			&bbinding, battribs, 4, VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_FALSE, VK_CULL_MODE_NONE );

		vk_resetPipelineCache2DBindless();
	}

	s_uiPipelineTarget = qtrue;
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qfalse, 0, qfalse );

	vk.pipeline_2d_ui_opaque = create_pipeline( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding, attribs, 3, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_FALSE, VK_CULL_MODE_NONE );
	vk.pipeline_2d_ui_blend = create_pipeline( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding, attribs, 3, VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_FALSE, VK_CULL_MODE_NONE );

	if ( vk.bindless ) {
		VkVertexInputBindingDescription bbinding;
		VkVertexInputAttributeDescription battribs[4];

		GetBindlessUIAttribs( &bbinding, battribs );

		vk.pipeline_2d_bindless_ui_opaque = create_pipeline( vk_ui_bindless_vs, vk_ui_bindless_fs, vk.ui_bindless_pipeline_layout, NULL,
			&bbinding, battribs, 4, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_FALSE, VK_CULL_MODE_NONE );
		vk.pipeline_2d_bindless_ui_blend = create_pipeline( vk_ui_bindless_vs, vk_ui_bindless_fs, vk.ui_bindless_pipeline_layout, NULL,
			&bbinding, battribs, 4, VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_FALSE, VK_CULL_MODE_NONE );
	}

	s_uiPipelineTarget = qfalse;
}
#define MAX_CACHED_2D_PIPELINES 16
typedef struct {
	VkBool32 blendEnable;
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
} cachedPipeline2DKey_t;
static cachedPipeline2DKey_t s_cachedPipeline2DKeys[2][MAX_CACHED_2D_PIPELINES];
static VkPipeline s_cachedPipelines2D[2][MAX_CACHED_2D_PIPELINES];
static int s_numCachedPipelines2D[2];

static void vk_resetPipelineCache2D( void ) {
	s_numCachedPipelines2D[0] = 0;
	s_numCachedPipelines2D[1] = 0;
}

static void vk_destroyPipelineCache2D( void ) {
	int i, pass;
	for ( pass = 0; pass < 2; pass++ ) {
		for ( i = 0; i < s_numCachedPipelines2D[pass]; i++ ) {
			qvkDestroyPipeline( vk.device, s_cachedPipelines2D[pass][i], NULL );
		}
		s_numCachedPipelines2D[pass] = 0;
	}
}

static VkPipeline vk_getPipeline2DForPass( qboolean uiPass, VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend ) {
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attribs[3];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	VkPipeline opaque = uiPass ? vk.pipeline_2d_ui_opaque : vk.pipeline_2d_opaque;
	VkPipeline blend = uiPass ? vk.pipeline_2d_ui_blend : vk.pipeline_2d_blend;
	int pass = uiPass ? 1 : 0;
	int i;

	if ( !blendEnable ) {
		return opaque;
	}
	if ( srcBlend == VK_BLEND_FACTOR_SRC_ALPHA && dstBlend == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA ) {
		return blend;
	}

	for ( i = 0; i < s_numCachedPipelines2D[pass]; i++ ) {
		const cachedPipeline2DKey_t *key = &s_cachedPipeline2DKeys[pass][i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend ) {
			return s_cachedPipelines2D[pass][i];
		}
	}

	if ( s_numCachedPipelines2D[pass] >= MAX_CACHED_2D_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_2D_PIPELINES hit, falling back to the default 2D blend pipeline\n" );
		return blend;
	}

	Get2DAttribs( &binding, attribs );
	s_uiPipelineTarget = uiPass;
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qfalse, 0, qfalse ); // fog off -- 2D UI must never be fogged

	s_cachedPipeline2DKeys[pass][s_numCachedPipelines2D[pass]].blendEnable = blendEnable;
	s_cachedPipeline2DKeys[pass][s_numCachedPipelines2D[pass]].srcBlend = srcBlend;
	s_cachedPipeline2DKeys[pass][s_numCachedPipelines2D[pass]].dstBlend = dstBlend;

	s_cachedPipelines2D[pass][s_numCachedPipelines2D[pass]] = create_pipeline( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding, attribs, 3, blendEnable, srcBlend, dstBlend, VK_FALSE, VK_CULL_MODE_NONE );
	s_uiPipelineTarget = qfalse;

	return s_cachedPipelines2D[pass][s_numCachedPipelines2D[pass]++];
}

VkPipeline vk_getPipeline2D( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend ) {
	return vk_getPipeline2DForPass( qfalse, blendEnable, srcBlend, dstBlend );
}

VkPipeline vk_getPipeline2DUI( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend ) {
	return vk_getPipeline2DForPass( qtrue, blendEnable, srcBlend, dstBlend );
}

static void GetBindlessUIAttribs( VkVertexInputBindingDescription *binding, VkVertexInputAttributeDescription attribs[4] ) {
	binding->binding = 0;
	binding->stride = sizeof( vk2dBindless_vertex_t );
	binding->inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	attribs[0].location = 0;
	attribs[0].binding = 0;
	attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
	attribs[0].offset = offsetof( vk2dBindless_vertex_t, pos );
	attribs[1].location = 1;
	attribs[1].binding = 0;
	attribs[1].format = VK_FORMAT_R8G8B8A8_UNORM;
	attribs[1].offset = offsetof( vk2dBindless_vertex_t, color );
	attribs[2].location = 2;
	attribs[2].binding = 0;
	attribs[2].format = VK_FORMAT_R32G32_SFLOAT;
	attribs[2].offset = offsetof( vk2dBindless_vertex_t, uv );
	attribs[3].location = 3;
	attribs[3].binding = 0;
	attribs[3].format = VK_FORMAT_R32_UINT;
	attribs[3].offset = offsetof( vk2dBindless_vertex_t, texture );
}

#define MAX_CACHED_2D_BINDLESS_PIPELINES 16
static cachedPipeline2DKey_t s_cachedPipeline2DBindlessKeys[2][MAX_CACHED_2D_BINDLESS_PIPELINES];
static VkPipeline s_cachedPipelines2DBindless[2][MAX_CACHED_2D_BINDLESS_PIPELINES];
static int s_numCachedPipelines2DBindless[2];

static void vk_resetPipelineCache2DBindless( void ) {
	s_numCachedPipelines2DBindless[0] = 0;
	s_numCachedPipelines2DBindless[1] = 0;
}

static void vk_destroyPipelineCache2DBindless( void ) {
	int i, pass;
	for ( pass = 0; pass < 2; pass++ ) {
		for ( i = 0; i < s_numCachedPipelines2DBindless[pass]; i++ ) {
			qvkDestroyPipeline( vk.device, s_cachedPipelines2DBindless[pass][i], NULL );
		}
		s_numCachedPipelines2DBindless[pass] = 0;
	}
}

static VkPipeline vk_getPipeline2DBindlessForPass( qboolean uiPass, VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend ) {
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attribs[4];
	VkPipeline opaque = uiPass ? vk.pipeline_2d_bindless_ui_opaque : vk.pipeline_2d_bindless_opaque;
	VkPipeline blend = uiPass ? vk.pipeline_2d_bindless_ui_blend : vk.pipeline_2d_bindless_blend;
	int pass = uiPass ? 1 : 0;
	int i;

	if ( !blendEnable ) {
		return opaque;
	}
	if ( srcBlend == VK_BLEND_FACTOR_SRC_ALPHA && dstBlend == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA ) {
		return blend;
	}

	for ( i = 0; i < s_numCachedPipelines2DBindless[pass]; i++ ) {
		const cachedPipeline2DKey_t *key = &s_cachedPipeline2DBindlessKeys[pass][i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend ) {
			return s_cachedPipelines2DBindless[pass][i];
		}
	}

	if ( s_numCachedPipelines2DBindless[pass] >= MAX_CACHED_2D_BINDLESS_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_2D_BINDLESS_PIPELINES hit, falling back to the default bindless 2D blend pipeline\n" );
		return blend;
	}

	GetBindlessUIAttribs( &binding, attribs );

	s_cachedPipeline2DBindlessKeys[pass][s_numCachedPipelines2DBindless[pass]].blendEnable = blendEnable;
	s_cachedPipeline2DBindlessKeys[pass][s_numCachedPipelines2DBindless[pass]].srcBlend = srcBlend;
	s_cachedPipeline2DBindlessKeys[pass][s_numCachedPipelines2DBindless[pass]].dstBlend = dstBlend;

	s_uiPipelineTarget = uiPass;
	s_cachedPipelines2DBindless[pass][s_numCachedPipelines2DBindless[pass]] = create_pipeline( vk_ui_bindless_vs, vk_ui_bindless_fs, vk.ui_bindless_pipeline_layout, NULL,
		&binding, attribs, 4, blendEnable, srcBlend, dstBlend, VK_FALSE, VK_CULL_MODE_NONE );
	s_uiPipelineTarget = qfalse;

	return s_cachedPipelines2DBindless[pass][s_numCachedPipelines2DBindless[pass]++];
}

VkPipeline vk_getPipeline2DBindless( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend ) {
	return vk_getPipeline2DBindlessForPass( qfalse, blendEnable, srcBlend, dstBlend );
}

VkPipeline vk_getPipeline2DBindlessUI( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend ) {
	return vk_getPipeline2DBindlessForPass( qtrue, blendEnable, srcBlend, dstBlend );
}

void vk_destroy2DPipelines( void ) {
	vk_destroyPipelineCache2D();
	qvkDestroyPipeline( vk.device, vk.pipeline_2d_opaque, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_2d_blend, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_2d_ui_opaque, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_2d_ui_blend, NULL );

	if ( vk.bindless ) {
		vk_destroyPipelineCache2DBindless();
		qvkDestroyPipeline( vk.device, vk.pipeline_2d_bindless_opaque, NULL );
		qvkDestroyPipeline( vk.device, vk.pipeline_2d_bindless_blend, NULL );
		qvkDestroyPipeline( vk.device, vk.pipeline_2d_bindless_ui_opaque, NULL );
		qvkDestroyPipeline( vk.device, vk.pipeline_2d_bindless_ui_blend, NULL );
	}
}

// Matches code/renderer's GL_Cull given this renderer's Y-flip + CLOCKWISE frontFace (no mirror flip: no mirrors yet).
VkCullModeFlags vk_cullModeForShader( cullType_t cullType ) {
	if ( cullType == CT_TWO_SIDED ) {
		return VK_CULL_MODE_NONE;
	}
	return ( cullType == CT_BACK_SIDED ) ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_BACK_BIT;
}

// NONE (two-sided) has no front/back to flip -- used for mirror pipeline variants, see tr_portal.h.
static VkCullModeFlags vk_flipCullMode( VkCullModeFlags cullMode ) {
	if ( cullMode == VK_CULL_MODE_FRONT_BIT ) {
		return VK_CULL_MODE_BACK_BIT;
	}
	if ( cullMode == VK_CULL_MODE_BACK_BIT ) {
		return VK_CULL_MODE_FRONT_BIT;
	}
	return cullMode;
}

// Cache of pipelines by (blend, cull, alphaTest, clipPlane, mirror, polygonOffset) state, linear-scanned: vkQuake3-scale content alone hits 60-100+ live pipelines on a smaller key (no clipPlane/mirror/polygonOffset axis), so 64 was already tight -- raised for headroom; hash-based lookup deliberately skipped with no profiling evidence the scan is ever hot.
#define MAX_CACHED_3D_PIPELINES 128

typedef struct {
	VkDeviceSize vertexStride;
	VkBool32 blendEnable;
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
	VkBool32 clipPlane;
	VkBool32 mirror;
	VkBool32 polygonOffset;
	depthFunc_t depthFunc;
	VkBool32 depthWrite;
} cachedPipelineKey_t;

static cachedPipelineKey_t s_cachedPipelineKeys[MAX_CACHED_3D_PIPELINES];
static VkPipeline s_cachedPipelines[MAX_CACHED_3D_PIPELINES];
static int s_numCachedPipelines;

static void vk_resetPipelineCache3D( void ) {
	s_numCachedPipelines = 0;
}

static void vk_destroyPipelineCache3D( void ) {
	int i;
	for ( i = 0; i < s_numCachedPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedPipelines[i], NULL );
	}
	s_numCachedPipelines = 0;
}

static VkCompareOp DepthFuncToCompareOp( depthFunc_t depthFunc ) {
	switch ( depthFunc ) {
	case DFUNC_EQUAL:
		return VK_COMPARE_OP_EQUAL;
	case DFUNC_GREATER:
		return VK_COMPARE_OP_LESS;
	case DFUNC_ALWAYS:
		return VK_COMPARE_OP_ALWAYS;
	default:
		return VK_COMPARE_OP_GREATER_OR_EQUAL;
	}
}

VkPipeline vk_getPipeline3DDepth( VkDeviceSize vertexStride, VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
							  VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 clipPlane, VkBool32 mirror,
							  VkBool32 polygonOffset, VkBool32 depthWrite, depthFunc_t depthFunc ) {
	VkVertexInputBindingDescription binding2d;
	VkVertexInputAttributeDescription attribs2d[3];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	VkShaderModule vs;
	int i;

	for ( i = 0; i < s_numCachedPipelines; i++ ) {
		const cachedPipelineKey_t *key = &s_cachedPipelineKeys[i];
		if ( key->vertexStride == vertexStride && key->blendEnable == blendEnable && key->srcBlend == srcBlend &&
			 key->dstBlend == dstBlend && key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc &&
			 key->clipPlane == clipPlane && key->mirror == mirror && key->polygonOffset == polygonOffset &&
			 key->depthFunc == depthFunc && key->depthWrite == depthWrite ) {
			return s_cachedPipelines[i];
		}
	}

	if ( s_numCachedPipelines >= MAX_CACHED_3D_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_3D_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	Get2DAttribs( &binding2d, attribs2d );
	binding2d.stride = vertexStride; // attribute offsets are stride-independent, so this alone retargets the binding

	// Hardware clip-distance needs its own vertex shader module; see single_texture_clip.vert.
	vs = ( clipPlane && vk.features.shaderClipDistance ) ? vk_single_texture_clip_vs : vk_single_texture_vs;
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qtrue, alphaTestFunc, clipPlane && !vk.features.shaderClipDistance );

	s_cachedPipelineKeys[s_numCachedPipelines].vertexStride = vertexStride;
	s_cachedPipelineKeys[s_numCachedPipelines].blendEnable = blendEnable;
	s_cachedPipelineKeys[s_numCachedPipelines].srcBlend = srcBlend;
	s_cachedPipelineKeys[s_numCachedPipelines].dstBlend = dstBlend;
	s_cachedPipelineKeys[s_numCachedPipelines].cullMode = cullMode;
	s_cachedPipelineKeys[s_numCachedPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedPipelineKeys[s_numCachedPipelines].clipPlane = clipPlane;
	s_cachedPipelineKeys[s_numCachedPipelines].mirror = mirror;
	s_cachedPipelineKeys[s_numCachedPipelines].polygonOffset = polygonOffset;
	s_cachedPipelineKeys[s_numCachedPipelines].depthFunc = depthFunc;
	s_cachedPipelineKeys[s_numCachedPipelines].depthWrite = depthWrite;
	s_cachedPipelines[s_numCachedPipelines] = create_pipeline_ex_depth( vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding2d, 1, attribs2d, 3, blendEnable, srcBlend, dstBlend, VK_TRUE, mirror ? vk_flipCullMode( cullMode ) : cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, depthWrite,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, DepthFuncToCompareOp( depthFunc ) );

	return s_cachedPipelines[s_numCachedPipelines++];
}

VkPipeline vk_getPipeline3D( VkDeviceSize vertexStride, VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
							  VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 clipPlane, VkBool32 mirror,
							  VkBool32 polygonOffset, VkBool32 depthWrite ) {
	return vk_getPipeline3DDepth( vertexStride, blendEnable, srcBlend, dstBlend, cullMode, alphaTestFunc, clipPlane, mirror,
		polygonOffset, depthWrite, DFUNC_DEFAULT );
}

static void vk_warmPipelineCache3D( void ) {
	static const struct {
		VkBool32 blendEnable;
		VkBlendFactor srcBlend;
		VkBlendFactor dstBlend;
	} blendModes[4] = {
		{ VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO },
		{ VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA },
		{ VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE },
		{ VK_TRUE, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO },
	};
	static const VkCullModeFlags cullModes[3] = { VK_CULL_MODE_BACK_BIT, VK_CULL_MODE_FRONT_BIT, VK_CULL_MODE_NONE };
	int ct, at, bm;

	for ( ct = 0; ct < 3; ct++ ) {
		for ( at = 0; at < 2; at++ ) {
			for ( bm = 0; bm < 4; bm++ ) {
				vk_getPipeline3D( sizeof( vk2d_vertex_t ), blendModes[bm].blendEnable, blendModes[bm].srcBlend, blendModes[bm].dstBlend,
					cullModes[ct], at, VK_FALSE, VK_FALSE, VK_FALSE, VK_TRUE );
			}
		}
	}

	vk_getPipeline3D( sizeof( vk2d_vertex_t ), VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_CULL_MODE_BACK_BIT, 0, VK_FALSE, VK_FALSE, VK_TRUE, VK_TRUE );
	vk_getPipeline3D( sizeof( vk2d_vertex_t ), VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
		VK_CULL_MODE_NONE, 0, VK_FALSE, VK_FALSE, VK_TRUE, VK_TRUE );

	vk_getPipeline3D( sizeof( vk2d_vertex_t ), VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE,
		VK_CULL_MODE_BACK_BIT, 0, VK_FALSE, VK_FALSE, VK_FALSE, VK_FALSE );
	vk_getPipeline3D( sizeof( vk2d_vertex_t ), VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE,
		VK_CULL_MODE_NONE, 0, VK_FALSE, VK_FALSE, VK_FALSE, VK_FALSE );

	vk_getPipeline3D( sizeof( vk2d_vertex_t ), VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_CULL_MODE_BACK_BIT, 0, VK_TRUE, VK_FALSE, VK_FALSE, VK_TRUE );
	vk_getPipeline3D( sizeof( vk2d_vertex_t ), VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_CULL_MODE_BACK_BIT, 0, VK_TRUE, VK_TRUE, VK_FALSE, VK_TRUE );
}

#define MAX_CACHED_SOFT_POLY_PIPELINES 16

typedef struct {
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
} cachedSoftPolyKey_t;

static cachedSoftPolyKey_t s_cachedSoftPolyKeys[MAX_CACHED_SOFT_POLY_PIPELINES];
static VkPipeline s_cachedSoftPolyPipelines[MAX_CACHED_SOFT_POLY_PIPELINES];
static int s_numCachedSoftPolyPipelines;

static void vk_resetPipelineCacheSoftPoly( void ) {
	s_numCachedSoftPolyPipelines = 0;
}

static void vk_destroyPipelineCacheSoftPoly( void ) {
	int i;
	for ( i = 0; i < s_numCachedSoftPolyPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedSoftPolyPipelines[i], NULL );
	}
	s_numCachedSoftPolyPipelines = 0;
}

VkPipeline vk_getPipelineSoftPoly( VkBlendFactor srcBlend, VkBlendFactor dstBlend, VkCullModeFlags cullMode, int32_t alphaTestFunc ) {
	VkVertexInputBindingDescription binding2d;
	VkVertexInputAttributeDescription attribs2d[3];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	if ( !vk.softParticlesSupported ) {
		return VK_NULL_HANDLE;
	}

	for ( i = 0; i < s_numCachedSoftPolyPipelines; i++ ) {
		const cachedSoftPolyKey_t *key = &s_cachedSoftPolyKeys[i];
		if ( key->srcBlend == srcBlend && key->dstBlend == dstBlend && key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc ) {
			return s_cachedSoftPolyPipelines[i];
		}
	}

	if ( s_numCachedSoftPolyPipelines >= MAX_CACHED_SOFT_POLY_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_SOFT_POLY_PIPELINES hit, falling back to no soft fade\n" );
		return VK_NULL_HANDLE;
	}

	Get2DAttribs( &binding2d, attribs2d );
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qtrue, alphaTestFunc, qfalse );

	s_cachedSoftPolyKeys[s_numCachedSoftPolyPipelines].srcBlend = srcBlend;
	s_cachedSoftPolyKeys[s_numCachedSoftPolyPipelines].dstBlend = dstBlend;
	s_cachedSoftPolyKeys[s_numCachedSoftPolyPipelines].cullMode = cullMode;
	s_cachedSoftPolyKeys[s_numCachedSoftPolyPipelines].alphaTestFunc = alphaTestFunc;

	s_cachedSoftPolyPipelines[s_numCachedSoftPolyPipelines] = create_pipeline_ex( vk_single_texture_vs, vk_single_texture_soft_fs,
		vk.poly_soft_pipeline_layout, &specInfo, &binding2d, 1, attribs2d, 3, VK_TRUE, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, VK_FALSE, VK_FALSE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedSoftPolyPipelines[s_numCachedSoftPolyPipelines++];
}

// Key space is tiny in practice (almost always one blend mode per sky shader) -- a linear-scanned cache like vk_getPipeline3D's, just much smaller.
#define MAX_CACHED_SKY_CLOUD_PIPELINES 8
static VkBlendFactor s_skyCloudSrc[MAX_CACHED_SKY_CLOUD_PIPELINES];
static VkBlendFactor s_skyCloudDst[MAX_CACHED_SKY_CLOUD_PIPELINES];
static VkPipeline s_skyCloudPipelines[MAX_CACHED_SKY_CLOUD_PIPELINES];
static int s_numSkyCloudPipelines;

static void vk_resetPipelineCacheSkyCloud( void ) {
	s_numSkyCloudPipelines = 0;
}

static void vk_destroyPipelineCacheSkyCloud( void ) {
	int i;
	for ( i = 0; i < s_numSkyCloudPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_skyCloudPipelines[i], NULL );
	}
	s_numSkyCloudPipelines = 0;
}

VkPipeline vk_getPipelineSkyCloud( VkBlendFactor srcBlend, VkBlendFactor dstBlend ) {
	VkVertexInputBindingDescription binding2d;
	VkVertexInputAttributeDescription attribs2d[3];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numSkyCloudPipelines; i++ ) {
		if ( s_skyCloudSrc[i] == srcBlend && s_skyCloudDst[i] == dstBlend ) {
			return s_skyCloudPipelines[i];
		}
	}

	if ( s_numSkyCloudPipelines >= MAX_CACHED_SKY_CLOUD_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_SKY_CLOUD_PIPELINES hit, falling back to vk.pipeline_sky\n" );
		return vk.pipeline_sky;
	}

	Get2DAttribs( &binding2d, attribs2d );
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qfalse, 0, qfalse ); // fog off, like vk.pipeline_sky

	s_skyCloudSrc[s_numSkyCloudPipelines] = srcBlend;
	s_skyCloudDst[s_numSkyCloudPipelines] = dstBlend;

	s_skyCloudPipelines[s_numSkyCloudPipelines] = create_pipeline_ex( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding2d, 1, attribs2d, 3, VK_TRUE, srcBlend, dstBlend, VK_FALSE, VK_CULL_MODE_FRONT_BIT,
		VK_POLYGON_MODE_FILL, VK_FALSE, VK_FALSE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_skyCloudPipelines[s_numSkyCloudPipelines++];
}

static void vk_destroyMultiTexPipelineCache( void );
static void vk_resetEntityLerpPipelineCache( void );
static void vk_destroyEntityLerpPipelineCache( void );
static void vk_resetEntityLerpEnvmapPipelineCache( void );
static void vk_destroyEntityLerpEnvmapPipelineCache( void );
static void vk_resetEntityLerpEnvmapStaticPipelineCache( void );
static void vk_destroyEntityLerpEnvmapStaticPipelineCache( void );
static void vk_resetEntityLerpMTPipelineCache( void );
static void vk_destroyEntityLerpMTPipelineCache( void );
static void vk_resetEntitySkinPipelineCache( void );
static void vk_destroyEntitySkinPipelineCache( void );
static void vk_resetEntitySkinMTPipelineCache( void );
static void vk_destroyEntitySkinMTPipelineCache( void );
static void vk_resetEntityLerpBindlessPipelineCache( void );
static void vk_destroyEntityLerpBindlessPipelineCache( void );
static void vk_resetEntitySkinBindlessPipelineCache( void );
static void vk_destroyEntitySkinBindlessPipelineCache( void );
static void vk_resetEntitySkinBindlessInstancedPipelineCache( void );
static void vk_destroyEntitySkinBindlessInstancedPipelineCache( void );
static void vk_resetEntityInstancedPipelineCache( void );
static void vk_destroyEntityInstancedPipelineCache( void );
static void vk_resetFoliageInstancedPipelineCache( void );
static void vk_destroyFoliageInstancedPipelineCache( void );
static void vk_resetFoliageWavePipelineCache( void );
static void vk_destroyFoliageWavePipelineCache( void );
static void vk_resetWorldLmMultiplyPipelineCache( void );
static void vk_destroyWorldLmMultiplyPipelineCache( void );
static void vk_resetWorldDlightPipelineCache( void );
static void vk_destroyWorldDlightPipelineCache( void );
static void vk_resetWorldDlightWavePipelineCache( void );
static void vk_destroyWorldDlightWavePipelineCache( void );
static void GetEntityLerpAttribs( VkVertexInputBindingDescription bindings[3], VkVertexInputAttributeDescription attribs[5] );
static void GetEntitySkinAttribs( VkVertexInputBindingDescription bindings[2], VkVertexInputAttributeDescription attribs[7] );

// world_lightmap.vert/.frag's spec constants: clip_plane is constant_id 0 (not single_texture's 2), alpha_test_func is constant_id 1.
typedef struct {
	int32_t clip_plane;
	int32_t alpha_test_func;
} worldLightmapSpecData_t;

static void GetWorldLightmapSpecInfo( worldLightmapSpecData_t *spec_data, VkSpecializationMapEntry spec_entries[2],
									   VkSpecializationInfo *specInfo, qboolean clipPlaneEnabled, int32_t alphaTestFunc ) {
	spec_data->clip_plane = clipPlaneEnabled ? 1 : 0;
	spec_data->alpha_test_func = alphaTestFunc;
	spec_entries[0].constantID = 0;
	spec_entries[0].offset = offsetof( worldLightmapSpecData_t, clip_plane );
	spec_entries[0].size = sizeof( int32_t );
	spec_entries[1].constantID = 1;
	spec_entries[1].offset = offsetof( worldLightmapSpecData_t, alpha_test_func );
	spec_entries[1].size = sizeof( int32_t );
	specInfo->mapEntryCount = 2;
	specInfo->pMapEntries = spec_entries;
	specInfo->dataSize = sizeof( *spec_data );
	specInfo->pData = spec_data;
}

// pipeline_3d_opaque/blend are vk_draw3d.c's debug pipeline + the cache's fallback; real entity/poly draws use vk_getPipeline3D.
void vk_create3DPipelines( void ) {
	VkVertexInputBindingDescription binding2d;
	VkVertexInputAttributeDescription attribs2d[3];
	VkVertexInputBindingDescription worldBinding;
	VkVertexInputAttributeDescription lightmapAttribs[7];
	vk2d_spec_data_t spec_data, sky_spec_data;
	VkSpecializationMapEntry spec_entries[5], sky_spec_entries[5];
	VkSpecializationInfo specInfo, skySpecInfo;
	VkBool32 hwClip = vk.features.shaderClipDistance;
	VkShaderModule worldPortalVs = hwClip ? vk_world_lightmap_clip_vs : vk_world_lightmap_vs;
	int ct, at;

	r_offsetFactor = ri.Cvar_Get( "r_offsetfactor", "1", CVAR_CHEAT );
	r_offsetUnits = ri.Cvar_Get( "r_offsetunits", "2", CVAR_CHEAT );

	Get2DAttribs( &binding2d, attribs2d );

	worldBinding.binding = 0;
	worldBinding.stride = sizeof( vkWorldVertex_t );
	worldBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	lightmapAttribs[0].location = 0;
	lightmapAttribs[0].binding = 0;
	lightmapAttribs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
	lightmapAttribs[0].offset = offsetof( vkWorldVertex_t, pos );
	lightmapAttribs[1].location = 1;
	lightmapAttribs[1].binding = 0;
	lightmapAttribs[1].format = VK_FORMAT_R8G8B8A8_UNORM;
	lightmapAttribs[1].offset = offsetof( vkWorldVertex_t, color );
	lightmapAttribs[2].location = 2;
	lightmapAttribs[2].binding = 0;
	lightmapAttribs[2].format = VK_FORMAT_R32G32_SFLOAT;
	lightmapAttribs[2].offset = offsetof( vkWorldVertex_t, uv );
	lightmapAttribs[3].location = 3;
	lightmapAttribs[3].binding = 0;
	lightmapAttribs[3].format = VK_FORMAT_R32G32_SFLOAT;
	lightmapAttribs[3].offset = offsetof( vkWorldVertex_t, lmUv );
	lightmapAttribs[4].location = 4;
	lightmapAttribs[4].binding = 0;
	lightmapAttribs[4].format = VK_FORMAT_R16G16B16A16_SNORM;
	lightmapAttribs[4].offset = offsetof( vkWorldVertex_t, normal );
	lightmapAttribs[5].location = 5;
	lightmapAttribs[5].binding = 0;
	lightmapAttribs[5].format = VK_FORMAT_R16G16B16A16_SNORM;
	lightmapAttribs[5].offset = offsetof( vkWorldVertex_t, tangent );
	lightmapAttribs[6].location = 6;
	lightmapAttribs[6].binding = 0;
	lightmapAttribs[6].format = VK_FORMAT_R16G16B16A16_SNORM;
	lightmapAttribs[6].offset = offsetof( vkWorldVertex_t, lightdir );

	GetSpecInfo( &spec_data, spec_entries, &specInfo, qtrue, 0, qfalse );
	GetSpecInfo( &sky_spec_data, sky_spec_entries, &skySpecInfo, qfalse, 0, qfalse );

	vk.pipeline_3d_opaque = create_pipeline( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding2d, attribs2d, 3, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, VK_CULL_MODE_NONE );
	vk.pipeline_3d_blend = create_pipeline( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding2d, attribs2d, 3, VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_TRUE, VK_CULL_MODE_NONE );
	for ( ct = CT_FRONT_SIDED; ct <= CT_TWO_SIDED; ct++ ) {
		VkCullModeFlags cull = vk_cullModeForShader( (cullType_t)ct );

		for ( at = 0; at < 4; at++ ) {
			worldLightmapSpecData_t lm_spec_data, lm_portal_spec_data;
			VkSpecializationMapEntry lm_spec_entries[2], lm_portal_spec_entries[2];
			VkSpecializationInfo lmSpecInfo, lmPortalSpecInfo;

			GetWorldLightmapSpecInfo( &lm_spec_data, lm_spec_entries, &lmSpecInfo, qfalse, at );
			GetWorldLightmapSpecInfo( &lm_portal_spec_data, lm_portal_spec_entries, &lmPortalSpecInfo, !hwClip, at ); // clip off when hwClip's vk_world_lightmap_clip_vs handles it instead

			vk.pipeline_3d_lightmap[ct][at] = create_pipeline( vk_world_lightmap_vs, vk_world_lightmap_fs, vk.lightmap_pipeline_layout, &lmSpecInfo,
				&worldBinding, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, cull );
			// Portal/mirror variants: clip plane active, mirror also flips cull mode (tr_portal.h).
			vk.pipeline_3d_lightmap_portal[ct][at] = create_pipeline( worldPortalVs, vk_world_lightmap_fs, vk.lightmap_pipeline_layout, &lmPortalSpecInfo,
				&worldBinding, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, cull );
			vk.pipeline_3d_lightmap_mirror[ct][at] = create_pipeline( worldPortalVs, vk_world_lightmap_fs, vk.lightmap_pipeline_layout, &lmPortalSpecInfo,
				&worldBinding, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, vk_flipCullMode( cull ) );

			if ( vk.staticWorldSupported ) {
				VkShaderModule staticPortalVs = hwClip ? vk_world_static_clip_vs : vk_world_static_vs;
				worldLightmapSpecData_t static_spec_data, static_portal_spec_data;
				VkSpecializationMapEntry static_spec_entries[2], static_portal_spec_entries[2];
				VkSpecializationInfo staticSpecInfo, staticPortalSpecInfo;

				GetWorldLightmapSpecInfo( &static_spec_data, static_spec_entries, &staticSpecInfo, qfalse, at );
				GetWorldLightmapSpecInfo( &static_portal_spec_data, static_portal_spec_entries, &staticPortalSpecInfo, !hwClip, at );

				vk.pipeline_3d_static_lightmap[ct][at] = create_pipeline( vk_world_static_vs, vk_world_lightmap_fs, vk.static_lightmap_pipeline_layout, &staticSpecInfo,
					&worldBinding, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, cull );
				vk.pipeline_3d_static_lightmap_portal[ct][at] = create_pipeline( staticPortalVs, vk_world_lightmap_fs, vk.static_lightmap_pipeline_layout, &staticPortalSpecInfo,
					&worldBinding, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, cull );
				vk.pipeline_3d_static_lightmap_mirror[ct][at] = create_pipeline( staticPortalVs, vk_world_lightmap_fs, vk.static_lightmap_pipeline_layout, &staticPortalSpecInfo,
					&worldBinding, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, vk_flipCullMode( cull ) );

				if ( vk.bindless ) {
					int32_t bindlessAlphaTestFunc = at;
					VkSpecializationMapEntry bindlessSpecEntry;
					VkSpecializationInfo bindlessSpecInfo;

					bindlessSpecEntry.constantID = 0;
					bindlessSpecEntry.offset = 0;
					bindlessSpecEntry.size = sizeof( int32_t );

					bindlessSpecInfo.mapEntryCount = 1;
					bindlessSpecInfo.pMapEntries = &bindlessSpecEntry;
					bindlessSpecInfo.dataSize = sizeof( int32_t );
					bindlessSpecInfo.pData = &bindlessAlphaTestFunc;

					vk.pipeline_3d_static_lightmap_bindless[ct][at] = create_pipeline( vk_world_static_bindless_vs, vk_world_static_bindless_fs,
						vk.world_static_bindless_pipeline_layout, &bindlessSpecInfo,
						&worldBinding, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, cull );
				} else {
					vk.pipeline_3d_static_lightmap_bindless[ct][at] = VK_NULL_HANDLE;
				}

				vk.pipeline_3d_static_wave[ct][at] = ( vk.staticWaveSupported && vk_world_static_wave_vs != VK_NULL_HANDLE ) ?
					create_pipeline( vk_world_static_wave_vs, vk_world_lightmap_fs, vk.static_wave_pipeline_layout, &staticSpecInfo,
						&worldBinding, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_TRUE, cull ) :
					VK_NULL_HANDLE;
			} else {
				vk.pipeline_3d_static_lightmap[ct][at] = VK_NULL_HANDLE;
				vk.pipeline_3d_static_lightmap_portal[ct][at] = VK_NULL_HANDLE;
				vk.pipeline_3d_static_lightmap_mirror[ct][at] = VK_NULL_HANDLE;
				vk.pipeline_3d_static_lightmap_bindless[ct][at] = VK_NULL_HANDLE;
				vk.pipeline_3d_static_wave[ct][at] = VK_NULL_HANDLE;
			}
		}
	}

	vk.pipeline_sky = create_pipeline( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &skySpecInfo,
		&binding2d, attribs2d, 3, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_FALSE, VK_CULL_MODE_FRONT_BIT );

	// r_showtris: VK_POLYGON_MODE_LINE needs fillModeNonSolid, which not every device supports.
	vk.pipeline_world_wireframe = vk.features.fillModeNonSolid ?
		create_pipeline_ex( vk_world_lightmap_vs, vk_world_lightmap_fs, vk.lightmap_pipeline_layout, NULL,
			&worldBinding, 1, lightmapAttribs, 7, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
			VK_TRUE, VK_CULL_MODE_NONE, VK_POLYGON_MODE_LINE, VK_FALSE, VK_TRUE,
			VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
			VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP ) : VK_NULL_HANDLE;

	// r_showtris entity overlay, same reuse-the-real-shader-just-change-polygon-mode approach as pipeline_world_wireframe above.
	if ( vk.features.fillModeNonSolid ) {
		VkVertexInputBindingDescription lerpBindings[3];
		VkVertexInputAttributeDescription lerpAttribs[5];
		VkVertexInputBindingDescription skinBindings[2];
		VkVertexInputAttributeDescription skinAttribs[9];

		GetEntityLerpAttribs( lerpBindings, lerpAttribs );
		vk.pipeline_entity_lerp_wireframe = create_pipeline_ex( vk_entity_lerp_vs, vk_single_texture_fs, vk.pipeline_layout, NULL,
			lerpBindings, 3, lerpAttribs, 5, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
			VK_TRUE, VK_CULL_MODE_NONE, VK_POLYGON_MODE_LINE, VK_FALSE, VK_TRUE,
			VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
			VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

		GetEntitySkinAttribs( skinBindings, skinAttribs );
		skinAttribs[7].location = 7; skinAttribs[7].binding = 1; skinAttribs[7].format = VK_FORMAT_R8G8B8A8_UNORM; skinAttribs[7].offset = offsetof( vkEntityDynamicVert_t, color );
		skinAttribs[8].location = 8; skinAttribs[8].binding = 1; skinAttribs[8].format = VK_FORMAT_R32G32_SFLOAT; skinAttribs[8].offset = offsetof( vkEntityDynamicVert_t, uv );
		vk.pipeline_entity_skin_wireframe = create_pipeline_ex( vk_entity_skin_vs, vk_single_texture_fs, vk.skin_pipeline_layout, NULL,
			skinBindings, 2, skinAttribs, 9, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
			VK_TRUE, VK_CULL_MODE_NONE, VK_POLYGON_MODE_LINE, VK_FALSE, VK_TRUE,
			VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
			VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );
	} else {
		vk.pipeline_entity_lerp_wireframe = VK_NULL_HANDLE;
		vk.pipeline_entity_skin_wireframe = VK_NULL_HANDLE;
	}

	// Coronas' occlusion-visibility probe (vk_flares.c): depth-tested like real geometry, writes neither depth nor color.
	vk.pipeline_occlusion_probe = create_pipeline_ex( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding2d, 1, attribs2d, 3, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_TRUE, VK_CULL_MODE_NONE, VK_POLYGON_MODE_FILL, VK_FALSE, VK_FALSE, 0,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	vk.pipeline_shadow_volume_incr = create_pipeline_ex( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding2d, 1, attribs2d, 3, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_TRUE, VK_CULL_MODE_FRONT_BIT, VK_POLYGON_MODE_FILL, VK_FALSE, VK_FALSE, 0,
		VK_TRUE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_STENCIL_OP_KEEP );
	vk.pipeline_shadow_volume_decr = create_pipeline_ex( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding2d, 1, attribs2d, 3, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_TRUE, VK_CULL_MODE_BACK_BIT, VK_POLYGON_MODE_FILL, VK_FALSE, VK_FALSE, 0,
		VK_TRUE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_KEEP );
	vk.pipeline_shadow_darken = create_pipeline_ex( vk_single_texture_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		&binding2d, 1, attribs2d, 3, VK_TRUE, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO,
		VK_FALSE, VK_CULL_MODE_NONE, VK_POLYGON_MODE_FILL, VK_FALSE, VK_FALSE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_TRUE, VK_COMPARE_OP_NOT_EQUAL, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	vk_resetPipelineCache3D();
	vk_warmPipelineCache3D();
	vk_resetPipelineCacheSoftPoly();
	vk_resetPipelineCacheSkyCloud();
	vk_resetEntityLerpPipelineCache();
	vk_resetEntityLerpEnvmapPipelineCache();
	vk_resetEntityLerpEnvmapStaticPipelineCache();
	vk_resetEntityLerpMTPipelineCache();
	vk_resetEntitySkinPipelineCache();
	vk_resetEntitySkinMTPipelineCache();
	vk_resetEntityLerpBindlessPipelineCache();
	vk_resetEntitySkinBindlessPipelineCache();
	vk_resetEntitySkinBindlessInstancedPipelineCache();
	vk_resetEntityInstancedPipelineCache();
	vk_resetFoliageInstancedPipelineCache();
	vk_resetFoliageWavePipelineCache();
	vk_resetWorldLmMultiplyPipelineCache();
	vk_resetWorldDlightPipelineCache();
	vk_resetWorldDlightWavePipelineCache();
}

void vk_destroy3DPipelines( void ) {
	int ct, at;

	vk_destroyPipelineCache3D();
	vk_destroyPipelineCacheSoftPoly();
	vk_destroyPipelineCacheSkyCloud();
	vk_destroyEntityLerpPipelineCache();
	vk_destroyEntityLerpEnvmapPipelineCache();
	vk_destroyEntityLerpEnvmapStaticPipelineCache();
	vk_destroyEntityLerpMTPipelineCache();
	vk_destroyEntitySkinPipelineCache();
	vk_destroyEntitySkinMTPipelineCache();
	vk_destroyEntityLerpBindlessPipelineCache();
	vk_destroyEntitySkinBindlessPipelineCache();
	vk_destroyEntitySkinBindlessInstancedPipelineCache();
	vk_destroyEntityInstancedPipelineCache();
	vk_destroyFoliageInstancedPipelineCache();
	vk_destroyFoliageWavePipelineCache();
	vk_destroyWorldLmMultiplyPipelineCache();
	vk_destroyWorldDlightPipelineCache();
	vk_destroyWorldDlightWavePipelineCache();

	qvkDestroyPipeline( vk.device, vk.pipeline_3d_opaque, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_3d_blend, NULL );
	for ( ct = CT_FRONT_SIDED; ct <= CT_TWO_SIDED; ct++ ) {
		for ( at = 0; at < 4; at++ ) {
			qvkDestroyPipeline( vk.device, vk.pipeline_3d_lightmap[ct][at], NULL );
			qvkDestroyPipeline( vk.device, vk.pipeline_3d_lightmap_portal[ct][at], NULL );
			qvkDestroyPipeline( vk.device, vk.pipeline_3d_lightmap_mirror[ct][at], NULL );
			if ( vk.staticWorldSupported ) {
				qvkDestroyPipeline( vk.device, vk.pipeline_3d_static_lightmap[ct][at], NULL );
				qvkDestroyPipeline( vk.device, vk.pipeline_3d_static_lightmap_portal[ct][at], NULL );
				qvkDestroyPipeline( vk.device, vk.pipeline_3d_static_lightmap_mirror[ct][at], NULL );
				qvkDestroyPipeline( vk.device, vk.pipeline_3d_static_lightmap_bindless[ct][at], NULL );
				qvkDestroyPipeline( vk.device, vk.pipeline_3d_static_wave[ct][at], NULL );
			}
		}
	}
	qvkDestroyPipeline( vk.device, vk.pipeline_sky, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_world_wireframe, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_entity_lerp_wireframe, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_entity_skin_wireframe, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_occlusion_probe, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_shadow_volume_incr, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_shadow_volume_decr, NULL );
	qvkDestroyPipeline( vk.device, vk.pipeline_shadow_darken, NULL );

	vk_destroyMultiTexPipelineCache();
}

// Stage-0 world+lightmap pipeline for (cullType, alphaTestFunc), auto-switched to the clip-plane/mirror variant while tr_portal.c is recursing.
VkPipeline vk_getWorldLightmapPipeline( cullType_t cullType, int32_t alphaTestFunc ) {
	if ( R_InMirrorView() ) {
		return vk.pipeline_3d_lightmap_mirror[cullType][alphaTestFunc];
	}
	if ( R_InPortalView() ) {
		return vk.pipeline_3d_lightmap_portal[cullType][alphaTestFunc];
	}
	return vk.pipeline_3d_lightmap[cullType][alphaTestFunc];
}

VkPipeline vk_getWorldStaticLightmapPipeline( cullType_t cullType, int32_t alphaTestFunc ) {
	if ( R_InMirrorView() ) {
		return vk.pipeline_3d_static_lightmap_mirror[cullType][alphaTestFunc];
	}
	if ( R_InPortalView() ) {
		return vk.pipeline_3d_static_lightmap_portal[cullType][alphaTestFunc];
	}
	return vk.pipeline_3d_static_lightmap[cullType][alphaTestFunc];
}

VkPipeline vk_getWorldStaticLightmapBindlessPipeline( cullType_t cullType, int32_t alphaTestFunc ) {
	return vk.pipeline_3d_static_lightmap_bindless[cullType][alphaTestFunc];
}

VkPipeline vk_getWorldStaticWavePipeline( cullType_t cullType, int32_t alphaTestFunc ) {
	if ( R_InPortalView() || R_InMirrorView() ) {
		return VK_NULL_HANDLE;
	}
	return vk.pipeline_3d_static_wave[cullType][alphaTestFunc];
}

typedef struct {
	cullType_t cullType;
	int32_t alphaTestFunc;
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
} cachedWorldLmMultiplyKey_t;

#define MAX_CACHED_WORLD_LM_MULTIPLY_PIPELINES 8
static cachedWorldLmMultiplyKey_t s_cachedWorldLmMultiplyKeys[MAX_CACHED_WORLD_LM_MULTIPLY_PIPELINES];
static VkPipeline s_cachedWorldLmMultiplyPipelines[MAX_CACHED_WORLD_LM_MULTIPLY_PIPELINES];
static int s_numCachedWorldLmMultiplyPipelines;

static void vk_resetWorldLmMultiplyPipelineCache( void ) {
	s_numCachedWorldLmMultiplyPipelines = 0;
}

static void vk_destroyWorldLmMultiplyPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedWorldLmMultiplyPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedWorldLmMultiplyPipelines[i], NULL );
	}
	s_numCachedWorldLmMultiplyPipelines = 0;
}

VkPipeline vk_getWorldStaticLightmapMultiplyPipeline( cullType_t cullType, int32_t alphaTestFunc, VkBlendFactor srcBlend, VkBlendFactor dstBlend ) {
	VkVertexInputBindingDescription worldBinding;
	VkVertexInputAttributeDescription lightmapAttribs[7];
	worldLightmapSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[2];
	VkSpecializationInfo specInfo;
	int i;

	if ( vk.static_lightmap_pipeline_layout == VK_NULL_HANDLE || R_InPortalView() || R_InMirrorView() ) {
		return VK_NULL_HANDLE;
	}

	for ( i = 0; i < s_numCachedWorldLmMultiplyPipelines; i++ ) {
		const cachedWorldLmMultiplyKey_t *key = &s_cachedWorldLmMultiplyKeys[i];
		if ( key->cullType == cullType && key->alphaTestFunc == alphaTestFunc &&
			 key->srcBlend == srcBlend && key->dstBlend == dstBlend ) {
			return s_cachedWorldLmMultiplyPipelines[i];
		}
	}

	if ( s_numCachedWorldLmMultiplyPipelines >= MAX_CACHED_WORLD_LM_MULTIPLY_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_WORLD_LM_MULTIPLY_PIPELINES hit, reusing the last cached pipeline\n" );
		return s_cachedWorldLmMultiplyPipelines[MAX_CACHED_WORLD_LM_MULTIPLY_PIPELINES - 1];
	}

	worldBinding.binding = 0;
	worldBinding.stride = sizeof( vkWorldVertex_t );
	worldBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	lightmapAttribs[0].location = 0; lightmapAttribs[0].binding = 0; lightmapAttribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; lightmapAttribs[0].offset = offsetof( vkWorldVertex_t, pos );
	lightmapAttribs[1].location = 1; lightmapAttribs[1].binding = 0; lightmapAttribs[1].format = VK_FORMAT_R8G8B8A8_UNORM; lightmapAttribs[1].offset = offsetof( vkWorldVertex_t, color );
	lightmapAttribs[2].location = 2; lightmapAttribs[2].binding = 0; lightmapAttribs[2].format = VK_FORMAT_R32G32_SFLOAT; lightmapAttribs[2].offset = offsetof( vkWorldVertex_t, uv );
	lightmapAttribs[3].location = 3; lightmapAttribs[3].binding = 0; lightmapAttribs[3].format = VK_FORMAT_R32G32_SFLOAT; lightmapAttribs[3].offset = offsetof( vkWorldVertex_t, lmUv );
	lightmapAttribs[4].location = 4; lightmapAttribs[4].binding = 0; lightmapAttribs[4].format = VK_FORMAT_R16G16B16A16_SNORM; lightmapAttribs[4].offset = offsetof( vkWorldVertex_t, normal );
	lightmapAttribs[5].location = 5; lightmapAttribs[5].binding = 0; lightmapAttribs[5].format = VK_FORMAT_R16G16B16A16_SNORM; lightmapAttribs[5].offset = offsetof( vkWorldVertex_t, tangent );
	lightmapAttribs[6].location = 6; lightmapAttribs[6].binding = 0; lightmapAttribs[6].format = VK_FORMAT_R16G16B16A16_SNORM; lightmapAttribs[6].offset = offsetof( vkWorldVertex_t, lightdir );

	GetWorldLightmapSpecInfo( &spec_data, spec_entries, &specInfo, qfalse, alphaTestFunc );

	s_cachedWorldLmMultiplyKeys[s_numCachedWorldLmMultiplyPipelines].cullType = cullType;
	s_cachedWorldLmMultiplyKeys[s_numCachedWorldLmMultiplyPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedWorldLmMultiplyKeys[s_numCachedWorldLmMultiplyPipelines].srcBlend = srcBlend;
	s_cachedWorldLmMultiplyKeys[s_numCachedWorldLmMultiplyPipelines].dstBlend = dstBlend;
	s_cachedWorldLmMultiplyPipelines[s_numCachedWorldLmMultiplyPipelines] = create_pipeline( vk_world_static_vs, vk_world_lightmap_fs,
		vk.static_lightmap_pipeline_layout, &specInfo, &worldBinding, lightmapAttribs, 7,
		VK_TRUE, srcBlend, dstBlend, VK_TRUE, vk_cullModeForShader( cullType ) );

	return s_cachedWorldLmMultiplyPipelines[s_numCachedWorldLmMultiplyPipelines++];
}

static int32_t vk_dlightMode( void ) {
	if ( !r_vkDlightMode ) {
		r_vkDlightMode = ri.Cvar_Get( "r_vkDlightMode", "1", CVAR_ARCHIVE );
	}
	return ( r_vkDlightMode->integer > 0 ) ? 1 : 0;
}

typedef struct {
	cullType_t cullType;
	int32_t alphaTestFunc;
	int32_t mode;
} cachedWorldDlightKey_t;

#define MAX_CACHED_WORLD_DLIGHT_PIPELINES 24
static cachedWorldDlightKey_t s_cachedWorldDlightKeys[MAX_CACHED_WORLD_DLIGHT_PIPELINES];
static VkPipeline s_cachedWorldDlightPipelines[MAX_CACHED_WORLD_DLIGHT_PIPELINES];
static int s_numCachedWorldDlightPipelines;

static void vk_resetWorldDlightPipelineCache( void ) {
	s_numCachedWorldDlightPipelines = 0;
}

static void vk_destroyWorldDlightPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedWorldDlightPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedWorldDlightPipelines[i], NULL );
	}
	s_numCachedWorldDlightPipelines = 0;
}

VkPipeline vk_getWorldDlightPipeline( cullType_t cullType, int32_t alphaTestFunc ) {
	VkVertexInputBindingDescription worldBinding;
	VkVertexInputAttributeDescription dlightAttribs[3];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	VkShaderModule vs, fs;
	uint32_t numAttribs;
	int32_t mode = vk_dlightMode();
	int i;

	if ( vk.world_dlight_pipeline_layout == VK_NULL_HANDLE || R_InPortalView() || R_InMirrorView() ) {
		return VK_NULL_HANDLE;
	}

	if ( mode && ( vk_world_dlight_pixel_vs == VK_NULL_HANDLE || vk_world_dlight_pixel_fs == VK_NULL_HANDLE ) ) {
		mode = 0;
	}

	for ( i = 0; i < s_numCachedWorldDlightPipelines; i++ ) {
		const cachedWorldDlightKey_t *key = &s_cachedWorldDlightKeys[i];
		if ( key->cullType == cullType && key->alphaTestFunc == alphaTestFunc && key->mode == mode ) {
			return s_cachedWorldDlightPipelines[i];
		}
	}

	if ( s_numCachedWorldDlightPipelines >= MAX_CACHED_WORLD_DLIGHT_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_WORLD_DLIGHT_PIPELINES hit, reusing the last cached pipeline\n" );
		return s_cachedWorldDlightPipelines[MAX_CACHED_WORLD_DLIGHT_PIPELINES - 1];
	}

	worldBinding.binding = 0;
	worldBinding.stride = sizeof( vkWorldVertex_t );
	worldBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	dlightAttribs[0].location = 0; dlightAttribs[0].binding = 0; dlightAttribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; dlightAttribs[0].offset = offsetof( vkWorldVertex_t, pos );
	dlightAttribs[1].location = 2; dlightAttribs[1].binding = 0; dlightAttribs[1].format = VK_FORMAT_R32G32_SFLOAT; dlightAttribs[1].offset = offsetof( vkWorldVertex_t, uv );

	if ( mode ) {
		dlightAttribs[2].location = 4; dlightAttribs[2].binding = 0; dlightAttribs[2].format = VK_FORMAT_R16G16B16A16_SNORM; dlightAttribs[2].offset = offsetof( vkWorldVertex_t, normal );
		numAttribs = 3;
		vs = vk_world_dlight_pixel_vs;
		fs = vk_world_dlight_pixel_fs;
	} else {
		numAttribs = 2;
		vs = vk_world_dlight_vs;
		fs = vk_single_texture_fs;
	}

	GetSpecInfo( &spec_data, spec_entries, &specInfo, qtrue, alphaTestFunc, qfalse );

	s_cachedWorldDlightKeys[s_numCachedWorldDlightPipelines].cullType = cullType;
	s_cachedWorldDlightKeys[s_numCachedWorldDlightPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedWorldDlightKeys[s_numCachedWorldDlightPipelines].mode = mode;
	s_cachedWorldDlightPipelines[s_numCachedWorldDlightPipelines] = create_pipeline_ex( vs, fs,
		vk.world_dlight_pipeline_layout, &specInfo, &worldBinding, 1, dlightAttribs, numAttribs,
		VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_TRUE, vk_cullModeForShader( cullType ),
		VK_POLYGON_MODE_FILL, VK_FALSE, VK_FALSE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedWorldDlightPipelines[s_numCachedWorldDlightPipelines++];
}

typedef struct {
	cullType_t cullType;
	int32_t alphaTestFunc;
	int32_t mode;
} cachedWorldDlightWaveKey_t;

#define MAX_CACHED_WORLD_DLIGHT_WAVE_PIPELINES 24
static cachedWorldDlightWaveKey_t s_cachedWorldDlightWaveKeys[MAX_CACHED_WORLD_DLIGHT_WAVE_PIPELINES];
static VkPipeline s_cachedWorldDlightWavePipelines[MAX_CACHED_WORLD_DLIGHT_WAVE_PIPELINES];
static int s_numCachedWorldDlightWavePipelines;

static void vk_resetWorldDlightWavePipelineCache( void ) {
	s_numCachedWorldDlightWavePipelines = 0;
}

static void vk_destroyWorldDlightWavePipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedWorldDlightWavePipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedWorldDlightWavePipelines[i], NULL );
	}
	s_numCachedWorldDlightWavePipelines = 0;
}

VkPipeline vk_getWorldDlightWavePipeline( cullType_t cullType, int32_t alphaTestFunc ) {
	VkVertexInputBindingDescription worldBinding;
	VkVertexInputAttributeDescription dlightAttribs[3];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	VkShaderModule vs, fs;
	int32_t mode = vk_dlightMode();
	int i;

	if ( vk.world_dlight_wave_pipeline_layout == VK_NULL_HANDLE || vk_world_dlight_wave_vs == VK_NULL_HANDLE ||
		R_InPortalView() || R_InMirrorView() ) {
		return VK_NULL_HANDLE;
	}

	if ( mode && ( vk_world_dlight_pixel_wave_vs == VK_NULL_HANDLE || vk_world_dlight_pixel_fs == VK_NULL_HANDLE ) ) {
		mode = 0;
	}

	for ( i = 0; i < s_numCachedWorldDlightWavePipelines; i++ ) {
		const cachedWorldDlightWaveKey_t *key = &s_cachedWorldDlightWaveKeys[i];
		if ( key->cullType == cullType && key->alphaTestFunc == alphaTestFunc && key->mode == mode ) {
			return s_cachedWorldDlightWavePipelines[i];
		}
	}

	if ( s_numCachedWorldDlightWavePipelines >= MAX_CACHED_WORLD_DLIGHT_WAVE_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_WORLD_DLIGHT_WAVE_PIPELINES hit, reusing the last cached pipeline\n" );
		return s_cachedWorldDlightWavePipelines[MAX_CACHED_WORLD_DLIGHT_WAVE_PIPELINES - 1];
	}

	worldBinding.binding = 0;
	worldBinding.stride = sizeof( vkWorldVertex_t );
	worldBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	dlightAttribs[0].location = 0; dlightAttribs[0].binding = 0; dlightAttribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; dlightAttribs[0].offset = offsetof( vkWorldVertex_t, pos );
	dlightAttribs[1].location = 2; dlightAttribs[1].binding = 0; dlightAttribs[1].format = VK_FORMAT_R32G32_SFLOAT; dlightAttribs[1].offset = offsetof( vkWorldVertex_t, uv );
	dlightAttribs[2].location = 4; dlightAttribs[2].binding = 0; dlightAttribs[2].format = VK_FORMAT_R16G16B16A16_SNORM; dlightAttribs[2].offset = offsetof( vkWorldVertex_t, normal );

	if ( mode ) {
		vs = vk_world_dlight_pixel_wave_vs;
		fs = vk_world_dlight_pixel_fs;
	} else {
		vs = vk_world_dlight_wave_vs;
		fs = vk_single_texture_fs;
	}

	GetSpecInfo( &spec_data, spec_entries, &specInfo, qtrue, alphaTestFunc, qfalse );

	s_cachedWorldDlightWaveKeys[s_numCachedWorldDlightWavePipelines].cullType = cullType;
	s_cachedWorldDlightWaveKeys[s_numCachedWorldDlightWavePipelines].alphaTestFunc = alphaTestFunc;
	s_cachedWorldDlightWaveKeys[s_numCachedWorldDlightWavePipelines].mode = mode;
	s_cachedWorldDlightWavePipelines[s_numCachedWorldDlightWavePipelines] = create_pipeline_ex( vs, fs,
		vk.world_dlight_wave_pipeline_layout, &specInfo, &worldBinding, 1, dlightAttribs, 3,
		VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_TRUE, vk_cullModeForShader( cullType ),
		VK_POLYGON_MODE_FILL, VK_FALSE, VK_FALSE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedWorldDlightWavePipelines[s_numCachedWorldDlightWavePipelines++];
}

// vkMultiTexVertex_t attribs -- byte-identical layout to vkWorldVertex_t, described independently since the types aren't otherwise related.
static void GetMultiTexAttribs( VkVertexInputBindingDescription *binding, VkVertexInputAttributeDescription attribs[4] ) {
	binding->binding = 0;
	binding->stride = sizeof( vkMultiTexVertex_t );
	binding->inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	attribs[0].location = 0;
	attribs[0].binding = 0;
	attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
	attribs[0].offset = offsetof( vkMultiTexVertex_t, pos );
	attribs[1].location = 1;
	attribs[1].binding = 0;
	attribs[1].format = VK_FORMAT_R8G8B8A8_UNORM;
	attribs[1].offset = offsetof( vkMultiTexVertex_t, color );
	attribs[2].location = 2;
	attribs[2].binding = 0;
	attribs[2].format = VK_FORMAT_R32G32_SFLOAT;
	attribs[2].offset = offsetof( vkMultiTexVertex_t, uv0 );
	attribs[3].location = 3;
	attribs[3].binding = 0;
	attribs[3].format = VK_FORMAT_R32G32_SFLOAT;
	attribs[3].offset = offsetof( vkMultiTexVertex_t, uv1 );
}

// Bisection aid for the shattered-geometry report; ruled out (no effect) but left in for now.
static cvar_t *r_vk_disableMultiTex;

qboolean vk_canCollapseMultiTex( const shader_t *shader, int *outCombineMode ) {
	const shaderStage_t *s0, *s1;

	if ( !r_vk_disableMultiTex ) {
		r_vk_disableMultiTex = ri.Cvar_Get( "r_vk_disableMultiTex", "0", 0 ); // not CVAR_CHEAT, needs no sv_cheats
	}
	if ( r_vk_disableMultiTex->integer ) {
		return qfalse;
	}

	if ( shader->numStages != 2 ) {
		return qfalse;
	}
	s0 = &shader->stages[0];
	s1 = &shader->stages[1];
	if ( s0->blendEnabled || !s1->blendEnabled || s1->rgbGen != CGEN_IDENTITY ) {
		return qfalse;
	}
	if ( s0->depthFunc != DFUNC_DEFAULT || s1->depthFunc != DFUNC_DEFAULT ) {
		return qfalse;
	}
	if ( s0->tcGen != TCGEN_BASE || s1->tcGen != TCGEN_BASE ) {
		return qfalse;
	}
	if ( s1->srcBlend == VK_BLEND_FACTOR_DST_COLOR && s1->dstBlend == VK_BLEND_FACTOR_ZERO ) {
		*outCombineMode = 0;
		return qtrue;
	}
	if ( s1->srcBlend == VK_BLEND_FACTOR_ONE && s1->dstBlend == VK_BLEND_FACTOR_ONE ) {
		*outCombineMode = 1;
		return qtrue;
	}
	return qfalse;
}

typedef struct {
	int32_t combine_mode;
	int32_t alpha_test_func;
} multiTexSpecData_t;

// Cache of multi_texture pipelines by (combine, cull, alphaTest); linear-scanned like vk_getPipeline3D's. Key space here is bounded (combine x cull x alphaTest = 2x3x4 = 24), comfortably under this cap -- no change needed when vk_getPipeline3D's cap was raised.
#define MAX_CACHED_MULTITEX_PIPELINES 32

typedef struct {
	int32_t combineMode;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
} cachedMultiTexPipelineKey_t;

static cachedMultiTexPipelineKey_t s_cachedMultiTexKeys[MAX_CACHED_MULTITEX_PIPELINES];
static VkPipeline s_cachedMultiTexPipelines[MAX_CACHED_MULTITEX_PIPELINES];
static int s_numCachedMultiTexPipelines;

static void vk_destroyMultiTexPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedMultiTexPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedMultiTexPipelines[i], NULL );
	}
	s_numCachedMultiTexPipelines = 0;
}

VkPipeline vk_getPipelineMultiTexture( int combineMode, VkCullModeFlags cullMode, int32_t alphaTestFunc ) {
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attribs[4];
	multiTexSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[2];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedMultiTexPipelines; i++ ) {
		const cachedMultiTexPipelineKey_t *key = &s_cachedMultiTexKeys[i];
		if ( key->combineMode == combineMode && key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc ) {
			return s_cachedMultiTexPipelines[i];
		}
	}

	if ( s_numCachedMultiTexPipelines >= MAX_CACHED_MULTITEX_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_MULTITEX_PIPELINES hit, falling back to the opaque 3D pipeline\n" );
		return vk.pipeline_3d_opaque;
	}

	GetMultiTexAttribs( &binding, attribs );

	spec_data.combine_mode = combineMode;
	spec_data.alpha_test_func = alphaTestFunc;
	spec_entries[0].constantID = 0;
	spec_entries[0].offset = offsetof( multiTexSpecData_t, combine_mode );
	spec_entries[0].size = sizeof( int32_t );
	spec_entries[1].constantID = 1;
	spec_entries[1].offset = offsetof( multiTexSpecData_t, alpha_test_func );
	spec_entries[1].size = sizeof( int32_t );
	specInfo.mapEntryCount = 2;
	specInfo.pMapEntries = spec_entries;
	specInfo.dataSize = sizeof( spec_data );
	specInfo.pData = &spec_data;

	s_cachedMultiTexKeys[s_numCachedMultiTexPipelines].combineMode = combineMode;
	s_cachedMultiTexKeys[s_numCachedMultiTexPipelines].cullMode = cullMode;
	s_cachedMultiTexKeys[s_numCachedMultiTexPipelines].alphaTestFunc = alphaTestFunc;
	// Always opaque (no blend) -- see vk_getPipelineMultiTexture's header comment for why.
	s_cachedMultiTexPipelines[s_numCachedMultiTexPipelines] = create_pipeline( vk_multi_texture_vs, vk_multi_texture_fs,
		vk.lightmap_pipeline_layout, &specInfo, &binding, attribs, 4, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_TRUE, cullMode );

	return s_cachedMultiTexPipelines[s_numCachedMultiTexPipelines++];
}

// Entity GPU vertex-lerp pipelines (MD3/MDC, vk_entity.c): 3 bindings -- the model's static per-surface buffer bound twice (current frame, old frame, same VkBuffer at two byte offsets) plus this frame's dynamic color/uv. Cached like vk_getPipeline3D's, minus the clipPlane/mirror axis (entities never use either) since vertex input layout, not just shader state, depends on this key.
typedef struct {
	VkBool32 blendEnable;
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
	VkBool32 polygonOffset;
	VkBool32 lightingDiffuse;
	depthFunc_t depthFunc;
} cachedEntityLerpKey_t;

#define MAX_CACHED_ENTITY_LERP_PIPELINES 32
static cachedEntityLerpKey_t s_cachedEntityLerpKeys[MAX_CACHED_ENTITY_LERP_PIPELINES];
static VkPipeline s_cachedEntityLerpPipelines[MAX_CACHED_ENTITY_LERP_PIPELINES];
static int s_numCachedEntityLerpPipelines;

static void vk_resetEntityLerpPipelineCache( void ) {
	s_numCachedEntityLerpPipelines = 0;
}

static void vk_destroyEntityLerpPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntityLerpPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntityLerpPipelines[i], NULL );
	}
	s_numCachedEntityLerpPipelines = 0;
}

// Entity-lerp/entity-skin single-tex pipelines' own spec constants -- the same 4 single_texture.frag already has (alpha_test_func/color_op/clip_plane/fog_enabled) plus lighting_diffuse (constant_id 4), read only by entity_lerp.vert/entity_skin.vert; kept separate from vk2d_spec_data_t/GetSpecInfo so this field doesn't ripple into every other consumer of that shared struct (2D, sky, world debug 3D, etc.).
typedef struct {
	int32_t alpha_test_func;
	int32_t color_op;
	int32_t clip_plane;
	int32_t fog_enabled;
	int32_t lighting_diffuse;
} entityLitSpecData_t;

static void GetEntityLitSpecInfo( entityLitSpecData_t *spec_data, VkSpecializationMapEntry spec_entries[5],
								   VkSpecializationInfo *specInfo, int32_t alphaTestFunc, VkBool32 lightingDiffuse ) {
	spec_data->alpha_test_func = alphaTestFunc;
	spec_data->color_op = 0;
	spec_data->clip_plane = 0; // entities never clip
	spec_data->fog_enabled = 1; // entities always want fog support
	spec_data->lighting_diffuse = lightingDiffuse ? 1 : 0;

	spec_entries[0].constantID = 0;
	spec_entries[0].offset = offsetof( entityLitSpecData_t, alpha_test_func );
	spec_entries[0].size = sizeof( int32_t );
	spec_entries[1].constantID = 1;
	spec_entries[1].offset = offsetof( entityLitSpecData_t, color_op );
	spec_entries[1].size = sizeof( int32_t );
	spec_entries[2].constantID = 2;
	spec_entries[2].offset = offsetof( entityLitSpecData_t, clip_plane );
	spec_entries[2].size = sizeof( int32_t );
	spec_entries[3].constantID = 3;
	spec_entries[3].offset = offsetof( entityLitSpecData_t, fog_enabled );
	spec_entries[3].size = sizeof( int32_t );
	spec_entries[4].constantID = 4;
	spec_entries[4].offset = offsetof( entityLitSpecData_t, lighting_diffuse );
	spec_entries[4].size = sizeof( int32_t );

	specInfo->mapEntryCount = 5;
	specInfo->pMapEntries = spec_entries;
	specInfo->dataSize = sizeof( *spec_data );
	specInfo->pData = spec_data;
}

static void GetEntityLerpAttribs( VkVertexInputBindingDescription bindings[3], VkVertexInputAttributeDescription attribs[5] ) {
	bindings[0].binding = 0;
	bindings[0].stride = sizeof( vkEntityFrameVert_t );
	bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[1] = bindings[0];
	bindings[1].binding = 1;
	bindings[2].binding = 2;
	bindings[2].stride = sizeof( vkEntityDynamicVert_t );
	bindings[2].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	attribs[0].location = 0; attribs[0].binding = 0; attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[0].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[1].location = 1; attribs[1].binding = 1; attribs[1].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[1].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[2].location = 2; attribs[2].binding = 2; attribs[2].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[2].offset = offsetof( vkEntityDynamicVert_t, color );
	attribs[3].location = 3; attribs[3].binding = 2; attribs[3].format = VK_FORMAT_R32G32_SFLOAT; attribs[3].offset = offsetof( vkEntityDynamicVert_t, uv );
	// Current frame's normal only (binding 0) -- not blended with oldframe's, a deliberate simplification for real-but-not-frame-blended lighting; see entity_lerp.vert.
	attribs[4].location = 4; attribs[4].binding = 0; attribs[4].format = VK_FORMAT_R16G16B16A16_SNORM; attribs[4].offset = offsetof( vkEntityFrameVert_t, normal );
}

VkPipeline vk_getPipelineEntityLerp( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
									   VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 polygonOffset,
									   VkBool32 lightingDiffuse, depthFunc_t depthFunc ) {
	VkVertexInputBindingDescription bindings[3];
	VkVertexInputAttributeDescription attribs[5];
	entityLitSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntityLerpPipelines; i++ ) {
		const cachedEntityLerpKey_t *key = &s_cachedEntityLerpKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc && key->polygonOffset == polygonOffset &&
			 key->lightingDiffuse == lightingDiffuse && key->depthFunc == depthFunc ) {
			return s_cachedEntityLerpPipelines[i];
		}
	}

	if ( s_numCachedEntityLerpPipelines >= MAX_CACHED_ENTITY_LERP_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_LERP_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetEntityLerpAttribs( bindings, attribs );
	GetEntityLitSpecInfo( &spec_data, spec_entries, &specInfo, alphaTestFunc, lightingDiffuse );

	s_cachedEntityLerpKeys[s_numCachedEntityLerpPipelines].blendEnable = blendEnable;
	s_cachedEntityLerpKeys[s_numCachedEntityLerpPipelines].srcBlend = srcBlend;
	s_cachedEntityLerpKeys[s_numCachedEntityLerpPipelines].dstBlend = dstBlend;
	s_cachedEntityLerpKeys[s_numCachedEntityLerpPipelines].cullMode = cullMode;
	s_cachedEntityLerpKeys[s_numCachedEntityLerpPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntityLerpKeys[s_numCachedEntityLerpPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntityLerpKeys[s_numCachedEntityLerpPipelines].polygonOffset = polygonOffset;
	s_cachedEntityLerpKeys[s_numCachedEntityLerpPipelines].depthFunc = depthFunc;
	s_cachedEntityLerpPipelines[s_numCachedEntityLerpPipelines] = create_pipeline_ex_depth( vk_entity_lerp_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		bindings, 3, attribs, 5, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, DepthFuncToCompareOp( depthFunc ) );

	return s_cachedEntityLerpPipelines[s_numCachedEntityLerpPipelines++];
}

typedef struct {
	VkBool32 blendEnable;
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
	VkBool32 polygonOffset;
	VkBool32 lightingDiffuse;
	VkBool32 tcgenEnvironment;
} cachedEntityLerpEnvmapKey_t;

static cachedEntityLerpEnvmapKey_t s_cachedEntityLerpEnvmapKeys[MAX_CACHED_ENTITY_LERP_PIPELINES];
static VkPipeline s_cachedEntityLerpEnvmapPipelines[MAX_CACHED_ENTITY_LERP_PIPELINES];
static int s_numCachedEntityLerpEnvmapPipelines;

static void vk_resetEntityLerpEnvmapPipelineCache( void ) {
	s_numCachedEntityLerpEnvmapPipelines = 0;
}

static void vk_destroyEntityLerpEnvmapPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntityLerpEnvmapPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntityLerpEnvmapPipelines[i], NULL );
	}
	s_numCachedEntityLerpEnvmapPipelines = 0;
}

// entityLitSpecData_t's 5 fields plus tcgen_environment (constant_id 5) -- see entity_lerp_envmap.vert.
typedef struct {
	int32_t alpha_test_func;
	int32_t color_op;
	int32_t clip_plane;
	int32_t fog_enabled;
	int32_t lighting_diffuse;
	int32_t tcgen_environment;
} entityEnvmapSpecData_t;

static void GetEntityEnvmapSpecInfo( entityEnvmapSpecData_t *spec_data, VkSpecializationMapEntry spec_entries[6],
									   VkSpecializationInfo *specInfo, int32_t alphaTestFunc, VkBool32 lightingDiffuse, VkBool32 tcgenEnvironment ) {
	spec_data->alpha_test_func = alphaTestFunc;
	spec_data->color_op = 0;
	spec_data->clip_plane = 0;
	spec_data->fog_enabled = 1;
	spec_data->lighting_diffuse = lightingDiffuse ? 1 : 0;
	spec_data->tcgen_environment = tcgenEnvironment ? 1 : 0;

	spec_entries[0].constantID = 0;
	spec_entries[0].offset = offsetof( entityEnvmapSpecData_t, alpha_test_func );
	spec_entries[0].size = sizeof( int32_t );
	spec_entries[1].constantID = 1;
	spec_entries[1].offset = offsetof( entityEnvmapSpecData_t, color_op );
	spec_entries[1].size = sizeof( int32_t );
	spec_entries[2].constantID = 2;
	spec_entries[2].offset = offsetof( entityEnvmapSpecData_t, clip_plane );
	spec_entries[2].size = sizeof( int32_t );
	spec_entries[3].constantID = 3;
	spec_entries[3].offset = offsetof( entityEnvmapSpecData_t, fog_enabled );
	spec_entries[3].size = sizeof( int32_t );
	spec_entries[4].constantID = 4;
	spec_entries[4].offset = offsetof( entityEnvmapSpecData_t, lighting_diffuse );
	spec_entries[4].size = sizeof( int32_t );
	spec_entries[5].constantID = 5;
	spec_entries[5].offset = offsetof( entityEnvmapSpecData_t, tcgen_environment );
	spec_entries[5].size = sizeof( int32_t );

	specInfo->mapEntryCount = 6;
	specInfo->pMapEntries = spec_entries;
	specInfo->dataSize = sizeof( *spec_data );
	specInfo->pData = spec_data;
}

VkPipeline vk_getPipelineEntityLerpEnvmap( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
											 VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 polygonOffset,
											 VkBool32 lightingDiffuse, VkBool32 tcgenEnvironment ) {
	VkVertexInputBindingDescription bindings[3];
	VkVertexInputAttributeDescription attribs[5];
	entityEnvmapSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[6];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntityLerpEnvmapPipelines; i++ ) {
		const cachedEntityLerpEnvmapKey_t *key = &s_cachedEntityLerpEnvmapKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc && key->polygonOffset == polygonOffset &&
			 key->lightingDiffuse == lightingDiffuse && key->tcgenEnvironment == tcgenEnvironment ) {
			return s_cachedEntityLerpEnvmapPipelines[i];
		}
	}

	if ( s_numCachedEntityLerpEnvmapPipelines >= MAX_CACHED_ENTITY_LERP_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_LERP_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetEntityLerpAttribs( bindings, attribs );
	GetEntityEnvmapSpecInfo( &spec_data, spec_entries, &specInfo, alphaTestFunc, lightingDiffuse, tcgenEnvironment );

	s_cachedEntityLerpEnvmapKeys[s_numCachedEntityLerpEnvmapPipelines].blendEnable = blendEnable;
	s_cachedEntityLerpEnvmapKeys[s_numCachedEntityLerpEnvmapPipelines].srcBlend = srcBlend;
	s_cachedEntityLerpEnvmapKeys[s_numCachedEntityLerpEnvmapPipelines].dstBlend = dstBlend;
	s_cachedEntityLerpEnvmapKeys[s_numCachedEntityLerpEnvmapPipelines].cullMode = cullMode;
	s_cachedEntityLerpEnvmapKeys[s_numCachedEntityLerpEnvmapPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntityLerpEnvmapKeys[s_numCachedEntityLerpEnvmapPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntityLerpEnvmapKeys[s_numCachedEntityLerpEnvmapPipelines].polygonOffset = polygonOffset;
	s_cachedEntityLerpEnvmapKeys[s_numCachedEntityLerpEnvmapPipelines].tcgenEnvironment = tcgenEnvironment;
	s_cachedEntityLerpEnvmapPipelines[s_numCachedEntityLerpEnvmapPipelines] = create_pipeline_ex( vk_entity_lerp_envmap_vs, vk_single_texture_fs, vk.entity_envmap_pipeline_layout, &specInfo,
		bindings, 3, attribs, 5, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedEntityLerpEnvmapPipelines[s_numCachedEntityLerpEnvmapPipelines++];
}

typedef cachedEntityLerpEnvmapKey_t cachedEntityLerpEnvmapStaticKey_t;

static cachedEntityLerpEnvmapStaticKey_t s_cachedEntityLerpEnvmapStaticKeys[MAX_CACHED_ENTITY_LERP_PIPELINES];
static VkPipeline s_cachedEntityLerpEnvmapStaticPipelines[MAX_CACHED_ENTITY_LERP_PIPELINES];
static int s_numCachedEntityLerpEnvmapStaticPipelines;

static void vk_resetEntityLerpEnvmapStaticPipelineCache( void ) {
	s_numCachedEntityLerpEnvmapStaticPipelines = 0;
}

static void vk_destroyEntityLerpEnvmapStaticPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntityLerpEnvmapStaticPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntityLerpEnvmapStaticPipelines[i], NULL );
	}
	s_numCachedEntityLerpEnvmapStaticPipelines = 0;
}

static void GetEntityLerpEnvmapStaticAttribs( VkVertexInputBindingDescription bindings[3], VkVertexInputAttributeDescription attribs[4] ) {
	bindings[0].binding = 0;
	bindings[0].stride = sizeof( vkEntityFrameVert_t );
	bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[1] = bindings[0];
	bindings[1].binding = 1;
	bindings[2].binding = 2;
	bindings[2].stride = sizeof( vkEntityStaticUVVert_t );
	bindings[2].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	attribs[0].location = 0; attribs[0].binding = 0; attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[0].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[1].location = 1; attribs[1].binding = 1; attribs[1].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[1].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[2].location = 2; attribs[2].binding = 2; attribs[2].format = VK_FORMAT_R32G32_SFLOAT; attribs[2].offset = offsetof( vkEntityStaticUVVert_t, uv );
	attribs[3].location = 3; attribs[3].binding = 0; attribs[3].format = VK_FORMAT_R16G16B16A16_SNORM; attribs[3].offset = offsetof( vkEntityFrameVert_t, normal );
}

VkPipeline vk_getPipelineEntityLerpEnvmapStatic( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
											 VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 polygonOffset,
											 VkBool32 lightingDiffuse, VkBool32 tcgenEnvironment ) {
	VkVertexInputBindingDescription bindings[3];
	VkVertexInputAttributeDescription attribs[4];
	entityEnvmapSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[6];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntityLerpEnvmapStaticPipelines; i++ ) {
		const cachedEntityLerpEnvmapStaticKey_t *key = &s_cachedEntityLerpEnvmapStaticKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc && key->polygonOffset == polygonOffset &&
			 key->lightingDiffuse == lightingDiffuse && key->tcgenEnvironment == tcgenEnvironment ) {
			return s_cachedEntityLerpEnvmapStaticPipelines[i];
		}
	}

	if ( s_numCachedEntityLerpEnvmapStaticPipelines >= MAX_CACHED_ENTITY_LERP_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_LERP_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetEntityLerpEnvmapStaticAttribs( bindings, attribs );
	GetEntityEnvmapSpecInfo( &spec_data, spec_entries, &specInfo, alphaTestFunc, lightingDiffuse, tcgenEnvironment );

	s_cachedEntityLerpEnvmapStaticKeys[s_numCachedEntityLerpEnvmapStaticPipelines].blendEnable = blendEnable;
	s_cachedEntityLerpEnvmapStaticKeys[s_numCachedEntityLerpEnvmapStaticPipelines].srcBlend = srcBlend;
	s_cachedEntityLerpEnvmapStaticKeys[s_numCachedEntityLerpEnvmapStaticPipelines].dstBlend = dstBlend;
	s_cachedEntityLerpEnvmapStaticKeys[s_numCachedEntityLerpEnvmapStaticPipelines].cullMode = cullMode;
	s_cachedEntityLerpEnvmapStaticKeys[s_numCachedEntityLerpEnvmapStaticPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntityLerpEnvmapStaticKeys[s_numCachedEntityLerpEnvmapStaticPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntityLerpEnvmapStaticKeys[s_numCachedEntityLerpEnvmapStaticPipelines].polygonOffset = polygonOffset;
	s_cachedEntityLerpEnvmapStaticKeys[s_numCachedEntityLerpEnvmapStaticPipelines].tcgenEnvironment = tcgenEnvironment;
	s_cachedEntityLerpEnvmapStaticPipelines[s_numCachedEntityLerpEnvmapStaticPipelines] = create_pipeline_ex( vk_entity_lerp_envmap_static_vs, vk_single_texture_fs, vk.entity_envmap_pipeline_layout, &specInfo,
		bindings, 3, attribs, 4, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedEntityLerpEnvmapStaticPipelines[s_numCachedEntityLerpEnvmapStaticPipelines++];
}

typedef struct {
	VkBool32 blendEnable;
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
	VkBool32 polygonOffset;
} cachedEntityInstancedKey_t;

#define MAX_CACHED_ENTITY_INSTANCED_PIPELINES 24
static cachedEntityInstancedKey_t s_cachedEntityInstancedKeys[MAX_CACHED_ENTITY_INSTANCED_PIPELINES];
static VkPipeline s_cachedEntityInstancedPipelines[MAX_CACHED_ENTITY_INSTANCED_PIPELINES];
static int s_numCachedEntityInstancedPipelines;

static void vk_resetEntityInstancedPipelineCache( void ) {
	s_numCachedEntityInstancedPipelines = 0;
}

static void vk_destroyEntityInstancedPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntityInstancedPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntityInstancedPipelines[i], NULL );
	}
	s_numCachedEntityInstancedPipelines = 0;
}

static void GetEntityInstancedAttribs( VkVertexInputBindingDescription bindings[3], VkVertexInputAttributeDescription attribs[6] ) {
	bindings[0].binding = 0;
	bindings[0].stride = sizeof( vkEntityFrameVert_t );
	bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[1].binding = 1;
	bindings[1].stride = sizeof( vkEntityDynamicVert_t );
	bindings[1].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[2].binding = 2;
	bindings[2].stride = sizeof( vkEntityInstanceVert_t );
	bindings[2].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

	attribs[0].location = 0; attribs[0].binding = 0; attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[0].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[1].location = 1; attribs[1].binding = 1; attribs[1].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[1].offset = offsetof( vkEntityDynamicVert_t, color );
	attribs[2].location = 2; attribs[2].binding = 1; attribs[2].format = VK_FORMAT_R32G32_SFLOAT; attribs[2].offset = offsetof( vkEntityDynamicVert_t, uv );
	attribs[3].location = 3; attribs[3].binding = 2; attribs[3].format = VK_FORMAT_R32G32B32A32_SFLOAT; attribs[3].offset = offsetof( vkEntityInstanceVert_t, row0 );
	attribs[4].location = 4; attribs[4].binding = 2; attribs[4].format = VK_FORMAT_R32G32B32A32_SFLOAT; attribs[4].offset = offsetof( vkEntityInstanceVert_t, row1 );
	attribs[5].location = 5; attribs[5].binding = 2; attribs[5].format = VK_FORMAT_R32G32B32A32_SFLOAT; attribs[5].offset = offsetof( vkEntityInstanceVert_t, row2 );
}

VkPipeline vk_getPipelineEntityInstanced( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
										   VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 polygonOffset ) {
	VkVertexInputBindingDescription bindings[3];
	VkVertexInputAttributeDescription attribs[6];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntityInstancedPipelines; i++ ) {
		const cachedEntityInstancedKey_t *key = &s_cachedEntityInstancedKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc && key->polygonOffset == polygonOffset ) {
			return s_cachedEntityInstancedPipelines[i];
		}
	}

	if ( s_numCachedEntityInstancedPipelines >= MAX_CACHED_ENTITY_INSTANCED_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_INSTANCED_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetEntityInstancedAttribs( bindings, attribs );
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qtrue, alphaTestFunc, qfalse );

	s_cachedEntityInstancedKeys[s_numCachedEntityInstancedPipelines].blendEnable = blendEnable;
	s_cachedEntityInstancedKeys[s_numCachedEntityInstancedPipelines].srcBlend = srcBlend;
	s_cachedEntityInstancedKeys[s_numCachedEntityInstancedPipelines].dstBlend = dstBlend;
	s_cachedEntityInstancedKeys[s_numCachedEntityInstancedPipelines].cullMode = cullMode;
	s_cachedEntityInstancedKeys[s_numCachedEntityInstancedPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntityInstancedKeys[s_numCachedEntityInstancedPipelines].polygonOffset = polygonOffset;
	s_cachedEntityInstancedPipelines[s_numCachedEntityInstancedPipelines] = create_pipeline_ex( vk_entity_instanced_vs, vk_single_texture_fs, vk.pipeline_layout, &specInfo,
		bindings, 3, attribs, 6, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedEntityInstancedPipelines[s_numCachedEntityInstancedPipelines++];
}

typedef struct {
	VkBool32 blendEnable;
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
} cachedFoliageInstancedKey_t;

#define MAX_CACHED_FOLIAGE_INSTANCED_PIPELINES 16
static cachedFoliageInstancedKey_t s_cachedFoliageInstancedKeys[MAX_CACHED_FOLIAGE_INSTANCED_PIPELINES];
static VkPipeline s_cachedFoliageInstancedPipelines[MAX_CACHED_FOLIAGE_INSTANCED_PIPELINES];
static int s_numCachedFoliageInstancedPipelines;

static void vk_resetFoliageInstancedPipelineCache( void ) {
	s_numCachedFoliageInstancedPipelines = 0;
}

static void vk_destroyFoliageInstancedPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedFoliageInstancedPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedFoliageInstancedPipelines[i], NULL );
	}
	s_numCachedFoliageInstancedPipelines = 0;
}

static void GetFoliageInstancedAttribs( VkVertexInputBindingDescription bindings[2], VkVertexInputAttributeDescription attribs[3] ) {
	bindings[0].binding = 0;
	bindings[0].stride = sizeof( vkFoliageBaseVert_t );
	bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[1].binding = 1;
	bindings[1].stride = sizeof( vkFoliageInstanceVert_t );
	bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

	attribs[0].location = 0; attribs[0].binding = 0; attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[0].offset = offsetof( vkFoliageBaseVert_t, pos );
	attribs[1].location = 1; attribs[1].binding = 0; attribs[1].format = VK_FORMAT_R32G32_SFLOAT; attribs[1].offset = offsetof( vkFoliageBaseVert_t, uv );
	attribs[2].location = 2; attribs[2].binding = 1; attribs[2].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[2].offset = offsetof( vkFoliageInstanceVert_t, origin );
	attribs[3].location = 3; attribs[3].binding = 1; attribs[3].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[3].offset = offsetof( vkFoliageInstanceVert_t, color );
}

VkPipeline vk_getPipelineFoliageInstanced( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
											VkCullModeFlags cullMode, int32_t alphaTestFunc ) {
	VkVertexInputBindingDescription bindings[2];
	VkVertexInputAttributeDescription attribs[4];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedFoliageInstancedPipelines; i++ ) {
		const cachedFoliageInstancedKey_t *key = &s_cachedFoliageInstancedKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc ) {
			return s_cachedFoliageInstancedPipelines[i];
		}
	}

	if ( s_numCachedFoliageInstancedPipelines >= MAX_CACHED_FOLIAGE_INSTANCED_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_FOLIAGE_INSTANCED_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetFoliageInstancedAttribs( bindings, attribs );
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qtrue, alphaTestFunc, qfalse );

	s_cachedFoliageInstancedKeys[s_numCachedFoliageInstancedPipelines].blendEnable = blendEnable;
	s_cachedFoliageInstancedKeys[s_numCachedFoliageInstancedPipelines].srcBlend = srcBlend;
	s_cachedFoliageInstancedKeys[s_numCachedFoliageInstancedPipelines].dstBlend = dstBlend;
	s_cachedFoliageInstancedKeys[s_numCachedFoliageInstancedPipelines].cullMode = cullMode;
	s_cachedFoliageInstancedKeys[s_numCachedFoliageInstancedPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedFoliageInstancedPipelines[s_numCachedFoliageInstancedPipelines] = create_pipeline_ex( vk_world_foliage_instanced_vs, vk_single_texture_fs,
		vk.foliage_instanced_pipeline_layout, &specInfo, bindings, 2, attribs, 4, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, VK_FALSE, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedFoliageInstancedPipelines[s_numCachedFoliageInstancedPipelines++];
}

typedef cachedFoliageInstancedKey_t cachedFoliageWaveKey_t;

#define MAX_CACHED_FOLIAGE_WAVE_PIPELINES 16
static cachedFoliageWaveKey_t s_cachedFoliageWaveKeys[MAX_CACHED_FOLIAGE_WAVE_PIPELINES];
static VkPipeline s_cachedFoliageWavePipelines[MAX_CACHED_FOLIAGE_WAVE_PIPELINES];
static int s_numCachedFoliageWavePipelines;

static void vk_resetFoliageWavePipelineCache( void ) {
	s_numCachedFoliageWavePipelines = 0;
}

static void vk_destroyFoliageWavePipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedFoliageWavePipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedFoliageWavePipelines[i], NULL );
	}
	s_numCachedFoliageWavePipelines = 0;
}

static void GetFoliageWaveAttribs( VkVertexInputBindingDescription bindings[2], VkVertexInputAttributeDescription attribs[5] ) {
	GetFoliageInstancedAttribs( bindings, attribs );
	attribs[4].location = 4; attribs[4].binding = 0; attribs[4].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[4].offset = offsetof( vkFoliageBaseVert_t, normal );
}

VkPipeline vk_getPipelineFoliageWave( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
										VkCullModeFlags cullMode, int32_t alphaTestFunc ) {
	VkVertexInputBindingDescription bindings[2];
	VkVertexInputAttributeDescription attribs[5];
	vk2d_spec_data_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	if ( !vk.foliageWaveSupported || vk.foliage_wave_pipeline_layout == VK_NULL_HANDLE || vk_world_foliage_wave_vs == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	for ( i = 0; i < s_numCachedFoliageWavePipelines; i++ ) {
		const cachedFoliageWaveKey_t *key = &s_cachedFoliageWaveKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc ) {
			return s_cachedFoliageWavePipelines[i];
		}
	}

	if ( s_numCachedFoliageWavePipelines >= MAX_CACHED_FOLIAGE_WAVE_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_FOLIAGE_WAVE_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetFoliageWaveAttribs( bindings, attribs );
	GetSpecInfo( &spec_data, spec_entries, &specInfo, qtrue, alphaTestFunc, qfalse );

	s_cachedFoliageWaveKeys[s_numCachedFoliageWavePipelines].blendEnable = blendEnable;
	s_cachedFoliageWaveKeys[s_numCachedFoliageWavePipelines].srcBlend = srcBlend;
	s_cachedFoliageWaveKeys[s_numCachedFoliageWavePipelines].dstBlend = dstBlend;
	s_cachedFoliageWaveKeys[s_numCachedFoliageWavePipelines].cullMode = cullMode;
	s_cachedFoliageWaveKeys[s_numCachedFoliageWavePipelines].alphaTestFunc = alphaTestFunc;
	s_cachedFoliageWavePipelines[s_numCachedFoliageWavePipelines] = create_pipeline_ex( vk_world_foliage_wave_vs, vk_single_texture_fs,
		vk.foliage_wave_pipeline_layout, &specInfo, bindings, 2, attribs, 5, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, VK_FALSE, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedFoliageWavePipelines[s_numCachedFoliageWavePipelines++];
}

typedef cachedEntityLerpKey_t cachedEntityLerpBindlessKey_t;

#define MAX_CACHED_ENTITY_LERP_BINDLESS_PIPELINES 32
static cachedEntityLerpBindlessKey_t s_cachedEntityLerpBindlessKeys[MAX_CACHED_ENTITY_LERP_BINDLESS_PIPELINES];
static VkPipeline s_cachedEntityLerpBindlessPipelines[MAX_CACHED_ENTITY_LERP_BINDLESS_PIPELINES];
static int s_numCachedEntityLerpBindlessPipelines;

static void vk_resetEntityLerpBindlessPipelineCache( void ) {
	s_numCachedEntityLerpBindlessPipelines = 0;
}

static void vk_destroyEntityLerpBindlessPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntityLerpBindlessPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntityLerpBindlessPipelines[i], NULL );
	}
	s_numCachedEntityLerpBindlessPipelines = 0;
}

static void GetEntityLerpBindlessAttribs( VkVertexInputBindingDescription bindings[3], VkVertexInputAttributeDescription attribs[6] ) {
	bindings[0].binding = 0;
	bindings[0].stride = sizeof( vkEntityFrameVert_t );
	bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[1] = bindings[0];
	bindings[1].binding = 1;
	bindings[2].binding = 2;
	bindings[2].stride = sizeof( vkEntityDynamicBindlessVert_t );
	bindings[2].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	attribs[0].location = 0; attribs[0].binding = 0; attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[0].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[1].location = 1; attribs[1].binding = 1; attribs[1].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[1].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[2].location = 2; attribs[2].binding = 2; attribs[2].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[2].offset = offsetof( vkEntityDynamicBindlessVert_t, color );
	attribs[3].location = 3; attribs[3].binding = 2; attribs[3].format = VK_FORMAT_R32G32_SFLOAT; attribs[3].offset = offsetof( vkEntityDynamicBindlessVert_t, uv );
	attribs[4].location = 4; attribs[4].binding = 0; attribs[4].format = VK_FORMAT_R16G16B16A16_SNORM; attribs[4].offset = offsetof( vkEntityFrameVert_t, normal );
	attribs[5].location = 5; attribs[5].binding = 2; attribs[5].format = VK_FORMAT_R32_UINT; attribs[5].offset = offsetof( vkEntityDynamicBindlessVert_t, texture );
}

VkPipeline vk_getPipelineEntityLerpBindless( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
										   VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 polygonOffset,
										   VkBool32 lightingDiffuse, depthFunc_t depthFunc ) {
	VkVertexInputBindingDescription bindings[3];
	VkVertexInputAttributeDescription attribs[6];
	entityLitSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntityLerpBindlessPipelines; i++ ) {
		const cachedEntityLerpBindlessKey_t *key = &s_cachedEntityLerpBindlessKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc && key->polygonOffset == polygonOffset &&
			 key->lightingDiffuse == lightingDiffuse && key->depthFunc == depthFunc ) {
			return s_cachedEntityLerpBindlessPipelines[i];
		}
	}

	if ( s_numCachedEntityLerpBindlessPipelines >= MAX_CACHED_ENTITY_LERP_BINDLESS_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_LERP_BINDLESS_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetEntityLerpBindlessAttribs( bindings, attribs );
	GetEntityLitSpecInfo( &spec_data, spec_entries, &specInfo, alphaTestFunc, lightingDiffuse );

	s_cachedEntityLerpBindlessKeys[s_numCachedEntityLerpBindlessPipelines].blendEnable = blendEnable;
	s_cachedEntityLerpBindlessKeys[s_numCachedEntityLerpBindlessPipelines].srcBlend = srcBlend;
	s_cachedEntityLerpBindlessKeys[s_numCachedEntityLerpBindlessPipelines].dstBlend = dstBlend;
	s_cachedEntityLerpBindlessKeys[s_numCachedEntityLerpBindlessPipelines].cullMode = cullMode;
	s_cachedEntityLerpBindlessKeys[s_numCachedEntityLerpBindlessPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntityLerpBindlessKeys[s_numCachedEntityLerpBindlessPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntityLerpBindlessKeys[s_numCachedEntityLerpBindlessPipelines].polygonOffset = polygonOffset;
	s_cachedEntityLerpBindlessKeys[s_numCachedEntityLerpBindlessPipelines].depthFunc = depthFunc;
	s_cachedEntityLerpBindlessPipelines[s_numCachedEntityLerpBindlessPipelines] = create_pipeline_ex_depth( vk_entity_lerp_bindless_vs, vk_entity_bindless_fs,
		vk.entity_bindless_pipeline_layout, &specInfo,
		bindings, 3, attribs, 6, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, DepthFuncToCompareOp( depthFunc ) );

	return s_cachedEntityLerpBindlessPipelines[s_numCachedEntityLerpBindlessPipelines++];
}

// Multitex twin of the above, mirroring vk_getPipelineMultiTexture's (combine, cull, alphaTest) key -- always opaque, same reasoning as that function's header comment.
typedef struct {
	int32_t combineMode;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
	VkBool32 lightingDiffuse;
} cachedEntityLerpMTKey_t;

// Entity multitex pipelines' own (combine, alphaTest, lighting_diffuse) spec constants -- kept separate from the shared multiTexSpecData_t (world/poly multitex) for the same reason entityLitSpecData_t is separate from vk2d_spec_data_t.
typedef struct {
	int32_t combine_mode;
	int32_t alpha_test_func;
	int32_t lighting_diffuse;
} entityLitMultiTexSpecData_t;

#define MAX_CACHED_ENTITY_LERP_MT_PIPELINES 16
static cachedEntityLerpMTKey_t s_cachedEntityLerpMTKeys[MAX_CACHED_ENTITY_LERP_MT_PIPELINES];
static VkPipeline s_cachedEntityLerpMTPipelines[MAX_CACHED_ENTITY_LERP_MT_PIPELINES];
static int s_numCachedEntityLerpMTPipelines;

static void vk_resetEntityLerpMTPipelineCache( void ) {
	s_numCachedEntityLerpMTPipelines = 0;
}

static void vk_destroyEntityLerpMTPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntityLerpMTPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntityLerpMTPipelines[i], NULL );
	}
	s_numCachedEntityLerpMTPipelines = 0;
}

static void GetEntityLerpMultiTexAttribs( VkVertexInputBindingDescription bindings[3], VkVertexInputAttributeDescription attribs[6] ) {
	bindings[0].binding = 0;
	bindings[0].stride = sizeof( vkEntityFrameVert_t );
	bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[1] = bindings[0];
	bindings[1].binding = 1;
	bindings[2].binding = 2;
	bindings[2].stride = sizeof( vkEntityDynamicMTVert_t );
	bindings[2].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	attribs[0].location = 0; attribs[0].binding = 0; attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[0].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[1].location = 1; attribs[1].binding = 1; attribs[1].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[1].offset = offsetof( vkEntityFrameVert_t, pos );
	attribs[2].location = 2; attribs[2].binding = 2; attribs[2].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[2].offset = offsetof( vkEntityDynamicMTVert_t, color );
	attribs[3].location = 3; attribs[3].binding = 2; attribs[3].format = VK_FORMAT_R32G32_SFLOAT; attribs[3].offset = offsetof( vkEntityDynamicMTVert_t, uv0 );
	attribs[4].location = 4; attribs[4].binding = 2; attribs[4].format = VK_FORMAT_R32G32_SFLOAT; attribs[4].offset = offsetof( vkEntityDynamicMTVert_t, uv1 );
	attribs[5].location = 5; attribs[5].binding = 0; attribs[5].format = VK_FORMAT_R16G16B16A16_SNORM; attribs[5].offset = offsetof( vkEntityFrameVert_t, normal );
}

VkPipeline vk_getPipelineEntityLerpMultiTex( int combineMode, VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 lightingDiffuse ) {
	VkVertexInputBindingDescription bindings[3];
	VkVertexInputAttributeDescription attribs[6];
	entityLitMultiTexSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[3];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntityLerpMTPipelines; i++ ) {
		const cachedEntityLerpMTKey_t *key = &s_cachedEntityLerpMTKeys[i];
		if ( key->combineMode == combineMode && key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc &&
			 key->lightingDiffuse == lightingDiffuse ) {
			return s_cachedEntityLerpMTPipelines[i];
		}
	}

	if ( s_numCachedEntityLerpMTPipelines >= MAX_CACHED_ENTITY_LERP_MT_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_LERP_MT_PIPELINES hit, falling back to the opaque 3D pipeline\n" );
		return vk.pipeline_3d_opaque;
	}

	GetEntityLerpMultiTexAttribs( bindings, attribs );

	spec_data.combine_mode = combineMode;
	spec_data.alpha_test_func = alphaTestFunc;
	spec_data.lighting_diffuse = lightingDiffuse ? 1 : 0;
	spec_entries[0].constantID = 0;
	spec_entries[0].offset = offsetof( entityLitMultiTexSpecData_t, combine_mode );
	spec_entries[0].size = sizeof( int32_t );
	spec_entries[1].constantID = 1;
	spec_entries[1].offset = offsetof( entityLitMultiTexSpecData_t, alpha_test_func );
	spec_entries[1].size = sizeof( int32_t );
	spec_entries[2].constantID = 2;
	spec_entries[2].offset = offsetof( entityLitMultiTexSpecData_t, lighting_diffuse );
	spec_entries[2].size = sizeof( int32_t );
	specInfo.mapEntryCount = 3;
	specInfo.pMapEntries = spec_entries;
	specInfo.dataSize = sizeof( spec_data );
	specInfo.pData = &spec_data;

	s_cachedEntityLerpMTKeys[s_numCachedEntityLerpMTPipelines].combineMode = combineMode;
	s_cachedEntityLerpMTKeys[s_numCachedEntityLerpMTPipelines].cullMode = cullMode;
	s_cachedEntityLerpMTKeys[s_numCachedEntityLerpMTPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntityLerpMTKeys[s_numCachedEntityLerpMTPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntityLerpMTPipelines[s_numCachedEntityLerpMTPipelines] = create_pipeline_ex( vk_entity_lerp_multitex_vs, vk_multi_texture_fs,
		vk.lightmap_pipeline_layout, &specInfo, bindings, 3, attribs, 6, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_TRUE, cullMode, VK_POLYGON_MODE_FILL, VK_FALSE, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedEntityLerpMTPipelines[s_numCachedEntityLerpMTPipelines++];
}

// Entity GPU bone-skinning pipelines (MDS/MDM, vk_entity.c): static bind-pose buffer + dynamic color/uv, using vk.skin_pipeline_layout/skin_lightmap_pipeline_layout (set 1 = the bone-matrix UBO) instead of vk.pipeline_layout/lightmap_pipeline_layout.
typedef struct {
	VkBool32 blendEnable;
	VkBlendFactor srcBlend;
	VkBlendFactor dstBlend;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
	VkBool32 polygonOffset;
	VkBool32 lightingDiffuse;
	depthFunc_t depthFunc;
} cachedEntitySkinKey_t;

#define MAX_CACHED_ENTITY_SKIN_PIPELINES 32
static cachedEntitySkinKey_t s_cachedEntitySkinKeys[MAX_CACHED_ENTITY_SKIN_PIPELINES];
static VkPipeline s_cachedEntitySkinPipelines[MAX_CACHED_ENTITY_SKIN_PIPELINES];
static int s_numCachedEntitySkinPipelines;

static void vk_resetEntitySkinPipelineCache( void ) {
	s_numCachedEntitySkinPipelines = 0;
}

static void vk_destroyEntitySkinPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntitySkinPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntitySkinPipelines[i], NULL );
	}
	s_numCachedEntitySkinPipelines = 0;
}

static void GetEntitySkinAttribs( VkVertexInputBindingDescription bindings[2], VkVertexInputAttributeDescription attribs[7] ) {
	bindings[0].binding = 0;
	bindings[0].stride = sizeof( vkEntitySkinnedVert_t );
	bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[1].binding = 1;
	bindings[1].stride = sizeof( vkEntityDynamicVert_t );
	bindings[1].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	attribs[0].location = 0; attribs[0].binding = 0; attribs[0].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[0].offset = offsetof( vkEntitySkinnedVert_t, offset[0] );
	attribs[1].location = 1; attribs[1].binding = 0; attribs[1].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[1].offset = offsetof( vkEntitySkinnedVert_t, offset[1] );
	attribs[2].location = 2; attribs[2].binding = 0; attribs[2].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[2].offset = offsetof( vkEntitySkinnedVert_t, offset[2] );
	attribs[3].location = 3; attribs[3].binding = 0; attribs[3].format = VK_FORMAT_R32G32B32_SFLOAT; attribs[3].offset = offsetof( vkEntitySkinnedVert_t, offset[3] );
	attribs[4].location = 4; attribs[4].binding = 0; attribs[4].format = VK_FORMAT_R8G8B8A8_UINT; attribs[4].offset = offsetof( vkEntitySkinnedVert_t, boneIndex );
	attribs[5].location = 5; attribs[5].binding = 0; attribs[5].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[5].offset = offsetof( vkEntitySkinnedVert_t, boneWeight );
	// Bind-pose normal -- skinned the same weighted-sum way as offset[0..3] in the shader so it rotates with the animated pose; see entity_skin.vert.
	attribs[6].location = 6; attribs[6].binding = 0; attribs[6].format = VK_FORMAT_R16G16B16A16_SNORM; attribs[6].offset = offsetof( vkEntitySkinnedVert_t, normal );
}

VkPipeline vk_getPipelineEntitySkin( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
									   VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 polygonOffset,
									   VkBool32 lightingDiffuse, depthFunc_t depthFunc ) {
	VkVertexInputBindingDescription bindings[2];
	VkVertexInputAttributeDescription skinAttribs[7];
	VkVertexInputAttributeDescription attribs[9];
	entityLitSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntitySkinPipelines; i++ ) {
		const cachedEntitySkinKey_t *key = &s_cachedEntitySkinKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc && key->polygonOffset == polygonOffset &&
			 key->lightingDiffuse == lightingDiffuse && key->depthFunc == depthFunc ) {
			return s_cachedEntitySkinPipelines[i];
		}
	}

	if ( s_numCachedEntitySkinPipelines >= MAX_CACHED_ENTITY_SKIN_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_SKIN_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetEntitySkinAttribs( bindings, skinAttribs );
	memcpy( attribs, skinAttribs, sizeof( skinAttribs ) );
	attribs[7].location = 7; attribs[7].binding = 1; attribs[7].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[7].offset = offsetof( vkEntityDynamicVert_t, color );
	attribs[8].location = 8; attribs[8].binding = 1; attribs[8].format = VK_FORMAT_R32G32_SFLOAT; attribs[8].offset = offsetof( vkEntityDynamicVert_t, uv );

	GetEntityLitSpecInfo( &spec_data, spec_entries, &specInfo, alphaTestFunc, lightingDiffuse );

	s_cachedEntitySkinKeys[s_numCachedEntitySkinPipelines].blendEnable = blendEnable;
	s_cachedEntitySkinKeys[s_numCachedEntitySkinPipelines].srcBlend = srcBlend;
	s_cachedEntitySkinKeys[s_numCachedEntitySkinPipelines].dstBlend = dstBlend;
	s_cachedEntitySkinKeys[s_numCachedEntitySkinPipelines].cullMode = cullMode;
	s_cachedEntitySkinKeys[s_numCachedEntitySkinPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntitySkinKeys[s_numCachedEntitySkinPipelines].polygonOffset = polygonOffset;
	s_cachedEntitySkinKeys[s_numCachedEntitySkinPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntitySkinKeys[s_numCachedEntitySkinPipelines].depthFunc = depthFunc;
	s_cachedEntitySkinPipelines[s_numCachedEntitySkinPipelines] = create_pipeline_ex_depth( vk_entity_skin_vs, vk_single_texture_fs, vk.skin_pipeline_layout, &specInfo,
		bindings, 2, attribs, 9, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, DepthFuncToCompareOp( depthFunc ) );

	return s_cachedEntitySkinPipelines[s_numCachedEntitySkinPipelines++];
}

typedef cachedEntitySkinKey_t cachedEntitySkinBindlessKey_t;

#define MAX_CACHED_ENTITY_SKIN_BINDLESS_PIPELINES 32
static cachedEntitySkinBindlessKey_t s_cachedEntitySkinBindlessKeys[MAX_CACHED_ENTITY_SKIN_BINDLESS_PIPELINES];
static VkPipeline s_cachedEntitySkinBindlessPipelines[MAX_CACHED_ENTITY_SKIN_BINDLESS_PIPELINES];
static int s_numCachedEntitySkinBindlessPipelines;

static void vk_resetEntitySkinBindlessPipelineCache( void ) {
	s_numCachedEntitySkinBindlessPipelines = 0;
}

static void vk_destroyEntitySkinBindlessPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntitySkinBindlessPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntitySkinBindlessPipelines[i], NULL );
	}
	s_numCachedEntitySkinBindlessPipelines = 0;
}

VkPipeline vk_getPipelineEntitySkinBindless( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
										   VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 polygonOffset,
										   VkBool32 lightingDiffuse, depthFunc_t depthFunc ) {
	VkVertexInputBindingDescription bindings[2];
	VkVertexInputAttributeDescription skinAttribs[7];
	VkVertexInputAttributeDescription attribs[10];
	entityLitSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntitySkinBindlessPipelines; i++ ) {
		const cachedEntitySkinBindlessKey_t *key = &s_cachedEntitySkinBindlessKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc && key->polygonOffset == polygonOffset &&
			 key->lightingDiffuse == lightingDiffuse && key->depthFunc == depthFunc ) {
			return s_cachedEntitySkinBindlessPipelines[i];
		}
	}

	if ( s_numCachedEntitySkinBindlessPipelines >= MAX_CACHED_ENTITY_SKIN_BINDLESS_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_SKIN_BINDLESS_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetEntitySkinAttribs( bindings, skinAttribs );
	memcpy( attribs, skinAttribs, sizeof( skinAttribs ) );
	bindings[1].stride = sizeof( vkEntityDynamicBindlessVert_t );
	attribs[7].location = 7; attribs[7].binding = 1; attribs[7].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[7].offset = offsetof( vkEntityDynamicBindlessVert_t, color );
	attribs[8].location = 8; attribs[8].binding = 1; attribs[8].format = VK_FORMAT_R32G32_SFLOAT; attribs[8].offset = offsetof( vkEntityDynamicBindlessVert_t, uv );
	attribs[9].location = 9; attribs[9].binding = 1; attribs[9].format = VK_FORMAT_R32_UINT; attribs[9].offset = offsetof( vkEntityDynamicBindlessVert_t, texture );

	GetEntityLitSpecInfo( &spec_data, spec_entries, &specInfo, alphaTestFunc, lightingDiffuse );

	s_cachedEntitySkinBindlessKeys[s_numCachedEntitySkinBindlessPipelines].blendEnable = blendEnable;
	s_cachedEntitySkinBindlessKeys[s_numCachedEntitySkinBindlessPipelines].srcBlend = srcBlend;
	s_cachedEntitySkinBindlessKeys[s_numCachedEntitySkinBindlessPipelines].dstBlend = dstBlend;
	s_cachedEntitySkinBindlessKeys[s_numCachedEntitySkinBindlessPipelines].cullMode = cullMode;
	s_cachedEntitySkinBindlessKeys[s_numCachedEntitySkinBindlessPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntitySkinBindlessKeys[s_numCachedEntitySkinBindlessPipelines].polygonOffset = polygonOffset;
	s_cachedEntitySkinBindlessKeys[s_numCachedEntitySkinBindlessPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntitySkinBindlessKeys[s_numCachedEntitySkinBindlessPipelines].depthFunc = depthFunc;
	s_cachedEntitySkinBindlessPipelines[s_numCachedEntitySkinBindlessPipelines] = create_pipeline_ex_depth( vk_entity_skin_bindless_vs, vk_entity_bindless_fs,
		vk.entity_skin_bindless_pipeline_layout, &specInfo,
		bindings, 2, attribs, 10, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, DepthFuncToCompareOp( depthFunc ) );

	return s_cachedEntitySkinBindlessPipelines[s_numCachedEntitySkinBindlessPipelines++];
}

typedef cachedEntitySkinKey_t cachedEntitySkinBindlessInstancedKey_t;

#define MAX_CACHED_ENTITY_SKIN_BINDLESS_INSTANCED_PIPELINES 32
static cachedEntitySkinBindlessInstancedKey_t s_cachedEntitySkinBindlessInstancedKeys[MAX_CACHED_ENTITY_SKIN_BINDLESS_INSTANCED_PIPELINES];
static VkPipeline s_cachedEntitySkinBindlessInstancedPipelines[MAX_CACHED_ENTITY_SKIN_BINDLESS_INSTANCED_PIPELINES];
static int s_numCachedEntitySkinBindlessInstancedPipelines;

static void vk_resetEntitySkinBindlessInstancedPipelineCache( void ) {
	s_numCachedEntitySkinBindlessInstancedPipelines = 0;
}

static void vk_destroyEntitySkinBindlessInstancedPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntitySkinBindlessInstancedPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntitySkinBindlessInstancedPipelines[i], NULL );
	}
	s_numCachedEntitySkinBindlessInstancedPipelines = 0;
}

VkPipeline vk_getPipelineEntitySkinBindlessInstanced( VkBool32 blendEnable, VkBlendFactor srcBlend, VkBlendFactor dstBlend,
										   VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 polygonOffset,
										   VkBool32 lightingDiffuse ) {
	VkVertexInputBindingDescription bindings[2];
	VkVertexInputAttributeDescription skinAttribs[7];
	VkVertexInputAttributeDescription attribs[10];
	entityLitSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[5];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntitySkinBindlessInstancedPipelines; i++ ) {
		const cachedEntitySkinBindlessInstancedKey_t *key = &s_cachedEntitySkinBindlessInstancedKeys[i];
		if ( key->blendEnable == blendEnable && key->srcBlend == srcBlend && key->dstBlend == dstBlend &&
			 key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc && key->polygonOffset == polygonOffset &&
			 key->lightingDiffuse == lightingDiffuse ) {
			return s_cachedEntitySkinBindlessInstancedPipelines[i];
		}
	}

	if ( s_numCachedEntitySkinBindlessInstancedPipelines >= MAX_CACHED_ENTITY_SKIN_BINDLESS_INSTANCED_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_SKIN_BINDLESS_INSTANCED_PIPELINES hit, falling back to the default pipeline\n" );
		return blendEnable ? vk.pipeline_3d_blend : vk.pipeline_3d_opaque;
	}

	GetEntitySkinAttribs( bindings, skinAttribs );
	memcpy( attribs, skinAttribs, sizeof( skinAttribs ) );
	bindings[1].stride = sizeof( vkEntityDynamicBindlessVert_t );
	attribs[7].location = 7; attribs[7].binding = 1; attribs[7].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[7].offset = offsetof( vkEntityDynamicBindlessVert_t, color );
	attribs[8].location = 8; attribs[8].binding = 1; attribs[8].format = VK_FORMAT_R32G32_SFLOAT; attribs[8].offset = offsetof( vkEntityDynamicBindlessVert_t, uv );
	attribs[9].location = 9; attribs[9].binding = 1; attribs[9].format = VK_FORMAT_R32_UINT; attribs[9].offset = offsetof( vkEntityDynamicBindlessVert_t, texture );

	GetEntityLitSpecInfo( &spec_data, spec_entries, &specInfo, alphaTestFunc, lightingDiffuse );

	s_cachedEntitySkinBindlessInstancedKeys[s_numCachedEntitySkinBindlessInstancedPipelines].blendEnable = blendEnable;
	s_cachedEntitySkinBindlessInstancedKeys[s_numCachedEntitySkinBindlessInstancedPipelines].srcBlend = srcBlend;
	s_cachedEntitySkinBindlessInstancedKeys[s_numCachedEntitySkinBindlessInstancedPipelines].dstBlend = dstBlend;
	s_cachedEntitySkinBindlessInstancedKeys[s_numCachedEntitySkinBindlessInstancedPipelines].cullMode = cullMode;
	s_cachedEntitySkinBindlessInstancedKeys[s_numCachedEntitySkinBindlessInstancedPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntitySkinBindlessInstancedKeys[s_numCachedEntitySkinBindlessInstancedPipelines].polygonOffset = polygonOffset;
	s_cachedEntitySkinBindlessInstancedKeys[s_numCachedEntitySkinBindlessInstancedPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntitySkinBindlessInstancedPipelines[s_numCachedEntitySkinBindlessInstancedPipelines] = create_pipeline_ex( vk_entity_skin_bindless_instanced_vs, vk_entity_bindless_fs,
		vk.entity_skin_bindless_instanced_pipeline_layout, &specInfo,
		bindings, 2, attribs, 10, blendEnable, srcBlend, dstBlend, VK_TRUE, cullMode,
		VK_POLYGON_MODE_FILL, polygonOffset, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedEntitySkinBindlessInstancedPipelines[s_numCachedEntitySkinBindlessInstancedPipelines++];
}

// Multitex twin of the above, mirroring vk_getPipelineMultiTexture's (combine, cull, alphaTest) key.
typedef struct {
	int32_t combineMode;
	VkCullModeFlags cullMode;
	int32_t alphaTestFunc;
	VkBool32 lightingDiffuse;
} cachedEntitySkinMTKey_t;

#define MAX_CACHED_ENTITY_SKIN_MT_PIPELINES 16
static cachedEntitySkinMTKey_t s_cachedEntitySkinMTKeys[MAX_CACHED_ENTITY_SKIN_MT_PIPELINES];
static VkPipeline s_cachedEntitySkinMTPipelines[MAX_CACHED_ENTITY_SKIN_MT_PIPELINES];
static int s_numCachedEntitySkinMTPipelines;

static void vk_resetEntitySkinMTPipelineCache( void ) {
	s_numCachedEntitySkinMTPipelines = 0;
}

static void vk_destroyEntitySkinMTPipelineCache( void ) {
	int i;
	for ( i = 0; i < s_numCachedEntitySkinMTPipelines; i++ ) {
		qvkDestroyPipeline( vk.device, s_cachedEntitySkinMTPipelines[i], NULL );
	}
	s_numCachedEntitySkinMTPipelines = 0;
}

VkPipeline vk_getPipelineEntitySkinMultiTex( int combineMode, VkCullModeFlags cullMode, int32_t alphaTestFunc, VkBool32 lightingDiffuse ) {
	VkVertexInputBindingDescription bindings[2];
	VkVertexInputAttributeDescription skinAttribs[7];
	VkVertexInputAttributeDescription attribs[10];
	entityLitMultiTexSpecData_t spec_data;
	VkSpecializationMapEntry spec_entries[3];
	VkSpecializationInfo specInfo;
	int i;

	for ( i = 0; i < s_numCachedEntitySkinMTPipelines; i++ ) {
		const cachedEntitySkinMTKey_t *key = &s_cachedEntitySkinMTKeys[i];
		if ( key->combineMode == combineMode && key->cullMode == cullMode && key->alphaTestFunc == alphaTestFunc &&
			 key->lightingDiffuse == lightingDiffuse ) {
			return s_cachedEntitySkinMTPipelines[i];
		}
	}

	if ( s_numCachedEntitySkinMTPipelines >= MAX_CACHED_ENTITY_SKIN_MT_PIPELINES ) {
		ri.Printf( PRINT_WARNING, "MAX_CACHED_ENTITY_SKIN_MT_PIPELINES hit, falling back to the opaque 3D pipeline\n" );
		return vk.pipeline_3d_opaque;
	}

	GetEntitySkinAttribs( bindings, skinAttribs );
	bindings[1].stride = sizeof( vkEntityDynamicMTVert_t );
	memcpy( attribs, skinAttribs, sizeof( skinAttribs ) );
	attribs[7].location = 7; attribs[7].binding = 1; attribs[7].format = VK_FORMAT_R8G8B8A8_UNORM; attribs[7].offset = offsetof( vkEntityDynamicMTVert_t, color );
	attribs[8].location = 8; attribs[8].binding = 1; attribs[8].format = VK_FORMAT_R32G32_SFLOAT; attribs[8].offset = offsetof( vkEntityDynamicMTVert_t, uv0 );
	attribs[9].location = 9; attribs[9].binding = 1; attribs[9].format = VK_FORMAT_R32G32_SFLOAT; attribs[9].offset = offsetof( vkEntityDynamicMTVert_t, uv1 );

	spec_data.combine_mode = combineMode;
	spec_data.alpha_test_func = alphaTestFunc;
	spec_data.lighting_diffuse = lightingDiffuse ? 1 : 0;
	spec_entries[0].constantID = 0;
	spec_entries[0].offset = offsetof( entityLitMultiTexSpecData_t, combine_mode );
	spec_entries[0].size = sizeof( int32_t );
	spec_entries[1].constantID = 1;
	spec_entries[1].offset = offsetof( entityLitMultiTexSpecData_t, alpha_test_func );
	spec_entries[1].size = sizeof( int32_t );
	spec_entries[2].constantID = 2;
	spec_entries[2].offset = offsetof( entityLitMultiTexSpecData_t, lighting_diffuse );
	spec_entries[2].size = sizeof( int32_t );
	specInfo.mapEntryCount = 3;
	specInfo.pMapEntries = spec_entries;
	specInfo.dataSize = sizeof( spec_data );
	specInfo.pData = &spec_data;

	s_cachedEntitySkinMTKeys[s_numCachedEntitySkinMTPipelines].combineMode = combineMode;
	s_cachedEntitySkinMTKeys[s_numCachedEntitySkinMTPipelines].cullMode = cullMode;
	s_cachedEntitySkinMTKeys[s_numCachedEntitySkinMTPipelines].alphaTestFunc = alphaTestFunc;
	s_cachedEntitySkinMTKeys[s_numCachedEntitySkinMTPipelines].lightingDiffuse = lightingDiffuse;
	s_cachedEntitySkinMTPipelines[s_numCachedEntitySkinMTPipelines] = create_pipeline_ex( vk_entity_skin_multitex_vs, vk_multi_texture_fs,
		vk.skin_lightmap_pipeline_layout, &specInfo, bindings, 2, attribs, 10, VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
		VK_TRUE, cullMode, VK_POLYGON_MODE_FILL, VK_FALSE, VK_TRUE,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
		VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP );

	return s_cachedEntitySkinMTPipelines[s_numCachedEntitySkinMTPipelines++];
}

// img0/img1 pointer-pair cache for vk.lightmap_set_layout-shaped sets; never freed individually, just dropped when s_multiTexDescriptorPool is destroyed.
static struct {
	const struct image_s *img0;
	const struct image_s *img1;
} s_cachedMultiTexDescKeys[MAX_MULTITEX_DESCRIPTORS];
static VkDescriptorSet s_cachedMultiTexDescSets[MAX_MULTITEX_DESCRIPTORS];
static int s_numCachedMultiTexDescSets;

static void vk_resetMultiTexDescriptorCache( void ) {
	s_numCachedMultiTexDescSets = 0;
}

VkDescriptorSet vk_getMultiTextureDescriptor( struct image_s *img0, struct image_s *img1 ) {
	VkDescriptorSetAllocateInfo allocInfo;
	VkDescriptorImageInfo imageInfo[2];
	VkWriteDescriptorSet writes[2];
	VkDescriptorSet set;
	int i;

	for ( i = 0; i < s_numCachedMultiTexDescSets; i++ ) {
		if ( s_cachedMultiTexDescKeys[i].img0 == img0 && s_cachedMultiTexDescKeys[i].img1 == img1 ) {
			return s_cachedMultiTexDescSets[i];
		}
	}

	if ( s_numCachedMultiTexDescSets >= MAX_MULTITEX_DESCRIPTORS ) {
		ri.Printf( PRINT_WARNING, "MAX_MULTITEX_DESCRIPTORS hit, reusing the last cached descriptor set\n" );
		return s_cachedMultiTexDescSets[MAX_MULTITEX_DESCRIPTORS - 1];
	}

	allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocInfo.pNext = NULL;
	allocInfo.descriptorPool = s_multiTexDescriptorPool;
	allocInfo.descriptorSetCount = 1;
	allocInfo.pSetLayouts = &vk.lightmap_set_layout;
	VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, &set ) );

	imageInfo[0].sampler = img0->vk_sampler;
	imageInfo[0].imageView = img0->vk_view;
	imageInfo[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	imageInfo[1].sampler = img1->vk_sampler;
	imageInfo[1].imageView = img1->vk_view;
	imageInfo[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[0].pNext = NULL;
	writes[0].dstSet = set;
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

	s_cachedMultiTexDescKeys[s_numCachedMultiTexDescSets].img0 = img0;
	s_cachedMultiTexDescKeys[s_numCachedMultiTexDescSets].img1 = img1;
	s_cachedMultiTexDescSets[s_numCachedMultiTexDescSets] = set;

	return s_cachedMultiTexDescSets[s_numCachedMultiTexDescSets++];
}
