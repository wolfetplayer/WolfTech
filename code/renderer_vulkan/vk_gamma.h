#ifndef VK_GAMMA_H_
#define VK_GAMMA_H_

#include "VKimpl.h"
#include "tr_local.h"

VkFormat vk_sceneColorFormat( void );
qboolean vk_sceneColorIsHDR( void );
float vk_gamma_invGamma( void );
float vk_gamma_greyscale( void );

void vk_createSceneColorImage( uint32_t width, uint32_t height );
void vk_destroySceneColorImage( void );

void vk_gamma_init( void );
void vk_gamma_shutdown( void );

void vk_gamma_createResources( uint32_t width, uint32_t height );
void vk_gamma_destroyResources( void );

void vk_gamma_apply( void );

#endif // VK_GAMMA_H_
