#include <string.h>
#include <math.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_pipelines.h"
#include "vk_frame.h"
#include "vk_cmd.h"
#include "tr_local.h"
#include "tr_shader.h"
#include "tr_shade_calc.h"
#include "tr_image.h"
#include "vk_rail.h"

#define VK_RAIL_SCRATCH_VERTS 16384
#define VK_RAIL_MAX_GEN_VERTS 512
#define VK_RAIL_MAX_RING_SEGS 64

static VkBuffer s_vertexBuffer;
static VkDeviceMemory s_vertexMemory;
static vk2d_vertex_t *s_mapped;

static uint32_t s_writeOffset;
static uint32_t s_regionBase;

static cvar_t *r_railWidth;
static cvar_t *r_railCoreWidth;
static cvar_t *r_railSegmentLength;

extern void vk_allocate_memory_preferred( const VkMemoryRequirements *mem_reqs, VkMemoryPropertyFlags preferred,
	VkMemoryPropertyFlags fallback, VkDeviceMemory *outMem );

static int s_numGen;
static float s_genPos[VK_RAIL_MAX_GEN_VERTS][3];
static float s_genUV[VK_RAIL_MAX_GEN_VERTS][2];
static byte s_genColor[VK_RAIL_MAX_GEN_VERTS][4];

void vk_rail_init( void ) {
	VkBufferCreateInfo buf_desc;
	VkMemoryRequirements mem_reqs;

	r_railWidth = ri.Cvar_Get( "r_railWidth", "16", CVAR_ARCHIVE );
	r_railCoreWidth = ri.Cvar_Get( "r_railCoreWidth", "1", CVAR_ARCHIVE );
	r_railSegmentLength = ri.Cvar_Get( "r_railSegmentLength", "32", CVAR_ARCHIVE );

	buf_desc.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buf_desc.pNext = NULL;
	buf_desc.flags = 0;
	buf_desc.size = (VkDeviceSize)VK_RAIL_SCRATCH_VERTS * VK_FRAMES_IN_FLIGHT * sizeof( vk2d_vertex_t );
	buf_desc.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	buf_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	buf_desc.queueFamilyIndexCount = 0;
	buf_desc.pQueueFamilyIndices = NULL;
	VK_CHECK( qvkCreateBuffer( vk.device, &buf_desc, NULL, &s_vertexBuffer ) );

	qvkGetBufferMemoryRequirements( vk.device, s_vertexBuffer, &mem_reqs );

	vk_allocate_memory_preferred( &mem_reqs,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &s_vertexMemory );
	VK_CHECK( qvkBindBufferMemory( vk.device, s_vertexBuffer, s_vertexMemory, 0 ) );

	VK_CHECK( qvkMapMemory( vk.device, s_vertexMemory, 0, VK_WHOLE_SIZE, 0, (void **)&s_mapped ) );
}

void vk_rail_shutdown( void ) {
	if ( s_mapped ) {
		qvkUnmapMemory( vk.device, s_vertexMemory );
		s_mapped = NULL;
	}
	qvkDestroyBuffer( vk.device, s_vertexBuffer, NULL );
	qvkFreeMemory( vk.device, s_vertexMemory, NULL );
}

void vk_rail_begin_frame( void ) {
	s_writeOffset = 0;
	s_regionBase = vk_current_frame_slot() * (uint32_t)VK_RAIL_SCRATCH_VERTS;
}

static void ResetGen( void ) {
	s_numGen = 0;
}

static void EmitTri( const float p0[3], const float uv0[2], const byte c0[4],
	const float p1[3], const float uv1[2], const byte c1[4],
	const float p2[3], const float uv2[2], const byte c2[4] ) {
	if ( s_numGen + 3 > VK_RAIL_MAX_GEN_VERTS ) {
		return;
	}
	VectorCopy( p0, s_genPos[s_numGen] ); s_genUV[s_numGen][0] = uv0[0]; s_genUV[s_numGen][1] = uv0[1]; memcpy( s_genColor[s_numGen], c0, 4 ); s_numGen++;
	VectorCopy( p1, s_genPos[s_numGen] ); s_genUV[s_numGen][0] = uv1[0]; s_genUV[s_numGen][1] = uv1[1]; memcpy( s_genColor[s_numGen], c1, 4 ); s_numGen++;
	VectorCopy( p2, s_genPos[s_numGen] ); s_genUV[s_numGen][0] = uv2[0]; s_genUV[s_numGen][1] = uv2[1]; memcpy( s_genColor[s_numGen], c2, 4 ); s_numGen++;
}

static void EmitQuad4( const float p[4][3], const float uv[4][2], const byte c[4][4], const int idx[6] ) {
	EmitTri( p[idx[0]], uv[idx[0]], c[idx[0]], p[idx[1]], uv[idx[1]], c[idx[1]], p[idx[2]], uv[idx[2]], c[idx[2]] );
	EmitTri( p[idx[3]], uv[idx[3]], c[idx[3]], p[idx[4]], uv[idx[4]], c[idx[4]], p[idx[5]], uv[idx[5]], c[idx[5]] );
}

static void GenSprite( const refEntity_t *ent, const vec3_t viewAxis[3], qboolean isMirror ) {
	vec3_t left, up;
	float p[4][3];
	float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	byte c[4][4];
	static const int idx[6] = { 0, 1, 3, 3, 1, 2 };
	int i;

	if ( ent->rotation == 0 ) {
		VectorScale( viewAxis[1], ent->radius, left );
		VectorScale( viewAxis[2], ent->radius, up );
	} else {
		float ang = (float)M_PI * ent->rotation / 180.0f;
		float s = sinf( ang ), cc = cosf( ang );
		VectorScale( viewAxis[1], cc * ent->radius, left );
		VectorMA( left, -s * ent->radius, viewAxis[2], left );
		VectorScale( viewAxis[2], cc * ent->radius, up );
		VectorMA( up, s * ent->radius, viewAxis[1], up );
	}
	if ( isMirror ) {
		VectorSubtract( vec3_origin, left, left );
	}

	VectorAdd( ent->origin, left, p[0] ); VectorAdd( p[0], up, p[0] );
	VectorSubtract( ent->origin, left, p[1] ); VectorAdd( p[1], up, p[1] );
	VectorSubtract( ent->origin, left, p[2] ); VectorSubtract( p[2], up, p[2] );
	VectorAdd( ent->origin, left, p[3] ); VectorSubtract( p[3], up, p[3] );

	for ( i = 0; i < 4; i++ ) {
		memcpy( c[i], ent->shaderRGBA, 4 );
	}

	EmitQuad4( p, uv, c, idx );
}

static void GenSplash( const refEntity_t *ent, qboolean isMirror ) {
	vec3_t left, up;
	float p[4][3];
	float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	byte c[4][4];
	static const int idx[6] = { 0, 1, 3, 3, 1, 2 };
	int i;

	VectorSet( left, -ent->radius, 0, 0 );
	VectorSet( up, 0, ent->radius, 0 );
	if ( isMirror ) {
		VectorSubtract( vec3_origin, left, left );
	}

	VectorAdd( ent->origin, left, p[0] ); VectorAdd( p[0], up, p[0] );
	VectorSubtract( ent->origin, left, p[1] ); VectorAdd( p[1], up, p[1] );
	VectorSubtract( ent->origin, left, p[2] ); VectorSubtract( p[2], up, p[2] );
	VectorAdd( ent->origin, left, p[3] ); VectorSubtract( p[3], up, p[3] );

	for ( i = 0; i < 4; i++ ) {
		memcpy( c[i], ent->shaderRGBA, 4 );
	}

	EmitQuad4( p, uv, c, idx );
}

static void GenBeam( const refEntity_t *ent ) {
#define NUM_BEAM_SEGS 6
	vec3_t direction, normalized_direction, perpvec;
	vec3_t start_points[NUM_BEAM_SEGS], end_points[NUM_BEAM_SEGS];
	byte color[4] = { 255, 0, 0, 255 };
	float uv0[2] = { 0, 0 };
	int i;

	VectorSubtract( ent->oldorigin, ent->origin, direction );
	VectorCopy( direction, normalized_direction );
	if ( VectorNormalize( normalized_direction ) == 0 ) {
		return;
	}

	PerpendicularVector( perpvec, normalized_direction );
	VectorScale( perpvec, 4, perpvec );

	for ( i = 0; i < NUM_BEAM_SEGS; i++ ) {
		RotatePointAroundVector( start_points[i], normalized_direction, perpvec, ( 360.0f / NUM_BEAM_SEGS ) * i );
		VectorAdd( start_points[i], direction, end_points[i] );
	}

	for ( i = 0; i < NUM_BEAM_SEGS; i++ ) {
		int n = ( i + 1 ) % NUM_BEAM_SEGS;
		EmitTri( start_points[i], uv0, color, end_points[i], uv0, color, start_points[n], uv0, color );
		EmitTri( end_points[i], uv0, color, end_points[n], uv0, color, start_points[n], uv0, color );
	}
#undef NUM_BEAM_SEGS
}

static void DoRailCoreGen( const vec3_t start, const vec3_t end, const vec3_t up, float len, float spanWidth, const byte baseColor[4] ) {
	float t = len / 256.0f;
	float spanWidth2 = -spanWidth;
	float p[4][3];
	float uv[4][2];
	byte c[4][4];
	static const int idx[6] = { 0, 1, 2, 2, 1, 3 };

	VectorMA( start, spanWidth, up, p[0] );
	uv[0][0] = 0; uv[0][1] = 0;
	c[0][0] = (byte)( baseColor[0] * 0.25f ); c[0][1] = (byte)( baseColor[1] * 0.25f ); c[0][2] = (byte)( baseColor[2] * 0.25f ); c[0][3] = baseColor[3];

	VectorMA( start, spanWidth2, up, p[1] );
	uv[1][0] = 0; uv[1][1] = 1;
	memcpy( c[1], baseColor, 4 );

	VectorMA( end, spanWidth, up, p[2] );
	uv[2][0] = t; uv[2][1] = 0;
	memcpy( c[2], baseColor, 4 );

	VectorMA( end, spanWidth2, up, p[3] );
	uv[3][0] = t; uv[3][1] = 1;
	memcpy( c[3], baseColor, 4 );

	EmitQuad4( p, uv, c, idx );
}

static void GenRailCore( const refEntity_t *ent, const vec3_t viewOrigin ) {
	vec3_t vec, v1, v2, right;
	float len;

	VectorSubtract( ent->origin, ent->oldorigin, vec );
	len = VectorNormalize( vec );

	VectorSubtract( ent->oldorigin, viewOrigin, v1 );
	VectorNormalize( v1 );
	VectorSubtract( ent->origin, viewOrigin, v2 );
	VectorNormalize( v2 );
	CrossProduct( v1, v2, right );
	VectorNormalize( right );

	DoRailCoreGen( ent->oldorigin, ent->origin, right, len, (float)r_railCoreWidth->integer, ent->shaderRGBA );
}

static void GenLightning( const refEntity_t *ent, const vec3_t viewOrigin ) {
	vec3_t vec, v1, v2, right, start, end;
	float len;
	int i;

	VectorCopy( ent->oldorigin, end );
	VectorCopy( ent->origin, start );

	VectorSubtract( end, start, vec );
	len = VectorNormalize( vec );

	VectorSubtract( start, viewOrigin, v1 );
	VectorNormalize( v1 );
	VectorSubtract( end, viewOrigin, v2 );
	VectorNormalize( v2 );
	CrossProduct( v1, v2, right );
	VectorNormalize( right );

	for ( i = 0; i < 4; i++ ) {
		vec3_t temp;
		DoRailCoreGen( start, end, right, len, 8.0f, ent->shaderRGBA );
		RotatePointAroundVector( temp, vec, right, 45.0f );
		VectorCopy( temp, right );
	}
}

static void GenRailRings( const refEntity_t *ent ) {
	vec3_t vec, right, up, start, end, dirStep, pos[4];
	float len, scale = 0.25f;
	int numSegs, i, j;
	byte color[4];
	static const int idx[6] = { 0, 1, 3, 3, 1, 2 };

	VectorCopy( ent->oldorigin, start );
	VectorCopy( ent->origin, end );

	VectorSubtract( end, start, vec );
	len = VectorNormalize( vec );
	MakeNormalVectors( vec, right, up );

	numSegs = (int)( len / r_railSegmentLength->value );
	if ( numSegs <= 0 ) {
		numSegs = 1;
	}
	if ( numSegs > 1 ) {
		numSegs--;
	}
	if ( numSegs > VK_RAIL_MAX_RING_SEGS ) {
		numSegs = VK_RAIL_MAX_RING_SEGS;
	}

	VectorScale( vec, r_railSegmentLength->value, dirStep );
	memcpy( color, ent->shaderRGBA, 4 );

	for ( j = 0; j < 4; j++ ) {
		float ang = DEG2RAD( 45 + j * 90 );
		float cc = cosf( ang ), ss = sinf( ang );
		vec3_t v;
		v[0] = ( right[0] * cc + up[0] * ss ) * scale * r_railWidth->integer;
		v[1] = ( right[1] * cc + up[1] * ss ) * scale * r_railWidth->integer;
		v[2] = ( right[2] * cc + up[2] * ss ) * scale * r_railWidth->integer;
		VectorAdd( start, v, pos[j] );
		if ( numSegs > 1 ) {
			VectorAdd( pos[j], dirStep, pos[j] );
		}
	}

	for ( i = 0; i < numSegs; i++ ) {
		float p[4][3];
		float uv[4][2];
		byte c[4][4];

		for ( j = 0; j < 4; j++ ) {
			VectorCopy( pos[j], p[j] );
			uv[j][0] = ( j < 2 ) ? 1.0f : 0.0f;
			uv[j][1] = ( j != 0 && j != 3 ) ? 1.0f : 0.0f;
			memcpy( c[j], color, 4 );
			VectorAdd( pos[j], dirStep, pos[j] );
		}

		EmitQuad4( p, uv, c, idx );
	}
}

static void DrawGenShaded( const refEntity_t *ent ) {
	shader_t *shader = R_GetShaderByHandle( ent->customShader );
	int s, v;

	if ( !shader || s_numGen <= 0 ) {
		return;
	}

	for ( s = 0; s < shader->numStages; s++ ) {
		const shaderStage_t *stage = &shader->stages[s];
		image_t *stageImage = R_GetStageImage( stage );
		VkPipeline pipeline;
		uint32_t firstVert;

		if ( !stageImage || stageImage->vk_descriptor == VK_NULL_HANDLE ||
			 s_writeOffset + (uint32_t)s_numGen > VK_RAIL_SCRATCH_VERTS ) {
			continue;
		}

		firstVert = s_writeOffset;

		for ( v = 0; v < s_numGen; v++ ) {
			byte stageColor[4];
			float stageUV[2];
			vk2d_vertex_t *out = &s_mapped[s_regionBase + s_writeOffset];

			R_CalcStageColorAlpha( stage, ent->shaderRGBA, s_genColor[v], stageColor );
			R_CalcStageTexCoord( stage, s_genUV[v][0], s_genUV[v][1], s_genPos[v], ent->shaderTexCoord, stageUV );

			out->pos[0] = s_genPos[v][0]; out->pos[1] = s_genPos[v][1]; out->pos[2] = s_genPos[v][2];
			out->color[0] = stageColor[0]; out->color[1] = stageColor[1]; out->color[2] = stageColor[2]; out->color[3] = stageColor[3];
			out->uv[0] = stageUV[0]; out->uv[1] = stageUV[1];
			s_writeOffset++;
		}

		pipeline = vk_getPipeline3DDepth( sizeof( vk2d_vertex_t ), stage->blendEnabled, stage->srcBlend, stage->dstBlend,
			vk_cullModeForShader( shader->cullType ), stage->alphaTestFunc, VK_FALSE, VK_FALSE, shader->polygonOffset, stage->depthWrite,
			stage->depthFunc );
		vk_bind_pipeline_cached( pipeline );
		vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, stageImage->vk_descriptor, 0, NULL );
		qvkCmdDraw( vk.command_buffer, (uint32_t)s_numGen, 1, firstVert, 0 );
	}
}

static void DrawGenFlat( void ) {
	image_t *white = R_GetWhiteImage();
	VkPipeline pipeline;
	uint32_t firstVert;
	int v;

	if ( !white || white->vk_descriptor == VK_NULL_HANDLE || s_numGen <= 0 ||
		 s_writeOffset + (uint32_t)s_numGen > VK_RAIL_SCRATCH_VERTS ) {
		return;
	}

	firstVert = s_writeOffset;
	for ( v = 0; v < s_numGen; v++ ) {
		vk2d_vertex_t *out = &s_mapped[s_regionBase + s_writeOffset];
		out->pos[0] = s_genPos[v][0]; out->pos[1] = s_genPos[v][1]; out->pos[2] = s_genPos[v][2];
		out->color[0] = s_genColor[v][0]; out->color[1] = s_genColor[v][1]; out->color[2] = s_genColor[v][2]; out->color[3] = s_genColor[v][3];
		out->uv[0] = s_genUV[v][0]; out->uv[1] = s_genUV[v][1];
		s_writeOffset++;
	}

	pipeline = vk_getPipeline3D( sizeof( vk2d_vertex_t ), VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE,
		VK_CULL_MODE_NONE, 0, VK_FALSE, VK_FALSE, VK_FALSE, VK_FALSE );
	vk_bind_pipeline_cached( pipeline );
	vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, white->vk_descriptor, 0, NULL );
	qvkCmdDraw( vk.command_buffer, (uint32_t)s_numGen, 1, firstVert, 0 );
}

void vk_rail_draw( const refEntity_t *entities, int numEntities, const float mvp[16], const float fogPush[12],
					const vec3_t viewAxis[3], const vec3_t viewOrigin, qboolean isMirror ) {
	float push_data[32];
	VkDeviceSize vb_offset;
	int e;

	if ( !s_mapped ) {
		return;
	}

	vb_offset = (VkDeviceSize)s_regionBase * sizeof( vk2d_vertex_t );

	memset( push_data, 0, sizeof( push_data ) );
	memcpy( push_data, mvp, 16 * sizeof( float ) );
	memcpy( push_data + 16, fogPush, 12 * sizeof( float ) );
	qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		0, sizeof( push_data ), push_data );
	qvkCmdBindVertexBuffers( vk.command_buffer, 0, 1, &s_vertexBuffer, &vb_offset );

	for ( e = 0; e < numEntities; e++ ) {
		const refEntity_t *ent = &entities[e];

		switch ( ent->reType ) {
		case RT_SPRITE:
			ResetGen();
			GenSprite( ent, viewAxis, isMirror );
			DrawGenShaded( ent );
			break;
		case RT_SPLASH:
			ResetGen();
			GenSplash( ent, isMirror );
			DrawGenShaded( ent );
			break;
		case RT_BEAM:
			ResetGen();
			GenBeam( ent );
			DrawGenFlat();
			break;
		case RT_RAIL_CORE:
			ResetGen();
			GenRailCore( ent, viewOrigin );
			DrawGenShaded( ent );
			break;
		case RT_RAIL_RINGS:
			ResetGen();
			GenRailRings( ent );
			DrawGenShaded( ent );
			break;
		case RT_LIGHTNING:
			ResetGen();
			GenLightning( ent, viewOrigin );
			DrawGenShaded( ent );
			break;
		default:
			break;
		}
	}
}
