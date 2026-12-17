// vk_image.h -- upload a decoded RGBA8 buffer to a device-local VkImage.

#ifndef VK_IMAGE_H_
#define VK_IMAGE_H_

#include "tr_image.h"

float vk_getMaxAnisotropy( void );
void vk_getTextureMode( VkFilter *magFilter, VkFilter *minFilter, VkSamplerMipmapMode *mipmapMode, qboolean *useMipmaps );
void vk_create_sampler( VkSamplerAddressMode address_mode, qboolean hasMipmaps, VkSampler *outSampler );
void vk_apply_texture_mode( void );

uint32_t vk_find_memory_type( uint32_t type_bits, VkMemoryPropertyFlags properties );
uint32_t vk_find_memory_type_preferred( uint32_t type_bits, VkMemoryPropertyFlags preferred, VkMemoryPropertyFlags fallback );

void vk_allocate_memory_preferred( const VkMemoryRequirements *mem_reqs, VkMemoryPropertyFlags preferred,
	VkMemoryPropertyFlags fallback, VkDeviceMemory *outMem );

VkCommandBuffer vk_begin_one_shot_cmd( void );
void vk_end_one_shot_cmd( VkCommandBuffer cmd );

qboolean vk_create_device_local_buffer( const void *data, VkDeviceSize size, VkBufferUsageFlags usage,
										  VkBuffer *outBuffer, VkDeviceMemory *outMemory );

// Fills in image's vk_* fields from an RGBA8 pixel buffer.
qboolean vk_create_texture( image_t *image, const byte *pixels, int width, int height, int flags );
void vk_destroy_texture( image_t *image );

// Image+view+sampler only, no descriptor set -- for textures bound into a caller-owned descriptor set (e.g. lightmaps).
qboolean vk_create_texture_image( const byte *pixels, int width, int height, int flags,
									VkImage *outImage, VkDeviceMemory *outMemory, VkImageView *outView, VkSampler *outSampler );
void vk_destroy_texture_image( VkImage image, VkDeviceMemory memory, VkImageView view, VkSampler sampler );

// Submits and waits on any uploads vk_create_texture_image batched up instead of waiting per-texture.
// Must run before the frame that first samples them -- called from RE_BeginFrame and RE_EndRegistration.
void vk_flush_pending_uploads( void );

void vk_copy_color_attachment_to_image( image_t *dest, int x, int y, int w, int h );

#endif // VK_IMAGE_H_
