#ifndef VK_SSAO_H_
#define VK_SSAO_H_

void vk_ssao_init( void );
void vk_ssao_shutdown( void );

void vk_ssao_createResources( uint32_t width, uint32_t height );
void vk_ssao_destroyResources( void );

qboolean vk_ssao_available( void );

void vk_ssao_apply( const float projMatrix[16] );

#endif // VK_SSAO_H_
