// vk_instance.c -- Vulkan instance/device/function-pointer bring-up, adapted from vkQuake3 (GPLv2-or-later); validation layer is checked before use so a missing SDK doesn't hard-fail.

#include <string.h>
#include <stdlib.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "glConfig.h"

struct Vk_Instance vk;

static PFN_vkGetDeviceFaultInfoEXT qvkGetDeviceFaultInfoEXT;

// Vulkan API functions used by the renderer.
PFN_vkGetInstanceProcAddr                       qvkGetInstanceProcAddr;
PFN_vkGetPhysicalDeviceFeatures2                qvkGetPhysicalDeviceFeatures2;
PFN_vkGetPhysicalDeviceProperties2              qvkGetPhysicalDeviceProperties2;
PFN_vkCreateRenderPass2                         qvkCreateRenderPass2;

PFN_vkEnumerateInstanceLayerProperties          qvkEnumerateInstanceLayerProperties;
PFN_vkCreateInstance                            qvkCreateInstance;
PFN_vkEnumerateInstanceExtensionProperties      qvkEnumerateInstanceExtensionProperties;

PFN_vkCreateDevice                              qvkCreateDevice;
PFN_vkDestroyInstance                           qvkDestroyInstance;
PFN_vkEnumerateDeviceExtensionProperties        qvkEnumerateDeviceExtensionProperties;
PFN_vkEnumeratePhysicalDevices                  qvkEnumeratePhysicalDevices;
PFN_vkGetDeviceProcAddr                         qvkGetDeviceProcAddr;
PFN_vkGetPhysicalDeviceFeatures                 qvkGetPhysicalDeviceFeatures;
PFN_vkGetPhysicalDeviceFormatProperties         qvkGetPhysicalDeviceFormatProperties;
PFN_vkGetPhysicalDeviceMemoryProperties         qvkGetPhysicalDeviceMemoryProperties;
PFN_vkGetPhysicalDeviceProperties               qvkGetPhysicalDeviceProperties;
PFN_vkGetPhysicalDeviceQueueFamilyProperties    qvkGetPhysicalDeviceQueueFamilyProperties;

PFN_vkDestroySurfaceKHR                         qvkDestroySurfaceKHR;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR   qvkGetPhysicalDeviceSurfaceCapabilitiesKHR;
PFN_vkGetPhysicalDeviceSurfaceFormatsKHR        qvkGetPhysicalDeviceSurfaceFormatsKHR;
PFN_vkGetPhysicalDeviceSurfacePresentModesKHR   qvkGetPhysicalDeviceSurfacePresentModesKHR;
PFN_vkGetPhysicalDeviceSurfaceSupportKHR        qvkGetPhysicalDeviceSurfaceSupportKHR;

#ifndef NDEBUG
PFN_vkCreateDebugReportCallbackEXT              qvkCreateDebugReportCallbackEXT;
PFN_vkDestroyDebugReportCallbackEXT             qvkDestroyDebugReportCallbackEXT;
#endif

PFN_vkAllocateCommandBuffers                    qvkAllocateCommandBuffers;
PFN_vkAllocateDescriptorSets                    qvkAllocateDescriptorSets;
PFN_vkAllocateMemory                            qvkAllocateMemory;
PFN_vkBeginCommandBuffer                        qvkBeginCommandBuffer;
PFN_vkBindBufferMemory                          qvkBindBufferMemory;
PFN_vkBindImageMemory                           qvkBindImageMemory;
PFN_vkCmdBeginRenderPass                        qvkCmdBeginRenderPass;
PFN_vkCmdBindDescriptorSets                     qvkCmdBindDescriptorSets;
PFN_vkCmdBindIndexBuffer                        qvkCmdBindIndexBuffer;
PFN_vkCmdBindPipeline                           qvkCmdBindPipeline;
PFN_vkCmdBindVertexBuffers                      qvkCmdBindVertexBuffers;
PFN_vkCmdBeginQuery                              qvkCmdBeginQuery;
PFN_vkCmdEndQuery                                qvkCmdEndQuery;
PFN_vkCmdResetQueryPool                          qvkCmdResetQueryPool;
PFN_vkCmdWriteTimestamp                          qvkCmdWriteTimestamp;
PFN_vkCmdBlitImage                              qvkCmdBlitImage;
PFN_vkCmdClearAttachments                       qvkCmdClearAttachments;
PFN_vkCmdClearColorImage                        qvkCmdClearColorImage;
PFN_vkCmdCopyBuffer                             qvkCmdCopyBuffer;
PFN_vkCmdCopyBufferToImage                      qvkCmdCopyBufferToImage;
PFN_vkCmdCopyImage                              qvkCmdCopyImage;
PFN_vkCmdCopyImageToBuffer                      qvkCmdCopyImageToBuffer;
PFN_vkCmdDispatch                               qvkCmdDispatch;
PFN_vkCmdDraw                                   qvkCmdDraw;
PFN_vkCmdDrawIndexed                            qvkCmdDrawIndexed;
PFN_vkCmdDrawIndexedIndirect                    qvkCmdDrawIndexedIndirect;
PFN_vkCmdEndRenderPass                          qvkCmdEndRenderPass;
PFN_vkCmdPipelineBarrier                        qvkCmdPipelineBarrier;
PFN_vkCmdPushConstants                          qvkCmdPushConstants;
PFN_vkCmdSetDepthBias                           qvkCmdSetDepthBias;
PFN_vkCmdSetScissor                             qvkCmdSetScissor;
PFN_vkCmdSetViewport                            qvkCmdSetViewport;
PFN_vkCreateBuffer                              qvkCreateBuffer;
PFN_vkCreateCommandPool                         qvkCreateCommandPool;
PFN_vkCreateComputePipelines                    qvkCreateComputePipelines;
PFN_vkCreateDescriptorPool                      qvkCreateDescriptorPool;
PFN_vkCreateDescriptorSetLayout                 qvkCreateDescriptorSetLayout;
PFN_vkCreateFence                               qvkCreateFence;
PFN_vkCreateFramebuffer                         qvkCreateFramebuffer;
PFN_vkCreateGraphicsPipelines                   qvkCreateGraphicsPipelines;
PFN_vkCreateImage                               qvkCreateImage;
PFN_vkCreateImageView                           qvkCreateImageView;
PFN_vkCreatePipelineLayout                      qvkCreatePipelineLayout;
PFN_vkCreatePipelineCache                       qvkCreatePipelineCache;
PFN_vkGetPipelineCacheData                      qvkGetPipelineCacheData;
PFN_vkCreateRenderPass                          qvkCreateRenderPass;
PFN_vkCreateSampler                             qvkCreateSampler;
PFN_vkCreateSemaphore                           qvkCreateSemaphore;
PFN_vkCreateShaderModule                        qvkCreateShaderModule;
PFN_vkCreateQueryPool                            qvkCreateQueryPool;
PFN_vkDestroyQueryPool                           qvkDestroyQueryPool;
PFN_vkGetQueryPoolResults                        qvkGetQueryPoolResults;
PFN_vkDestroyBuffer                             qvkDestroyBuffer;
PFN_vkDestroyCommandPool                        qvkDestroyCommandPool;
PFN_vkDestroyDescriptorPool                     qvkDestroyDescriptorPool;
PFN_vkDestroyDescriptorSetLayout                qvkDestroyDescriptorSetLayout;
PFN_vkDestroyDevice                             qvkDestroyDevice;
PFN_vkDestroyFence                              qvkDestroyFence;
PFN_vkDestroyFramebuffer                        qvkDestroyFramebuffer;
PFN_vkDestroyImage                              qvkDestroyImage;
PFN_vkDestroyImageView                          qvkDestroyImageView;
PFN_vkDestroyPipeline                           qvkDestroyPipeline;
PFN_vkDestroyPipelineLayout                     qvkDestroyPipelineLayout;
PFN_vkDestroyPipelineCache                      qvkDestroyPipelineCache;
PFN_vkDestroyRenderPass                         qvkDestroyRenderPass;
PFN_vkDestroySampler                            qvkDestroySampler;
PFN_vkDestroySemaphore                          qvkDestroySemaphore;
PFN_vkDestroyShaderModule                       qvkDestroyShaderModule;
PFN_vkDeviceWaitIdle                            qvkDeviceWaitIdle;
PFN_vkEndCommandBuffer                          qvkEndCommandBuffer;
PFN_vkFreeCommandBuffers                        qvkFreeCommandBuffers;
PFN_vkFreeDescriptorSets                        qvkFreeDescriptorSets;
PFN_vkFreeMemory                                qvkFreeMemory;
PFN_vkGetBufferMemoryRequirements               qvkGetBufferMemoryRequirements;
PFN_vkGetDeviceQueue                            qvkGetDeviceQueue;
PFN_vkGetImageMemoryRequirements                qvkGetImageMemoryRequirements;
PFN_vkGetImageSubresourceLayout                 qvkGetImageSubresourceLayout;
PFN_vkMapMemory                                 qvkMapMemory;
PFN_vkUnmapMemory                               qvkUnmapMemory;
PFN_vkInvalidateMappedMemoryRanges              qvkInvalidateMappedMemoryRanges;
PFN_vkQueueSubmit                               qvkQueueSubmit;
PFN_vkQueueWaitIdle                             qvkQueueWaitIdle;
PFN_vkResetDescriptorPool                       qvkResetDescriptorPool;
PFN_vkResetFences                               qvkResetFences;
PFN_vkUpdateDescriptorSets                      qvkUpdateDescriptorSets;
PFN_vkWaitForFences                             qvkWaitForFences;
PFN_vkAcquireNextImageKHR                       qvkAcquireNextImageKHR;
PFN_vkCreateSwapchainKHR                        qvkCreateSwapchainKHR;
PFN_vkDestroySwapchainKHR                       qvkDestroySwapchainKHR;
PFN_vkGetSwapchainImagesKHR                     qvkGetSwapchainImagesKHR;
PFN_vkQueuePresentKHR                           qvkQueuePresentKHR;


#ifndef NDEBUG

static VKAPI_ATTR VkBool32 VKAPI_CALL vk_DebugCallback(
		VkDebugReportFlagsEXT flags, VkDebugReportObjectTypeEXT object_type,
		uint64_t object, size_t location, int32_t message_code,
		const char *layer_prefix, const char *message, void *user_data ) {
	(void)flags; (void)object_type; (void)object; (void)location;
	(void)message_code; (void)layer_prefix; (void)user_data;
	ri.Printf( PRINT_WARNING, "%s\n", message );
	return VK_FALSE;
}

static void vk_createDebugCallback( PFN_vkDebugReportCallbackEXT qvkDebugCB ) {
	VkDebugReportCallbackCreateInfoEXT desc;
	desc.sType = VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT;
	desc.pNext = NULL;
	desc.flags = VK_DEBUG_REPORT_WARNING_BIT_EXT |
				 VK_DEBUG_REPORT_PERFORMANCE_WARNING_BIT_EXT |
				 VK_DEBUG_REPORT_ERROR_BIT_EXT;
	desc.pfnCallback = qvkDebugCB;
	desc.pUserData = NULL;

	VK_CHECK( qvkCreateDebugReportCallbackEXT( vk.instance, &desc, NULL, &vk.h_debugCB ) );
}

// VK_LAYER_KHRONOS_validation is only present with the Vulkan SDK installed; check before requesting it.
static qboolean vk_validationLayerAvailable( const char *layer_name ) {
	uint32_t count = 0;
	uint32_t i;
	VkLayerProperties *layers;
	qboolean found = qfalse;

	qvkEnumerateInstanceLayerProperties( &count, NULL );
	if ( count == 0 ) {
		return qfalse;
	}

	layers = (VkLayerProperties *) malloc( sizeof( VkLayerProperties ) * count );
	qvkEnumerateInstanceLayerProperties( &count, layers );

	for ( i = 0; i < count; i++ ) {
		if ( !strcmp( layers[i].layerName, layer_name ) ) {
			found = qtrue;
			break;
		}
	}

	free( layers );
	return found;
}

#endif // !NDEBUG


// vkEnumerateInstanceVersion is itself a 1.1+ loader entrypoint -- a pure-1.0 loader simply won't
// resolve it, which is how a 1.0-only system is told apart from one that just reports 1.1/1.2/etc.
// Called after vk_getInstanceProcAddrImpl() so qvkGetInstanceProcAddr is already valid.
static uint32_t vk_queryInstanceVersion( void ) {
	PFN_vkEnumerateInstanceVersion qvkEnumerateInstanceVersion =
		(PFN_vkEnumerateInstanceVersion) qvkGetInstanceProcAddr( NULL, "vkEnumerateInstanceVersion" );
	uint32_t version = VK_API_VERSION_1_0;

	if ( qvkEnumerateInstanceVersion != NULL ) {
		VK_CHECK( qvkEnumerateInstanceVersion( &version ) );
	}
	return version;
}

static void vk_createInstance( void ) {
	ri.Printf( PRINT_ALL, " Creating instance: vk.instance\n" );

	// 1.2 is as high as this renderer has any actual use for right now (it's the version the
	// future bindless-texture work needs, see docs/vulkan-renderer-roadmap.md) -- request the
	// lesser of that and whatever the loader actually reports, so this never asks for a version
	// the loader doesn't have.
	vk.instanceVersion = vk_queryInstanceVersion();
	if ( vk.instanceVersion > VK_API_VERSION_1_2 ) {
		vk.instanceVersion = VK_API_VERSION_1_2;
	}
	ri.Printf( PRINT_ALL, " Instance API version requested: %d.%d.%d\n",
		VK_VERSION_MAJOR( vk.instanceVersion ), VK_VERSION_MINOR( vk.instanceVersion ), VK_VERSION_PATCH( vk.instanceVersion ) );

	VkApplicationInfo appInfo;
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pNext = NULL;
	appInfo.pApplicationName = "Wolf-Tech";
	appInfo.applicationVersion = VK_MAKE_VERSION( 1, 0, 0 );
	appInfo.pEngineName = "Wolf-Tech";
	appInfo.engineVersion = VK_MAKE_VERSION( 1, 0, 0 );
	appInfo.apiVersion = vk.instanceVersion;

	VkInstanceCreateInfo instanceCreateInfo;
	instanceCreateInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	instanceCreateInfo.pNext = NULL;
	instanceCreateInfo.flags = 0;
	instanceCreateInfo.pApplicationInfo = &appInfo;

	// Enable every advertised instance extension -- safe since the driver/loader advertises them.
	uint32_t nInsExt = 0;
	VK_CHECK( qvkEnumerateInstanceExtensionProperties( NULL, &nInsExt, NULL ) );

	VkExtensionProperties *pInsExt = (VkExtensionProperties *) malloc( sizeof( VkExtensionProperties ) * nInsExt );
	const char **ppInstanceExt = (const char **) malloc( sizeof( char * ) * nInsExt );

	VK_CHECK( qvkEnumerateInstanceExtensionProperties( NULL, &nInsExt, pInsExt ) );

	ri.Printf( PRINT_ALL, "--- Total %d instance extensions. ---\n", nInsExt );

	uint32_t i;
	for ( i = 0; i < nInsExt; i++ ) {
		ppInstanceExt[i] = pInsExt[i].extensionName;
	}

	instanceCreateInfo.enabledExtensionCount = nInsExt;
	instanceCreateInfo.ppEnabledExtensionNames = ppInstanceExt;

#ifndef NDEBUG
	static const char *const validation_layer_name = "VK_LAYER_KHRONOS_validation";
	if ( vk_validationLayerAvailable( validation_layer_name ) ) {
		ri.Printf( PRINT_ALL, "Using VK_LAYER_KHRONOS_validation\n" );
		instanceCreateInfo.enabledLayerCount = 1;
		instanceCreateInfo.ppEnabledLayerNames = &validation_layer_name;
	} else {
		ri.Printf( PRINT_ALL, "VK_LAYER_KHRONOS_validation not found (Vulkan SDK not installed?), skipping\n" );
		instanceCreateInfo.enabledLayerCount = 0;
		instanceCreateInfo.ppEnabledLayerNames = NULL;
	}
#else
	instanceCreateInfo.enabledLayerCount = 0;
	instanceCreateInfo.ppEnabledLayerNames = NULL;
#endif

	VkResult e = qvkCreateInstance( &instanceCreateInfo, NULL, &vk.instance );
	if ( e == VK_SUCCESS ) {
		ri.Printf( PRINT_ALL, "--- Vulkan create instance success! ---\n\n" );
	} else if ( e == VK_ERROR_INCOMPATIBLE_DRIVER ) {
		ri.Error( ERR_FATAL, "The requested version of Vulkan is not supported by the driver." );
	} else if ( e == VK_ERROR_EXTENSION_NOT_PRESENT ) {
		ri.Error( ERR_FATAL, "Cannot find a specified extension library." );
	} else {
		ri.Error( ERR_FATAL, "%d, returned by qvkCreateInstance.", e );
	}

	free( ppInstanceExt );
	free( pInsExt );
}


static void vk_loadGlobalFunctions( void ) {
	ri.Printf( PRINT_ALL, " Loading vulkan instance functions \n" );

	vk_getInstanceProcAddrImpl();

	#define INIT_INSTANCE_FUNCTION(func)                                \
	q##func = (PFN_ ## func)qvkGetInstanceProcAddr(vk.instance, #func); \
	if (q##func == NULL) {                                              \
		ri.Error(ERR_FATAL, "Failed to find entrypoint %s", #func);     \
	}

	INIT_INSTANCE_FUNCTION( vkCreateInstance )
	INIT_INSTANCE_FUNCTION( vkEnumerateInstanceExtensionProperties )
	INIT_INSTANCE_FUNCTION( vkEnumerateInstanceLayerProperties )

	// Get instance level functions.
	vk_createInstance();

	INIT_INSTANCE_FUNCTION( vkCreateDevice )
	INIT_INSTANCE_FUNCTION( vkDestroyInstance )
	INIT_INSTANCE_FUNCTION( vkDestroySurfaceKHR )
	INIT_INSTANCE_FUNCTION( vkEnumerateDeviceExtensionProperties )
	INIT_INSTANCE_FUNCTION( vkEnumeratePhysicalDevices )
	INIT_INSTANCE_FUNCTION( vkGetDeviceProcAddr )

	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceFeatures )
	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceProperties )
	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceFormatProperties )
	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceMemoryProperties )
	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceQueueFamilyProperties )

	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceSurfaceCapabilitiesKHR )
	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceSurfaceFormatsKHR )
	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceSurfacePresentModesKHR )
	INIT_INSTANCE_FUNCTION( vkGetPhysicalDeviceSurfaceSupportKHR )

#ifndef NDEBUG
	if ( vk_validationLayerAvailable( "VK_LAYER_KHRONOS_validation" ) ) {
		INIT_INSTANCE_FUNCTION( vkCreateDebugReportCallbackEXT )
		INIT_INSTANCE_FUNCTION( vkDestroyDebugReportCallbackEXT )
	}
#endif

	#undef INIT_INSTANCE_FUNCTION

	qvkGetPhysicalDeviceFeatures2 = (PFN_vkGetPhysicalDeviceFeatures2)
		qvkGetInstanceProcAddr( vk.instance, "vkGetPhysicalDeviceFeatures2" );
	qvkGetPhysicalDeviceProperties2 = (PFN_vkGetPhysicalDeviceProperties2)
		qvkGetInstanceProcAddr( vk.instance, "vkGetPhysicalDeviceProperties2" );

	ri.Printf( PRINT_ALL, " Init global functions done. \n" );
}


static void vk_selectPhysicalDevice( void ) {
	uint32_t gpu_count = 0;
	qvkEnumeratePhysicalDevices( vk.instance, &gpu_count, NULL );

	if ( gpu_count <= 0 ) {
		ri.Error( ERR_FATAL, "Vulkan: no physical device found" );
	}

	VkPhysicalDevice *pPhyDev = (VkPhysicalDevice *) malloc( sizeof( VkPhysicalDevice ) * gpu_count );

	// TODO: multi graphics card selection support.
	VK_CHECK( qvkEnumeratePhysicalDevices( vk.instance, &gpu_count, pPhyDev ) );
	// Just grab the first physical device for now.
	vk.physical_device = pPhyDev[0];

	free( pPhyDev );

	ri.Printf( PRINT_ALL, " Total %d graphics card, the first one is chosen. \n", gpu_count );

	qvkGetPhysicalDeviceMemoryProperties( vk.physical_device, &vk.devMemProperties );
	qvkGetPhysicalDeviceProperties( vk.physical_device, &vk.deviceProperties );
}


static void vk_selectSurfaceFormat( void ) {
	uint32_t nSurfmt;

	VK_CHECK( qvkGetPhysicalDeviceSurfaceFormatsKHR( vk.physical_device, vk.surface, &nSurfmt, NULL ) );
	if ( nSurfmt == 0 ) {
		ri.Error( ERR_FATAL, "Vulkan: no surface formats supported" );
	}

	VkSurfaceFormatKHR *pSurfFmts = (VkSurfaceFormatKHR *) malloc( nSurfmt * sizeof( VkSurfaceFormatKHR ) );
	VK_CHECK( qvkGetPhysicalDeviceSurfaceFormatsKHR( vk.physical_device, vk.surface, &nSurfmt, pSurfFmts ) );

	if ( ( nSurfmt == 1 ) && ( pSurfFmts[0].format == VK_FORMAT_UNDEFINED ) ) {
		// special case that means we can choose any format
		vk.surface_format.format = VK_FORMAT_B8G8R8A8_UNORM;
		vk.surface_format.colorSpace = VK_COLORSPACE_SRGB_NONLINEAR_KHR;
	} else {
		uint32_t i;
		for ( i = 0; i < nSurfmt; i++ ) {
			if ( ( pSurfFmts[i].format == VK_FORMAT_B8G8R8A8_UNORM ) &&
				 ( pSurfFmts[i].colorSpace == VK_COLORSPACE_SRGB_NONLINEAR_KHR ) ) {
				vk.surface_format = pSurfFmts[i];
				break;
			}
		}
		if ( i == nSurfmt ) {
			vk.surface_format = pSurfFmts[0];
		}
	}

	ri.Printf( PRINT_ALL, " Surface format: %d, colorSpace: %d\n", vk.surface_format.format, vk.surface_format.colorSpace );

	free( pSurfFmts );

	VK_CHECK( qvkGetPhysicalDeviceSurfaceCapabilitiesKHR( vk.physical_device, vk.surface, &vk.surface_caps ) );

	if ( ( vk.surface_caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) == 0 ) {
		ri.Error( ERR_FATAL, "VK_IMAGE_USAGE_TRANSFER_DST_BIT is not supported by your GPU." );
	}
}


static void vk_selectQueueFamilyForPresentation( void ) {
	uint32_t nQueueFam;
	qvkGetPhysicalDeviceQueueFamilyProperties( vk.physical_device, &nQueueFam, NULL );

	if ( nQueueFam == 0 ) {
		ri.Error( ERR_FATAL, "Vulkan: no queue families found" );
	}

	VkQueueFamilyProperties *pQueueFamilies = (VkQueueFamilyProperties *) malloc( nQueueFam * sizeof( VkQueueFamilyProperties ) );
	qvkGetPhysicalDeviceQueueFamilyProperties( vk.physical_device, &nQueueFam, pQueueFamilies );

	vk.queue_family_index = (uint32_t)-1;

	uint32_t i;
	for ( i = 0; i < nQueueFam; ++i ) {
		VkBool32 presentation_supported = VK_FALSE;
		VK_CHECK( qvkGetPhysicalDeviceSurfaceSupportKHR( vk.physical_device, i, vk.surface, &presentation_supported ) );

		if ( presentation_supported && ( pQueueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT ) != 0 ) {
			vk.queue_family_index = i;
			ri.Printf( PRINT_ALL, " Queue family for presentation selected: %d\n", vk.queue_family_index );
			break;
		}
	}

	free( pQueueFamilies );

	if ( vk.queue_family_index == (uint32_t)-1 ) {
		ri.Error( ERR_FATAL, "Vulkan: failed to find queue family" );
	}
}


static void vk_createLogicalDevice( void ) {
	const char *enabledExtensions[4];
	uint32_t numEnabledExtensions = 0;
	uint32_t nDevExts = 0;
	VkBool32 swapchainExtFound = VK_FALSE;
	VkBool32 deviceFaultExtFound = VK_FALSE;
	VkBool32 renderPass2ExtFound = VK_FALSE;
	VkBool32 depthStencilResolveExtFound = VK_FALSE;
	VkPhysicalDeviceFaultFeaturesEXT faultFeatures;
	qboolean enableDeviceFault = qfalse;
	qboolean depthResolveCore12 = qfalse;
	qboolean depthResolveViaExt = qfalse;
	void *pNextChain = NULL;

	qvkEnumerateDeviceExtensionProperties( vk.physical_device, NULL, &nDevExts, NULL );

	VkExtensionProperties *pDeviceExt = (VkExtensionProperties *) malloc( sizeof( VkExtensionProperties ) * nDevExts );
	qvkEnumerateDeviceExtensionProperties( vk.physical_device, NULL, &nDevExts, pDeviceExt );

	uint32_t j;
	for ( j = 0; j < nDevExts; j++ ) {
		if ( !strcmp( VK_KHR_SWAPCHAIN_EXTENSION_NAME, pDeviceExt[j].extensionName ) ) {
			swapchainExtFound = VK_TRUE;
		} else if ( !strcmp( VK_EXT_DEVICE_FAULT_EXTENSION_NAME, pDeviceExt[j].extensionName ) ) {
			deviceFaultExtFound = VK_TRUE;
		} else if ( !strcmp( VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME, pDeviceExt[j].extensionName ) ) {
			renderPass2ExtFound = VK_TRUE;
		} else if ( !strcmp( VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME, pDeviceExt[j].extensionName ) ) {
			depthStencilResolveExtFound = VK_TRUE;
		}
	}
	free( pDeviceExt );

	if ( !swapchainExtFound ) {
		ri.Error( ERR_FATAL, "VK_KHR_SWAPCHAIN_EXTENSION_NAME is not available" );
	}
	enabledExtensions[numEnabledExtensions++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;

	depthResolveCore12 = ( vk.instanceVersion >= VK_API_VERSION_1_2 && vk.deviceProperties.apiVersion >= VK_API_VERSION_1_2 ) ? qtrue : qfalse;
	depthResolveViaExt = ( renderPass2ExtFound && depthStencilResolveExtFound ) ? qtrue : qfalse;
	if ( !depthResolveCore12 && depthResolveViaExt ) {
		enabledExtensions[numEnabledExtensions++] = VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME;
		enabledExtensions[numEnabledExtensions++] = VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME;
	}
	vk.depthResolveSupported = ( depthResolveCore12 || depthResolveViaExt ) ? qtrue : qfalse;

	memset( &faultFeatures, 0, sizeof( faultFeatures ) );
	if ( deviceFaultExtFound && qvkGetPhysicalDeviceFeatures2 != NULL ) {
		VkPhysicalDeviceFeatures2 features2;

		faultFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT;
		memset( &features2, 0, sizeof( features2 ) );
		features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		features2.pNext = &faultFeatures;
		qvkGetPhysicalDeviceFeatures2( vk.physical_device, &features2 );

		if ( faultFeatures.deviceFault ) {
			enableDeviceFault = qtrue;
			faultFeatures.deviceFaultVendorBinary = VK_FALSE;
			enabledExtensions[numEnabledExtensions++] = VK_EXT_DEVICE_FAULT_EXTENSION_NAME;
		}
	}
	vk.deviceFault = enableDeviceFault ? qtrue : qfalse;
	ri.Printf( PRINT_ALL, " Vulkan: device fault reports %s\n", vk.deviceFault ? "on" : "off" );

	const float priority = 1.0f;
	VkDeviceQueueCreateInfo queue_desc;
	queue_desc.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queue_desc.pNext = NULL;
	queue_desc.flags = 0;
	queue_desc.queueFamilyIndex = vk.queue_family_index;
	queue_desc.queueCount = 1;
	queue_desc.pQueuePriorities = &priority;

	qvkGetPhysicalDeviceFeatures( vk.physical_device, &vk.features );

	VkPhysicalDeviceVulkan12Features enableFeatures12;
	cvar_t *r_vkBindless = ri.Cvar_Get( "r_vkBindless", "1", CVAR_ARCHIVE | CVAR_LATCH );

	vk.bindless = qfalse;
	if ( r_vkBindless->integer && vk.instanceVersion >= VK_API_VERSION_1_2 &&
			qvkGetPhysicalDeviceFeatures2 != NULL && qvkGetPhysicalDeviceProperties2 != NULL ) {
		VkPhysicalDeviceVulkan12Features features12;
		VkPhysicalDeviceFeatures2 features2;
		VkPhysicalDeviceVulkan12Properties props12;
		VkPhysicalDeviceProperties2 props2;

		memset( &features12, 0, sizeof( features12 ) );
		features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
		features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		features2.pNext = &features12;
		qvkGetPhysicalDeviceFeatures2( vk.physical_device, &features2 );

		memset( &props12, 0, sizeof( props12 ) );
		props12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
		props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		props2.pNext = &props12;
		qvkGetPhysicalDeviceProperties2( vk.physical_device, &props2 );

		if ( features12.descriptorIndexing && features12.shaderSampledImageArrayNonUniformIndexing &&
				features12.descriptorBindingPartiallyBound && features12.descriptorBindingSampledImageUpdateAfterBind &&
				props12.maxPerStageDescriptorUpdateAfterBindSampledImages >= VK_BINDLESS_MAX_IMAGES &&
				props12.maxDescriptorSetUpdateAfterBindSampledImages >= VK_BINDLESS_MAX_IMAGES &&
				props12.maxPerStageDescriptorUpdateAfterBindSamplers >= VK_BINDLESS_NUM_SAMPLERS &&
				props12.maxDescriptorSetUpdateAfterBindSamplers >= VK_BINDLESS_NUM_SAMPLERS ) {
			vk.bindless = qtrue;
		}
	}
	ri.Printf( PRINT_ALL, " Vulkan: bindless textures %s\n", vk.bindless ? "on" : "off" );

	VkDeviceCreateInfo device_desc;
	device_desc.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	device_desc.pNext = NULL;
	device_desc.flags = 0;
	device_desc.queueCreateInfoCount = 1;
	device_desc.pQueueCreateInfos = &queue_desc;
	device_desc.enabledLayerCount = 0;
	device_desc.ppEnabledLayerNames = NULL;
	device_desc.enabledExtensionCount = numEnabledExtensions;
	device_desc.ppEnabledExtensionNames = enabledExtensions;
	device_desc.pEnabledFeatures = &vk.features;

	if ( vk.bindless ) {
		memset( &enableFeatures12, 0, sizeof( enableFeatures12 ) );
		enableFeatures12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
		enableFeatures12.descriptorIndexing = VK_TRUE;
		enableFeatures12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
		enableFeatures12.descriptorBindingPartiallyBound = VK_TRUE;
		enableFeatures12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
		enableFeatures12.pNext = pNextChain;
		pNextChain = &enableFeatures12;
	}

	if ( enableDeviceFault ) {
		faultFeatures.pNext = pNextChain;
		pNextChain = &faultFeatures;
	}

	device_desc.pNext = pNextChain;

	ri.Printf( PRINT_ALL, " Create logical device: vk.device \n" );
	VK_CHECK( qvkCreateDevice( vk.physical_device, &device_desc, NULL, &vk.device ) );

	qvkGetDeviceFaultInfoEXT = vk.deviceFault ?
		(PFN_vkGetDeviceFaultInfoEXT)qvkGetDeviceProcAddr( vk.device, "vkGetDeviceFaultInfoEXT" ) : NULL;

	qvkCreateRenderPass2 = NULL;
	if ( vk.depthResolveSupported ) {
		qvkCreateRenderPass2 = (PFN_vkCreateRenderPass2)qvkGetDeviceProcAddr( vk.device, "vkCreateRenderPass2" );
		if ( !qvkCreateRenderPass2 ) {
			qvkCreateRenderPass2 = (PFN_vkCreateRenderPass2)qvkGetDeviceProcAddr( vk.device, "vkCreateRenderPass2KHR" );
		}
	}
	vk.depthResolveSupported = ( vk.depthResolveSupported && qvkCreateRenderPass2 != NULL ) ? qtrue : qfalse;
}

static void vk_reportDriverInfo( void ) {
	VkPhysicalDeviceProperties props;
	VkPhysicalDeviceDriverProperties driverProps;
	qboolean haveDriverProps = qfalse;
	char rendererStr[MAX_STRING_CHARS];
	char vendorStr[MAX_STRING_CHARS];
	char versionStr[MAX_STRING_CHARS];

	qvkGetPhysicalDeviceProperties( vk.physical_device, &props );

	memset( &driverProps, 0, sizeof( driverProps ) );
	if ( vk.instanceVersion >= VK_API_VERSION_1_2 && props.apiVersion >= VK_API_VERSION_1_2 && qvkGetPhysicalDeviceProperties2 != NULL ) {
		VkPhysicalDeviceProperties2 props2;

		driverProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
		memset( &props2, 0, sizeof( props2 ) );
		props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		props2.pNext = &driverProps;
		qvkGetPhysicalDeviceProperties2( vk.physical_device, &props2 );
		haveDriverProps = ( driverProps.driverName[0] != '\0' ) ? qtrue : qfalse;
	}

	Q_strncpyz( rendererStr, props.deviceName, sizeof( rendererStr ) );
	Com_sprintf( versionStr, sizeof( versionStr ), "API: %d.%d.%d",
		(int)VK_VERSION_MAJOR( props.apiVersion ), (int)VK_VERSION_MINOR( props.apiVersion ), (int)VK_VERSION_PATCH( props.apiVersion ) );

	if ( haveDriverProps ) {
		Q_strncpyz( vendorStr, driverProps.driverName, sizeof( vendorStr ) );
		Q_strcat( versionStr, sizeof( versionStr ), va( " Driver: %s", driverProps.driverInfo ) );
	} else {
		Com_sprintf( vendorStr, sizeof( vendorStr ), "Unknown (0x%04X)", props.vendorID );
		Q_strcat( versionStr, sizeof( versionStr ), va( " Driver: 0x%08X", props.driverVersion ) );
	}

	ri.Printf( PRINT_ALL, " Vulkan: GPU %s, driver %s, %s\n", rendererStr, vendorStr, versionStr );
	R_SetGlConfigDriverInfo( rendererStr, vendorStr, versionStr );
}


static void vk_loadDeviceFunctions( void ) {
	ri.Printf( PRINT_ALL, " Loading device level function. \n" );

	#define INIT_DEVICE_FUNCTION(func)                              \
	q##func = (PFN_ ## func)qvkGetDeviceProcAddr(vk.device, #func); \
	if (q##func == NULL) {                                          \
		ri.Error(ERR_FATAL, "Failed to find entrypoint %s", #func); \
	}

	INIT_DEVICE_FUNCTION( vkAllocateCommandBuffers )
	INIT_DEVICE_FUNCTION( vkAllocateDescriptorSets )
	INIT_DEVICE_FUNCTION( vkAllocateMemory )
	INIT_DEVICE_FUNCTION( vkBeginCommandBuffer )
	INIT_DEVICE_FUNCTION( vkBindBufferMemory )
	INIT_DEVICE_FUNCTION( vkBindImageMemory )
	INIT_DEVICE_FUNCTION( vkCmdBeginRenderPass )
	INIT_DEVICE_FUNCTION( vkCmdBindDescriptorSets )
	INIT_DEVICE_FUNCTION( vkCmdBindIndexBuffer )
	INIT_DEVICE_FUNCTION( vkCmdBindPipeline )
	INIT_DEVICE_FUNCTION( vkCmdBindVertexBuffers )
	INIT_DEVICE_FUNCTION( vkCmdBlitImage )
	INIT_DEVICE_FUNCTION( vkCmdClearAttachments )
	INIT_DEVICE_FUNCTION( vkCmdClearColorImage )
	INIT_DEVICE_FUNCTION( vkCmdCopyBuffer )
	INIT_DEVICE_FUNCTION( vkCmdCopyBufferToImage )
	INIT_DEVICE_FUNCTION( vkCmdCopyImage )
	INIT_DEVICE_FUNCTION( vkCmdCopyImageToBuffer )
	INIT_DEVICE_FUNCTION( vkCmdDispatch )
	INIT_DEVICE_FUNCTION( vkCmdDraw )
	INIT_DEVICE_FUNCTION( vkCmdDrawIndexed )
	INIT_DEVICE_FUNCTION( vkCmdDrawIndexedIndirect )
	INIT_DEVICE_FUNCTION( vkCmdEndRenderPass )
	INIT_DEVICE_FUNCTION( vkCmdPipelineBarrier )
	INIT_DEVICE_FUNCTION( vkCmdPushConstants )
	INIT_DEVICE_FUNCTION( vkCmdSetDepthBias )
	INIT_DEVICE_FUNCTION( vkCmdSetScissor )
	INIT_DEVICE_FUNCTION( vkCmdSetViewport )
	INIT_DEVICE_FUNCTION( vkCmdBeginQuery )
	INIT_DEVICE_FUNCTION( vkCmdEndQuery )
	INIT_DEVICE_FUNCTION( vkCmdResetQueryPool )
	INIT_DEVICE_FUNCTION( vkCmdWriteTimestamp )
	INIT_DEVICE_FUNCTION( vkCreateBuffer )
	INIT_DEVICE_FUNCTION( vkCreateCommandPool )
	INIT_DEVICE_FUNCTION( vkCreateComputePipelines )
	INIT_DEVICE_FUNCTION( vkCreateDescriptorPool )
	INIT_DEVICE_FUNCTION( vkCreateDescriptorSetLayout )
	INIT_DEVICE_FUNCTION( vkCreateFence )
	INIT_DEVICE_FUNCTION( vkCreateFramebuffer )
	INIT_DEVICE_FUNCTION( vkCreateGraphicsPipelines )
	INIT_DEVICE_FUNCTION( vkCreateImage )
	INIT_DEVICE_FUNCTION( vkCreateImageView )
	INIT_DEVICE_FUNCTION( vkCreatePipelineLayout )
	INIT_DEVICE_FUNCTION( vkCreatePipelineCache )
	INIT_DEVICE_FUNCTION( vkGetPipelineCacheData )
	INIT_DEVICE_FUNCTION( vkCreateRenderPass )
	INIT_DEVICE_FUNCTION( vkCreateSampler )
	INIT_DEVICE_FUNCTION( vkCreateSemaphore )
	INIT_DEVICE_FUNCTION( vkCreateShaderModule )
	INIT_DEVICE_FUNCTION( vkDestroyBuffer )
	INIT_DEVICE_FUNCTION( vkDestroyCommandPool )
	INIT_DEVICE_FUNCTION( vkDestroyDescriptorPool )
	INIT_DEVICE_FUNCTION( vkDestroyDescriptorSetLayout )
	INIT_DEVICE_FUNCTION( vkDestroyDevice )
	INIT_DEVICE_FUNCTION( vkDestroyFence )
	INIT_DEVICE_FUNCTION( vkDestroyFramebuffer )
	INIT_DEVICE_FUNCTION( vkDestroyImage )
	INIT_DEVICE_FUNCTION( vkDestroyImageView )
	INIT_DEVICE_FUNCTION( vkDestroyPipeline )
	INIT_DEVICE_FUNCTION( vkDestroyPipelineLayout )
	INIT_DEVICE_FUNCTION( vkDestroyPipelineCache )
	INIT_DEVICE_FUNCTION( vkDestroyRenderPass )
	INIT_DEVICE_FUNCTION( vkDestroySampler )
	INIT_DEVICE_FUNCTION( vkDestroySemaphore )
	INIT_DEVICE_FUNCTION( vkDestroyShaderModule )
	INIT_DEVICE_FUNCTION( vkDeviceWaitIdle )
	INIT_DEVICE_FUNCTION( vkEndCommandBuffer )
	INIT_DEVICE_FUNCTION( vkFreeCommandBuffers )
	INIT_DEVICE_FUNCTION( vkFreeDescriptorSets )
	INIT_DEVICE_FUNCTION( vkFreeMemory )
	INIT_DEVICE_FUNCTION( vkGetBufferMemoryRequirements )
	INIT_DEVICE_FUNCTION( vkGetDeviceQueue )
	INIT_DEVICE_FUNCTION( vkGetImageMemoryRequirements )
	INIT_DEVICE_FUNCTION( vkGetImageSubresourceLayout )
	INIT_DEVICE_FUNCTION( vkMapMemory )
	INIT_DEVICE_FUNCTION( vkUnmapMemory )
	INIT_DEVICE_FUNCTION( vkInvalidateMappedMemoryRanges )
	INIT_DEVICE_FUNCTION( vkQueueSubmit )
	INIT_DEVICE_FUNCTION( vkQueueWaitIdle )
	INIT_DEVICE_FUNCTION( vkResetDescriptorPool )
	INIT_DEVICE_FUNCTION( vkResetFences )
	INIT_DEVICE_FUNCTION( vkUpdateDescriptorSets )
	INIT_DEVICE_FUNCTION( vkWaitForFences )
	INIT_DEVICE_FUNCTION( vkCreateQueryPool )
	INIT_DEVICE_FUNCTION( vkDestroyQueryPool )
	INIT_DEVICE_FUNCTION( vkGetQueryPoolResults )

	INIT_DEVICE_FUNCTION( vkCreateSwapchainKHR )
	INIT_DEVICE_FUNCTION( vkDestroySwapchainKHR )
	INIT_DEVICE_FUNCTION( vkGetSwapchainImagesKHR )
	INIT_DEVICE_FUNCTION( vkAcquireNextImageKHR )
	INIT_DEVICE_FUNCTION( vkQueuePresentKHR )

	#undef INIT_DEVICE_FUNCTION
}


void vk_getProcAddress( void ) {
	vk_loadGlobalFunctions();

#ifndef NDEBUG
	if ( qvkCreateDebugReportCallbackEXT ) {
		vk_createDebugCallback( vk_DebugCallback );
	}
#endif

	// Surface must be created right after the instance -- it can influence presentation mode and device selection.
	vk_createSurfaceImpl();

	vk_selectPhysicalDevice();
	vk_selectSurfaceFormat();
	vk_selectQueueFamilyForPresentation();
	vk_createLogicalDevice();
	vk_reportDriverInfo();

	vk_loadDeviceFunctions();

	qvkGetDeviceQueue( vk.device, vk.queue_family_index, 0, &vk.queue );
}


void vk_clearProcAddress( void ) {
	ri.Printf( PRINT_ALL, " Destroy logical device: vk.device. \n" );
	qvkDestroyDevice( vk.device, NULL );

	ri.Printf( PRINT_ALL, " Destroy surface: vk.surface. \n" );
	qvkDestroySurfaceKHR( vk.instance, vk.surface, NULL );

#ifndef NDEBUG
	if ( qvkDestroyDebugReportCallbackEXT && vk.h_debugCB ) {
		qvkDestroyDebugReportCallbackEXT( vk.instance, vk.h_debugCB, NULL );
	}
#endif

	ri.Printf( PRINT_ALL, " Destroy instance: vk.instance. \n" );
	qvkDestroyInstance( vk.instance, NULL );
}


const char *cvtResToStr( VkResult result ) {
	switch ( result ) {
		case VK_SUCCESS: return "VK_SUCCESS";
		case VK_NOT_READY: return "VK_NOT_READY";
		case VK_TIMEOUT: return "VK_TIMEOUT";
		case VK_EVENT_SET: return "VK_EVENT_SET";
		case VK_EVENT_RESET: return "VK_EVENT_RESET";
		case VK_INCOMPLETE: return "VK_INCOMPLETE";
		case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
		case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
		case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
		case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
		case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
		case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
		case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
		case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
		case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
		case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
		case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
		case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
		case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
		case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
		case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
		case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
		case VK_ERROR_INCOMPATIBLE_DISPLAY_KHR: return "VK_ERROR_INCOMPATIBLE_DISPLAY_KHR";
		case VK_ERROR_VALIDATION_FAILED_EXT: return "VK_ERROR_VALIDATION_FAILED_EXT";
		default: return "UNKNOWN_ERROR";
	}
}

#define VK_LOST_SERIES_MSEC  60000
#define VK_LOST_MAX_RESTARTS 2

qboolean vk_restart_pending( void ) {
	return vk.restartPending;
}

void vk_log_device_fault( void ) {
	static const char *addressTypes[] = {
		"none", "invalid read", "invalid write", "invalid execute",
		"instruction pointer (unknown)", "instruction pointer (invalid)", "instruction pointer (fault)"
	};
	VkDeviceFaultCountsEXT counts;
	VkDeviceFaultInfoEXT info;
	VkDeviceFaultAddressInfoEXT *addresses = NULL;
	VkDeviceFaultVendorInfoEXT *vendors = NULL;
	VkResult result;
	uint32_t i;

	if ( !qvkGetDeviceFaultInfoEXT || vk.device == VK_NULL_HANDLE ) {
		return;
	}

	memset( &counts, 0, sizeof( counts ) );
	counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
	if ( qvkGetDeviceFaultInfoEXT( vk.device, &counts, NULL ) != VK_SUCCESS ) {
		return;
	}
	counts.vendorBinarySize = 0;

	if ( counts.addressInfoCount ) {
		addresses = calloc( counts.addressInfoCount, sizeof( *addresses ) );
	}
	if ( counts.vendorInfoCount ) {
		vendors = calloc( counts.vendorInfoCount, sizeof( *vendors ) );
	}
	if ( !addresses ) {
		counts.addressInfoCount = 0;
	}
	if ( !vendors ) {
		counts.vendorInfoCount = 0;
	}

	memset( &info, 0, sizeof( info ) );
	info.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
	info.pAddressInfos = addresses;
	info.pVendorInfos = vendors;
	result = qvkGetDeviceFaultInfoEXT( vk.device, &counts, &info );
	if ( result == VK_SUCCESS || result == VK_INCOMPLETE ) {
		ri.Printf( PRINT_ALL, "Vulkan: device fault: %s\n", info.description[0] ? info.description : "(no description)" );
		for ( i = 0; i < counts.addressInfoCount; i++ ) {
			ri.Printf( PRINT_ALL, "  %s at 0x%llx (precision 0x%llx)\n",
				( (unsigned)addresses[i].addressType < ARRAY_LEN( addressTypes ) ) ? addressTypes[addresses[i].addressType] : "unknown",
				(unsigned long long)addresses[i].reportedAddress, (unsigned long long)addresses[i].addressPrecision );
		}
		for ( i = 0; i < counts.vendorInfoCount; i++ ) {
			ri.Printf( PRINT_ALL, "  vendor fault: %s (code 0x%llx, data 0x%llx)\n", vendors[i].description,
				(unsigned long long)vendors[i].vendorFaultCode, (unsigned long long)vendors[i].vendorFaultData );
		}
	}
	free( addresses );
	free( vendors );
}

static void vk_request_restart( const char *error, const char *what ) {
	cvar_t *lostTime, *lostRestarts;
	int now, restarts;

	if ( vk.restartPending ) {
		return;
	}
	vk.restartPending = qtrue;

	lostTime = ri.Cvar_Get( "r_vkLostTime", "0", CVAR_ROM | CVAR_TEMP );
	lostRestarts = ri.Cvar_Get( "r_vkLostRestarts", "0", CVAR_ROM | CVAR_TEMP );
	now = ri.Milliseconds();
	restarts = ( now - lostTime->integer > VK_LOST_SERIES_MSEC ) ? 1 : lostRestarts->integer + 1;
	ri.Cvar_Set( "r_vkLostTime", va( "%i", now ) );
	ri.Cvar_Set( "r_vkLostRestarts", va( "%i", restarts ) );

	if ( restarts > VK_LOST_MAX_RESTARTS ) {
		vk.deviceLostFatal = qtrue;
		ri.Error( ERR_FATAL, "Vulkan: %s in %s, again after restarting the renderer.\n"
			"This is often a graphics driver problem - try updating your GPU driver.\n"
			"Workaround: switch to the OpenGL renderer (set cl_renderer to opengl1).\n", error, what );
	}

	ri.Printf( PRINT_WARNING, "Vulkan: %s in %s, restarting the renderer\n", error, what );
	ri.Cmd_ExecuteText( EXEC_INSERT, "vid_restart\n" );
}

qboolean vk_check_device_lost( VkResult result, const char *what ) {
	if ( result == VK_ERROR_DEVICE_LOST ) {
		if ( !vk.restartPending ) {
			vk_log_device_fault();
		}
		vk_request_restart( "the GPU device was lost (VK_ERROR_DEVICE_LOST)", what );
		return qtrue;
	}
	return qfalse;
}

qboolean vk_check_surface_lost( VkResult result, const char *what ) {
	if ( result == VK_ERROR_SURFACE_LOST_KHR ) {
		vk_request_restart( "the window surface was lost (VK_ERROR_SURFACE_LOST_KHR)", what );
		return qtrue;
	}
	return qfalse;
}

#define VK_FENCE_TIMEOUT_NS 10000000000ull
#define VK_FENCE_HANG_STEPS 3

VkResult vk_wait_for_fence( VkFence fence, const char *what ) {
	VkResult result;
	int step;

	for ( step = 1; ; step++ ) {
		result = qvkWaitForFences( vk.device, 1, &fence, VK_TRUE, VK_FENCE_TIMEOUT_NS );
		if ( result != VK_TIMEOUT ) {
			break;
		}
		if ( step == VK_FENCE_HANG_STEPS ) {
			ri.Error( ERR_FATAL, "Vulkan: the GPU stopped responding (%s timed out after %d s).\n"
				"This is often a graphics driver problem - try updating your GPU driver.\n"
				"Workaround: switch to the OpenGL renderer (set cl_renderer to opengl1).\n",
				what, (int)( step * ( VK_FENCE_TIMEOUT_NS / 1000000000ull ) ) );
		}
		ri.Printf( PRINT_WARNING, "Vulkan: the GPU hasn't finished a frame for %d s (%s), waiting for a driver reset\n",
			(int)( step * ( VK_FENCE_TIMEOUT_NS / 1000000000ull ) ), what );
	}
	vk_check_device_lost( result, what );
	return result;
}
