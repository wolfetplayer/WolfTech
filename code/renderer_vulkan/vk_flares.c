// vk_flares.c -- coronas (RE_AddCoronaToScene). See vk_flares.h.
// Visibility is a 1-sample occlusion query per corona (unlike the classic GL1 glReadPixels trick in code/renderer/tr_flares.c): a depth-tested, color/depth-write-disabled quad is drawn at the corona's position, and the query issued VK_FRAMES_IN_FLIGHT frames ago for this same frame slot is read back -- that never blocks, since vk_begin_frame's fence wait already guarantees that slot's prior GPU work is done. Visible/hidden transitions fade linearly at r_flareFade instead of popping.
// The billboard is a screen-space quad, sized and faded the way code/renderer/tr_flares.c's RB_RenderFlare does it: a fraction of viewport width plus an 8/distance term, with intensity from r_flareCoeff. A corona therefore keeps its on-screen size as it recedes instead of shrinking like a world-space sprite. Spotlight coronas (flags bit 1) use the spotLight shader.

#include <string.h>
#include <math.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_pipelines.h"
#include "vk_frame.h"
#include "vk_cmd.h"
#include "glConfig.h"
#include "tr_shader.h"
#include "tr_shade_calc.h"
#include "tr_scene.h"
#include "tr_image.h"
#include "vk_flares.h"

#define MAX_FLARES ( MAX_SCENE_CORONAS + MAX_SCENE_DLIGHTS )
#define FLARE_SCRATCH_VERTS ( MAX_FLARES * 6 * 2 ) // one quad (6 verts) each for this frame's probes + billboards

#define FLARE_STDCOEFF 150.0f // code/renderer's FLARE_STDCOEFF
#define FLARE_PROBE_MIN_HALF_SIZE 1.0f

typedef struct {
	qboolean inUse;
	int id;
	int lastSeenFrame; // s_flareFrame value this id was last seen in the scene corona list
	qboolean visible; // state of last test
	qboolean spotlight; // flags bit 1 -- draw with the spotLight shader
	int fadeStartTime; // fd->time the current visible/hidden state began
	float drawIntensity; // 0..1; may be nonzero while fading out even after visible has gone false
	float distance; // view-space depth of the corona, for the screen-size/intensity formulas
	vec3_t origin;
	vec3_t color;
} flare_t;

static flare_t s_flares[MAX_FLARES];
static int s_flareFrame;

static VkQueryPool s_queryPool;
static qboolean s_queryPoolReady;
static uint32_t s_queryRegionBase; // this frame's slot * MAX_FLARES -- see vk_flares_begin_frame

static VkBuffer s_vertexBuffer;
static VkDeviceMemory s_vertexMemory;
static vk2d_vertex_t *s_mapped;
static uint32_t s_writeOffset; // absolute index into s_mapped -- starts each frame at its slot's region base, not 0
static uint32_t s_writeRegionEnd; // s_writeOffset must stay below this (one past this frame's region)

static cvar_t *r_flares;
static cvar_t *r_flareSize;
static cvar_t *r_flareFade;
static cvar_t *r_flareCoeff;

static qhandle_t s_flareShaderHandle;
static qhandle_t s_spotFlareShaderHandle;
static qboolean s_flareShaderLooked;

typedef struct {
	vec3_t origin;
	vec3_t color;
	int id;
	int flags;
} flareSource_t;

extern uint32_t vk_find_memory_type( uint32_t type_bits, VkMemoryPropertyFlags properties );

void vk_flares_init( void ) {
	VkQueryPoolCreateInfo pool_desc;
	VkBufferCreateInfo buf_desc;
	VkMemoryRequirements mem_reqs;
	VkMemoryAllocateInfo alloc_info;

	r_flares = ri.Cvar_Get( "r_flares", "1", CVAR_ARCHIVE );
	r_flareSize = ri.Cvar_Get( "r_flareSize", "40", CVAR_ARCHIVE );
	r_flareFade = ri.Cvar_Get( "r_flareFade", "5", CVAR_ARCHIVE );
	r_flareCoeff = ri.Cvar_Get( "r_flareCoeff", "150", CVAR_ARCHIVE );

	memset( &pool_desc, 0, sizeof( pool_desc ) );
	pool_desc.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
	pool_desc.queryType = VK_QUERY_TYPE_OCCLUSION;
	pool_desc.queryCount = MAX_FLARES * VK_FRAMES_IN_FLIGHT; // one region per frame slot -- see vk_flares_begin_frame
	VK_CHECK( qvkCreateQueryPool( vk.device, &pool_desc, NULL, &s_queryPool ) );
	s_queryPoolReady = qtrue;

	buf_desc.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buf_desc.pNext = NULL;
	buf_desc.flags = 0;
	buf_desc.size = (VkDeviceSize)FLARE_SCRATCH_VERTS * VK_FRAMES_IN_FLIGHT * sizeof( vk2d_vertex_t );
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

	vk_flares_clear();
}

void vk_flares_shutdown( void ) {
	if ( s_queryPoolReady ) {
		qvkDestroyQueryPool( vk.device, s_queryPool, NULL );
		s_queryPoolReady = qfalse;
	}
	if ( s_mapped ) {
		qvkUnmapMemory( vk.device, s_vertexMemory );
		s_mapped = NULL;
	}
	qvkDestroyBuffer( vk.device, s_vertexBuffer, NULL );
	qvkFreeMemory( vk.device, s_vertexMemory, NULL );

	s_flareShaderHandle = 0;
	s_spotFlareShaderHandle = 0;
	s_flareShaderLooked = qfalse;
}

void vk_flares_clear( void ) {
	memset( s_flares, 0, sizeof( s_flares ) );
	s_flareFrame = 0;
}

void vk_flares_begin_frame( void ) {
	uint32_t slot = vk_current_frame_slot();

	s_writeOffset = (uint32_t)FLARE_SCRATCH_VERTS * slot;
	s_writeRegionEnd = s_writeOffset + (uint32_t)FLARE_SCRATCH_VERTS;
	s_queryRegionBase = (uint32_t)MAX_FLARES * slot;

	if ( !s_queryPoolReady ) {
		return;
	}
	// Only this slot's own queries -- the other slot's may still be executing from a frame that hasn't finished yet.
	qvkCmdResetQueryPool( vk.command_buffer, s_queryPool, s_queryRegionBase, MAX_FLARES );
}

static flare_t *FindOrAllocFlare( int id ) {
	int i, oldest = 0;
	flare_t *free_slot = NULL;

	for ( i = 0; i < MAX_FLARES; i++ ) {
		if ( s_flares[i].inUse && s_flares[i].id == id ) {
			return &s_flares[i];
		}
		if ( !s_flares[i].inUse && !free_slot ) {
			free_slot = &s_flares[i];
		}
		if ( s_flares[i].lastSeenFrame < s_flares[oldest].lastSeenFrame ) {
			oldest = i;
		}
	}

	// table full -- steal the stalest slot rather than dropping the newest corona
	free_slot = free_slot ? free_slot : &s_flares[oldest];
	memset( free_slot, 0, sizeof( *free_slot ) );
	return free_slot;
}

static void BuildBillboardCorners( vec3_t out[4], const vec3_t origin, const vec3_t right, const vec3_t up, float halfSize ) {
	vec3_t rightScaled, upScaled;

	VectorScale( right, halfSize, rightScaled );
	VectorScale( up, halfSize, upScaled );

	VectorSubtract( origin, rightScaled, out[0] ); VectorSubtract( out[0], upScaled, out[0] );
	VectorAdd( origin, rightScaled, out[1] );      VectorSubtract( out[1], upScaled, out[1] );
	VectorAdd( origin, rightScaled, out[2] );      VectorAdd( out[2], upScaled, out[2] );
	VectorSubtract( origin, rightScaled, out[3] ); VectorAdd( out[3], upScaled, out[3] );
}

// Fan-triangulates the quad's 4 corners into 6 verts (2 triangles), matching vk_poly.c's non-indexed convention.
static void EmitQuadFan( vk2d_vertex_t *out, const vec3_t corners[4], const byte colors[4][4], const float uvs[4][2] ) {
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	int i;

	for ( i = 0; i < 6; i++ ) {
		int c = order[i];
		VectorCopy( corners[c], out[i].pos );
		out[i].color[0] = colors[c][0]; out[i].color[1] = colors[c][1]; out[i].color[2] = colors[c][2]; out[i].color[3] = colors[c][3];
		out[i].uv[0] = uvs[c][0]; out[i].uv[1] = uvs[c][1];
	}
}

static void PushTransform( const float viewProj[16], const float fogPush[12] ) {
	float push_data[32];

	memset( push_data, 0, sizeof( push_data ) );
	memcpy( push_data, viewProj, 16 * sizeof( float ) );
	memcpy( push_data + 16, fogPush, 12 * sizeof( float ) );
	qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		0, sizeof( push_data ), push_data );
}

// Screen pixels (0,0 top-left) -> Vulkan NDC, the same mapping vk_draw2d.c uses for its quads.
static void PushScreenTransform( int width, int height ) {
	float push_data[32];

	memset( push_data, 0, sizeof( push_data ) );
	push_data[0] = 2.0f / (float)width;
	push_data[5] = 2.0f / (float)height;
	push_data[10] = 1.0f;
	push_data[12] = -1.0f;
	push_data[13] = -1.0f;
	push_data[15] = 1.0f;

	qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		0, sizeof( push_data ), push_data );
}

static qboolean ProjectToScreen( const float viewProj[16], const vec3_t origin, int width, int height, float *outX, float *outY ) {
	float cx, cy, cw;

	cx = viewProj[0] * origin[0] + viewProj[4] * origin[1] + viewProj[8] * origin[2] + viewProj[12];
	cy = viewProj[1] * origin[0] + viewProj[5] * origin[1] + viewProj[9] * origin[2] + viewProj[13];
	cw = viewProj[3] * origin[0] + viewProj[7] * origin[1] + viewProj[11] * origin[2] + viewProj[15];

	if ( cw <= 0.0f ) {
		return qfalse;
	}

	*outX = ( cx / cw * 0.5f + 0.5f ) * (float)width;
	*outY = ( cy / cw * 0.5f + 0.5f ) * (float)height;
	return qtrue;
}

// Depth-tests a tiny quad at the corona's position, wrapped in an occlusion query read back next frame (see
// this file's header comment). Skipped if the corona is behind the camera -- clip-space w<=0 there, not worth
// the projection math just to discard it.
static void IssueOcclusionProbe( const vec3_t origin, const vec3_t right, const vec3_t up, float distance, uint32_t queryIndex ) {
	vec3_t corners[4];
	static const byte white[4][4] = { { 255, 255, 255, 255 }, { 255, 255, 255, 255 }, { 255, 255, 255, 255 }, { 255, 255, 255, 255 } };
	static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	float halfSize = distance * 0.01f;

	if ( halfSize < FLARE_PROBE_MIN_HALF_SIZE ) {
		halfSize = FLARE_PROBE_MIN_HALF_SIZE;
	}
	if ( s_writeOffset + 6 > s_writeRegionEnd ) {
		return;
	}

	BuildBillboardCorners( corners, origin, right, up, halfSize );
	EmitQuadFan( &s_mapped[s_writeOffset], corners, white, uv );

	qvkCmdBeginQuery( vk.command_buffer, s_queryPool, queryIndex, 0 );
	qvkCmdDraw( vk.command_buffer, 6, 1, s_writeOffset, 0 );
	qvkCmdEndQuery( vk.command_buffer, s_queryPool, queryIndex );

	s_writeOffset += 6;
}

static qboolean ReadLastProbeResult( uint32_t queryIndex ) {
	uint64_t sampleCount = 0;

	if ( qvkGetQueryPoolResults( vk.device, s_queryPool, queryIndex, 1, sizeof( sampleCount ), &sampleCount,
			sizeof( sampleCount ), VK_QUERY_RESULT_64_BIT ) != VK_SUCCESS ) {
		return qfalse; // not ready yet (e.g. this slot was never issued) -- treat as "not visible" this frame
	}
	return sampleCount > 0;
}

// r_flareFade is a rate: 1/rate is how long a full visible<->hidden transition takes.
static int FlareFadeMs( void ) {
	float rate = r_flareFade->value;

	if ( rate < 0.001f ) {
		rate = 0.001f;
	}
	return (int)( 1000.0f / rate );
}

static void UpdateFade( flare_t *f, qboolean nowVisible, int timeMs ) {
	float elapsed, fade;

	if ( nowVisible != f->visible ) {
		f->visible = nowVisible;
		f->fadeStartTime = timeMs;
	}

	elapsed = (float)( timeMs - f->fadeStartTime ) / (float)FlareFadeMs();
	fade = f->visible ? elapsed : 1.0f - elapsed;
	f->drawIntensity = fade < 0.0f ? 0.0f : ( fade > 1.0f ? 1.0f : fade );
}

static void DrawScreenFlare( const flare_t *f, const float viewProj[16], int width, int height ) {
	shader_t *shader;
	vec3_t corners[4];
	float screenX, screenY, distance, size, coeff, factor, intensity;
	byte baseColor[4];
	int s, c;
	static const float baseUV[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };

	if ( !ProjectToScreen( viewProj, f->origin, width, height, &screenX, &screenY ) ) {
		return;
	}

	distance = f->distance;
	if ( distance < 1.0f ) {
		distance = 1.0f;
	}

	coeff = r_flareCoeff->value;
	if ( coeff <= 0.0f ) {
		coeff = FLARE_STDCOEFF;
	}

	size = (float)width * ( r_flareSize->value / 640.0f + 8.0f / distance );
	factor = distance + size * sqrtf( coeff );
	intensity = coeff * size * size / ( factor * factor );

	if ( size <= 0.0f || intensity <= 0.0f ) {
		return;
	}

	if ( screenX + size < 0.0f || screenX - size > (float)width ||
		 screenY + size < 0.0f || screenY - size > (float)height ) {
		return;
	}

	if ( !s_flareShaderLooked ) {
		s_flareShaderHandle = RE_RegisterShaderInternal( "flareShader", qfalse );
		s_spotFlareShaderHandle = RE_RegisterShaderInternal( "spotLight", qfalse );
		s_flareShaderLooked = qtrue;
	}
	shader = R_GetShaderByHandle( f->spotlight ? s_spotFlareShaderHandle : s_flareShaderHandle );

	corners[0][0] = screenX - size; corners[0][1] = screenY - size; corners[0][2] = 0.0f;
	corners[1][0] = screenX + size; corners[1][1] = screenY - size; corners[1][2] = 0.0f;
	corners[2][0] = screenX + size; corners[2][1] = screenY + size; corners[2][2] = 0.0f;
	corners[3][0] = screenX - size; corners[3][1] = screenY + size; corners[3][2] = 0.0f;

	baseColor[0] = (byte)( MIN( MAX( f->color[0] * f->drawIntensity * intensity, 0.0f ), 1.0f ) * 255.0f );
	baseColor[1] = (byte)( MIN( MAX( f->color[1] * f->drawIntensity * intensity, 0.0f ), 1.0f ) * 255.0f );
	baseColor[2] = (byte)( MIN( MAX( f->color[2] * f->drawIntensity * intensity, 0.0f ), 1.0f ) * 255.0f );
	baseColor[3] = (byte)( MIN( MAX( f->drawIntensity, 0.0f ), 1.0f ) * 255.0f );

	for ( s = 0; s < shader->numStages; s++ ) {
		const shaderStage_t *stage = &shader->stages[s];
		image_t *stageImage = R_GetStageImage( stage );
		byte stageColors[4][4];
		float stageUVs[4][2];
		VkPipeline pipeline;

		if ( !stageImage || stageImage->vk_descriptor == VK_NULL_HANDLE || s_writeOffset + 6 > s_writeRegionEnd ) {
			continue;
		}

		for ( c = 0; c < 4; c++ ) {
			memcpy( stageColors[c], baseColor, 4 );
			R_CalcStageTexCoord( stage, baseUV[c][0], baseUV[c][1], f->origin, NULL, stageUVs[c] );
		}

		EmitQuadFan( &s_mapped[s_writeOffset], corners, stageColors, stageUVs );

		pipeline = vk_getPipeline2D( stage->blendEnabled, stage->srcBlend, stage->dstBlend );
		vk_bind_pipeline_cached( pipeline );
		vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, stageImage->vk_descriptor, 0, NULL );
		qvkCmdDraw( vk.command_buffer, 6, 1, s_writeOffset, 0 );
		s_writeOffset += 6;
	}
}

static int CollectFlareSources( flareSource_t *out, int maxOut ) {
	const sceneCorona_t *coronas;
	const dlight_t *dlights;
	int numCoronas, numDlights, count = 0;
	int i, mode = r_flares->integer;

	if ( mode == 1 || mode == 3 ) {
		coronas = R_GetSceneCoronas( &numCoronas );
		for ( i = 0; i < numCoronas && count < maxOut; i++ ) {
			VectorCopy( coronas[i].origin, out[count].origin );
			VectorCopy( coronas[i].color, out[count].color );
			out[count].id = coronas[i].id;
			out[count].flags = coronas[i].flags;
			count++;
		}
	}

	if ( mode >= 2 ) {
		dlights = R_GetSceneDlights( &numDlights );
		for ( i = 0; i < numDlights && count < maxOut; i++ ) {
			VectorCopy( dlights[i].origin, out[count].origin );
			VectorCopy( dlights[i].color, out[count].color );
			out[count].id = -( i + 1 );
			out[count].flags = 1;
			count++;
		}
	}

	return count;
}

void vk_flares_draw( const refdef_t *fd, const float viewProj[16], const float fogPush[12] ) {
	flareSource_t sources[MAX_FLARES];
	int numSources, i, width, height;
	vec3_t right, up;
	VkDeviceSize vb_offset = 0;

	if ( !r_flares->integer || !s_queryPoolReady ) {
		return;
	}

	R_GetWinResolution( &width, &height );

	numSources = CollectFlareSources( sources, MAX_FLARES );
	VectorCopy( fd->viewaxis[1], right );
	VectorCopy( fd->viewaxis[2], up );

	s_flareFrame++;

	qvkCmdBindVertexBuffers( vk.command_buffer, 0, 1, &s_vertexBuffer, &vb_offset );

	// Pass 1: this frame's flare sources -- read back last frame's probe, fade, issue this frame's probe.
	if ( numSources > 0 ) {
		PushTransform( viewProj, fogPush );
		vk_bind_pipeline_cached( vk.pipeline_occlusion_probe );
		// Writes neither depth nor color (see vk.pipeline_occlusion_probe's creation) so the texture
		// bound here never actually shows -- white anyway, to stay consistent with other vertex-colored
		// debug/dummy draws rather than the unrelated "shader failed to resolve" default.
		vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, R_GetWhiteImage()->vk_descriptor, 0, NULL );
	}

	for ( i = 0; i < numSources; i++ ) {
		const flareSource_t *src = &sources[i];
		flare_t *f = FindOrAllocFlare( src->id );
		vec3_t toFlare;
		float distance;
		qboolean inFront, callerVisible, nowVisible;
		uint32_t queryIndex = s_queryRegionBase + (uint32_t)( f - s_flares );

		VectorSubtract( src->origin, fd->vieworg, toFlare );
		distance = DotProduct( toFlare, fd->viewaxis[0] );
		inFront = distance > 0.0f;
		callerVisible = ( src->flags & 1 ) != 0;

		if ( !f->inUse || f->lastSeenFrame != s_flareFrame - 1 ) {
			// brand new, or this id dropped out and came back -- start a fresh fade instead of popping
			f->visible = qfalse;
			f->fadeStartTime = fd->time - FlareFadeMs();
		}

		nowVisible = inFront && callerVisible && ReadLastProbeResult( queryIndex );
		UpdateFade( f, nowVisible, fd->time );

		f->inUse = qtrue;
		f->id = src->id;
		f->lastSeenFrame = s_flareFrame;
		f->spotlight = ( src->flags & 2 ) != 0;
		f->distance = distance;
		VectorCopy( src->origin, f->origin );
		VectorCopy( src->color, f->color );

		// Issued unconditionally (even if the caller's flag says hidden) so a corona that goes hidden still
		// fades out properly next time it's visible again, instead of popping -- see this file's header comment.
		if ( inFront ) {
			IssueOcclusionProbe( src->origin, right, up, distance, queryIndex );
		}
	}

	// Pass 2: ids that stopped being added this frame (left the snapshot/PVS) -- keep fading, don't pop.
	for ( i = 0; i < MAX_FLARES; i++ ) {
		flare_t *f = &s_flares[i];

		if ( !f->inUse || f->lastSeenFrame == s_flareFrame ) {
			continue;
		}
		UpdateFade( f, qfalse, fd->time );
		if ( f->drawIntensity <= 0.0f ) {
			f->inUse = qfalse;
		}
	}

	// Pass 3: draw whatever's still got nonzero intensity, through the flare shader's real stages.
	PushScreenTransform( width, height );
	for ( i = 0; i < MAX_FLARES; i++ ) {
		const flare_t *f = &s_flares[i];
		if ( f->inUse && f->drawIntensity > 0.0f ) {
			DrawScreenFlare( f, viewProj, width, height );
		}
	}
}
