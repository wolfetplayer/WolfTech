#ifndef VK_RAIL_H_
#define VK_RAIL_H_

void vk_rail_init( void );
void vk_rail_shutdown( void );
void vk_rail_begin_frame( void );

void vk_rail_draw( const refEntity_t *entities, int numEntities, const float mvp[16], const float fogPush[12],
	const vec3_t viewAxis[3], const vec3_t viewOrigin, qboolean isMirror );

#endif // VK_RAIL_H_
