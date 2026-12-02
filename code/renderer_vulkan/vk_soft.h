#ifndef VK_SOFT_H_
#define VK_SOFT_H_

void vk_soft_init( void );
void vk_soft_shutdown( void );

void vk_soft_createResources( uint32_t width, uint32_t height );
void vk_soft_destroyResources( void );

qboolean vk_soft_available( void );

qboolean vk_soft_beginPass( void );

VkDescriptorSet vk_soft_getDescriptorSet( void );

#endif // VK_SOFT_H_
