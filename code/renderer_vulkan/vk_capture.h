#ifndef VK_CAPTURE_H_
#define VK_CAPTURE_H_

#include "tr_image.h"

void vk_capture_init( void );
void vk_capture_shutdown( void );

void vk_capture_createResources( uint32_t width, uint32_t height );
void vk_capture_destroyResources( void );

void vk_capture_render_luminance( image_t *dest, int x, int y, int w, int h );
void vk_capture_render_copy( image_t *dest, int x, int y, int w, int h );

#endif // VK_CAPTURE_H_
