// vk_image.c -- uploads a decoded RGBA8 buffer to a device-local VkImage via a one-shot staging buffer, generating a full mip chain with vkCmdBlitImage unless IMGFLAG_NOMIPMAP is set.

#include <string.h>
#include <math.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_image.h"
#include "vk_pipelines.h"
#include "vk_world.h"
#include "vk_gamma.h"

static qboolean vk_try_find_memory_type( uint32_t type_bits, VkMemoryPropertyFlags properties, uint32_t *outIndex ) {
	uint32_t i;
	for ( i = 0; i < vk.devMemProperties.memoryTypeCount; i++ ) {
		if ( ( type_bits & ( 1u << i ) ) &&
			 ( vk.devMemProperties.memoryTypes[i].propertyFlags & properties ) == properties ) {
			*outIndex = i;
			return qtrue;
		}
	}
	return qfalse;
}

uint32_t vk_find_memory_type( uint32_t type_bits, VkMemoryPropertyFlags properties ) {
	uint32_t index;
	if ( vk_try_find_memory_type( type_bits, properties, &index ) ) {
		return index;
	}
	ri.Error( ERR_FATAL, "Vulkan: failed to find a suitable memory type" );
	return 0;
}

uint32_t vk_find_memory_type_preferred( uint32_t type_bits, VkMemoryPropertyFlags preferred, VkMemoryPropertyFlags fallback ) {
	uint32_t index;
	if ( vk_try_find_memory_type( type_bits, preferred, &index ) ) {
		return index;
	}
	if ( vk_try_find_memory_type( type_bits, fallback, &index ) ) {
		return index;
	}
	ri.Error( ERR_FATAL, "Vulkan: failed to find a suitable memory type" );
	return 0;
}

void vk_allocate_memory_preferred( const VkMemoryRequirements *mem_reqs, VkMemoryPropertyFlags preferred,
	VkMemoryPropertyFlags fallback, VkDeviceMemory *outMem ) {
	VkMemoryAllocateInfo alloc_info;
	uint32_t index;

	alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.allocationSize = mem_reqs->size;

	if ( vk_try_find_memory_type( mem_reqs->memoryTypeBits, preferred, &index ) ) {
		VkResult result;

		alloc_info.memoryTypeIndex = index;
		result = qvkAllocateMemory( vk.device, &alloc_info, NULL, outMem );
		if ( result == VK_SUCCESS ) {
			return;
		}
		if ( result != VK_ERROR_OUT_OF_DEVICE_MEMORY && result != VK_ERROR_OUT_OF_HOST_MEMORY ) {
			ri.Error( ERR_FATAL, "Vulkan: error %s returned by qvkAllocateMemory", cvtResToStr( result ) );
		}
		ri.Printf( PRINT_WARNING, "Vulkan: preferred memory type %u exhausted (%s), falling back\n",
			index, cvtResToStr( result ) );
	}

	if ( !vk_try_find_memory_type( mem_reqs->memoryTypeBits, fallback, &index ) ) {
		ri.Error( ERR_FATAL, "Vulkan: failed to find a suitable memory type" );
	}
	alloc_info.memoryTypeIndex = index;
	VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, outMem ) );
}

VkCommandBuffer vk_begin_one_shot_cmd( void ) {
	VkCommandBuffer cmd;

	VkCommandBufferAllocateInfo alloc_info;
	alloc_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.commandPool = vk.command_pool;
	alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	alloc_info.commandBufferCount = 1;
	VK_CHECK( qvkAllocateCommandBuffers( vk.device, &alloc_info, &cmd ) );

	VkCommandBufferBeginInfo begin_info;
	begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	begin_info.pNext = NULL;
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	begin_info.pInheritanceInfo = NULL;
	VK_CHECK( qvkBeginCommandBuffer( cmd, &begin_info ) );

	return cmd;
}

// Bulk loading (a map's textures/lightmaps, a model's skins, a menu's UI images) can mean hundreds to
// thousands of vk_create_texture_image calls back to back. A vkQueueWaitIdle() per texture -- cheap when
// each one is just a trivial copy -- becomes the dominant cost once mip-chain blits make each submission
// bigger, so uploads share one command buffer and one wait across up to MAX_PENDING_UPLOADS textures
// instead. vk_flush_pending_uploads() must run before anything uploaded this way gets sampled.
#define MAX_PENDING_UPLOADS 32

typedef struct {
	VkBuffer buffer;
	VkDeviceMemory memory;
} pendingStaging_t;

static VkCommandBuffer s_uploadCmd = VK_NULL_HANDLE;
static pendingStaging_t s_pendingStaging[MAX_PENDING_UPLOADS];
static int s_numPendingStaging = 0;

static VkCommandBuffer vk_get_upload_cmd( void ) {
	if ( s_uploadCmd == VK_NULL_HANDLE ) {
		s_uploadCmd = vk_begin_one_shot_cmd();
	}
	return s_uploadCmd;
}

void vk_flush_pending_uploads( void ) {
	int i;

	if ( s_uploadCmd == VK_NULL_HANDLE ) {
		return;
	}

	vk_end_one_shot_cmd( s_uploadCmd );
	s_uploadCmd = VK_NULL_HANDLE;

	for ( i = 0; i < s_numPendingStaging; i++ ) {
		qvkDestroyBuffer( vk.device, s_pendingStaging[i].buffer, NULL );
		qvkFreeMemory( vk.device, s_pendingStaging[i].memory, NULL );
	}

	s_numPendingStaging = 0;
}

static void vk_track_pending_staging( VkBuffer buffer, VkDeviceMemory memory ) {
	s_pendingStaging[s_numPendingStaging].buffer = buffer;
	s_pendingStaging[s_numPendingStaging].memory = memory;
	s_numPendingStaging++;
}

void vk_end_one_shot_cmd( VkCommandBuffer cmd ) {
	VK_CHECK( qvkEndCommandBuffer( cmd ) );

	VkSubmitInfo submit_info;
	submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submit_info.pNext = NULL;
	submit_info.waitSemaphoreCount = 0;
	submit_info.pWaitSemaphores = NULL;
	submit_info.pWaitDstStageMask = NULL;
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &cmd;
	submit_info.signalSemaphoreCount = 0;
	submit_info.pSignalSemaphores = NULL;

	{
		VkResult submitResult = qvkQueueSubmit( vk.queue, 1, &submit_info, VK_NULL_HANDLE );
		if ( submitResult != VK_SUCCESS ) {
			ri.Printf( PRINT_ALL, "Vulkan: error %s returned by qvkQueueSubmit\n", cvtResToStr( submitResult ) );
		}
		if ( !vk_check_device_lost( submitResult, "vkQueueSubmit (upload)" ) ) {
			VkResult waitResult = qvkQueueWaitIdle( vk.queue ); // not per-frame, a wait-idle is fine
			if ( waitResult != VK_SUCCESS ) {
				ri.Printf( PRINT_ALL, "Vulkan: error %s returned by qvkQueueWaitIdle\n", cvtResToStr( waitResult ) );
			}
			vk_check_device_lost( waitResult, "vkQueueWaitIdle (upload)" );
		}
	}

	qvkFreeCommandBuffers( vk.device, vk.command_pool, 1, &cmd );
}

static void create_staging_buffer( VkDeviceSize size, VkBuffer *pBuf, VkDeviceMemory *pMem, void **pMapped ) {
	VkBufferCreateInfo buf_desc;
	buf_desc.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buf_desc.pNext = NULL;
	buf_desc.flags = 0;
	buf_desc.size = size;
	buf_desc.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	buf_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	buf_desc.queueFamilyIndexCount = 0;
	buf_desc.pQueueFamilyIndices = NULL;
	VK_CHECK( qvkCreateBuffer( vk.device, &buf_desc, NULL, pBuf ) );

	VkMemoryRequirements mem_reqs;
	qvkGetBufferMemoryRequirements( vk.device, *pBuf, &mem_reqs );

	VkMemoryAllocateInfo alloc_info;
	alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.allocationSize = mem_reqs.size;
	alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
	VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, pMem ) );
	VK_CHECK( qvkBindBufferMemory( vk.device, *pBuf, *pMem, 0 ) );

	VK_CHECK( qvkMapMemory( vk.device, *pMem, 0, size, 0, pMapped ) );
}

// One-time upload of static data (e.g. world geometry) to a device-local buffer via a staging copy.
qboolean vk_create_device_local_buffer( const void *data, VkDeviceSize size, VkBufferUsageFlags usage,
										  VkBuffer *outBuffer, VkDeviceMemory *outMemory ) {
	VkBuffer staging_buf;
	VkDeviceMemory staging_mem;
	void *mapped;
	create_staging_buffer( size, &staging_buf, &staging_mem, &mapped );
	memcpy( mapped, data, (size_t)size );
	qvkUnmapMemory( vk.device, staging_mem );

	VkBufferCreateInfo buf_desc;
	buf_desc.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buf_desc.pNext = NULL;
	buf_desc.flags = 0;
	buf_desc.size = size;
	buf_desc.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	buf_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	buf_desc.queueFamilyIndexCount = 0;
	buf_desc.pQueueFamilyIndices = NULL;
	VK_CHECK( qvkCreateBuffer( vk.device, &buf_desc, NULL, outBuffer ) );

	VkMemoryRequirements mem_reqs;
	qvkGetBufferMemoryRequirements( vk.device, *outBuffer, &mem_reqs );

	VkMemoryAllocateInfo alloc_info;
	alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.allocationSize = mem_reqs.size;
	alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, outMemory ) );
	VK_CHECK( qvkBindBufferMemory( vk.device, *outBuffer, *outMemory, 0 ) );

	{
		VkCommandBuffer cmd = vk_begin_one_shot_cmd();
		VkBufferCopy region;
		region.srcOffset = 0;
		region.dstOffset = 0;
		region.size = size;
		qvkCmdCopyBuffer( cmd, staging_buf, *outBuffer, 1, &region );
		vk_end_one_shot_cmd( cmd );
	}

	qvkDestroyBuffer( vk.device, staging_buf, NULL );
	qvkFreeMemory( vk.device, staging_mem, NULL );

	return qtrue;
}

static cvar_t *r_ext_texture_filter_anisotropic;
static cvar_t *r_ext_max_anisotropy;

float vk_getMaxAnisotropy( void ) {
	if ( !r_ext_texture_filter_anisotropic ) {
		r_ext_texture_filter_anisotropic = ri.Cvar_Get( "r_ext_texture_filter_anisotropic", "0", CVAR_ARCHIVE | CVAR_LATCH );
		r_ext_max_anisotropy = ri.Cvar_Get( "r_ext_max_anisotropy", "2", CVAR_ARCHIVE | CVAR_LATCH );
		ri.Cvar_CheckRange( r_ext_max_anisotropy, 1, vk.deviceProperties.limits.maxSamplerAnisotropy, qtrue );
	}

	if ( !vk.features.samplerAnisotropy || !r_ext_texture_filter_anisotropic->integer ) {
		return 1.0f;
	}

	return (float)r_ext_max_anisotropy->integer;
}

typedef struct {
	const char *name;
	VkFilter magFilter;
	VkFilter minFilter;
	VkSamplerMipmapMode mipmapMode;
	qboolean useMipmaps;
} vkTextureMode_t;

static const vkTextureMode_t s_textureModes[] = {
	{ "GL_NEAREST", VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, qfalse },
	{ "GL_LINEAR", VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, qfalse },
	{ "GL_NEAREST_MIPMAP_NEAREST", VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, qtrue },
	{ "GL_LINEAR_MIPMAP_NEAREST", VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, qtrue },
	{ "GL_NEAREST_MIPMAP_LINEAR", VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_LINEAR, qtrue },
	{ "GL_LINEAR_MIPMAP_LINEAR", VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, qtrue }
};

static cvar_t *r_textureMode;
static int s_textureModeIndex = 5;
static char s_textureModeName[64] = "GL_LINEAR_MIPMAP_LINEAR";

static qboolean vk_set_texture_mode( const char *name ) {
	int i;
	int numModes = ARRAY_LEN( s_textureModes );

	for ( i = 0; i < numModes; i++ ) {
		if ( !Q_stricmp( name, s_textureModes[i].name ) ) {
			break;
		}
	}
	Q_strncpyz( s_textureModeName, name, sizeof( s_textureModeName ) );
	if ( i >= numModes ) {
		ri.Printf( PRINT_WARNING, "bad filter name\n" );
		return qfalse;
	}
	if ( i == s_textureModeIndex ) {
		return qfalse;
	}
	s_textureModeIndex = i;
	return qtrue;
}

static void vk_ensure_texture_mode( void ) {
	if ( !r_textureMode ) {
		r_textureMode = ri.Cvar_Get( "r_textureMode", "GL_LINEAR_MIPMAP_LINEAR", CVAR_ARCHIVE );
		vk_set_texture_mode( r_textureMode->string );
	}
}

void vk_getTextureMode( VkFilter *magFilter, VkFilter *minFilter, VkSamplerMipmapMode *mipmapMode, qboolean *useMipmaps ) {
	vk_ensure_texture_mode();
	*magFilter = s_textureModes[s_textureModeIndex].magFilter;
	*minFilter = s_textureModes[s_textureModeIndex].minFilter;
	*mipmapMode = s_textureModes[s_textureModeIndex].mipmapMode;
	*useMipmaps = s_textureModes[s_textureModeIndex].useMipmaps;
}

void vk_create_sampler( VkSamplerAddressMode address_mode, qboolean hasMipmaps, VkSampler *outSampler ) {
	VkFilter magFilter, minFilter;
	VkSamplerMipmapMode mipmapMode;
	qboolean useMipmaps;
	VkSamplerCreateInfo sampler_desc;

	vk_getTextureMode( &magFilter, &minFilter, &mipmapMode, &useMipmaps );

	sampler_desc.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	sampler_desc.pNext = NULL;
	sampler_desc.flags = 0;
	sampler_desc.magFilter = magFilter;
	sampler_desc.minFilter = minFilter;
	sampler_desc.mipmapMode = mipmapMode;
	sampler_desc.addressModeU = address_mode;
	sampler_desc.addressModeV = address_mode;
	sampler_desc.addressModeW = address_mode;
	sampler_desc.mipLodBias = 0.0f;
	sampler_desc.maxAnisotropy = vk_getMaxAnisotropy();
	sampler_desc.anisotropyEnable = ( sampler_desc.maxAnisotropy > 1.0f && magFilter == VK_FILTER_LINEAR && minFilter == VK_FILTER_LINEAR ) ? VK_TRUE : VK_FALSE;
	sampler_desc.compareEnable = VK_FALSE;
	sampler_desc.compareOp = VK_COMPARE_OP_ALWAYS;
	sampler_desc.minLod = 0.0f;
	sampler_desc.maxLod = ( useMipmaps && hasMipmaps ) ? VK_LOD_CLAMP_NONE : 0.0f;
	sampler_desc.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
	sampler_desc.unnormalizedCoordinates = VK_FALSE;
	VK_CHECK( qvkCreateSampler( vk.device, &sampler_desc, NULL, outSampler ) );
}

static uint32_t calc_mip_levels( int width, int height ) {
	uint32_t levels = 1;
	int dim = ( width > height ) ? width : height;
	while ( dim > 1 ) {
		dim >>= 1;
		levels++;
	}
	return levels;
}

void vk_apply_texture_mode( void ) {
	int i, numImages;
	qboolean changed;

	vk_ensure_texture_mode();
	if ( !Q_stricmp( r_textureMode->string, s_textureModeName ) ) {
		return;
	}
	changed = vk_set_texture_mode( r_textureMode->string );
	if ( !changed || !vk.isInitialized || vk.device == VK_NULL_HANDLE ) {
		return;
	}

	vk_check_device_lost( qvkDeviceWaitIdle( vk.device ), "vkDeviceWaitIdle (texture mode)" );

	numImages = R_GetNumImages();
	for ( i = 0; i < numImages; i++ ) {
		image_t *image = R_GetImageByIndex( i );
		VkSampler sampler;
		VkDescriptorImageInfo image_info;
		VkWriteDescriptorSet write;

		if ( !image || !image->vk_view ) {
			continue;
		}
		vk_create_sampler( ( image->flags & IMGFLAG_CLAMPTOEDGE ) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT,
			( image->flags & IMGFLAG_NOMIPMAP ) == 0, &sampler );
		qvkDestroySampler( vk.device, image->vk_sampler, NULL );
		image->vk_sampler = sampler;

		image_info.sampler = sampler;
		image_info.imageView = image->vk_view;
		image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.pNext = NULL;
		write.dstSet = image->vk_descriptor;
		write.dstBinding = 0;
		write.dstArrayElement = 0;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		write.pImageInfo = &image_info;
		write.pBufferInfo = NULL;
		write.pTexelBufferView = NULL;
		qvkUpdateDescriptorSets( vk.device, 1, &write, 0, NULL );
	}

	vk_textureModeChanged();
	vk_world_refreshSamplers();
}

qboolean vk_create_texture_image( const byte *pixels, int width, int height, int flags,
									VkImage *outImage, VkDeviceMemory *outMemory, VkImageView *outView, VkSampler *outSampler ) {
	VkDeviceSize image_size = (VkDeviceSize)width * height * 4;
	uint32_t mipLevels = ( flags & IMGFLAG_NOMIPMAP ) ? 1 : calc_mip_levels( width, height );

	VkBuffer staging_buf;
	VkDeviceMemory staging_mem;
	void *mapped;
	create_staging_buffer( image_size, &staging_buf, &staging_mem, &mapped );
	memcpy( mapped, pixels, (size_t)image_size );
	qvkUnmapMemory( vk.device, staging_mem );

	VkImageCreateInfo image_desc;
	image_desc.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_desc.pNext = NULL;
	image_desc.flags = 0;
	image_desc.imageType = VK_IMAGE_TYPE_2D;
	image_desc.format = VK_FORMAT_R8G8B8A8_UNORM;
	image_desc.extent.width = (uint32_t)width;
	image_desc.extent.height = (uint32_t)height;
	image_desc.extent.depth = 1;
	image_desc.mipLevels = mipLevels;
	image_desc.arrayLayers = 1;
	image_desc.samples = VK_SAMPLE_COUNT_1_BIT;
	image_desc.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_desc.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	image_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	image_desc.queueFamilyIndexCount = 0;
	image_desc.pQueueFamilyIndices = NULL;
	image_desc.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VK_CHECK( qvkCreateImage( vk.device, &image_desc, NULL, outImage ) );

	VkMemoryRequirements mem_reqs;
	qvkGetImageMemoryRequirements( vk.device, *outImage, &mem_reqs );

	VkMemoryAllocateInfo alloc_info;
	alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.allocationSize = mem_reqs.size;
	alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, outMemory ) );
	VK_CHECK( qvkBindImageMemory( vk.device, *outImage, *outMemory, 0 ) );

	if ( s_numPendingStaging >= MAX_PENDING_UPLOADS ) {
		vk_flush_pending_uploads();
	}

	{
		VkCommandBuffer cmd = vk_get_upload_cmd();

		VkImageMemoryBarrier barrier;
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		barrier.pNext = NULL;
		barrier.srcAccessMask = 0;
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = *outImage;
		barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		barrier.subresourceRange.baseMipLevel = 0;
		barrier.subresourceRange.levelCount = mipLevels; // every level starts out undefined, not just level 0
		barrier.subresourceRange.baseArrayLayer = 0;
		barrier.subresourceRange.layerCount = 1;
		qvkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			0, 0, NULL, 0, NULL, 1, &barrier );

		VkBufferImageCopy region;
		region.bufferOffset = 0;
		region.bufferRowLength = 0;
		region.bufferImageHeight = 0;
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.mipLevel = 0;
		region.imageSubresource.baseArrayLayer = 0;
		region.imageSubresource.layerCount = 1;
		region.imageOffset.x = 0;
		region.imageOffset.y = 0;
		region.imageOffset.z = 0;
		region.imageExtent.width = (uint32_t)width;
		region.imageExtent.height = (uint32_t)height;
		region.imageExtent.depth = 1;
		qvkCmdCopyBufferToImage( cmd, staging_buf, *outImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );

		if ( mipLevels > 1 ) {
			int srcWidth = width, srcHeight = height;
			uint32_t level;

			barrier.subresourceRange.levelCount = 1;

			for ( level = 1; level < mipLevels; level++ ) {
				int dstWidth = ( srcWidth > 1 ) ? srcWidth / 2 : 1;
				int dstHeight = ( srcHeight > 1 ) ? srcHeight / 2 : 1;
				VkImageBlit blit;

				barrier.subresourceRange.baseMipLevel = level - 1;
				barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
				barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
				qvkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
					0, 0, NULL, 0, NULL, 1, &barrier );

				blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				blit.srcSubresource.mipLevel = level - 1;
				blit.srcSubresource.baseArrayLayer = 0;
				blit.srcSubresource.layerCount = 1;
				blit.srcOffsets[0].x = 0; blit.srcOffsets[0].y = 0; blit.srcOffsets[0].z = 0;
				blit.srcOffsets[1].x = srcWidth; blit.srcOffsets[1].y = srcHeight; blit.srcOffsets[1].z = 1;
				blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				blit.dstSubresource.mipLevel = level;
				blit.dstSubresource.baseArrayLayer = 0;
				blit.dstSubresource.layerCount = 1;
				blit.dstOffsets[0].x = 0; blit.dstOffsets[0].y = 0; blit.dstOffsets[0].z = 0;
				blit.dstOffsets[1].x = dstWidth; blit.dstOffsets[1].y = dstHeight; blit.dstOffsets[1].z = 1;
				qvkCmdBlitImage( cmd, *outImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					*outImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR );

				srcWidth = dstWidth;
				srcHeight = dstHeight;
			}

			// levels [0, mipLevels-2] are now TRANSFER_SRC_OPTIMAL from the loop above; the last level is still TRANSFER_DST_OPTIMAL.
			barrier.subresourceRange.baseMipLevel = 0;
			barrier.subresourceRange.levelCount = mipLevels - 1;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			qvkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, NULL, 0, NULL, 1, &barrier );

			barrier.subresourceRange.baseMipLevel = mipLevels - 1;
			barrier.subresourceRange.levelCount = 1;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			qvkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, NULL, 0, NULL, 1, &barrier );
		} else {
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			qvkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, NULL, 0, NULL, 1, &barrier );
		}

	}

	vk_track_pending_staging( staging_buf, staging_mem );

	VkImageViewCreateInfo view_desc;
	view_desc.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	view_desc.pNext = NULL;
	view_desc.flags = 0;
	view_desc.image = *outImage;
	view_desc.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view_desc.format = VK_FORMAT_R8G8B8A8_UNORM;
	view_desc.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
	view_desc.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	view_desc.subresourceRange.baseMipLevel = 0;
	view_desc.subresourceRange.levelCount = mipLevels;
	view_desc.subresourceRange.baseArrayLayer = 0;
	view_desc.subresourceRange.layerCount = 1;
	VK_CHECK( qvkCreateImageView( vk.device, &view_desc, NULL, outView ) );

	VkSamplerAddressMode address_mode = ( flags & IMGFLAG_CLAMPTOEDGE ) ?
		VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;

	vk_create_sampler( address_mode, mipLevels > 1, outSampler );

	return qtrue;
}

void vk_destroy_texture_image( VkImage image, VkDeviceMemory memory, VkImageView view, VkSampler sampler ) {
	if ( sampler ) {
		qvkDestroySampler( vk.device, sampler, NULL );
	}
	if ( view ) {
		qvkDestroyImageView( vk.device, view, NULL );
	}
	if ( image ) {
		qvkDestroyImage( vk.device, image, NULL );
	}
	if ( memory ) {
		qvkFreeMemory( vk.device, memory, NULL );
	}
}

qboolean vk_create_texture( image_t *image, const byte *pixels, int width, int height, int flags ) {
	image->vk_bindless_index = -1;

	if ( !vk_create_texture_image( pixels, width, height, flags,
			&image->vk_image, &image->vk_memory, &image->vk_view, &image->vk_sampler ) ) {
		return qfalse;
	}

	if ( vk.bindless && vk.bindless_num_free > 0 ) {
		int slot = vk.bindless_free[--vk.bindless_num_free];
		uint32_t samplerIdx = vk_bindlessSamplerIndex( ( flags & IMGFLAG_NOMIPMAP ) == 0, ( flags & IMGFLAG_CLAMPTOEDGE ) != 0 );

		vk_bindlessWriteSlot( slot, image->vk_view );
		image->vk_bindless_index = slot | (int)( samplerIdx << 12 );
	}

	VkDescriptorSetAllocateInfo set_alloc;
	set_alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	set_alloc.pNext = NULL;
	set_alloc.descriptorPool = vk.descriptor_pool;
	set_alloc.descriptorSetCount = 1;
	set_alloc.pSetLayouts = &vk.set_layout;
	VK_CHECK( qvkAllocateDescriptorSets( vk.device, &set_alloc, &image->vk_descriptor ) );

	VkDescriptorImageInfo image_info;
	image_info.sampler = image->vk_sampler;
	image_info.imageView = image->vk_view;
	image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkWriteDescriptorSet write;
	write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	write.pNext = NULL;
	write.dstSet = image->vk_descriptor;
	write.dstBinding = 0;
	write.dstArrayElement = 0;
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	write.pImageInfo = &image_info;
	write.pBufferInfo = NULL;
	write.pTexelBufferView = NULL;
	qvkUpdateDescriptorSets( vk.device, 1, &write, 0, NULL );

	return qtrue;
}

void vk_destroy_texture( image_t *image ) {
	if ( image->vk_descriptor ) {
		qvkFreeDescriptorSets( vk.device, vk.descriptor_pool, 1, &image->vk_descriptor );
	}
	if ( vk.bindless && image->vk_bindless_index >= 0 && vk.bindless_num_free < VK_BINDLESS_MAX_IMAGES ) {
		vk.bindless_free[vk.bindless_num_free++] = image->vk_bindless_index & 0xFFF;
	}
	vk_destroy_texture_image( image->vk_image, image->vk_memory, image->vk_view, image->vk_sampler );
}

void vk_copy_color_attachment_to_image( image_t *dest, int x, int y, int w, int h ) {
	VkImageMemoryBarrier barriers[2];
	VkImageBlit blit;

	if ( w <= 0 || h <= 0 || dest->width <= 0 || dest->height <= 0 ) {
		return;
	}

	if ( vk_sceneColorIsHDR() ) {
		static qboolean warned = qfalse;
		if ( !warned ) {
			warned = qtrue;
			ri.Printf( PRINT_WARNING, "r_hdr: render-to-texture copy needs an 8-bit scene target, skipping.\n" );
		}
		return;
	}

	memset( barriers, 0, sizeof( barriers ) );
	barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barriers[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	barriers[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barriers[0].image = vk.scene_color_image;
	barriers[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	barriers[0].subresourceRange.levelCount = 1;
	barriers[0].subresourceRange.layerCount = 1;

	barriers[1] = barriers[0];
	barriers[1].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barriers[1].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barriers[1].image = dest->vk_image;

	qvkCmdPipelineBarrier( vk.command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, barriers );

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
	blit.dstOffsets[1].x = dest->width;
	blit.dstOffsets[1].y = dest->height;
	blit.dstOffsets[1].z = 1;

	qvkCmdBlitImage( vk.command_buffer, vk.scene_color_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		dest->vk_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR );

	barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	barriers[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barriers[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	qvkCmdPipelineBarrier( vk.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		0, 0, NULL, 0, NULL, 2, barriers );
}
