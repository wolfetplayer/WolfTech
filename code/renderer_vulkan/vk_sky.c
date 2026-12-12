// vk_sky.c -- static, camera-centered sky box, see vk_sky.h. No per-triangle visibility clipping or portal sky; relies on pipeline_sky's depth test/write being off to stay behind everything.

#include <math.h>
#include <string.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_pipelines.h"
#include "vk_cmd.h"
#include "tr_image.h"
#include "tr_bsp.h"
#include "tr_shade_calc.h"
#include "vk_sky.h"
#include "vk_profile.h"

#define SKY_SUBDIVISIONS 8
#define SKY_VERTS_PER_FACE ( SKY_SUBDIVISIONS * SKY_SUBDIVISIONS * 6 ) // 2 triangles * 3 verts per grid cell, non-indexed
#define SKY_VERTS ( SKY_VERTS_PER_FACE * 6 ) // 6 faces
#define SKY_ZFAR_SCALE ( 1.0f / 1.75f ) // matches code/renderer/tr_sky.c's MakeSkyVec: keeps the box's farthest corner inside zFar
#define SKY_CLOUD_MAX_LAYERS MAX_SHADER_STAGES // one vertex block per potential cloud-layer stage, after the outer box's own block
#define SKY_CLOUD_REF_SIZE 1024.0f
#define SKY_SUN_VERTS 12
#define SKY_SUN_OFFSET ( SKY_VERTS * ( 1 + SKY_CLOUD_MAX_LAYERS ) )

static VkBuffer s_vertexBuffer;
static VkDeviceMemory s_vertexMemory;
static vk2d_vertex_t *s_mapped;
static vec3_t s_boxCpuPos[SKY_VERTS];
static cvar_t *r_drawSun;
static qhandle_t s_sunFlareShader;
static qboolean s_sunFlareShaderLooked;

extern uint32_t vk_find_memory_type( uint32_t type_bits, VkMemoryPropertyFlags properties );

void vk_sky_init( void ) {
	VkBufferCreateInfo buf_desc;
	VkMemoryRequirements mem_reqs;
	VkMemoryAllocateInfo alloc_info;

	r_drawSun = ri.Cvar_Get( "r_drawSun", "1", CVAR_ARCHIVE );

	buf_desc.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buf_desc.pNext = NULL;
	buf_desc.flags = 0;
	buf_desc.size = ( SKY_VERTS * ( 1 + SKY_CLOUD_MAX_LAYERS ) + SKY_SUN_VERTS ) * sizeof( vk2d_vertex_t );
	buf_desc.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	buf_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	buf_desc.queueFamilyIndexCount = 0;
	buf_desc.pQueueFamilyIndices = NULL;
	VK_CHECK( qvkCreateBuffer( vk.device, &buf_desc, NULL, &s_vertexBuffer ) );

	qvkGetBufferMemoryRequirements( vk.device, s_vertexBuffer, &mem_reqs );

	alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc_info.pNext = NULL;
	alloc_info.allocationSize = mem_reqs.size;
	alloc_info.memoryTypeIndex = vk_find_memory_type( mem_reqs.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
	VK_CHECK( qvkAllocateMemory( vk.device, &alloc_info, NULL, &s_vertexMemory ) );
	VK_CHECK( qvkBindBufferMemory( vk.device, s_vertexBuffer, s_vertexMemory, 0 ) );

	VK_CHECK( qvkMapMemory( vk.device, s_vertexMemory, 0, VK_WHOLE_SIZE, 0, (void **)&s_mapped ) );
}

void vk_sky_shutdown( void ) {
	if ( s_mapped ) {
		qvkUnmapMemory( vk.device, s_vertexMemory );
		s_mapped = NULL;
	}
	qvkDestroyBuffer( vk.device, s_vertexBuffer, NULL );
	qvkFreeMemory( vk.device, s_vertexMemory, NULL );

	s_sunFlareShader = 0;
	s_sunFlareShaderLooked = qfalse;
}

static void set_sky_vert( vk2d_vertex_t *v, vec3_t posOut, const vec3_t camPos, float ox, float oy, float oz, float u, float vcoord ) {
	float px = camPos[0] + ox;
	float py = camPos[1] + oy;
	float pz = camPos[2] + oz;

	v->pos[0] = px;
	v->pos[1] = py;
	v->pos[2] = pz;
	v->color[0] = v->color[1] = v->color[2] = v->color[3] = 255;
	v->uv[0] = u;
	v->uv[1] = vcoord;

	posOut[0] = px;
	posOut[1] = py;
	posOut[2] = pz;
}

// Matches code/renderer/tr_sky.c's MakeSkyVec exactly (face axis order rt/lf/bk/ft/up/dn) -- the old hand-picked corners/UVs here didn't, which mirrored/misplaced at least the rt face.
static const int sky_st_to_vec[6][3] = {
	{  3, -1,  2 }, // rt
	{ -3,  1,  2 }, // lf
	{  1,  3,  2 }, // bk
	{ -1, -3,  2 }, // ft
	{ -2, -1,  3 }, // up
	{  2, -1, -3 }, // dn
};

static void sky_vec( float s, float t, int face, float size, vec3_t outOffset ) {
	float b[3] = { s * size, t * size, size };
	int j;
	for ( j = 0; j < 3; j++ ) {
		int k = sky_st_to_vec[face][j];
		outOffset[j] = ( k < 0 ) ? -b[-k - 1] : b[k - 1];
	}
}

static void sky_grid_vert( float s, float t, int face, float size, const vec3_t camPos, vk2d_vertex_t *out, vec3_t posOut ) {
	vec3_t offset;
	float u, v;

	sky_vec( s, t, face, size, offset );
	u = ( s + 1.0f ) * 0.5f;
	v = 1.0f - ( t + 1.0f ) * 0.5f; // matches MakeSkyVec's own t = 1 - t flip
	set_sky_vert( out, posOut, camPos, offset[0], offset[1], offset[2], u, v );
}

static void build_sky_box( vk2d_vertex_t *out, vec3_t *posOut, const vec3_t camPos, float size ) {
	int face, gs, gt, i = 0;

	for ( face = 0; face < 6; face++ ) {
		for ( gt = 0; gt < SKY_SUBDIVISIONS; gt++ ) {
			float t0 = -1.0f + 2.0f * (float)gt / SKY_SUBDIVISIONS;
			float t1 = -1.0f + 2.0f * (float)( gt + 1 ) / SKY_SUBDIVISIONS;

			for ( gs = 0; gs < SKY_SUBDIVISIONS; gs++ ) {
				float s0 = -1.0f + 2.0f * (float)gs / SKY_SUBDIVISIONS;
				float s1 = -1.0f + 2.0f * (float)( gs + 1 ) / SKY_SUBDIVISIONS;

				sky_grid_vert( s0, t0, face, size, camPos, &out[i], posOut[i] ); i++;
				sky_grid_vert( s1, t0, face, size, camPos, &out[i], posOut[i] ); i++;
				sky_grid_vert( s1, t1, face, size, camPos, &out[i], posOut[i] ); i++;
				sky_grid_vert( s0, t0, face, size, camPos, &out[i], posOut[i] ); i++;
				sky_grid_vert( s1, t1, face, size, camPos, &out[i], posOut[i] ); i++;
				sky_grid_vert( s0, t1, face, size, camPos, &out[i], posOut[i] ); i++;
			}
		}
	}
}

static void build_sky_dirs( vec3_t *out ) {
	int face, gs, gt, i = 0;

	for ( face = 0; face < 6; face++ ) {
		for ( gt = 0; gt < SKY_SUBDIVISIONS; gt++ ) {
			float t0 = -1.0f + 2.0f * (float)gt / SKY_SUBDIVISIONS;
			float t1 = -1.0f + 2.0f * (float)( gt + 1 ) / SKY_SUBDIVISIONS;

			for ( gs = 0; gs < SKY_SUBDIVISIONS; gs++ ) {
				float s0 = -1.0f + 2.0f * (float)gs / SKY_SUBDIVISIONS;
				float s1 = -1.0f + 2.0f * (float)( gs + 1 ) / SKY_SUBDIVISIONS;

				sky_vec( s0, t0, face, SKY_CLOUD_REF_SIZE, out[i++] );
				sky_vec( s1, t0, face, SKY_CLOUD_REF_SIZE, out[i++] );
				sky_vec( s1, t1, face, SKY_CLOUD_REF_SIZE, out[i++] );
				sky_vec( s0, t0, face, SKY_CLOUD_REF_SIZE, out[i++] );
				sky_vec( s1, t1, face, SKY_CLOUD_REF_SIZE, out[i++] );
				sky_vec( s0, t1, face, SKY_CLOUD_REF_SIZE, out[i++] );
			}
		}
	}
}

#define SQR( a ) ( ( a ) * ( a ) )
#define SKY_CLOUD_RADIUS_WORLD 4096.0f // matches code/renderer/tr_sky.c's R_InitSkyTexCoords

static void cloud_dir_to_uv( const vec3_t dir, float heightCloud, float outST[2] ) {
	float dd = DotProduct( dir, dir );
	float p, v[3];

	if ( dd < 0.000001f ) {
		outST[0] = outST[1] = 0.0f;
		return;
	}

	p = ( 1.0f / ( 2.0f * dd ) ) *
		( -2.0f * dir[2] * SKY_CLOUD_RADIUS_WORLD +
		  2.0f * sqrtf( SQR( dir[2] ) * SQR( SKY_CLOUD_RADIUS_WORLD ) +
						2.0f * SQR( dir[0] ) * SKY_CLOUD_RADIUS_WORLD * heightCloud +
						SQR( dir[0] ) * SQR( heightCloud ) +
						2.0f * SQR( dir[1] ) * SKY_CLOUD_RADIUS_WORLD * heightCloud +
						SQR( dir[1] ) * SQR( heightCloud ) +
						2.0f * SQR( dir[2] ) * SKY_CLOUD_RADIUS_WORLD * heightCloud +
						SQR( dir[2] ) * SQR( heightCloud ) ) );

	VectorScale( dir, p, v );
	v[2] += SKY_CLOUD_RADIUS_WORLD;
	VectorNormalize( v );

	outST[0] = acosf( ( v[0] < -1.0f ) ? -1.0f : ( v[0] > 1.0f ) ? 1.0f : v[0] );
	outST[1] = acosf( ( v[1] < -1.0f ) ? -1.0f : ( v[1] > 1.0f ) ? 1.0f : v[1] );
}


static float s_cloudBaseST[SKY_VERTS][2];
static qboolean s_cloudBaseSTValid = qfalse;
static float s_cloudCachedHeight = -1.0f;

static void RebuildCloudBaseST( float cloudHeight ) {
	static vec3_t s_cloudRefDirs[SKY_VERTS];
	static qboolean s_cloudRefDirsValid = qfalse;
	int i;

	if ( !s_cloudRefDirsValid ) {
		build_sky_dirs( s_cloudRefDirs );
		s_cloudRefDirsValid = qtrue;
	}
	for ( i = 0; i < SKY_VERTS; i++ ) {
		cloud_dir_to_uv( s_cloudRefDirs[i], cloudHeight, s_cloudBaseST[i] );
	}
}

static void write_cloud_layer( vk2d_vertex_t *out, const vec3_t *basePos, const shaderStage_t *stage ) {
	static const byte whiteBase[4] = { 255, 255, 255, 255 };
	byte color[4];
	int i;

	R_CalcStageColorAlpha( stage, NULL, whiteBase, color );

	for ( i = 0; i < SKY_VERTS; i++ ) {
		float st[2];

		out[i].pos[0] = basePos[i][0];
		out[i].pos[1] = basePos[i][1];
		out[i].pos[2] = basePos[i][2];

		R_CalcStageTexCoord( stage, s_cloudBaseST[i][0], s_cloudBaseST[i][1], basePos[i], NULL, st );
		out[i].uv[0] = st[0];
		out[i].uv[1] = st[1];

		out[i].color[0] = color[0];
		out[i].color[1] = color[1];
		out[i].color[2] = color[2];
		out[i].color[3] = color[3];
	}
}

static void PushSkyConstants( const float mvp[16], const float *fogPush ) {
	float push_data[32];

	memset( push_data, 0, sizeof( push_data ) );
	memcpy( push_data, mvp, 16 * sizeof( float ) );
	if ( fogPush ) {
		memcpy( push_data + 16, fogPush, 12 * sizeof( float ) );
	}

	qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		0, sizeof( push_data ), push_data );
}

static void WriteSunQuad( vk2d_vertex_t *out, const vec3_t origin, const vec3_t left, const vec3_t up, const byte color[4] ) {
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	static const float uvs[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	vec3_t corners[4];
	int i;

	VectorSubtract( origin, left, corners[0] ); VectorSubtract( corners[0], up, corners[0] );
	VectorAdd( origin, left, corners[1] );      VectorSubtract( corners[1], up, corners[1] );
	VectorAdd( origin, left, corners[2] );      VectorAdd( corners[2], up, corners[2] );
	VectorSubtract( origin, left, corners[3] ); VectorAdd( corners[3], up, corners[3] );

	for ( i = 0; i < 6; i++ ) {
		int c = order[i];

		VectorCopy( corners[c], out[i].pos );
		out[i].color[0] = color[0];
		out[i].color[1] = color[1];
		out[i].color[2] = color[2];
		out[i].color[3] = color[3];
		out[i].uv[0] = uvs[c][0];
		out[i].uv[1] = uvs[c][1];
	}
}

static void DrawSunShader( const shader_t *shader, const vec3_t origin, const vec3_t left, const vec3_t up, uint32_t firstVertex ) {
	static const byte white[4] = { 255, 255, 255, 255 };
	int s;

	if ( !shader ) {
		return;
	}

	for ( s = 0; s < shader->numStages; s++ ) {
		const shaderStage_t *stage = &shader->stages[s];
		image_t *image = R_GetStageImage( stage );
		byte color[4];

		if ( !image || image->vk_descriptor == VK_NULL_HANDLE ) {
			continue;
		}

		R_CalcStageColorAlpha( stage, NULL, white, color );
		WriteSunQuad( s_mapped + firstVertex, origin, left, up, color );

		vk_bind_pipeline_cached( vk_getPipeline3D( sizeof( vk2d_vertex_t ), stage->blendEnabled, stage->srcBlend, stage->dstBlend,
			VK_CULL_MODE_NONE, stage->alphaTestFunc, VK_FALSE, VK_FALSE, VK_FALSE, VK_FALSE ) );
		vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, image->vk_descriptor, 0, NULL );
		qvkCmdDraw( vk.command_buffer, 6, 1, firstVertex, 0 );
	}
}

static void DrawSun( const vec3_t camPos, const float mvp[16], float zFar, const vec3_t forward ) {
	vec3_t origin, left, up, temp;
	float dist, size;

	if ( !r_drawSun->integer || !tr_world.sunShader ) {
		return;
	}

	dist = zFar * SKY_ZFAR_SCALE;
	size = dist * 0.2f;

	VectorScale( tr_world.sunDirection, dist, origin );
	VectorAdd( origin, camPos, origin );
	PerpendicularVector( left, tr_world.sunDirection );
	CrossProduct( tr_world.sunDirection, left, up );
	VectorScale( left, size, left );
	VectorScale( up, size, up );

	PushSkyConstants( mvp, NULL );
	DrawSunShader( R_GetShaderByHandle( tr_world.sunShader ), origin, left, up, SKY_SUN_OFFSET );

	if ( r_drawSun->integer <= 1 ) {
		return;
	}

	if ( !s_sunFlareShaderLooked ) {
		s_sunFlareShader = RE_RegisterShaderInternal( "sunflare1", qfalse );
		s_sunFlareShaderLooked = qtrue;
	}
	if ( !s_sunFlareShader ) {
		return;
	}

	VectorScale( tr_world.sunDirection, dist * 0.7f, origin );
	VectorAdd( origin, camPos, origin );
	VectorScale( left, 0.5f, left );
	VectorScale( up, 0.5f, up );
	VectorAdd( tr_world.sunDirection, forward, temp );
	VectorNormalize( temp );
	VectorMA( origin, 500.0f, temp, origin );

	DrawSunShader( R_GetShaderByHandle( s_sunFlareShader ), origin, left, up, SKY_SUN_OFFSET + 6 );
}

void vk_sky_draw( const vec3_t camPos, const float mvp[16], const float fogPush[12], float zFar, const vec3_t forward ) {
	VkDeviceSize vb_offset = 0;
	int face, i, numCloudLayers;
	shader_t *skyShader;

	float size = zFar * SKY_ZFAR_SCALE;

	if ( !tr_world.hasSky || !s_mapped ) {
		return;
	}

	vk_profile_cpu_zone_begin( VKPROF_SKY_BOX );
	build_sky_box( s_mapped, s_boxCpuPos, camPos, size );
	vk_profile_cpu_zone_end( VKPROF_SKY_BOX );

	skyShader = tr_world.skyShader;
	numCloudLayers = 0;
	if ( skyShader && skyShader->skyCloudHeight > 0.0f ) { // matches reference R_BuildCloudData's "if (shader->sky.cloudHeight)" gate
		numCloudLayers = skyShader->numStages;
		if ( numCloudLayers > SKY_CLOUD_MAX_LAYERS ) {
			numCloudLayers = SKY_CLOUD_MAX_LAYERS;
		}

		vk_profile_cpu_zone_begin( VKPROF_SKY_CLOUDS );
		if ( !s_cloudBaseSTValid || s_cloudCachedHeight != skyShader->skyCloudHeight ) {
			RebuildCloudBaseST( skyShader->skyCloudHeight );
			s_cloudCachedHeight = skyShader->skyCloudHeight;
			s_cloudBaseSTValid = qtrue;
		}

		for ( i = 0; i < numCloudLayers; i++ ) {
			write_cloud_layer( s_mapped + SKY_VERTS * ( 1 + i ), s_boxCpuPos, &skyShader->stages[i] );
		}
		vk_profile_cpu_zone_end( VKPROF_SKY_CLOUDS );
	}

	PushSkyConstants( mvp, fogPush );

	vk_bind_pipeline_cached( vk.pipeline_sky );
	qvkCmdBindVertexBuffers( vk.command_buffer, 0, 1, &s_vertexBuffer, &vb_offset );

	for ( face = 0; face < 6; face++ ) {
		image_t *img = tr_world.skyOuterBox[face];
		if ( !img || img->vk_descriptor == VK_NULL_HANDLE ) {
			continue;
		}
		vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, img->vk_descriptor, 0, NULL );
		qvkCmdDraw( vk.command_buffer, SKY_VERTS_PER_FACE, 1, (uint32_t)face * SKY_VERTS_PER_FACE, 0 );
	}

	for ( i = 0; i < numCloudLayers; i++ ) {
		const shaderStage_t *stage = &skyShader->stages[i];
		image_t *img = R_GetStageImage( stage );
		VkPipeline pipeline;

		if ( !img || img->vk_descriptor == VK_NULL_HANDLE ) {
			continue;
		}

		pipeline = stage->blendEnabled ?
			vk_getPipelineSkyCloud( stage->srcBlend, stage->dstBlend ) :
			vk_getPipelineSkyCloud( VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO );
		vk_bind_pipeline_cached( pipeline );
		vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, img->vk_descriptor, 0, NULL );
		qvkCmdDraw( vk.command_buffer, SKY_VERTS, 1, (uint32_t)SKY_VERTS * ( 1 + i ), 0 );
	}

	DrawSun( camPos, mvp, zFar, forward );
}
