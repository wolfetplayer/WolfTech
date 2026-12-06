#ifndef VK_BLOOM_H_
#define VK_BLOOM_H_

void vk_bloom_init( void );
void vk_bloom_shutdown( void );

void vk_bloom_createResources( uint32_t width, uint32_t height );
void vk_bloom_destroyResources( void );

void vk_bloom_apply( void );

#endif // VK_BLOOM_H_
