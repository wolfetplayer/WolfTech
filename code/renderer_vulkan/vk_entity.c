// vk_entity.c -- CPU-skinned entity mesh rendering (MD3/MDC frame-morph, MDS/MDM bone-weighted), see vk_entity.h.

#include <string.h>
#include <stdlib.h>
#include <math.h>

#include "VKimpl.h"
#include "vk_instance.h"
#include "vk_pipelines.h"
#include "vk_shaders.h"
#include "vk_frame.h"
#include "vk_cmd.h"
#include "vk_image.h"
#include "glConfig.h"
#include "tr_image.h"
#include "tr_shader.h"
#include "tr_shade_calc.h"
#include "tr_model.h"
#include "tr_skin.h"
#include "tr_bones.h"
#include "tr_light.h"
#include "tr_fog.h"
#include "tr_main.h"
#include "tr_portal.h"
#include "tr_scene.h"
#include "vk_world.h"
#include "vk_shadows.h"
#include "vk_profile.h"
#include "vk_entity.h"

// Same falloff shape the opengl1 renderer uses for dlight contributions to entity lighting.
#define DLIGHT_AT_RADIUS 16.0f
#define DLIGHT_MINIMUM_RADIUS 16.0f

// 4x the old single-scene budget: shared across every scene drawn in one real frame (sky-portal, main, view-weapon -- see CG_RenderViewWeapon), not just one.
// The view weapon is drawn last, so anything that needlessly consumes this budget drops it first; see DrawLerpSurface's static-envmap path.
#define ENTITY_MAX_VERTS ( 65536 * 4 )
#define ENTITY_MAX_INDEXES ( 262144 * 4 )

#define MDC_DIST_SCALE 0.05f
#define MDC_MAX_OFS 127.0f

#define SKIN_SCRATCH_VERTS 40000
static vec3_t s_skinScratch[SKIN_SCRATCH_VERTS];
static vec3_t s_skinNormalScratch[SKIN_SCRATCH_VERTS];

typedef struct {
	float pos[3];
	float uv[2];
	float localPos[3];
	float normal[3];
} entityBaseVert_t;
static entityBaseVert_t s_baseScratch[SKIN_SCRATCH_VERTS];

// RF_DEPTHHACK: code/renderer's glDepthRange(0, 0.3) weapon hack, reverse-Z equivalent.
static void SetDepthRange( qboolean weaponHack ) {
	int width, height;
	VkViewport viewport;

	R_GetWinResolution( &width, &height );
	viewport.x = 0.0f;
	viewport.y = 0.0f;
	viewport.width = (float)width;
	viewport.height = (float)height;
	viewport.minDepth = weaponHack ? 0.7f : 0.0f;
	viewport.maxDepth = 1.0f;
	qvkCmdSetViewport( vk.command_buffer, 0, 1, &viewport );
}

static VkBuffer s_indexBuffer;
static VkDeviceMemory s_indexMemory;
static uint32_t *s_indexMapped;

// Dynamic (color/uv only) buffers for the GPU vertex-lerp path (MD3/MDC, see vk_entity_register_model); position/normal/tangent come from each model's static per-surface buffer instead. Indices are plain integers agnostic to which vertex buffer they pair with, so this path reuses s_indexBuffer/s_idxWrite.
static VkBuffer s_lerpVertexBuffer;
static VkDeviceMemory s_lerpVertexMemory;
static vkEntityDynamicVert_t *s_lerpVertexMapped;

static VkBuffer s_lerpMtVertexBuffer;
static VkDeviceMemory s_lerpMtVertexMemory;
static vkEntityDynamicMTVert_t *s_lerpMtVertexMapped;

static VkBuffer s_lerpBindlessVertexBuffer;
static VkDeviceMemory s_lerpBindlessVertexMemory;
static vkEntityDynamicBindlessVert_t *s_lerpBindlessVertexMapped;

static uint32_t s_lerpVertWrite;
static uint32_t s_lerpMtVertWrite;
static uint32_t s_lerpBindlessVertWrite;
static uint32_t s_lerpVertRegionBase;
static uint32_t s_lerpMtVertRegionBase;
static uint32_t s_lerpBindlessVertRegionBase;

#define MAX_INSTANCED_ENTITIES 512
static VkBuffer s_instanceBuffer;
static VkDeviceMemory s_instanceMemory;
static vkEntityInstanceVert_t *s_instanceMapped;
static uint32_t s_instanceWrite;
static uint32_t s_instanceRegionBase;

// Bone-matrix UBO for the GPU bone-skinning path (MDS/MDM): one MDX_MAX_BONES-sized mat4 array per skinned entity drawn this frame (bones are shared across all of one entity's surfaces, so this is written once per entity, not per surface -- see WriteBoneMatricesMDS/MDM). s_skinDescriptorSet is the one persistent descriptor set pointing at the whole buffer; each draw rebinds it with a different dynamic offset instead of allocating a set per entity.
#define MAX_SKINNED_ENTITY_DRAWS 256
static VkBuffer s_boneUboBuffer;
static VkDeviceMemory s_boneUboMemory;
static byte *s_boneUboMapped;
static VkDeviceSize s_boneUboStride; // MDX_MAX_BONES * sizeof(mat4), rounded up to the device's minUniformBufferOffsetAlignment
static VkDescriptorPool s_skinDescriptorPool;
static VkDescriptorSet s_skinDescriptorSet;
static uint32_t s_boneUboWrite;
static VkDeviceSize s_boneUboRegionBase;

#define MAX_SKIN_INSTANCE_SLOTS MAX_SKINNED_ENTITY_DRAWS
#define MAX_INSTANCE_SURFACES_SKIN 32

static cvar_t *r_vk_skinInstancing;

static VkBuffer s_skinInstBoneBuffer;
static VkDeviceMemory s_skinInstBoneMemory;
static float *s_skinInstBoneMapped;

static VkBuffer s_skinInstDataBuffer;
static VkDeviceMemory s_skinInstDataMemory;
static vkSkinInstanceData_t *s_skinInstDataMapped;

static VkDescriptorPool s_skinInstDescriptorPool;
static VkDescriptorSet s_skinInstDescriptorSet;

static uint32_t s_skinInstWrite;
static uint32_t s_skinInstRegionBase;

// Shared index write cursor into s_indexMapped (plain integers, agnostic to which vertex buffer they pair with -- both the lerp and skin immediate-draw paths share it); persists across every vk_entity_draw_all call this frame, reset only in vk_entity_begin_frame.
static uint32_t s_idxWrite;

// This frame's region within each (now VK_FRAMES_IN_FLIGHT-sized) buffer; the write cursors above stay region-relative, added in at write/bind time.
static uint32_t s_idxRegionBase;

static cvar_t *r_showtris;
static qboolean s_showtrisEntities = qfalse; // set once per vk_entity_draw_all call, read by DrawLerpSurface/DrawSkinSurface

void vk_entity_begin_frame( void ) {
	s_idxWrite = 0;
	s_lerpVertWrite = 0;
	s_lerpMtVertWrite = 0;
	s_lerpVertRegionBase = vk_current_frame_slot() * (uint32_t)ENTITY_MAX_VERTS;
	s_lerpMtVertRegionBase = vk_current_frame_slot() * (uint32_t)ENTITY_MAX_VERTS;
	if ( vk.bindless ) {
		s_lerpBindlessVertWrite = 0;
		s_lerpBindlessVertRegionBase = vk_current_frame_slot() * (uint32_t)ENTITY_MAX_VERTS;
	}
	s_idxRegionBase = vk_current_frame_slot() * (uint32_t)ENTITY_MAX_INDEXES;
	s_boneUboWrite = 0;
	s_boneUboRegionBase = (VkDeviceSize)vk_current_frame_slot() * MAX_SKINNED_ENTITY_DRAWS * s_boneUboStride;
	s_instanceWrite = 0;
	s_instanceRegionBase = vk_current_frame_slot() * (uint32_t)MAX_INSTANCED_ENTITIES;
	s_skinInstWrite = 0;
	s_skinInstRegionBase = vk_current_frame_slot() * (uint32_t)MAX_SKIN_INSTANCE_SLOTS;
}

extern uint32_t vk_find_memory_type( uint32_t type_bits, VkMemoryPropertyFlags properties );

static void create_mapped_buffer( VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer *outBuffer, VkDeviceMemory *outMemory, void **outMapped ) {
	VkBufferCreateInfo buf_desc;
	buf_desc.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buf_desc.pNext = NULL;
	buf_desc.flags = 0;
	buf_desc.size = size;
	buf_desc.usage = usage;
	buf_desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	buf_desc.queueFamilyIndexCount = 0;
	buf_desc.pQueueFamilyIndices = NULL;
	VK_CHECK( qvkCreateBuffer( vk.device, &buf_desc, NULL, outBuffer ) );

	VkMemoryRequirements mem_reqs;
	qvkGetBufferMemoryRequirements( vk.device, *outBuffer, &mem_reqs );

	vk_allocate_memory_preferred( &mem_reqs,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, outMemory );
	VK_CHECK( qvkBindBufferMemory( vk.device, *outBuffer, *outMemory, 0 ) );

	VK_CHECK( qvkMapMemory( vk.device, *outMemory, 0, VK_WHOLE_SIZE, 0, outMapped ) );
}

static void destroy_mapped_buffer( VkBuffer buffer, VkDeviceMemory memory, void *mapped ) {
	if ( mapped ) {
		qvkUnmapMemory( vk.device, memory );
	}
	qvkDestroyBuffer( vk.device, buffer, NULL );
	qvkFreeMemory( vk.device, memory, NULL );
}

static void FreeModelAnimData( model_t *mod ); // defined below, alongside vk_entity_register_model
static qhandle_t ResolveShaderDirect( qhandle_t customShader, qhandle_t customSkin, const char *surfaceName, qhandle_t bakedShader ); // defined below, alongside ResolveShader
static qhandle_t ResolveShader( qhandle_t customShader, qhandle_t customSkin, const char *surfaceName, int numShaders, const void *shadersPtr ); // defined below, alongside vk_entity_draw_all

void vk_entity_init( void ) {
	create_mapped_buffer( (VkDeviceSize)ENTITY_MAX_INDEXES * VK_FRAMES_IN_FLIGHT * sizeof( uint32_t ), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
		&s_indexBuffer, &s_indexMemory, (void **)&s_indexMapped );
	create_mapped_buffer( (VkDeviceSize)ENTITY_MAX_VERTS * VK_FRAMES_IN_FLIGHT * sizeof( vkEntityDynamicVert_t ), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		&s_lerpVertexBuffer, &s_lerpVertexMemory, (void **)&s_lerpVertexMapped );
	create_mapped_buffer( (VkDeviceSize)ENTITY_MAX_VERTS * VK_FRAMES_IN_FLIGHT * sizeof( vkEntityDynamicMTVert_t ), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		&s_lerpMtVertexBuffer, &s_lerpMtVertexMemory, (void **)&s_lerpMtVertexMapped );
	if ( vk.bindless ) {
		create_mapped_buffer( (VkDeviceSize)ENTITY_MAX_VERTS * VK_FRAMES_IN_FLIGHT * sizeof( vkEntityDynamicBindlessVert_t ), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
			&s_lerpBindlessVertexBuffer, &s_lerpBindlessVertexMemory, (void **)&s_lerpBindlessVertexMapped );
	}
	create_mapped_buffer( (VkDeviceSize)MAX_INSTANCED_ENTITIES * VK_FRAMES_IN_FLIGHT * sizeof( vkEntityInstanceVert_t ), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		&s_instanceBuffer, &s_instanceMemory, (void **)&s_instanceMapped );

	{
		VkDeviceSize rawSize = (VkDeviceSize)MDX_MAX_BONES * 16 * sizeof( float );
		VkDeviceSize align = vk.deviceProperties.limits.minUniformBufferOffsetAlignment;
		VkDescriptorPoolSize poolSize;
		VkDescriptorPoolCreateInfo poolDesc;
		VkDescriptorSetAllocateInfo allocInfo;
		VkDescriptorBufferInfo bufInfo;
		VkWriteDescriptorSet write;

		s_boneUboStride = align > 0 ? ( ( rawSize + align - 1 ) / align ) * align : rawSize;

		create_mapped_buffer( s_boneUboStride * MAX_SKINNED_ENTITY_DRAWS * VK_FRAMES_IN_FLIGHT, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			&s_boneUboBuffer, &s_boneUboMemory, (void **)&s_boneUboMapped );

		poolSize.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		poolSize.descriptorCount = 1;
		poolDesc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolDesc.pNext = NULL;
		poolDesc.flags = 0;
		poolDesc.maxSets = 1;
		poolDesc.poolSizeCount = 1;
		poolDesc.pPoolSizes = &poolSize;
		VK_CHECK( qvkCreateDescriptorPool( vk.device, &poolDesc, NULL, &s_skinDescriptorPool ) );

		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.pNext = NULL;
		allocInfo.descriptorPool = s_skinDescriptorPool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &vk.skin_set_layout;
		VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, &s_skinDescriptorSet ) );

		bufInfo.buffer = s_boneUboBuffer;
		bufInfo.offset = 0;
		bufInfo.range = s_boneUboStride; // the dynamic offset at bind time selects which slot's worth of bytes this covers

		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.pNext = NULL;
		write.dstSet = s_skinDescriptorSet;
		write.dstBinding = 0;
		write.dstArrayElement = 0;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		write.pImageInfo = NULL;
		write.pBufferInfo = &bufInfo;
		write.pTexelBufferView = NULL;
		qvkUpdateDescriptorSets( vk.device, 1, &write, 0, NULL );
	}

	if ( !r_vk_skinInstancing ) {
		r_vk_skinInstancing = ri.Cvar_Get( "r_vk_skinInstancing", "1", 0 );
	}

	if ( vk.bindless ) {
		VkDeviceSize boneArenaSize = (VkDeviceSize)MDX_MAX_BONES * 16 * sizeof( float ) * MAX_SKIN_INSTANCE_SLOTS * VK_FRAMES_IN_FLIGHT;
		VkDeviceSize instDataSize = (VkDeviceSize)sizeof( vkSkinInstanceData_t ) * MAX_SKIN_INSTANCE_SLOTS * VK_FRAMES_IN_FLIGHT;
		VkDescriptorPoolSize poolSize;
		VkDescriptorPoolCreateInfo poolDesc;
		VkDescriptorSetAllocateInfo allocInfo;
		VkDescriptorBufferInfo bufInfos[2];
		VkWriteDescriptorSet writes[2];

		create_mapped_buffer( boneArenaSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			&s_skinInstBoneBuffer, &s_skinInstBoneMemory, (void **)&s_skinInstBoneMapped );
		create_mapped_buffer( instDataSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			&s_skinInstDataBuffer, &s_skinInstDataMemory, (void **)&s_skinInstDataMapped );

		poolSize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		poolSize.descriptorCount = 2;
		poolDesc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolDesc.pNext = NULL;
		poolDesc.flags = 0;
		poolDesc.maxSets = 1;
		poolDesc.poolSizeCount = 1;
		poolDesc.pPoolSizes = &poolSize;
		VK_CHECK( qvkCreateDescriptorPool( vk.device, &poolDesc, NULL, &s_skinInstDescriptorPool ) );

		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.pNext = NULL;
		allocInfo.descriptorPool = s_skinInstDescriptorPool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &vk.skin_instanced_set_layout;
		VK_CHECK( qvkAllocateDescriptorSets( vk.device, &allocInfo, &s_skinInstDescriptorSet ) );

		bufInfos[0].buffer = s_skinInstBoneBuffer;
		bufInfos[0].offset = 0;
		bufInfos[0].range = VK_WHOLE_SIZE;
		bufInfos[1].buffer = s_skinInstDataBuffer;
		bufInfos[1].offset = 0;
		bufInfos[1].range = VK_WHOLE_SIZE;

		writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[0].pNext = NULL;
		writes[0].dstSet = s_skinInstDescriptorSet;
		writes[0].dstBinding = 0;
		writes[0].dstArrayElement = 0;
		writes[0].descriptorCount = 1;
		writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[0].pImageInfo = NULL;
		writes[0].pBufferInfo = &bufInfos[0];
		writes[0].pTexelBufferView = NULL;
		writes[1] = writes[0];
		writes[1].dstBinding = 1;
		writes[1].pBufferInfo = &bufInfos[1];

		qvkUpdateDescriptorSets( vk.device, 2, writes, 0, NULL );
	}
}

static void ClearNormalCache( void ); // defined below, alongside the cache it clears

void vk_entity_shutdown( void ) {
	int h, numModels = R_GetNumModels();
	for ( h = 1; h < numModels; h++ ) {
		model_t *mod = R_GetModelByHandle( h );
		if ( mod ) {
			FreeModelAnimData( mod );
		}
	}

	destroy_mapped_buffer( s_indexBuffer, s_indexMemory, s_indexMapped );
	s_indexMapped = NULL;
	destroy_mapped_buffer( s_lerpVertexBuffer, s_lerpVertexMemory, s_lerpVertexMapped );
	s_lerpVertexMapped = NULL;
	destroy_mapped_buffer( s_lerpMtVertexBuffer, s_lerpMtVertexMemory, s_lerpMtVertexMapped );
	s_lerpMtVertexMapped = NULL;
	if ( vk.bindless ) {
		destroy_mapped_buffer( s_lerpBindlessVertexBuffer, s_lerpBindlessVertexMemory, s_lerpBindlessVertexMapped );
		s_lerpBindlessVertexMapped = NULL;
	}
	destroy_mapped_buffer( s_instanceBuffer, s_instanceMemory, s_instanceMapped );
	s_instanceMapped = NULL;
	qvkDestroyDescriptorPool( vk.device, s_skinDescriptorPool, NULL ); // frees s_skinDescriptorSet too
	destroy_mapped_buffer( s_boneUboBuffer, s_boneUboMemory, s_boneUboMapped );
	s_boneUboMapped = NULL;
	if ( vk.bindless ) {
		qvkDestroyDescriptorPool( vk.device, s_skinInstDescriptorPool, NULL );
		destroy_mapped_buffer( s_skinInstBoneBuffer, s_skinInstBoneMemory, s_skinInstBoneMapped );
		s_skinInstBoneMapped = NULL;
		destroy_mapped_buffer( s_skinInstDataBuffer, s_skinInstDataMemory, s_skinInstDataMapped );
		s_skinInstDataMapped = NULL;
	}

	ClearNormalCache(); // defensive: a surf pointer could theoretically be reused by different model data after a full reload
}

qboolean vk_entity_has_mesh( const refEntity_t *ent ) {
	model_t *model = R_GetModelByHandle( ent->hModel );
	if ( !model ) {
		return qfalse;
	}
	return ( model->type == MOD_MD3 && model->md3 ) || ( model->type == MOD_MDC && model->mdc ) ||
		   ( model->type == MOD_MDS && model->mds ) || ( model->type == MOD_MDM && model->mdm ) ||
		   model->type == MOD_BRUSH;
}

static void DecodeMD3Normal( short packed, vec3_t out );

#define NORMAL_CACHE_SIZE 8
typedef struct {
	const void *surf;
	int frame, oldframe;
	float backlerp;
	int numVerts;
	vec3_t *normals; // malloc'd, numVerts entries
} normalCacheEntry_t;
static normalCacheEntry_t s_normalCache[NORMAL_CACHE_SIZE];
static int s_normalCacheNext;

static qboolean FindCachedNormals( const void *surf, int frame, int oldframe, float backlerp, int numVerts, const vec3_t **outNormals ) {
	int i;
	for ( i = 0; i < NORMAL_CACHE_SIZE; i++ ) {
		if ( s_normalCache[i].surf == surf && s_normalCache[i].frame == frame && s_normalCache[i].oldframe == oldframe &&
			 s_normalCache[i].backlerp == backlerp && s_normalCache[i].numVerts == numVerts ) {
			*outNormals = s_normalCache[i].normals;
			return qtrue;
		}
	}
	return qfalse;
}

// Claims the next ring slot for this key and returns its (uninitialized) normals buffer for the caller to fill in.
static vec3_t *ClaimNormalCacheSlot( const void *surf, int frame, int oldframe, float backlerp, int numVerts ) {
	normalCacheEntry_t *e = &s_normalCache[s_normalCacheNext];
	s_normalCacheNext = ( s_normalCacheNext + 1 ) % NORMAL_CACHE_SIZE;
	if ( e->numVerts != numVerts ) {
		free( e->normals );
		e->normals = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	}
	e->surf = surf; e->frame = frame; e->oldframe = oldframe; e->backlerp = backlerp; e->numVerts = numVerts;
	return e->normals;
}

static void ClearNormalCache( void ) {
	int i;
	for ( i = 0; i < NORMAL_CACHE_SIZE; i++ ) {
		free( s_normalCache[i].normals );
		s_normalCache[i].normals = NULL;
		s_normalCache[i].surf = NULL;
		s_normalCache[i].numVerts = 0;
	}
	s_normalCacheNext = 0;
}

static void LerpSurfaceVerts( const refEntity_t *ent, const md3Surface_t *surf, int frame, int oldframe, float backlerp, entityBaseVert_t *out ) {
	const md3XyzNormal_t *base = (const md3XyzNormal_t *)( (const byte *)surf + surf->ofsXyzNormals );
	const md3XyzNormal_t *newXyz = base + (size_t)frame * surf->numVerts;
	const md3XyzNormal_t *oldXyz = base + (size_t)oldframe * surf->numVerts;
	const md3St_t *st = (const md3St_t *)( (const byte *)surf + surf->ofsSt );
	float frontlerp = 1.0f - backlerp;
	const vec3_t *cachedNormals = NULL;
	vec3_t *writeNormals = NULL;
	qboolean haveCache = FindCachedNormals( surf, frame, oldframe, backlerp, surf->numVerts, &cachedNormals );
	int i, k;

	if ( !haveCache ) {
		writeNormals = ClaimNormalCacheSlot( surf, frame, oldframe, backlerp, surf->numVerts );
	}

	for ( i = 0; i < surf->numVerts; i++ ) {
		float local[3];

		for ( k = 0; k < 3; k++ ) {
			local[k] = ( frontlerp * (float)newXyz[i].xyz[k] + backlerp * (float)oldXyz[i].xyz[k] ) * MD3_XYZ_SCALE;
		}

		out[i].pos[0] = ent->origin[0] + local[0] * ent->axis[0][0] + local[1] * ent->axis[1][0] + local[2] * ent->axis[2][0];
		out[i].pos[1] = ent->origin[1] + local[0] * ent->axis[0][1] + local[1] * ent->axis[1][1] + local[2] * ent->axis[2][1];
		out[i].pos[2] = ent->origin[2] + local[0] * ent->axis[0][2] + local[1] * ent->axis[1][2] + local[2] * ent->axis[2][2];

		out[i].uv[0] = st[i].st[0];
		out[i].uv[1] = st[i].st[1];

		out[i].localPos[0] = local[0]; out[i].localPos[1] = local[1]; out[i].localPos[2] = local[2];

		if ( haveCache ) {
			VectorCopy( cachedNormals[i], out[i].normal );
		} else {
			vec3_t newN, oldN;
			DecodeMD3Normal( newXyz[i].normal, newN );
			DecodeMD3Normal( oldXyz[i].normal, oldN );
			out[i].normal[0] = frontlerp * newN[0] + backlerp * oldN[0];
			out[i].normal[1] = frontlerp * newN[1] + backlerp * oldN[1];
			out[i].normal[2] = frontlerp * newN[2] + backlerp * oldN[2];
			VectorNormalize( out[i].normal );
			VectorCopy( out[i].normal, writeNormals[i] );
		}
	}
}

static void WriteMD3SurfaceUVOnly( const md3Surface_t *surf, entityBaseVert_t *out ) {
	const md3St_t *st = (const md3St_t *)( (const byte *)surf + surf->ofsSt );
	int i;

	for ( i = 0; i < surf->numVerts; i++ ) {
		out[i].uv[0] = st[i].st[0];
		out[i].uv[1] = st[i].st[1];
	}
}


static void LerpSurfacePositionOnly( const refEntity_t *ent, const md3Surface_t *surf, int frame, int oldframe, float backlerp, entityBaseVert_t *out ) {
	const md3XyzNormal_t *base = (const md3XyzNormal_t *)( (const byte *)surf + surf->ofsXyzNormals );
	const md3XyzNormal_t *newXyz = base + (size_t)frame * surf->numVerts;
	const md3XyzNormal_t *oldXyz = base + (size_t)oldframe * surf->numVerts;
	const md3St_t *st = (const md3St_t *)( (const byte *)surf + surf->ofsSt );
	float frontlerp = 1.0f - backlerp;
	int i, k;

	for ( i = 0; i < surf->numVerts; i++ ) {
		float local[3];

		for ( k = 0; k < 3; k++ ) {
			local[k] = ( frontlerp * (float)newXyz[i].xyz[k] + backlerp * (float)oldXyz[i].xyz[k] ) * MD3_XYZ_SCALE;
		}

		out[i].pos[0] = ent->origin[0] + local[0] * ent->axis[0][0] + local[1] * ent->axis[1][0] + local[2] * ent->axis[2][0];
		out[i].pos[1] = ent->origin[1] + local[0] * ent->axis[0][1] + local[1] * ent->axis[1][1] + local[2] * ent->axis[2][1];
		out[i].pos[2] = ent->origin[2] + local[0] * ent->axis[0][2] + local[1] * ent->axis[1][2] + local[2] * ent->axis[2][2];

		out[i].uv[0] = st[i].st[0];
		out[i].uv[1] = st[i].st[1];
	}
}

// Position only -- the compressed delta's normal byte is unused since entities aren't lit yet.
static void DecodeMDCVertex( const md3XyzNormal_t *base, const mdcXyzCompressed_t *comp, vec3_t out ) {
	out[0] = (float)base->xyz[0] * MD3_XYZ_SCALE;
	out[1] = (float)base->xyz[1] * MD3_XYZ_SCALE;
	out[2] = (float)base->xyz[2] * MD3_XYZ_SCALE;

	if ( comp ) {
		unsigned int ofsVec = comp->ofsVec;
		out[0] += ( (float)( ofsVec & 255 ) - MDC_MAX_OFS ) * MDC_DIST_SCALE;
		out[1] += ( (float)( ( ofsVec >> 8 ) & 255 ) - MDC_MAX_OFS ) * MDC_DIST_SCALE;
		out[2] += ( (float)( ( ofsVec >> 16 ) & 255 ) - MDC_MAX_OFS ) * MDC_DIST_SCALE;
	}
}

// Per-model GPU vertex-animation data (MD3/MDC frames; MDS/MDM bind pose is Stage 3), built once at load time by vk_entity_register_model and stored opaquely in model_t.vkAnimData.
typedef struct {
	VkBuffer buffer;
	VkDeviceMemory memory;
	uint32_t numVertsPerFrame;
	VkBuffer uvBuffer;
	VkDeviceMemory uvMemory;
} entitySurfAnimBuffer_t;

typedef struct {
	int numSurfaces;
	entitySurfAnimBuffer_t *surfaces;
} entityModelAnimData_t;

// float[3] in [-1,1] -> snorm int16[4], w left 0 (vk_world.c has its own copy of this same small helper -- not worth a shared header for 8 lines of math).
static void pack_entity_snorm16_3( const vec3_t in, int16_t out[4] ) {
	int i;
	for ( i = 0; i < 3; i++ ) {
		float v = in[i];
		if ( v < -1.0f ) v = -1.0f;
		if ( v > 1.0f ) v = 1.0f;
		out[i] = (int16_t)( v * 32767.0f );
	}
	out[3] = 0;
}

// vec4 (xyz tangent direction, w handedness sign already +-1) -> snorm int16[4].
static void pack_entity_snorm16_4( const vec4_t in, int16_t out[4] ) {
	int i;
	for ( i = 0; i < 4; i++ ) {
		float v = in[i];
		if ( v < -1.0f ) v = -1.0f;
		if ( v > 1.0f ) v = 1.0f;
		out[i] = (int16_t)( v * 32767.0f );
	}
}

// MD3's lat/long-packed normal; same formula as tr_light.c's (private) LatLongToNormal, applied to the model-format field instead of a light-grid sample.
static void DecodeMD3Normal( short packed, vec3_t out ) {
	float lat = (float)( ( (unsigned short)packed >> 8 ) & 0xff ) * ( 2.0f * (float)M_PI / 256.0f );
	float lng = (float)( (unsigned short)packed & 0xff ) * ( 2.0f * (float)M_PI / 256.0f );
	out[0] = cosf( lat ) * sinf( lng );
	out[1] = sinf( lat ) * sinf( lng );
	out[2] = cosf( lng );
}

// MDC compressed delta frames pack a coarser normal (one of bytedirs[]'s 162 directions) in ofsVec's top byte instead of repeating the base frame's lat/long one.
static void DecodeMDCNormal( const md3XyzNormal_t *base, const mdcXyzCompressed_t *comp, vec3_t out ) {
	if ( comp ) {
		ByteToDir( (int)( ( comp->ofsVec >> 24 ) & 0xff ), out );
	} else {
		DecodeMD3Normal( base->normal, out );
	}
}

// Standard per-triangle tangent accumulation (Lengyel's method) + Gram-Schmidt orthogonalization against the normal; handedness in outTangents[i][3] matches rend2's convention (its shader reconstructs bitangent as cross(normal, tangent) * handedness). One frame's worth at a time -- UVs/triangles are frame-invariant, only positions/normals vary, so the load-time buffer build calls this once per frame.
static void ComputeFrameTangents( const vec3_t *positions, const vec3_t *normals, const vec2_t *uvs,
									const md3Triangle_t *triangles, int numTriangles, int numVerts, vec4_t *outTangents ) {
	vec3_t *tan1 = calloc( (size_t)numVerts, sizeof( vec3_t ) );
	vec3_t *tan2 = calloc( (size_t)numVerts, sizeof( vec3_t ) );
	int i;

	for ( i = 0; i < numTriangles; i++ ) {
		int i0 = triangles[i].indexes[0], i1 = triangles[i].indexes[1], i2 = triangles[i].indexes[2];
		vec3_t edge1, edge2, sdir, tdir;
		float du1, dv1, du2, dv2, denom, r;

		VectorSubtract( positions[i1], positions[i0], edge1 );
		VectorSubtract( positions[i2], positions[i0], edge2 );
		du1 = uvs[i1][0] - uvs[i0][0]; dv1 = uvs[i1][1] - uvs[i0][1];
		du2 = uvs[i2][0] - uvs[i0][0]; dv2 = uvs[i2][1] - uvs[i0][1];

		denom = du1 * dv2 - du2 * dv1;
		r = ( denom != 0.0f ) ? ( 1.0f / denom ) : 0.0f;

		sdir[0] = ( dv2 * edge1[0] - dv1 * edge2[0] ) * r;
		sdir[1] = ( dv2 * edge1[1] - dv1 * edge2[1] ) * r;
		sdir[2] = ( dv2 * edge1[2] - dv1 * edge2[2] ) * r;
		tdir[0] = ( du1 * edge2[0] - du2 * edge1[0] ) * r;
		tdir[1] = ( du1 * edge2[1] - du2 * edge1[1] ) * r;
		tdir[2] = ( du1 * edge2[2] - du2 * edge1[2] ) * r;

		VectorAdd( tan1[i0], sdir, tan1[i0] ); VectorAdd( tan1[i1], sdir, tan1[i1] ); VectorAdd( tan1[i2], sdir, tan1[i2] );
		VectorAdd( tan2[i0], tdir, tan2[i0] ); VectorAdd( tan2[i1], tdir, tan2[i1] ); VectorAdd( tan2[i2], tdir, tan2[i2] );
	}

	for ( i = 0; i < numVerts; i++ ) {
		vec3_t t, crossNT;
		float d, len, handedness;

		VectorCopy( tan1[i], t );
		d = DotProduct( normals[i], t );
		VectorMA( t, -d, normals[i], t );
		len = VectorNormalize( t );

		if ( len < 1e-6f ) {
			// Degenerate (isolated vertex, or a UV-degenerate triangle fan) -- any tangent perpendicular to the normal works equally well.
			vec3_t arbitrary = { 1.0f, 0.0f, 0.0f };
			if ( fabsf( normals[i][0] ) > 0.9f ) {
				arbitrary[0] = 0.0f; arbitrary[1] = 1.0f; arbitrary[2] = 0.0f;
			}
			CrossProduct( normals[i], arbitrary, t );
			VectorNormalize( t );
		}

		CrossProduct( normals[i], t, crossNT );
		handedness = ( DotProduct( crossNT, tan2[i] ) < 0.0f ) ? -1.0f : 1.0f;

		outTangents[i][0] = t[0]; outTangents[i][1] = t[1]; outTangents[i][2] = t[2]; outTangents[i][3] = handedness;
	}

	free( tan1 );
	free( tan2 );
}

// Builds one MD3 surface's static GPU buffer: numFrames * numVerts entries, position/normal/tangent decoded once per frame (not per-draw).
static void BuildMD3SurfaceAnimBuffer( const md3Surface_t *surf, entitySurfAnimBuffer_t *out ) {
	int numVerts = surf->numVerts, numFrames = surf->numFrames;
	const md3XyzNormal_t *xyzBase = (const md3XyzNormal_t *)( (const byte *)surf + surf->ofsXyzNormals );
	const md3St_t *stSrc = (const md3St_t *)( (const byte *)surf + surf->ofsSt );
	const md3Triangle_t *tris = (const md3Triangle_t *)( (const byte *)surf + surf->ofsTriangles );
	vkEntityFrameVert_t *staging = malloc( (size_t)numVerts * (size_t)numFrames * sizeof( vkEntityFrameVert_t ) );
	vec3_t *positions = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	vec3_t *normals = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	vec4_t *tangents = malloc( (size_t)numVerts * sizeof( vec4_t ) );
	vec2_t *uvs = malloc( (size_t)numVerts * sizeof( vec2_t ) );
	int f, i;

	for ( i = 0; i < numVerts; i++ ) {
		uvs[i][0] = stSrc[i].st[0];
		uvs[i][1] = stSrc[i].st[1];
	}

	for ( f = 0; f < numFrames; f++ ) {
		const md3XyzNormal_t *xyz = xyzBase + (size_t)f * numVerts;

		for ( i = 0; i < numVerts; i++ ) {
			positions[i][0] = (float)xyz[i].xyz[0] * MD3_XYZ_SCALE;
			positions[i][1] = (float)xyz[i].xyz[1] * MD3_XYZ_SCALE;
			positions[i][2] = (float)xyz[i].xyz[2] * MD3_XYZ_SCALE;
			DecodeMD3Normal( xyz[i].normal, normals[i] );
		}

		ComputeFrameTangents( positions, normals, uvs, tris, surf->numTriangles, numVerts, tangents );

		for ( i = 0; i < numVerts; i++ ) {
			vkEntityFrameVert_t *dst = &staging[(size_t)f * numVerts + i];
			dst->pos[0] = positions[i][0]; dst->pos[1] = positions[i][1]; dst->pos[2] = positions[i][2];
			pack_entity_snorm16_3( normals[i], dst->normal );
			pack_entity_snorm16_4( tangents[i], dst->tangent );
		}
	}

	vk_create_device_local_buffer( staging, (VkDeviceSize)numVerts * numFrames * sizeof( vkEntityFrameVert_t ),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &out->buffer, &out->memory );
	out->numVertsPerFrame = (uint32_t)numVerts;
	vk_create_device_local_buffer( uvs, (VkDeviceSize)numVerts * sizeof( vec2_t ),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &out->uvBuffer, &out->uvMemory );

	free( staging ); free( positions ); free( normals ); free( tangents ); free( uvs );
}

// Same as BuildMD3SurfaceAnimBuffer, but decodes each actual frame's base+optional-compressed-delta position/normal first (same math as DecodeMDCVertex/DecodeMDCNormal below), so the resulting buffer is dense (numFrames * numVerts) like MD3's -- no base/delta indirection needed at draw time.
static void BuildMDCSurfaceAnimBuffer( const mdcSurface_t *surf, int numFrames, entitySurfAnimBuffer_t *out ) {
	int numVerts = surf->numVerts;
	const short *frameBaseFrames = (const short *)( (const byte *)surf + surf->ofsFrameBaseFrames );
	const short *frameCompFrames = (const short *)( (const byte *)surf + surf->ofsFrameCompFrames );
	const md3XyzNormal_t *baseArray = (const md3XyzNormal_t *)( (const byte *)surf + surf->ofsXyzNormals );
	const mdcXyzCompressed_t *compArray = (const mdcXyzCompressed_t *)( (const byte *)surf + surf->ofsXyzCompressed );
	const md3St_t *stSrc = (const md3St_t *)( (const byte *)surf + surf->ofsSt );
	const md3Triangle_t *tris = (const md3Triangle_t *)( (const byte *)surf + surf->ofsTriangles );
	qboolean hasComp = surf->numCompFrames > 0;
	vkEntityFrameVert_t *staging = malloc( (size_t)numVerts * (size_t)numFrames * sizeof( vkEntityFrameVert_t ) );
	vec3_t *positions = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	vec3_t *normals = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	vec4_t *tangents = malloc( (size_t)numVerts * sizeof( vec4_t ) );
	vec2_t *uvs = malloc( (size_t)numVerts * sizeof( vec2_t ) );
	int f, i;

	for ( i = 0; i < numVerts; i++ ) {
		uvs[i][0] = stSrc[i].st[0];
		uvs[i][1] = stSrc[i].st[1];
	}

	for ( f = 0; f < numFrames; f++ ) {
		int base = frameBaseFrames[f];
		int comp = hasComp ? frameCompFrames[f] : -1;

		for ( i = 0; i < numVerts; i++ ) {
			const md3XyzNormal_t *baseVert = &baseArray[(size_t)base * numVerts + i];
			const mdcXyzCompressed_t *compVert = comp >= 0 ? &compArray[(size_t)comp * numVerts + i] : NULL;
			DecodeMDCVertex( baseVert, compVert, positions[i] );
			DecodeMDCNormal( baseVert, compVert, normals[i] );
		}

		ComputeFrameTangents( positions, normals, uvs, tris, surf->numTriangles, numVerts, tangents );

		for ( i = 0; i < numVerts; i++ ) {
			vkEntityFrameVert_t *dst = &staging[(size_t)f * numVerts + i];
			dst->pos[0] = positions[i][0]; dst->pos[1] = positions[i][1]; dst->pos[2] = positions[i][2];
			pack_entity_snorm16_3( normals[i], dst->normal );
			pack_entity_snorm16_4( tangents[i], dst->tangent );
		}
	}

	vk_create_device_local_buffer( staging, (VkDeviceSize)numVerts * numFrames * sizeof( vkEntityFrameVert_t ),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &out->buffer, &out->memory );
	out->numVertsPerFrame = (uint32_t)numVerts;
	vk_create_device_local_buffer( uvs, (VkDeviceSize)numVerts * sizeof( vec2_t ),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &out->uvBuffer, &out->uvMemory );

	free( staging ); free( positions ); free( normals ); free( tangents ); free( uvs );
}

// A real asset's per-vertex weight count rarely exceeds this; if it ever did, ReduceBoneWeights would just see a truncated list (extra influences past this cap silently ignored, not just deprioritized).
#define MAX_VERTEX_WEIGHTS_SCRATCH 16

// Reduces a variable-length (boneIndex, boneWeight, offset) list to the top 4 by weight magnitude, renormalized to sum 255 (unorm8) -- standard GPU-skinning reduction, applied per-slot here since offset (unlike a single shared bind-pose position) genuinely differs per bone influence, see vkEntitySkinnedVert_t's comment. Real MDS/MDM content rarely exceeds 4 influences per vertex; when it does, the smallest contributions are the ones dropped.
static void ReduceBoneWeights( const int *boneIndex, const float *boneWeight, const vec3_t *offset, int numWeights,
								 byte outIndex[4], byte outWeight[4], float outOffset[4][3] ) {
	int top[4] = { 0, 0, 0, 0 };
	float topW[4] = { -1.0f, -1.0f, -1.0f, -1.0f };
	int i, k;
	float sum;

	for ( i = 0; i < numWeights; i++ ) {
		float w = boneWeight[i];
		for ( k = 0; k < 4; k++ ) {
			if ( w > topW[k] ) {
				int j;
				for ( j = 3; j > k; j-- ) {
					topW[j] = topW[j - 1]; top[j] = top[j - 1];
				}
				topW[k] = w; top[k] = i;
				break;
			}
		}
	}

	sum = 0.0f;
	for ( k = 0; k < 4; k++ ) {
		if ( topW[k] < 0.0f ) {
			topW[k] = 0.0f;
		}
		sum += topW[k];
	}
	if ( sum <= 0.0f ) {
		sum = 1.0f;
	}

	for ( k = 0; k < 4; k++ ) {
		if ( topW[k] > 0.0f ) {
			int srcIdx = top[k];
			outIndex[k] = (byte)boneIndex[srcIdx];
			outOffset[k][0] = offset[srcIdx][0]; outOffset[k][1] = offset[srcIdx][1]; outOffset[k][2] = offset[srcIdx][2];
		} else {
			outIndex[k] = 0;
			outOffset[k][0] = outOffset[k][1] = outOffset[k][2] = 0.0f;
		}
		outWeight[k] = (byte)( ( topW[k] / sum ) * 255.0f + 0.5f );
	}
}

// Builds one MDS surface's static GPU buffer. bindPositions (fed only to ComputeFrameTangents, for a geometrically reasonable tangent direction) is the same weight*offset sum R_SkinMDMSurface's own "no skeleton linked yet" fallback already treats as this format's bind pose -- not the actual per-vertex GPU data, which needs each weight slot's own offset (see vkEntitySkinnedVert_t).
static void BuildMDSSurfaceSkinBuffer( const mdsSurface_t *surf, entitySurfAnimBuffer_t *out ) {
	int numVerts = surf->numVerts;
	const mdsVertex_t *vSrc = (const mdsVertex_t *)( (const byte *)surf + surf->ofsVerts );
	const mdsTriangle_t *tris = (const mdsTriangle_t *)( (const byte *)surf + surf->ofsTriangles );
	vkEntitySkinnedVert_t *staging = malloc( (size_t)numVerts * sizeof( vkEntitySkinnedVert_t ) );
	vec3_t *bindPositions = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	vec3_t *normals = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	vec2_t *uvs = malloc( (size_t)numVerts * sizeof( vec2_t ) );
	vec4_t *tangents = malloc( (size_t)numVerts * sizeof( vec4_t ) );
	const mdsVertex_t *v;
	int i;

	v = vSrc;
	for ( i = 0; i < numVerts; i++ ) {
		int k;
		VectorCopy( v->normal, normals[i] );
		uvs[i][0] = v->texCoords[0]; uvs[i][1] = v->texCoords[1];
		VectorClear( bindPositions[i] );
		for ( k = 0; k < v->numWeights; k++ ) {
			VectorMA( bindPositions[i], v->weights[k].boneWeight, v->weights[k].offset, bindPositions[i] );
		}
		v = (const mdsVertex_t *)&v->weights[v->numWeights];
	}

	ComputeFrameTangents( bindPositions, normals, uvs, (const md3Triangle_t *)tris, surf->numTriangles, numVerts, tangents );

	v = vSrc;
	for ( i = 0; i < numVerts; i++ ) {
		vkEntitySkinnedVert_t *dst = &staging[i];
		int boneIdx[MAX_VERTEX_WEIGHTS_SCRATCH];
		float boneW[MAX_VERTEX_WEIGHTS_SCRATCH];
		vec3_t boneOff[MAX_VERTEX_WEIGHTS_SCRATCH];
		int numW = v->numWeights < MAX_VERTEX_WEIGHTS_SCRATCH ? v->numWeights : MAX_VERTEX_WEIGHTS_SCRATCH;
		float outOffset[4][3];
		int k;

		for ( k = 0; k < numW; k++ ) {
			boneIdx[k] = v->weights[k].boneIndex;
			boneW[k] = v->weights[k].boneWeight;
			VectorCopy( v->weights[k].offset, boneOff[k] );
		}

		pack_entity_snorm16_3( normals[i], dst->normal );
		pack_entity_snorm16_4( tangents[i], dst->tangent );
		ReduceBoneWeights( boneIdx, boneW, boneOff, numW, dst->boneIndex, dst->boneWeight, outOffset );
		for ( k = 0; k < 4; k++ ) {
			dst->offset[k][0] = outOffset[k][0]; dst->offset[k][1] = outOffset[k][1]; dst->offset[k][2] = outOffset[k][2];
		}

		v = (const mdsVertex_t *)&v->weights[v->numWeights];
	}

	vk_create_device_local_buffer( staging, (VkDeviceSize)numVerts * sizeof( vkEntitySkinnedVert_t ),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &out->buffer, &out->memory );
	out->numVertsPerFrame = (uint32_t)numVerts; // naming is vkEntityFrameVert_t's; skinned data has just one entry per vertex, reusing the same wrapper struct

	free( staging ); free( bindPositions ); free( normals ); free( uvs ); free( tangents );
}

// Same as BuildMDSSurfaceSkinBuffer but for MDM's mdmVertex_t/mdmWeight_t/mdmTriangle_t (identical layout, distinct types -- same duplication LerpMDSSurfaceVerts/LerpMDMSurfaceVerts already use elsewhere in this file).
static void BuildMDMSurfaceSkinBuffer( const mdmSurface_t *surf, entitySurfAnimBuffer_t *out ) {
	int numVerts = surf->numVerts;
	const mdmVertex_t *vSrc = (const mdmVertex_t *)( (const byte *)surf + surf->ofsVerts );
	const mdmTriangle_t *tris = (const mdmTriangle_t *)( (const byte *)surf + surf->ofsTriangles );
	vkEntitySkinnedVert_t *staging = malloc( (size_t)numVerts * sizeof( vkEntitySkinnedVert_t ) );
	vec3_t *bindPositions = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	vec3_t *normals = malloc( (size_t)numVerts * sizeof( vec3_t ) );
	vec2_t *uvs = malloc( (size_t)numVerts * sizeof( vec2_t ) );
	vec4_t *tangents = malloc( (size_t)numVerts * sizeof( vec4_t ) );
	const mdmVertex_t *v;
	int i;

	v = vSrc;
	for ( i = 0; i < numVerts; i++ ) {
		int k;
		VectorCopy( v->normal, normals[i] );
		uvs[i][0] = v->texCoords[0]; uvs[i][1] = v->texCoords[1];
		VectorClear( bindPositions[i] );
		for ( k = 0; k < v->numWeights; k++ ) {
			VectorMA( bindPositions[i], v->weights[k].boneWeight, v->weights[k].offset, bindPositions[i] );
		}
		v = (const mdmVertex_t *)&v->weights[v->numWeights];
	}

	ComputeFrameTangents( bindPositions, normals, uvs, (const md3Triangle_t *)tris, surf->numTriangles, numVerts, tangents );

	v = vSrc;
	for ( i = 0; i < numVerts; i++ ) {
		vkEntitySkinnedVert_t *dst = &staging[i];
		int boneIdx[MAX_VERTEX_WEIGHTS_SCRATCH];
		float boneW[MAX_VERTEX_WEIGHTS_SCRATCH];
		vec3_t boneOff[MAX_VERTEX_WEIGHTS_SCRATCH];
		int numW = v->numWeights < MAX_VERTEX_WEIGHTS_SCRATCH ? v->numWeights : MAX_VERTEX_WEIGHTS_SCRATCH;
		float outOffset[4][3];
		int k;

		for ( k = 0; k < numW; k++ ) {
			boneIdx[k] = v->weights[k].boneIndex;
			boneW[k] = v->weights[k].boneWeight;
			VectorCopy( v->weights[k].offset, boneOff[k] );
		}

		pack_entity_snorm16_3( normals[i], dst->normal );
		pack_entity_snorm16_4( tangents[i], dst->tangent );
		ReduceBoneWeights( boneIdx, boneW, boneOff, numW, dst->boneIndex, dst->boneWeight, outOffset );
		for ( k = 0; k < 4; k++ ) {
			dst->offset[k][0] = outOffset[k][0]; dst->offset[k][1] = outOffset[k][1]; dst->offset[k][2] = outOffset[k][2];
		}

		v = (const mdmVertex_t *)&v->weights[v->numWeights];
	}

	vk_create_device_local_buffer( staging, (VkDeviceSize)numVerts * sizeof( vkEntitySkinnedVert_t ),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &out->buffer, &out->memory );
	out->numVertsPerFrame = (uint32_t)numVerts;

	free( staging ); free( bindPositions ); free( normals ); free( uvs ); free( tangents );
}

static qboolean EntityStageBlends( const shader_t *shader, const shaderStage_t *stage ) {
	return stage->blendEnabled && shader->explicitlyDefined;
}

static void PrewarmEntityShaderPipelines( const shader_t *shaderPtr, qboolean isSkin ) {
	VkCullModeFlags cull;
	int combineMode, s;

	if ( !shaderPtr || shaderPtr->numStages < 1 ) {
		return;
	}
	cull = vk_cullModeForShader( shaderPtr->cullType );

	if ( vk_canCollapseMultiTex( shaderPtr, &combineMode ) ) {
		VkBool32 lightingDiffuse = shaderPtr->stages[0].rgbGen == CGEN_LIGHTING_DIFFUSE;
		if ( isSkin ) {
			vk_getPipelineEntitySkinMultiTex( combineMode, cull, shaderPtr->stages[0].alphaTestFunc, lightingDiffuse );
		} else {
			vk_getPipelineEntityLerpMultiTex( combineMode, cull, shaderPtr->stages[0].alphaTestFunc, lightingDiffuse );
		}
		return;
	}

	for ( s = 0; s < shaderPtr->numStages; s++ ) {
		const shaderStage_t *stage = &shaderPtr->stages[s];
		VkBool32 lightingDiffuse = stage->rgbGen == CGEN_LIGHTING_DIFFUSE;

		if ( isSkin ) {
			vk_getPipelineEntitySkin( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend, cull,
				stage->alphaTestFunc, shaderPtr->polygonOffset, lightingDiffuse, stage->depthFunc );
			if ( vk.bindless ) {
				vk_getPipelineEntitySkinBindless( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend, cull,
					stage->alphaTestFunc, shaderPtr->polygonOffset, lightingDiffuse, stage->depthFunc );
			}
		} else {
			vk_getPipelineEntityLerp( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend, cull,
				stage->alphaTestFunc, shaderPtr->polygonOffset, lightingDiffuse, stage->depthFunc );
			if ( vk.bindless ) {
				vk_getPipelineEntityLerpBindless( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend, cull,
					stage->alphaTestFunc, shaderPtr->polygonOffset, lightingDiffuse, stage->depthFunc );
			}
		}
	}
}

void vk_entity_register_model( model_t *mod ) {
	entityModelAnimData_t *animData;
	int numSurfaces, s;

	if ( mod->type == MOD_MD3 && mod->md3 ) {
		numSurfaces = mod->md3->numSurfaces;
	} else if ( mod->type == MOD_MDC && mod->mdc ) {
		numSurfaces = mod->mdc->numSurfaces;
	} else if ( mod->type == MOD_MDS && mod->mds ) {
		numSurfaces = mod->mds->numSurfaces;
	} else if ( mod->type == MOD_MDM && mod->mdm ) {
		numSurfaces = mod->mdm->numSurfaces;
	} else {
		return; // everything else (MOD_MDX, MOD_BRUSH, MOD_OTHER) has no per-frame mesh data this applies to
	}
	if ( numSurfaces <= 0 ) {
		return;
	}

	animData = ri.Hunk_Alloc( sizeof( entityModelAnimData_t ), h_low );
	animData->numSurfaces = numSurfaces;
	animData->surfaces = ri.Hunk_Alloc( (size_t)numSurfaces * sizeof( entitySurfAnimBuffer_t ), h_low );

	if ( mod->type == MOD_MD3 ) {
		const md3Surface_t *surf = (const md3Surface_t *)( (const byte *)mod->md3 + mod->md3->ofsSurfaces );
		for ( s = 0; s < numSurfaces; s++ ) {
			qhandle_t shaderHandle = ResolveShader( 0, 0, surf->name, surf->numShaders, (const byte *)surf + surf->ofsShaders );
			BuildMD3SurfaceAnimBuffer( surf, &animData->surfaces[s] );
			PrewarmEntityShaderPipelines( R_GetShaderByHandle( shaderHandle ), qfalse );
			surf = (const md3Surface_t *)( (const byte *)surf + surf->ofsEnd );
		}
	} else if ( mod->type == MOD_MDC ) {
		const mdcSurface_t *surf = (const mdcSurface_t *)( (const byte *)mod->mdc + mod->mdc->ofsSurfaces );
		for ( s = 0; s < numSurfaces; s++ ) {
			qhandle_t shaderHandle = ResolveShader( 0, 0, surf->name, surf->numShaders, (const byte *)surf + surf->ofsShaders );
			BuildMDCSurfaceAnimBuffer( surf, mod->mdc->numFrames, &animData->surfaces[s] );
			PrewarmEntityShaderPipelines( R_GetShaderByHandle( shaderHandle ), qfalse );
			surf = (const mdcSurface_t *)( (const byte *)surf + surf->ofsEnd );
		}
	} else if ( mod->type == MOD_MDS ) {
		const mdsSurface_t *surf = (const mdsSurface_t *)( (const byte *)mod->mds + mod->mds->ofsSurfaces );
		for ( s = 0; s < numSurfaces; s++ ) {
			qhandle_t shaderHandle = ResolveShaderDirect( 0, 0, surf->name, surf->shaderIndex );
			BuildMDSSurfaceSkinBuffer( surf, &animData->surfaces[s] );
			PrewarmEntityShaderPipelines( R_GetShaderByHandle( shaderHandle ), qtrue );
			surf = (const mdsSurface_t *)( (const byte *)surf + surf->ofsEnd );
		}
	} else {
		const mdmSurface_t *surf = (const mdmSurface_t *)( (const byte *)mod->mdm + mod->mdm->ofsSurfaces );
		for ( s = 0; s < numSurfaces; s++ ) {
			qhandle_t shaderHandle = ResolveShaderDirect( 0, 0, surf->name, surf->shaderIndex );
			BuildMDMSurfaceSkinBuffer( surf, &animData->surfaces[s] );
			PrewarmEntityShaderPipelines( R_GetShaderByHandle( shaderHandle ), qtrue );
			surf = (const mdmSurface_t *)( (const byte *)surf + surf->ofsEnd );
		}
	}

	mod->vkAnimData = animData;
}

// Frees every registered model's GPU anim buffer; called from vk_entity_shutdown before R_InitModels wipes model_t (there's no finer-grained per-model free in this engine -- see the plan's research notes).
static void FreeModelAnimData( model_t *mod ) {
	entityModelAnimData_t *animData = (entityModelAnimData_t *)mod->vkAnimData;
	int s;

	if ( !animData ) {
		return;
	}
	for ( s = 0; s < animData->numSurfaces; s++ ) {
		qvkDestroyBuffer( vk.device, animData->surfaces[s].buffer, NULL );
		qvkFreeMemory( vk.device, animData->surfaces[s].memory, NULL );
		qvkDestroyBuffer( vk.device, animData->surfaces[s].uvBuffer, NULL );
		qvkFreeMemory( vk.device, animData->surfaces[s].uvMemory, NULL );
	}
	mod->vkAnimData = NULL; // the hunk memory itself isn't freed, matching every other model allocation
}

// Each actual frame maps to a base frame (full position) plus an optional compressed delta against it.
static void LerpMDCSurfaceVerts( const refEntity_t *ent, const mdcSurface_t *surf, int frame, int oldframe, float backlerp, entityBaseVert_t *out ) {
	const short *frameBaseFrames = (const short *)( (const byte *)surf + surf->ofsFrameBaseFrames );
	const short *frameCompFrames = (const short *)( (const byte *)surf + surf->ofsFrameCompFrames );
	const md3XyzNormal_t *baseArray = (const md3XyzNormal_t *)( (const byte *)surf + surf->ofsXyzNormals );
	const mdcXyzCompressed_t *compArray = (const mdcXyzCompressed_t *)( (const byte *)surf + surf->ofsXyzCompressed );
	const md3St_t *st = (const md3St_t *)( (const byte *)surf + surf->ofsSt );
	qboolean hasComp = surf->numCompFrames > 0;
	int newBase = frameBaseFrames[frame];
	int oldBase = frameBaseFrames[oldframe];
	int newComp = hasComp ? frameCompFrames[frame] : -1;
	int oldComp = hasComp ? frameCompFrames[oldframe] : -1;
	float frontlerp = 1.0f - backlerp;
	const vec3_t *cachedNormals = NULL;
	vec3_t *writeNormals = NULL;
	qboolean haveCache = FindCachedNormals( surf, frame, oldframe, backlerp, surf->numVerts, &cachedNormals );
	int i;

	if ( !haveCache ) {
		writeNormals = ClaimNormalCacheSlot( surf, frame, oldframe, backlerp, surf->numVerts );
	}

	for ( i = 0; i < surf->numVerts; i++ ) {
		vec3_t newXyz, oldXyz, local;
		const mdcXyzCompressed_t *newCompVert = newComp >= 0 ? &compArray[(size_t)newComp * surf->numVerts + i] : NULL;
		const mdcXyzCompressed_t *oldCompVert = oldComp >= 0 ? &compArray[(size_t)oldComp * surf->numVerts + i] : NULL;
		const md3XyzNormal_t *newBaseVert = &baseArray[(size_t)newBase * surf->numVerts + i];
		const md3XyzNormal_t *oldBaseVert = &baseArray[(size_t)oldBase * surf->numVerts + i];

		DecodeMDCVertex( newBaseVert, newCompVert, newXyz );
		DecodeMDCVertex( oldBaseVert, oldCompVert, oldXyz );

		local[0] = frontlerp * newXyz[0] + backlerp * oldXyz[0];
		local[1] = frontlerp * newXyz[1] + backlerp * oldXyz[1];
		local[2] = frontlerp * newXyz[2] + backlerp * oldXyz[2];

		out[i].pos[0] = ent->origin[0] + local[0] * ent->axis[0][0] + local[1] * ent->axis[1][0] + local[2] * ent->axis[2][0];
		out[i].pos[1] = ent->origin[1] + local[0] * ent->axis[0][1] + local[1] * ent->axis[1][1] + local[2] * ent->axis[2][1];
		out[i].pos[2] = ent->origin[2] + local[0] * ent->axis[0][2] + local[1] * ent->axis[1][2] + local[2] * ent->axis[2][2];

		out[i].uv[0] = st[i].st[0];
		out[i].uv[1] = st[i].st[1];

		out[i].localPos[0] = local[0]; out[i].localPos[1] = local[1]; out[i].localPos[2] = local[2];

		if ( haveCache ) {
			VectorCopy( cachedNormals[i], out[i].normal );
		} else {
			vec3_t newN, oldN;
			DecodeMDCNormal( newBaseVert, newCompVert, newN );
			DecodeMDCNormal( oldBaseVert, oldCompVert, oldN );
			out[i].normal[0] = frontlerp * newN[0] + backlerp * oldN[0];
			out[i].normal[1] = frontlerp * newN[1] + backlerp * oldN[1];
			out[i].normal[2] = frontlerp * newN[2] + backlerp * oldN[2];
			VectorNormalize( out[i].normal );
			VectorCopy( out[i].normal, writeNormals[i] );
		}
	}
}

static void WriteMDCSurfaceUVOnly( const mdcSurface_t *surf, entityBaseVert_t *out ) {
	const md3St_t *st = (const md3St_t *)( (const byte *)surf + surf->ofsSt );
	int i;

	for ( i = 0; i < surf->numVerts; i++ ) {
		out[i].uv[0] = st[i].st[0];
		out[i].uv[1] = st[i].st[1];
	}
}


static void LerpMDCSurfacePositionOnly( const refEntity_t *ent, const mdcSurface_t *surf, int frame, int oldframe, float backlerp, entityBaseVert_t *out ) {
	const short *frameBaseFrames = (const short *)( (const byte *)surf + surf->ofsFrameBaseFrames );
	const short *frameCompFrames = (const short *)( (const byte *)surf + surf->ofsFrameCompFrames );
	const md3XyzNormal_t *baseArray = (const md3XyzNormal_t *)( (const byte *)surf + surf->ofsXyzNormals );
	const mdcXyzCompressed_t *compArray = (const mdcXyzCompressed_t *)( (const byte *)surf + surf->ofsXyzCompressed );
	const md3St_t *st = (const md3St_t *)( (const byte *)surf + surf->ofsSt );
	qboolean hasComp = surf->numCompFrames > 0;
	int newBase = frameBaseFrames[frame];
	int oldBase = frameBaseFrames[oldframe];
	int newComp = hasComp ? frameCompFrames[frame] : -1;
	int oldComp = hasComp ? frameCompFrames[oldframe] : -1;
	float frontlerp = 1.0f - backlerp;
	int i;

	for ( i = 0; i < surf->numVerts; i++ ) {
		vec3_t newXyz, oldXyz, local;
		const mdcXyzCompressed_t *newCompVert = newComp >= 0 ? &compArray[(size_t)newComp * surf->numVerts + i] : NULL;
		const mdcXyzCompressed_t *oldCompVert = oldComp >= 0 ? &compArray[(size_t)oldComp * surf->numVerts + i] : NULL;
		const md3XyzNormal_t *newBaseVert = &baseArray[(size_t)newBase * surf->numVerts + i];
		const md3XyzNormal_t *oldBaseVert = &baseArray[(size_t)oldBase * surf->numVerts + i];

		DecodeMDCVertex( newBaseVert, newCompVert, newXyz );
		DecodeMDCVertex( oldBaseVert, oldCompVert, oldXyz );

		local[0] = frontlerp * newXyz[0] + backlerp * oldXyz[0];
		local[1] = frontlerp * newXyz[1] + backlerp * oldXyz[1];
		local[2] = frontlerp * newXyz[2] + backlerp * oldXyz[2];

		out[i].pos[0] = ent->origin[0] + local[0] * ent->axis[0][0] + local[1] * ent->axis[1][0] + local[2] * ent->axis[2][0];
		out[i].pos[1] = ent->origin[1] + local[0] * ent->axis[0][1] + local[1] * ent->axis[1][1] + local[2] * ent->axis[2][1];
		out[i].pos[2] = ent->origin[2] + local[0] * ent->axis[0][2] + local[1] * ent->axis[1][2] + local[2] * ent->axis[2][2];

		out[i].uv[0] = st[i].st[0];
		out[i].uv[1] = st[i].st[1];
	}
}

// Skins into s_skinScratch (model-local), then places by the entity's axis/origin like the MD3/MDC frame-morph verts.
static void LerpMDSSurfaceVerts( const refEntity_t *ent, const mdsHeader_t *mds, const mdsSurface_t *surf, int numVerts, entityBaseVert_t *out ) {
	const mdsVertex_t *v = (const mdsVertex_t *)( (const byte *)surf + surf->ofsVerts );
	int i;

	R_SkinMDSSurface( mds, surf, ent, numVerts, s_skinScratch );

	for ( i = 0; i < numVerts; i++ ) {
		const float *local = s_skinScratch[i];

		out[i].pos[0] = ent->origin[0] + local[0] * ent->axis[0][0] + local[1] * ent->axis[1][0] + local[2] * ent->axis[2][0];
		out[i].pos[1] = ent->origin[1] + local[0] * ent->axis[0][1] + local[1] * ent->axis[1][1] + local[2] * ent->axis[2][1];
		out[i].pos[2] = ent->origin[2] + local[0] * ent->axis[0][2] + local[1] * ent->axis[1][2] + local[2] * ent->axis[2][2];

		out[i].normal[0] = v->normal[0];
		out[i].normal[1] = v->normal[1];
		out[i].normal[2] = v->normal[2];

		out[i].uv[0] = v->texCoords[0];
		out[i].uv[1] = v->texCoords[1];

		v = (const mdsVertex_t *)&v->weights[v->numWeights];
	}
}

static void WriteMDSSurfaceUVOnly( const mdsSurface_t *surf, int numVerts, entityBaseVert_t *out ) {
	const mdsVertex_t *v = (const mdsVertex_t *)( (const byte *)surf + surf->ofsVerts );
	int i;

	for ( i = 0; i < numVerts; i++ ) {
		out[i].uv[0] = v->texCoords[0];
		out[i].uv[1] = v->texCoords[1];
		v = (const mdsVertex_t *)&v->weights[v->numWeights];
	}
}

static void LerpMDMSurfaceVerts( const refEntity_t *ent, const mdmSurface_t *surf, int numVerts, entityBaseVert_t *out ) {
	const mdmVertex_t *v = (const mdmVertex_t *)( (const byte *)surf + surf->ofsVerts );
	int i;

	R_SkinMDMSurface( surf, ent, numVerts, s_skinScratch );

	for ( i = 0; i < numVerts; i++ ) {
		const float *local = s_skinScratch[i];

		out[i].pos[0] = ent->origin[0] + local[0] * ent->axis[0][0] + local[1] * ent->axis[1][0] + local[2] * ent->axis[2][0];
		out[i].pos[1] = ent->origin[1] + local[0] * ent->axis[0][1] + local[1] * ent->axis[1][1] + local[2] * ent->axis[2][1];
		out[i].pos[2] = ent->origin[2] + local[0] * ent->axis[0][2] + local[1] * ent->axis[1][2] + local[2] * ent->axis[2][2];

		out[i].normal[0] = v->normal[0];
		out[i].normal[1] = v->normal[1];
		out[i].normal[2] = v->normal[2];

		out[i].uv[0] = v->texCoords[0];
		out[i].uv[1] = v->texCoords[1];

		v = (const mdmVertex_t *)&v->weights[v->numWeights];
	}
}

static void LerpMDSSurfaceVertsEnv( const refEntity_t *ent, const mdsHeader_t *mds, const mdsSurface_t *surf, int numVerts, entityBaseVert_t *out ) {
	const mdsVertex_t *v = (const mdsVertex_t *)( (const byte *)surf + surf->ofsVerts );
	int i;

	R_SkinMDSSurface( mds, surf, ent, numVerts, s_skinScratch );
	R_SkinMDSSurfaceNormals( mds, surf, ent, numVerts, s_skinNormalScratch );

	for ( i = 0; i < numVerts; i++ ) {
		const float *local = s_skinScratch[i];

		out[i].pos[0] = ent->origin[0] + local[0] * ent->axis[0][0] + local[1] * ent->axis[1][0] + local[2] * ent->axis[2][0];
		out[i].pos[1] = ent->origin[1] + local[0] * ent->axis[0][1] + local[1] * ent->axis[1][1] + local[2] * ent->axis[2][1];
		out[i].pos[2] = ent->origin[2] + local[0] * ent->axis[0][2] + local[1] * ent->axis[1][2] + local[2] * ent->axis[2][2];

		out[i].localPos[0] = local[0]; out[i].localPos[1] = local[1]; out[i].localPos[2] = local[2];
		VectorCopy( s_skinNormalScratch[i], out[i].normal );

		out[i].uv[0] = v->texCoords[0];
		out[i].uv[1] = v->texCoords[1];

		v = (const mdsVertex_t *)&v->weights[v->numWeights];
	}
}

static void LerpMDMSurfaceVertsEnv( const refEntity_t *ent, const mdmSurface_t *surf, int numVerts, entityBaseVert_t *out ) {
	const mdmVertex_t *v = (const mdmVertex_t *)( (const byte *)surf + surf->ofsVerts );
	int i;

	R_SkinMDMSurface( surf, ent, numVerts, s_skinScratch );
	R_SkinMDMSurfaceNormals( surf, ent, numVerts, s_skinNormalScratch );

	for ( i = 0; i < numVerts; i++ ) {
		const float *local = s_skinScratch[i];

		out[i].pos[0] = ent->origin[0] + local[0] * ent->axis[0][0] + local[1] * ent->axis[1][0] + local[2] * ent->axis[2][0];
		out[i].pos[1] = ent->origin[1] + local[0] * ent->axis[0][1] + local[1] * ent->axis[1][1] + local[2] * ent->axis[2][1];
		out[i].pos[2] = ent->origin[2] + local[0] * ent->axis[0][2] + local[1] * ent->axis[1][2] + local[2] * ent->axis[2][2];

		out[i].localPos[0] = local[0]; out[i].localPos[1] = local[1]; out[i].localPos[2] = local[2];
		VectorCopy( s_skinNormalScratch[i], out[i].normal );

		out[i].uv[0] = v->texCoords[0];
		out[i].uv[1] = v->texCoords[1];

		v = (const mdmVertex_t *)&v->weights[v->numWeights];
	}
}

static void WriteMDMSurfaceUVOnly( const mdmSurface_t *surf, int numVerts, entityBaseVert_t *out ) {
	const mdmVertex_t *v = (const mdmVertex_t *)( (const byte *)surf + surf->ofsVerts );
	int i;

	for ( i = 0; i < numVerts; i++ ) {
		out[i].uv[0] = v->texCoords[0];
		out[i].uv[1] = v->texCoords[1];
		v = (const mdmVertex_t *)&v->weights[v->numWeights];
	}
}

// Per-entity ambient/directed light + direction from the light grid plus dynamic lights, for the GPU per-vertex diffuse lighting CGEN_LIGHTING_DIFFUSE stages now use (entity_lerp.vert/entity_skin.vert compute ambient + max(dot(normal,lightDir),0)*directed, matching code/renderer's RB_CalcDiffuseColor) -- replaces the old flat "same tint for every vertex" approximation. Values are 0-255-ish scale, not pre-clamped; lightDir is world-space, normalized.
static void ComputeEntityLighting( const refEntity_t *ent, vec3_t outAmbient, vec3_t outDirected, vec3_t outLightDir ) {
	vec3_t origin;
	qboolean hasGrid;
	const dlight_t *dlights;
	int numDlights, i;

	if ( ent->renderfx & RF_LIGHTING_ORIGIN ) {
		VectorCopy( ent->lightingOrigin, origin );
	} else {
		VectorCopy( ent->origin, origin );
	}

	hasGrid = R_LightForPoint( origin, outAmbient, outDirected, outLightDir );
	dlights = R_GetSceneDlights( &numDlights );

	if ( !hasGrid && numDlights == 0 ) {
		VectorSet( outAmbient, 150.0f, 150.0f, 150.0f );
		VectorSet( outDirected, 150.0f, 150.0f, 150.0f );
		return;
	}

	if ( ent->renderfx & RF_MINLIGHT ) {
		outAmbient[0] += 32.0f;
		outAmbient[1] += 32.0f;
		outAmbient[2] += 32.0f;
	}

	for ( i = 0; i < numDlights; i++ ) {
		vec3_t dir;
		float dist, power, d;

		VectorSubtract( dlights[i].origin, origin, dir );
		dist = VectorNormalize( dir );
		power = DLIGHT_AT_RADIUS * ( dlights[i].radius * dlights[i].radius );
		if ( dist < DLIGHT_MINIMUM_RADIUS ) {
			dist = DLIGHT_MINIMUM_RADIUS;
		}
		d = power / ( dist * dist );
		VectorMA( outDirected, d, dlights[i].color, outDirected );
	}
}

// customShader overrides every surface; customSkin looks the surface name up in a .skin file; otherwise each surface uses its own baked-in shader.
static qhandle_t ResolveShaderDirect( qhandle_t customShader, qhandle_t customSkin, const char *surfaceName, qhandle_t bakedShader ) {
	if ( customShader ) {
		return customShader;
	}
	if ( customSkin ) {
		return R_SkinShaderForSurface( R_GetSkinByHandle( customSkin ), surfaceName, 0 );
	}
	return bakedShader;
}

static qhandle_t ResolveShader( qhandle_t customShader, qhandle_t customSkin, const char *surfaceName, int numShaders, const void *shadersPtr ) {
	qhandle_t baked = ( numShaders > 0 ) ? (qhandle_t)( (const md3Shader_t *)shadersPtr )->shaderIndex : 0;
	return ResolveShaderDirect( customShader, customSkin, surfaceName, baked );
}

static void WriteIndices( int numTriangles, const void *trianglesPtr, uint32_t idxWrite ) {
	const md3Triangle_t *tri = (const md3Triangle_t *)trianglesPtr;
	int i;

	for ( i = 0; i < numTriangles; i++, tri++ ) {
		s_indexMapped[idxWrite + (uint32_t)i * 3 + 0] = (uint32_t)tri->indexes[0];
		s_indexMapped[idxWrite + (uint32_t)i * 3 + 1] = (uint32_t)tri->indexes[1];
		s_indexMapped[idxWrite + (uint32_t)i * 3 + 2] = (uint32_t)tri->indexes[2];
	}
}

// GPU vertex-lerp path (MD3/MDC, see vk_entity_register_model): position/normal/tangent come from the model's static per-surface buffer, so only color/uv are written here into the smaller vkEntityDynamicVert_t/vkEntityDynamicMTVert_t buffers -- deformVertexes/rgbGen/alphaGen/tcMod are still evaluated fresh every frame, same as every other per-frame-expanded system in this renderer (vk_world.c/vk_poly.c).
static qboolean ReserveLerpSurfaceVerts( int numVerts, int numStages, uint32_t vertWrite ) {
	return vertWrite + (uint32_t)numVerts * (uint32_t)numStages <= ENTITY_MAX_VERTS;
}

static qboolean ReserveLerpSurfaceIndices( int numTriangles, uint32_t idxWrite ) {
	return idxWrite + (uint32_t)numTriangles * 3 <= ENTITY_MAX_INDEXES;
}

static qboolean ReserveLerpSurface( int numVerts, int numStages, int numTriangles, uint32_t vertWrite, uint32_t idxWrite ) {
	return ReserveLerpSurfaceVerts( numVerts, numStages, vertWrite ) &&
		   ReserveLerpSurfaceIndices( numTriangles, idxWrite );
}

static void ComputeFireRiseDirWorld( const refEntity_t *ent, vec3_t outDir ) {
	if ( VectorCompare( ent->fireRiseDir, vec3_origin ) ) {
		VectorSet( outDir, 0.0f, 0.0f, 1.0f );
	} else {
		VectorCopy( ent->fireRiseDir, outDir );
	}
	VectorScale( outDir, 0.4f + 0.6f * fabsf( outDir[2] ), outDir );
}

static void RotateLocalNormalToWorld( const float normal[3], const refEntity_t *ent, vec3_t outNormal ) {
	outNormal[0] = normal[0] * ent->axis[0][0] + normal[1] * ent->axis[1][0] + normal[2] * ent->axis[2][0];
	outNormal[1] = normal[0] * ent->axis[0][1] + normal[1] * ent->axis[1][1] + normal[2] * ent->axis[2][1];
	outNormal[2] = normal[0] * ent->axis[0][2] + normal[1] * ent->axis[1][2] + normal[2] * ent->axis[2][2];
}

static qboolean ShaderHasCustomDepthFunc( const shader_t *shader ) {
	int s;

	if ( !shader ) {
		return qfalse;
	}
	for ( s = 0; s < shader->numStages; s++ ) {
		if ( shader->stages[s].depthFunc != DFUNC_DEFAULT ) {
			return qtrue;
		}
	}
	return qfalse;
}

static qboolean ShaderGpuEnvmapEligible( const shader_t *shader ) {
	int s, m;

	if ( !shader || shader->numDeforms > 0 || ShaderHasCustomDepthFunc( shader ) ) {
		return qfalse;
	}

	for ( s = 0; s < shader->numStages; s++ ) {
		const shaderStage_t *stage = &shader->stages[s];

		for ( m = 0; m < stage->numTexMods; m++ ) {
			if ( stage->texMods[m].type == TMOD_TURBULENT ) {
				return qfalse;
			}
		}
	}
	return qtrue;
}

static void GetStageAffine( const shaderStage_t *stage, const float entityTranslate[2], float outAffine[6] ) {
	float a00 = 1.0f, a01 = 0.0f, a10 = 0.0f, a11 = 1.0f;
	float b0 = 0.0f, b1 = 0.0f;
	int m;

	for ( m = 0; m < stage->numTexMods; m++ ) {
		const texModInfo_t *tmi = &stage->texMods[m];
		float i00 = 1.0f, i01 = 0.0f, i10 = 0.0f, i11 = 1.0f, ib0 = 0.0f, ib1 = 0.0f;
		float na00, na01, na10, na11, nb0, nb1;

		switch ( tmi->type ) {
		default:
		case TMOD_NONE:
		case TMOD_TURBULENT: // excluded by ShaderGpuEnvmapEligible -- treated as identity here defensively
			break;

		case TMOD_ENTITY_TRANSLATE:
			if ( entityTranslate ) {
				ib0 = entityTranslate[0]; ib1 = entityTranslate[1];
			}
			break;

		case TMOD_TRANSFORM:
			i00 = tmi->matrix[0][0]; i01 = tmi->matrix[1][0];
			i10 = tmi->matrix[0][1]; i11 = tmi->matrix[1][1];
			ib0 = tmi->translate[0]; ib1 = tmi->translate[1];
			break;

		case TMOD_SCROLL: {
			float ss = tmi->scroll[0] * R_GetShaderTimeSeconds();
			float tt = tmi->scroll[1] * R_GetShaderTimeSeconds();
			ss -= floorf( ss );
			tt -= floorf( tt );
			ib0 = ss; ib1 = tt;
			break;
		}

		case TMOD_SCALE:
			i00 = tmi->scale[0]; i11 = tmi->scale[1];
			break;

		case TMOD_STRETCH: {
			float p = 1.0f / EvalWaveForm( &tmi->wave );
			i00 = p; i11 = p;
			ib0 = 0.5f - 0.5f * p; ib1 = 0.5f - 0.5f * p;
			break;
		}

		case TMOD_ROTATE: {
			float degs = -tmi->rotateSpeed * R_GetShaderTimeSeconds();
			float rad = degs * ( (float)M_PI / 180.0f );
			float sinValue = sinf( rad );
			float cosValue = cosf( rad );
			i00 = cosValue; i01 = -sinValue;
			i10 = sinValue; i11 = cosValue;
			ib0 = 0.5f - 0.5f * cosValue + 0.5f * sinValue;
			ib1 = 0.5f - 0.5f * sinValue - 0.5f * cosValue;
			break;
		}
		}

		na00 = i00 * a00 + i01 * a10; na01 = i00 * a01 + i01 * a11;
		na10 = i10 * a00 + i11 * a10; na11 = i10 * a01 + i11 * a11;
		nb0 = i00 * b0 + i01 * b1 + ib0;
		nb1 = i10 * b0 + i11 * b1 + ib1;

		a00 = na00; a01 = na01; a10 = na10; a11 = na11;
		b0 = nb0; b1 = nb1;
	}

	outAffine[0] = a00; outAffine[1] = a01; outAffine[2] = a10; outAffine[3] = a11;
	outAffine[4] = b0; outAffine[5] = b1;
}

static void CalcStageBaseST( const shaderStage_t *stage, const entityBaseVert_t *v, const float *localViewOrigin, float outBaseST[2] ) {
	if ( stage->tcGen == TCGEN_ENVIRONMENT && localViewOrigin ) {
		R_CalcEnvironmentTexCoord( v->normal, localViewOrigin, v->localPos, outBaseST );
	} else {
		outBaseST[0] = v->uv[0];
		outBaseST[1] = v->uv[1];
	}
}

static qboolean ShaderHasDeform( const shader_t *shader, deform_t type ) {
	int i;
	for ( i = 0; i < shader->numDeforms; i++ ) {
		if ( shader->deforms[i].deformation == type ) {
			return qtrue;
		}
	}
	return qfalse;
}

static const deformShadowCtx_t *BuildShadowDeformCtx( const shader_t *shader, const refEntity_t *ent, deformShadowCtx_t *outCtx ) {
	vec3_t ambient, directed, lightDirWorld;

	if ( !ShaderHasDeform( shader, DEFORM_PROJECTION_SHADOW ) ) {
		return NULL;
	}

	ComputeEntityLighting( ent, ambient, directed, lightDirWorld );

	outCtx->groundNormalStore[0] = ent->axis[0][2];
	outCtx->groundNormalStore[1] = ent->axis[1][2];
	outCtx->groundNormalStore[2] = ent->axis[2][2];

	outCtx->lightDirLocalStore[0] = DotProduct( lightDirWorld, ent->axis[0] );
	outCtx->lightDirLocalStore[1] = DotProduct( lightDirWorld, ent->axis[1] );
	outCtx->lightDirLocalStore[2] = DotProduct( lightDirWorld, ent->axis[2] );

	outCtx->groundNormal = outCtx->groundNormalStore;
	outCtx->lightDirLocal = outCtx->lightDirLocalStore;
	outCtx->groundDist = ent->origin[2] - ent->shadowPlane;

	return outCtx;
}

static void WriteLerpStageVertices( const shader_t *shader, const byte *entityColor, const float *shaderTexCoord,
									  const float *localViewOrigin, const refEntity_t *fireEnt, int numVerts, const entityBaseVert_t *base, vkEntityDynamicVert_t *out,
									  qboolean gpuEnvmapActive, qboolean staticPipelineAvailable ) {
	int v, s;
	static const byte baseColor[4] = { 255, 255, 255, 255 };

	byte stageColor[MAX_SHADER_STAGES][4];
	qboolean stageInvariant[MAX_SHADER_STAGES];
	qboolean stageUsesStaticPipeline[MAX_SHADER_STAGES];
	vec3_t fireRiseWorld;
	deformShadowCtx_t shadowCtx;
	const deformShadowCtx_t *shadowCtxPtr = NULL;

	if ( fireEnt ) {
		ComputeFireRiseDirWorld( fireEnt, fireRiseWorld );
		shadowCtxPtr = BuildShadowDeformCtx( shader, fireEnt, &shadowCtx );
	}

	for ( s = 0; s < shader->numStages; s++ ) {
		stageInvariant[s] = R_StageColorAlphaIsVertexInvariantForEntity( &shader->stages[s] );
		stageUsesStaticPipeline[s] = gpuEnvmapActive && stageInvariant[s] && staticPipelineAvailable;
		if ( stageInvariant[s] ) {
			R_CalcStageColorAlpha( &shader->stages[s], entityColor, baseColor, stageColor[s] );
		}
	}

	for ( v = 0; v < numVerts; v++ ) {
		float deformed[3];
		vec3_t worldNormal;
		const float *deformNormal = NULL;
		const float *deformFireRise = NULL;

		if ( fireEnt ) {
			RotateLocalNormalToWorld( base[v].normal, fireEnt, worldNormal );
			R_DeformNormal( shader, base[v].pos, worldNormal );
			deformNormal = worldNormal;
			deformFireRise = fireRiseWorld;
		}

		R_DeformPosition( shader, base[v].pos, deformNormal, 0.0f, deformFireRise, shadowCtxPtr, deformed );

		for ( s = 0; s < shader->numStages; s++ ) {
			const shaderStage_t *stage = &shader->stages[s];
			vkEntityDynamicVert_t *dst;
			const byte *color;
			byte computedColor[4];
			float st[2], baseST[2];

			if ( stageUsesStaticPipeline[s] ) {
				continue;
			}
			dst = &out[(uint32_t)s * (uint32_t)numVerts + (uint32_t)v];

			if ( stageInvariant[s] ) {
				color = stageColor[s];
			} else {
				R_CalcStageColorAlpha( stage, entityColor, baseColor, computedColor );
				if ( stage->alphaGen == AGEN_NORMALZFADE && fireEnt ) {
					computedColor[3] = R_CalcNormalZFadeAlpha( stage, worldNormal, fireRiseWorld, entityColor );
				}
				color = computedColor;
			}
			if ( gpuEnvmapActive ) {
				if ( stage->tcGen == TCGEN_BASE ) { st[0] = base[v].uv[0]; st[1] = base[v].uv[1]; } else { st[0] = 0.0f; st[1] = 0.0f; }
			} else {
				CalcStageBaseST( stage, &base[v], localViewOrigin, baseST );
				R_CalcStageTexCoord( stage, baseST[0], baseST[1], deformed, shaderTexCoord, st );
			}

			dst->color[0] = color[0]; dst->color[1] = color[1]; dst->color[2] = color[2]; dst->color[3] = color[3];
			dst->uv[0] = st[0]; dst->uv[1] = st[1];
		}
	}
}

static void WriteLerpStageVerticesBindless( const shader_t *shader, const byte *entityColor, const float *shaderTexCoord,
									  const float *localViewOrigin, const refEntity_t *fireEnt, int numVerts, const entityBaseVert_t *base, vkEntityDynamicBindlessVert_t *out ) {
	int v, s;
	static const byte baseColor[4] = { 255, 255, 255, 255 };

	byte stageColor[MAX_SHADER_STAGES][4];
	qboolean stageInvariant[MAX_SHADER_STAGES];
	uint32_t stageTexture[MAX_SHADER_STAGES];
	vec3_t fireRiseWorld;
	deformShadowCtx_t shadowCtx;
	const deformShadowCtx_t *shadowCtxPtr = NULL;

	if ( fireEnt ) {
		ComputeFireRiseDirWorld( fireEnt, fireRiseWorld );
		shadowCtxPtr = BuildShadowDeformCtx( shader, fireEnt, &shadowCtx );
	}

	for ( s = 0; s < shader->numStages; s++ ) {
		image_t *stageImage = R_GetStageImage( &shader->stages[s] );
		stageTexture[s] = ( stageImage && stageImage->vk_bindless_index >= 0 ) ? (uint32_t)stageImage->vk_bindless_index : 0;
		stageInvariant[s] = R_StageColorAlphaIsVertexInvariantForEntity( &shader->stages[s] );
		if ( stageInvariant[s] ) {
			R_CalcStageColorAlpha( &shader->stages[s], entityColor, baseColor, stageColor[s] );
		}
	}

	for ( v = 0; v < numVerts; v++ ) {
		float deformed[3];
		vec3_t worldNormal;
		const float *deformNormal = NULL;
		const float *deformFireRise = NULL;

		if ( fireEnt ) {
			RotateLocalNormalToWorld( base[v].normal, fireEnt, worldNormal );
			R_DeformNormal( shader, base[v].pos, worldNormal );
			deformNormal = worldNormal;
			deformFireRise = fireRiseWorld;
		}

		R_DeformPosition( shader, base[v].pos, deformNormal, 0.0f, deformFireRise, shadowCtxPtr, deformed );

		for ( s = 0; s < shader->numStages; s++ ) {
			const shaderStage_t *stage = &shader->stages[s];
			vkEntityDynamicBindlessVert_t *dst = &out[(uint32_t)s * (uint32_t)numVerts + (uint32_t)v];
			const byte *color;
			byte computedColor[4];
			float st[2], baseST[2];

			if ( stageInvariant[s] ) {
				color = stageColor[s];
			} else {
				R_CalcStageColorAlpha( stage, entityColor, baseColor, computedColor );
				if ( stage->alphaGen == AGEN_NORMALZFADE && fireEnt ) {
					computedColor[3] = R_CalcNormalZFadeAlpha( stage, worldNormal, fireRiseWorld, entityColor );
				}
				color = computedColor;
			}
			CalcStageBaseST( stage, &base[v], localViewOrigin, baseST );
			R_CalcStageTexCoord( stage, baseST[0], baseST[1], deformed, shaderTexCoord, st );

			dst->color[0] = color[0]; dst->color[1] = color[1]; dst->color[2] = color[2]; dst->color[3] = color[3];
			dst->uv[0] = st[0]; dst->uv[1] = st[1];
			dst->texture = stageTexture[s];
		}
	}
}

static void WriteLerpMultiTexVertices( const shader_t *shader, const byte *entityColor, const float *shaderTexCoord,
										 const float *localViewOrigin, const refEntity_t *fireEnt, int numVerts, const entityBaseVert_t *base, vkEntityDynamicMTVert_t *out ) {
	const shaderStage_t *stage0 = &shader->stages[0];
	const shaderStage_t *stage1 = &shader->stages[1];
	static const byte baseColor[4] = { 255, 255, 255, 255 };

	qboolean stage0Invariant = R_StageColorAlphaIsVertexInvariantForEntity( stage0 );
	byte stage0Color[4];
	vec3_t fireRiseWorld;
	int v;
	deformShadowCtx_t shadowCtx;
	const deformShadowCtx_t *shadowCtxPtr = NULL;

	if ( fireEnt ) {
		ComputeFireRiseDirWorld( fireEnt, fireRiseWorld );
		shadowCtxPtr = BuildShadowDeformCtx( shader, fireEnt, &shadowCtx );
	}

	if ( stage0Invariant ) {
		R_CalcStageColorAlpha( stage0, entityColor, baseColor, stage0Color );
	}

	for ( v = 0; v < numVerts; v++ ) {
		float deformed[3];
		vec3_t worldNormal;
		const float *deformNormal = NULL;
		const float *deformFireRise = NULL;
		const byte *color;
		byte computedColor[4];
		float st0[2], st1[2], baseST0[2], baseST1[2];

		if ( fireEnt ) {
			RotateLocalNormalToWorld( base[v].normal, fireEnt, worldNormal );
			R_DeformNormal( shader, base[v].pos, worldNormal );
			deformNormal = worldNormal;
			deformFireRise = fireRiseWorld;
		}

		R_DeformPosition( shader, base[v].pos, deformNormal, 0.0f, deformFireRise, shadowCtxPtr, deformed );
		if ( stage0Invariant ) {
			color = stage0Color;
		} else {
			R_CalcStageColorAlpha( stage0, entityColor, baseColor, computedColor );
			if ( stage0->alphaGen == AGEN_NORMALZFADE && fireEnt ) {
				computedColor[3] = R_CalcNormalZFadeAlpha( stage0, worldNormal, fireRiseWorld, entityColor );
			}
			color = computedColor;
		}
		CalcStageBaseST( stage0, &base[v], localViewOrigin, baseST0 );
		CalcStageBaseST( stage1, &base[v], localViewOrigin, baseST1 );
		R_CalcStageTexCoord( stage0, baseST0[0], baseST0[1], deformed, shaderTexCoord, st0 );
		R_CalcStageTexCoord( stage1, baseST1[0], baseST1[1], deformed, shaderTexCoord, st1 );

		out[v].color[0] = color[0]; out[v].color[1] = color[1]; out[v].color[2] = color[2]; out[v].color[3] = color[3];
		out[v].uv0[0] = st0[0]; out[v].uv0[1] = st0[1];
		out[v].uv1[0] = st1[0]; out[v].uv1[1] = st1[1];
	}
}

// rgb (0-255-ish, not yet clamped) -> unorm4x8 bit pattern matching GLSL's unpackUnorm4x8 byte order (byte0=r..byte3=a).
static uint32_t PackColorUnorm4x8( const vec3_t color ) {
	int r = (int)color[0], g = (int)color[1], b = (int)color[2];
	r = r < 0 ? 0 : ( r > 255 ? 255 : r );
	g = g < 0 ? 0 : ( g > 255 ? 255 : g );
	b = b < 0 ? 0 : ( b > 255 ? 255 : b );
	return (uint32_t)r | ( (uint32_t)g << 8 ) | ( (uint32_t)b << 16 ) | ( 255u << 24 );
}

// Unit direction -> the (lat, long) radian pair entity_lerp.vert/entity_skin.vert decode back via vec3(cos(lat)*sin(lng), sin(lat)*sin(lng), cos(lng)) -- the inverse of tr_light.c's LatLongToNormal.
static void EncodeDirectionRadians( const vec3_t dir, float *outLat, float *outLng ) {
	float z = dir[2] < -1.0f ? -1.0f : ( dir[2] > 1.0f ? 1.0f : dir[2] );
	*outLng = acosf( z );
	*outLat = atan2f( dir[1], dir[0] );
}

// Combines the camera VP with this entity's model transform (cameraMVP * entityModel) and transforms the camera into the entity's local space (exact for a rigid axis/origin transform -- same world-space distance) so entity_lerp.vert/.frag can reuse single_texture.vert/.frag's existing 128-byte push-constant layout unchanged: camPos.xyz becomes the local-space camera, and the otherwise-unused camPos.w/fogColor.a/clipPlane.yzw slots carry the CGEN_LIGHTING_DIFFUSE data (ambient/directed packed unorm4x8, light direction as entity-local-space lat/long radians) the GPU needs for real per-vertex diffuse lighting -- see ComputeEntityLighting. clipPlane.x still carries backlerp (entities never clip). Valid for both the single-tex and multitex pipelines -- they read the same pushed bytes, just declare the trailing fields under different names (see entity_lerp.vert/entity_lerp_multitex.vert).
static void BuildLerpPushConstants( const refEntity_t *ent, const float cameraMvp[16], const float fogPush[12],
									  const vec3_t ambient, const vec3_t directed, const vec3_t lightDirWorld, float out[32] ) {
	float entityModel[16];
	vec3_t delta, lightDirLocal;
	uint32_t ambientPacked, directedPacked;
	float lat, lng;

	entityModel[0] = ent->axis[0][0]; entityModel[1] = ent->axis[0][1]; entityModel[2] = ent->axis[0][2]; entityModel[3] = 0.0f;
	entityModel[4] = ent->axis[1][0]; entityModel[5] = ent->axis[1][1]; entityModel[6] = ent->axis[1][2]; entityModel[7] = 0.0f;
	entityModel[8] = ent->axis[2][0]; entityModel[9] = ent->axis[2][1]; entityModel[10] = ent->axis[2][2]; entityModel[11] = 0.0f;
	entityModel[12] = ent->origin[0]; entityModel[13] = ent->origin[1]; entityModel[14] = ent->origin[2]; entityModel[15] = 1.0f;

	R_MultMatrix( cameraMvp, entityModel, out );

	delta[0] = fogPush[0] - ent->origin[0];
	delta[1] = fogPush[1] - ent->origin[1];
	delta[2] = fogPush[2] - ent->origin[2];
	out[16] = DotProduct( ent->axis[0], delta );
	out[17] = DotProduct( ent->axis[1], delta );
	out[18] = DotProduct( ent->axis[2], delta );

	ambientPacked = PackColorUnorm4x8( ambient );
	memcpy( &out[19], &ambientPacked, sizeof( float ) );

	out[20] = fogPush[4]; out[21] = fogPush[5]; out[22] = fogPush[6];
	directedPacked = PackColorUnorm4x8( directed );
	memcpy( &out[23], &directedPacked, sizeof( float ) );

	out[24] = fogPush[8]; out[25] = fogPush[9]; out[26] = fogPush[10]; out[27] = fogPush[11];

	out[28] = ent->backlerp;
	lightDirLocal[0] = DotProduct( ent->axis[0], lightDirWorld );
	lightDirLocal[1] = DotProduct( ent->axis[1], lightDirWorld );
	lightDirLocal[2] = DotProduct( ent->axis[2], lightDirWorld );
	EncodeDirectionRadians( lightDirLocal, &lat, &lng );
	out[29] = lat; out[30] = lng; out[31] = 0.0f;
}

static qboolean ShaderHasStageForPhase( const shader_t *shader, qboolean transparentPass ) {
	int s;

	for ( s = 0; s < shader->numStages; s++ ) {
		if ( EntityStageBlends( shader, &shader->stages[s] ) == transparentPass ) {
			return qtrue;
		}
	}
	return qfalse;
}

static qboolean ShaderListHasStageForPhase( shader_t *const *shaders, int count, qboolean transparentPass ) {
	int i;

	for ( i = 0; i < count; i++ ) {
		if ( shaders[i] && ShaderHasStageForPhase( shaders[i], transparentPass ) ) {
			return qtrue;
		}
	}
	return qfalse;
}

// Issues this surface's draw(s) immediately: binding 0/1 are the model's static per-surface buffer at frame/oldframe's byte offsets (position only -- see vkEntityFrameVert_t), binding 2 is this frame's freshly-evaluated color/uv. A shared vertexOffset can't give bindings 0/1 and binding 2 different per-stage offsets at once, so binding 2 gets rebound between stages instead, with vertexOffset left at 0 throughout. push_data must already hold this entity's combined mvp/localCamPos/backlerp (see BuildLerpPushConstants) and gets pushed once per surface since it's shared across the surface's multitex-or-per-stage draws; curDepthHack is shared with the deferred draw phase at the bottom of vk_entity_draw_all so the view-weapon depth hack doesn't go stale crossing between the two phases.
static void DrawLerpSurface( const shader_t *shaderPtr, const refEntity_t *ent,
							   int numVerts, int numTriangles, const void *trianglesPtr, const entityBaseVert_t *baseVerts,
							   const entitySurfAnimBuffer_t *animBuf, VkDeviceSize frameOffset, VkDeviceSize oldframeOffset,
							   const float push_data[32], const float *localViewOrigin, qboolean *curDepthHack, qboolean gpuEnvmapActive,
							   qboolean transparentPass ) {
	VkBuffer staticBufs[2];
	VkDeviceSize staticOffsets[2];
	qboolean depthHack = ( ent->renderfx & RF_DEPTHHACK ) != 0;
	int combineMode;
	float fogFixed[32];
	const float *pc = push_data;

	if ( !shaderPtr || shaderPtr->numStages < 1 ) {
		return;
	}

	if ( depthHack != *curDepthHack ) {
		SetDepthRange( depthHack );
		*curDepthHack = depthHack;
	}

	staticBufs[0] = animBuf->buffer; staticOffsets[0] = frameOffset;
	staticBufs[1] = animBuf->buffer; staticOffsets[1] = oldframeOffset;
	qvkCmdBindVertexBuffers( vk.command_buffer, 0, 2, staticBufs, staticOffsets );

	if ( shaderPtr->noFog || !shaderPtr->stages[0].isFogged ) {
		memcpy( fogFixed, push_data, sizeof( fogFixed ) );
		fogFixed[27] = 0.0f;
		pc = fogFixed;
	}
	qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof( float ), pc );

	if ( transparentPass && vk_canCollapseMultiTex( shaderPtr, &combineMode ) ) {
		return;
	}

	if ( !gpuEnvmapActive && vk_canCollapseMultiTex( shaderPtr, &combineMode ) ) {
		image_t *image0 = R_GetStageImage( &shaderPtr->stages[0] );
		image_t *image1 = R_GetStageImage( &shaderPtr->stages[1] );
		VkDeviceSize dynOffset;
		VkPipeline pipeline;
		VkDescriptorSet descSet;

		if ( !image0 || !image1 ) {
			return;
		}
		if ( !ReserveLerpSurface( numVerts, 1, numTriangles, s_lerpMtVertWrite, s_idxWrite ) ) {
			static qboolean warned = qfalse;
			if ( !warned ) {
				ri.Printf( PRINT_WARNING, "vk_entity: GPU vertex-lerp multitex scratch buffer full, dropping remaining entity surfaces this frame\n" );
				warned = qtrue;
			}
			return;
		}

		vk_profile_cpu_zone_begin( VKPROF_ENTITY_STAGE_WRITE );
		WriteLerpMultiTexVertices( shaderPtr, ent->shaderRGBA, ent->shaderTexCoord, localViewOrigin, ent, numVerts, baseVerts,
			&s_lerpMtVertexMapped[s_lerpMtVertRegionBase + s_lerpMtVertWrite] );
		vk_profile_cpu_zone_end( VKPROF_ENTITY_STAGE_WRITE );
		vk_profile_add_count( VKPROF_COUNT_ENTITY_STAGE_VERTS, numVerts * 2 ); // 2 stages, fixed -- see vk_canCollapseMultiTex
		WriteIndices( numTriangles, trianglesPtr, s_idxRegionBase + s_idxWrite );
		qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + s_idxWrite ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );

		dynOffset = (VkDeviceSize)( s_lerpMtVertRegionBase + s_lerpMtVertWrite ) * sizeof( vkEntityDynamicMTVert_t );
		pipeline = vk_getPipelineEntityLerpMultiTex( combineMode, vk_cullModeForShader( shaderPtr->cullType ), shaderPtr->stages[0].alphaTestFunc,
			shaderPtr->stages[0].rgbGen == CGEN_LIGHTING_DIFFUSE );
		descSet = vk_getMultiTextureDescriptor( image0, image1 );

		vk_bind_pipeline_cached( pipeline );
		qvkCmdBindVertexBuffers( vk.command_buffer, 2, 1, &s_lerpMtVertexBuffer, &dynOffset );
		vk_bind_descriptor_set_cached( vk.lightmap_pipeline_layout, 0, descSet, 0, NULL );
		qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );

		s_lerpMtVertWrite += (uint32_t)numVerts;
		s_idxWrite += (uint32_t)numTriangles * 3;
		return;
	}

	if ( !ShaderHasStageForPhase( shaderPtr, transparentPass ) ) {
		return;
	}

	if ( !gpuEnvmapActive && vk.bindless ) {
		if ( !ReserveLerpSurface( numVerts, shaderPtr->numStages, numTriangles, s_lerpBindlessVertWrite, s_idxWrite ) ) {
			static qboolean warned = qfalse;
			if ( !warned ) {
				ri.Printf( PRINT_WARNING, "vk_entity: GPU vertex-lerp bindless scratch buffer full, dropping remaining entity surfaces this frame\n" );
				warned = qtrue;
			}
			return;
		}

		{
			int s;
			uint32_t idxBase = s_idxWrite;

			vk_profile_cpu_zone_begin( VKPROF_ENTITY_STAGE_WRITE );
			WriteLerpStageVerticesBindless( shaderPtr, ent->shaderRGBA, ent->shaderTexCoord, localViewOrigin, ent, numVerts, baseVerts,
				&s_lerpBindlessVertexMapped[s_lerpBindlessVertRegionBase + s_lerpBindlessVertWrite] );
			vk_profile_cpu_zone_end( VKPROF_ENTITY_STAGE_WRITE );
			vk_profile_add_count( VKPROF_COUNT_ENTITY_STAGE_VERTS, numVerts * shaderPtr->numStages );
			WriteIndices( numTriangles, trianglesPtr, s_idxRegionBase + idxBase );
			qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + idxBase ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );
			vk_bind_descriptor_set_cached( vk.entity_bindless_pipeline_layout, 0, vk.bindless_set, 0, NULL );

			for ( s = 0; s < shaderPtr->numStages; s++ ) {
				const shaderStage_t *stage = &shaderPtr->stages[s];
				image_t *stageImage = R_GetStageImage( stage );
				VkDeviceSize dynOffset;
				VkPipeline pipeline;

				if ( (qboolean)EntityStageBlends( shaderPtr, stage ) != transparentPass ) {
					continue;
				}
				if ( !stageImage || stageImage->vk_bindless_index < 0 ) {
					continue;
				}

				dynOffset = (VkDeviceSize)( s_lerpBindlessVertRegionBase + s_lerpBindlessVertWrite + (uint32_t)s * (uint32_t)numVerts ) * sizeof( vkEntityDynamicBindlessVert_t );
				pipeline = vk_getPipelineEntityLerpBindless( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
					vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset,
					stage->rgbGen == CGEN_LIGHTING_DIFFUSE, stage->depthFunc );

				vk_bind_pipeline_cached( pipeline );
				qvkCmdBindVertexBuffers( vk.command_buffer, 2, 1, &s_lerpBindlessVertexBuffer, &dynOffset );
				qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );
			}

			s_lerpBindlessVertWrite += (uint32_t)numVerts * (uint32_t)shaderPtr->numStages;
			s_idxWrite += (uint32_t)numTriangles * 3;
		}
		return;
	}

	{
		int s;
		uint32_t idxBase;
		qboolean usingEnvmapLayout = qfalse;
		qboolean wireframeDrawn = qfalse;
		qboolean staticPipelineAvailable = gpuEnvmapActive && animBuf->uvBuffer != VK_NULL_HANDLE && vk_entity_lerp_envmap_static_vs != VK_NULL_HANDLE;
		qboolean needDynamicVerts = qtrue;

		if ( staticPipelineAvailable ) {
			needDynamicVerts = qfalse;
			for ( s = 0; s < shaderPtr->numStages; s++ ) {
				if ( !R_StageColorAlphaIsVertexInvariantForEntity( &shaderPtr->stages[s] ) ) {
					needDynamicVerts = qtrue;
					break;
				}
			}
		}

		if ( needDynamicVerts && !ReserveLerpSurfaceVerts( numVerts, shaderPtr->numStages, s_lerpVertWrite ) ) {
			static qboolean warned = qfalse;
			if ( !warned ) {
				ri.Printf( PRINT_WARNING, "vk_entity: GPU vertex-lerp scratch buffer full (verts %u + %d x %d stages > %d), shader '%s', dropping remaining entity surfaces this frame\n",
					s_lerpVertWrite, numVerts, shaderPtr->numStages, ENTITY_MAX_VERTS, shaderPtr->name );
				warned = qtrue;
			}
			return;
		}
		if ( !ReserveLerpSurfaceIndices( numTriangles, s_idxWrite ) ) {
			static qboolean warned = qfalse;
			if ( !warned ) {
				ri.Printf( PRINT_WARNING, "vk_entity: entity index scratch buffer full (indices %u + %d > %d), shader '%s', dropping remaining entity surfaces this frame\n",
					s_idxWrite, numTriangles * 3, ENTITY_MAX_INDEXES, shaderPtr->name );
				warned = qtrue;
			}
			return;
		}

		idxBase = s_idxWrite;
		if ( needDynamicVerts ) {
			vk_profile_cpu_zone_begin( VKPROF_ENTITY_STAGE_WRITE );
			WriteLerpStageVertices( shaderPtr, ent->shaderRGBA, ent->shaderTexCoord, localViewOrigin, ent, numVerts, baseVerts,
				&s_lerpVertexMapped[s_lerpVertRegionBase + s_lerpVertWrite], gpuEnvmapActive, staticPipelineAvailable );
			vk_profile_cpu_zone_end( VKPROF_ENTITY_STAGE_WRITE );
			vk_profile_add_count( VKPROF_COUNT_ENTITY_STAGE_VERTS, numVerts * shaderPtr->numStages );
		}
		WriteIndices( numTriangles, trianglesPtr, s_idxRegionBase + idxBase );
		qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + idxBase ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );

		for ( s = 0; s < shaderPtr->numStages; s++ ) {
			const shaderStage_t *stage = &shaderPtr->stages[s];
			image_t *stageImage = R_GetStageImage( stage );
			VkDeviceSize dynOffset;
			VkPipeline pipeline;
			qboolean useEnvmapPipeline = gpuEnvmapActive;
			qboolean useStaticPipeline = gpuEnvmapActive && staticPipelineAvailable && R_StageColorAlphaIsVertexInvariantForEntity( stage );

			if ( (qboolean)EntityStageBlends( shaderPtr, stage ) != transparentPass ) {
				continue;
			}
			if ( !stageImage || stageImage->vk_descriptor == VK_NULL_HANDLE ) {
				continue;
			}

			dynOffset = (VkDeviceSize)( s_lerpVertRegionBase + s_lerpVertWrite + (uint32_t)s * (uint32_t)numVerts ) * sizeof( vkEntityDynamicVert_t );

			if ( useStaticPipeline ) {
				float envPushData[44];
				float affine[6];
				byte baseColor[4] = { 255, 255, 255, 255 };
				byte stageColorOut[4];
				VkDeviceSize uvOffset = 0;

				GetStageAffine( stage, ent->shaderTexCoord, affine );
				R_CalcStageColorAlpha( stage, ent->shaderRGBA, baseColor, stageColorOut );
				memcpy( envPushData, pc, 32 * sizeof( float ) );
				envPushData[32] = affine[0]; envPushData[33] = affine[1]; envPushData[34] = affine[2]; envPushData[35] = affine[3];
				envPushData[36] = affine[4]; envPushData[37] = affine[5]; envPushData[38] = 0.0f; envPushData[39] = 0.0f;
				envPushData[40] = (float)stageColorOut[0] * ( 1.0f / 255.0f ); envPushData[41] = (float)stageColorOut[1] * ( 1.0f / 255.0f );
				envPushData[42] = (float)stageColorOut[2] * ( 1.0f / 255.0f ); envPushData[43] = (float)stageColorOut[3] * ( 1.0f / 255.0f );

				pipeline = vk_getPipelineEntityLerpEnvmapStatic( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
					vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset,
					stage->rgbGen == CGEN_LIGHTING_DIFFUSE, stage->tcGen == TCGEN_ENVIRONMENT );

				qvkCmdPushConstants( vk.command_buffer, vk.entity_envmap_pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 44 * sizeof( float ), envPushData );
				vk_bind_pipeline_cached( pipeline );
				qvkCmdBindVertexBuffers( vk.command_buffer, 2, 1, &animBuf->uvBuffer, &uvOffset );
				vk_bind_descriptor_set_cached( vk.entity_envmap_pipeline_layout, 0, stageImage->vk_descriptor, 0, NULL );
				qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );
				usingEnvmapLayout = qtrue;
			} else if ( useEnvmapPipeline ) {
				float envPushData[40];
				float affine[6];

				GetStageAffine( stage, ent->shaderTexCoord, affine );
				memcpy( envPushData, pc, 32 * sizeof( float ) );
				envPushData[32] = affine[0]; envPushData[33] = affine[1]; envPushData[34] = affine[2]; envPushData[35] = affine[3];
				envPushData[36] = affine[4]; envPushData[37] = affine[5]; envPushData[38] = 0.0f; envPushData[39] = 0.0f;

				pipeline = vk_getPipelineEntityLerpEnvmap( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
					vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset,
					stage->rgbGen == CGEN_LIGHTING_DIFFUSE, stage->tcGen == TCGEN_ENVIRONMENT );

				qvkCmdPushConstants( vk.command_buffer, vk.entity_envmap_pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 40 * sizeof( float ), envPushData );
				vk_bind_pipeline_cached( pipeline );
				qvkCmdBindVertexBuffers( vk.command_buffer, 2, 1, &s_lerpVertexBuffer, &dynOffset );
				vk_bind_descriptor_set_cached( vk.entity_envmap_pipeline_layout, 0, stageImage->vk_descriptor, 0, NULL );
				qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );
				usingEnvmapLayout = qtrue;
			} else {
				if ( usingEnvmapLayout ) {
					qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof( float ), pc );
					usingEnvmapLayout = qfalse;
				}

				pipeline = vk_getPipelineEntityLerp( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
					vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset,
					stage->rgbGen == CGEN_LIGHTING_DIFFUSE, stage->depthFunc );

				vk_bind_pipeline_cached( pipeline );
				qvkCmdBindVertexBuffers( vk.command_buffer, 2, 1, &s_lerpVertexBuffer, &dynOffset ); // offset always differs per stage, nothing to dedup
				vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, stageImage->vk_descriptor, 0, NULL );
				qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );

				if ( s_showtrisEntities && !wireframeDrawn ) {
					vk_bind_pipeline_cached( vk.pipeline_entity_lerp_wireframe );
					qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );
					wireframeDrawn = qtrue;
				}
			}
		}

		if ( needDynamicVerts ) {
			s_lerpVertWrite += (uint32_t)numVerts * (uint32_t)shaderPtr->numStages;
		}
		s_idxWrite += (uint32_t)numTriangles * 3;
	}
}

static qboolean AllocSkinInstanceSlot( uint32_t *outSlot ) {
	static qboolean warned = qfalse;

	if ( s_skinInstWrite >= MAX_SKIN_INSTANCE_SLOTS ) {
		if ( !warned ) {
			ri.Printf( PRINT_WARNING, "vk_entity: MAX_SKIN_INSTANCE_SLOTS hit, dropping remaining instanced skinned entities this frame\n" );
			warned = qtrue;
		}
		return qfalse;
	}
	*outSlot = s_skinInstRegionBase + s_skinInstWrite;
	s_skinInstWrite++;
	return qtrue;
}

static void WriteSkinInstanceBonesMDS( const mdsHeader_t *mds, const refEntity_t *ent, uint32_t slot ) {
	float mats[MDX_MAX_BONES][16];

	R_CalcAllBoneMatricesMDS( mds, ent, mats );
	memcpy( s_skinInstBoneMapped + (size_t)slot * MDX_MAX_BONES * 16, mats, sizeof( mats ) );
}

static void WriteSkinInstanceBonesMDM( const refEntity_t *ent, uint32_t slot ) {
	float mats[MDX_MAX_BONES][16];

	if ( !R_CalcAllBoneMatricesMDM( ent, mats ) ) {
		static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		int i;
		for ( i = 0; i < MDX_MAX_BONES; i++ ) {
			memcpy( mats[i], identity, sizeof( identity ) );
		}
	}
	memcpy( s_skinInstBoneMapped + (size_t)slot * MDX_MAX_BONES * 16, mats, sizeof( mats ) );
}

static void WriteSkinInstanceData( uint32_t slot, const refEntity_t *ent,
									 const vec3_t ambient, const vec3_t directed, const vec3_t lightDirWorld ) {
	vkSkinInstanceData_t *dst = &s_skinInstDataMapped[slot];

	dst->row0[0] = ent->axis[0][0]; dst->row0[1] = ent->axis[1][0]; dst->row0[2] = ent->axis[2][0]; dst->row0[3] = ent->origin[0];
	dst->row1[0] = ent->axis[0][1]; dst->row1[1] = ent->axis[1][1]; dst->row1[2] = ent->axis[2][1]; dst->row1[3] = ent->origin[1];
	dst->row2[0] = ent->axis[0][2]; dst->row2[1] = ent->axis[1][2]; dst->row2[2] = ent->axis[2][2]; dst->row2[3] = ent->origin[2];
	memcpy( &dst->misc0[0], &slot, sizeof( float ) );
	dst->misc0[1] = ambient[0]; dst->misc0[2] = ambient[1]; dst->misc0[3] = ambient[2];
	dst->misc1[0] = directed[0]; dst->misc1[1] = directed[1]; dst->misc1[2] = directed[2]; dst->misc1[3] = lightDirWorld[0];
	dst->misc2[0] = lightDirWorld[1]; dst->misc2[1] = lightDirWorld[2]; dst->misc2[2] = 0.0f; dst->misc2[3] = 0.0f;
}

static qboolean SkinInstanceMatches( const refEntity_t *a, const refEntity_t *b ) {
	if ( a->hModel != b->hModel ) {
		return qfalse;
	}
	if ( a->customShader != b->customShader || a->customSkin != b->customSkin ) {
		return qfalse;
	}
	if ( memcmp( a->shaderRGBA, b->shaderRGBA, sizeof( a->shaderRGBA ) ) != 0 ) {
		return qfalse;
	}
	if ( a->shaderTexCoord[0] != b->shaderTexCoord[0] || a->shaderTexCoord[1] != b->shaderTexCoord[1] ) {
		return qfalse;
	}
	return qtrue;
}

// Writes refent's bone matrices into this frame's next bone-UBO slot and returns the dynamic byte
// offset to bind set 1 at for it, shared across all of this entity's surfaces (bones don't vary per
// surface). qfalse only when this frame's skinned-draw budget (MAX_SKINNED_ENTITY_DRAWS) is used up;
// an MDM with no skeleton linked yet gets an identity-matrix set instead of failing, so the weighted
// transform sum in the shader reduces to the same bind-pose sum R_SkinMDMSurface's own CPU fallback
// already uses (VectorMA accumulation) -- see vk_entity_register_model's MDM build for where that
// bind-pose data itself comes from.
static qboolean WriteBoneMatricesMDS( const mdsHeader_t *mds, const refEntity_t *ent, uint32_t *outDynOffset ) {
	float mats[MDX_MAX_BONES][16];

	if ( s_boneUboWrite >= MAX_SKINNED_ENTITY_DRAWS ) {
		static qboolean warned = qfalse;
		if ( !warned ) {
			ri.Printf( PRINT_WARNING, "vk_entity: MAX_SKINNED_ENTITY_DRAWS hit, dropping remaining skinned entities this frame\n" );
			warned = qtrue;
		}
		return qfalse;
	}

	R_CalcAllBoneMatricesMDS( mds, ent, mats );
	memcpy( s_boneUboMapped + s_boneUboRegionBase + (VkDeviceSize)s_boneUboWrite * s_boneUboStride, mats, sizeof( mats ) );
	*outDynOffset = (uint32_t)( s_boneUboRegionBase + (VkDeviceSize)s_boneUboWrite * s_boneUboStride );
	s_boneUboWrite++;
	return qtrue;
}

static qboolean WriteBoneMatricesMDM( const refEntity_t *ent, uint32_t *outDynOffset ) {
	float mats[MDX_MAX_BONES][16];

	if ( s_boneUboWrite >= MAX_SKINNED_ENTITY_DRAWS ) {
		static qboolean warned = qfalse;
		if ( !warned ) {
			ri.Printf( PRINT_WARNING, "vk_entity: MAX_SKINNED_ENTITY_DRAWS hit, dropping remaining skinned entities this frame\n" );
			warned = qtrue;
		}
		return qfalse;
	}

	if ( !R_CalcAllBoneMatricesMDM( ent, mats ) ) {
		static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		int i;
		for ( i = 0; i < MDX_MAX_BONES; i++ ) {
			memcpy( mats[i], identity, sizeof( identity ) );
		}
	}

	memcpy( s_boneUboMapped + s_boneUboRegionBase + (VkDeviceSize)s_boneUboWrite * s_boneUboStride, mats, sizeof( mats ) );
	*outDynOffset = (uint32_t)( s_boneUboRegionBase + (VkDeviceSize)s_boneUboWrite * s_boneUboStride );
	s_boneUboWrite++;
	return qtrue;
}

// Issues this surface's draw(s) immediately, mirroring DrawLerpSurface but for the GPU bone-skinning
// path: binding 0 is the model's static bind-pose buffer (one entry per vertex, no frame/oldframe
// duplication -- bones animate it, not frame-blending), binding 1 is this frame's dynamic color/uv
// (shared buffers/cursors with the lerp path -- it's the same generic rgbGen/alphaGen/tcMod data
// either way), and set 1 is the bone-matrix UBO at boneUboDynOffset (shared across this entity's
// surfaces, written once by WriteBoneMatricesMDS/MDM before the surface loop starts).
static void DrawSkinSurface( const shader_t *shaderPtr, const refEntity_t *ent,
							   int numVerts, int numTriangles, const void *trianglesPtr, const entityBaseVert_t *baseVerts,
							   const entitySurfAnimBuffer_t *skinBuf, const float push_data[32], const float *localViewOrigin,
							   uint32_t boneUboDynOffset, qboolean *curDepthHack, qboolean transparentPass ) {
	VkDeviceSize staticOffset = 0;
	qboolean depthHack = ( ent->renderfx & RF_DEPTHHACK ) != 0;
	int combineMode;
	float fogFixed[32];
	const float *pc = push_data;

	if ( !shaderPtr || shaderPtr->numStages < 1 ) {
		return;
	}

	if ( depthHack != *curDepthHack ) {
		SetDepthRange( depthHack );
		*curDepthHack = depthHack;
	}

	qvkCmdBindVertexBuffers( vk.command_buffer, 0, 1, &skinBuf->buffer, &staticOffset );
	// vk.skin_pipeline_layout/skin_lightmap_pipeline_layout declare the same push-constant range, so one push here covers draws through either (same compatibility DrawLerpSurface already relies on for vk.pipeline_layout/lightmap_pipeline_layout).
	if ( shaderPtr->noFog || !shaderPtr->stages[0].isFogged ) {
		memcpy( fogFixed, push_data, sizeof( fogFixed ) );
		fogFixed[27] = 0.0f;
		pc = fogFixed;
	}
	qvkCmdPushConstants( vk.command_buffer, vk.skin_pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof( float ), pc );

	if ( transparentPass && vk_canCollapseMultiTex( shaderPtr, &combineMode ) ) {
		return;
	}

	if ( vk_canCollapseMultiTex( shaderPtr, &combineMode ) ) {
		image_t *image0 = R_GetStageImage( &shaderPtr->stages[0] );
		image_t *image1 = R_GetStageImage( &shaderPtr->stages[1] );
		VkDeviceSize dynOffset;
		VkPipeline pipeline;
		VkDescriptorSet texDescSet;

		if ( !image0 || !image1 ) {
			return;
		}
		if ( !ReserveLerpSurface( numVerts, 1, numTriangles, s_lerpMtVertWrite, s_idxWrite ) ) {
			static qboolean warned = qfalse;
			if ( !warned ) {
				ri.Printf( PRINT_WARNING, "vk_entity: GPU skin multitex scratch buffer full, dropping remaining entity surfaces this frame\n" );
				warned = qtrue;
			}
			return;
		}

		WriteLerpMultiTexVertices( shaderPtr, ent->shaderRGBA, ent->shaderTexCoord, localViewOrigin, ent, numVerts, baseVerts,
			&s_lerpMtVertexMapped[s_lerpMtVertRegionBase + s_lerpMtVertWrite] );
		WriteIndices( numTriangles, trianglesPtr, s_idxRegionBase + s_idxWrite );
		qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + s_idxWrite ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );

		dynOffset = (VkDeviceSize)( s_lerpMtVertRegionBase + s_lerpMtVertWrite ) * sizeof( vkEntityDynamicMTVert_t );
		pipeline = vk_getPipelineEntitySkinMultiTex( combineMode, vk_cullModeForShader( shaderPtr->cullType ), shaderPtr->stages[0].alphaTestFunc,
			shaderPtr->stages[0].rgbGen == CGEN_LIGHTING_DIFFUSE );
		texDescSet = vk_getMultiTextureDescriptor( image0, image1 );

		vk_bind_pipeline_cached( pipeline );
		qvkCmdBindVertexBuffers( vk.command_buffer, 1, 1, &s_lerpMtVertexBuffer, &dynOffset );
		vk_bind_descriptor_set_cached( vk.skin_lightmap_pipeline_layout, 0, texDescSet, 0, NULL );
		vk_bind_descriptor_set_cached( vk.skin_lightmap_pipeline_layout, 1, s_skinDescriptorSet, 1, &boneUboDynOffset );
		qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );

		s_lerpMtVertWrite += (uint32_t)numVerts;
		s_idxWrite += (uint32_t)numTriangles * 3;
		return;
	}

	if ( !ShaderHasStageForPhase( shaderPtr, transparentPass ) ) {
		return;
	}

	if ( vk.bindless ) {
		if ( !ReserveLerpSurface( numVerts, shaderPtr->numStages, numTriangles, s_lerpBindlessVertWrite, s_idxWrite ) ) {
			static qboolean warned = qfalse;
			if ( !warned ) {
				ri.Printf( PRINT_WARNING, "vk_entity: GPU skin bindless scratch buffer full, dropping remaining entity surfaces this frame\n" );
				warned = qtrue;
			}
			return;
		}

		{
			int s;
			uint32_t idxBase = s_idxWrite;

			WriteLerpStageVerticesBindless( shaderPtr, ent->shaderRGBA, ent->shaderTexCoord, localViewOrigin, ent, numVerts, baseVerts,
				&s_lerpBindlessVertexMapped[s_lerpBindlessVertRegionBase + s_lerpBindlessVertWrite] );
			WriteIndices( numTriangles, trianglesPtr, s_idxRegionBase + idxBase );
			qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + idxBase ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );
			vk_bind_descriptor_set_cached( vk.entity_skin_bindless_pipeline_layout, 0, vk.bindless_set, 0, NULL );
			vk_bind_descriptor_set_cached( vk.entity_skin_bindless_pipeline_layout, 1, s_skinDescriptorSet, 1, &boneUboDynOffset );

			for ( s = 0; s < shaderPtr->numStages; s++ ) {
				const shaderStage_t *stage = &shaderPtr->stages[s];
				image_t *stageImage = R_GetStageImage( stage );
				VkDeviceSize dynOffset;
				VkPipeline pipeline;

				if ( (qboolean)EntityStageBlends( shaderPtr, stage ) != transparentPass ) {
					continue;
				}
				if ( !stageImage || stageImage->vk_bindless_index < 0 ) {
					continue;
				}

				dynOffset = (VkDeviceSize)( s_lerpBindlessVertRegionBase + s_lerpBindlessVertWrite + (uint32_t)s * (uint32_t)numVerts ) * sizeof( vkEntityDynamicBindlessVert_t );
				pipeline = vk_getPipelineEntitySkinBindless( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
					vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset,
					stage->rgbGen == CGEN_LIGHTING_DIFFUSE, stage->depthFunc );

				vk_bind_pipeline_cached( pipeline );
				qvkCmdBindVertexBuffers( vk.command_buffer, 1, 1, &s_lerpBindlessVertexBuffer, &dynOffset );
				qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );
			}

			s_lerpBindlessVertWrite += (uint32_t)numVerts * (uint32_t)shaderPtr->numStages;
			s_idxWrite += (uint32_t)numTriangles * 3;
		}
		return;
	}

	if ( !ReserveLerpSurface( numVerts, shaderPtr->numStages, numTriangles, s_lerpVertWrite, s_idxWrite ) ) {
		static qboolean warned = qfalse;
		if ( !warned ) {
			ri.Printf( PRINT_WARNING, "vk_entity: GPU skin scratch buffer full, dropping remaining entity surfaces this frame\n" );
			warned = qtrue;
		}
		return;
	}

	{
		int s;
		uint32_t idxBase = s_idxWrite;
		qboolean wireframeDrawn = qfalse;

		WriteLerpStageVertices( shaderPtr, ent->shaderRGBA, ent->shaderTexCoord, localViewOrigin, ent, numVerts, baseVerts,
			&s_lerpVertexMapped[s_lerpVertRegionBase + s_lerpVertWrite], qfalse, qfalse );
		WriteIndices( numTriangles, trianglesPtr, s_idxRegionBase + idxBase );
		qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + idxBase ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );
		vk_bind_descriptor_set_cached( vk.skin_pipeline_layout, 1, s_skinDescriptorSet, 1, &boneUboDynOffset );

		for ( s = 0; s < shaderPtr->numStages; s++ ) {
			const shaderStage_t *stage = &shaderPtr->stages[s];
			image_t *stageImage = R_GetStageImage( stage );
			VkDeviceSize dynOffset;
			VkPipeline pipeline;

			if ( (qboolean)EntityStageBlends( shaderPtr, stage ) != transparentPass ) {
				continue;
			}
			if ( !stageImage || stageImage->vk_descriptor == VK_NULL_HANDLE ) {
				continue;
			}

			dynOffset = (VkDeviceSize)( s_lerpVertRegionBase + s_lerpVertWrite + (uint32_t)s * (uint32_t)numVerts ) * sizeof( vkEntityDynamicVert_t );
			pipeline = vk_getPipelineEntitySkin( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
				vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset,
				stage->rgbGen == CGEN_LIGHTING_DIFFUSE, stage->depthFunc );

			vk_bind_pipeline_cached( pipeline );
			qvkCmdBindVertexBuffers( vk.command_buffer, 1, 1, &s_lerpVertexBuffer, &dynOffset ); // offset always differs per stage, nothing to dedup
			vk_bind_descriptor_set_cached( vk.skin_pipeline_layout, 0, stageImage->vk_descriptor, 0, NULL );
			qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );

			if ( s_showtrisEntities && !wireframeDrawn && vk.pipeline_entity_skin_wireframe != VK_NULL_HANDLE ) {
				vk_bind_pipeline_cached( vk.pipeline_entity_skin_wireframe );
				qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)numTriangles * 3, 1, 0, 0, 0 );
				wireframeDrawn = qtrue;
			}
		}

		s_lerpVertWrite += (uint32_t)numVerts * (uint32_t)shaderPtr->numStages;
		s_idxWrite += (uint32_t)numTriangles * 3;
	}
}

static qboolean ShaderNeedsRealVertexPosition( const shader_t *shader, qboolean envMappingPossible ) {
	int s, m;

	if ( !shader ) {
		return qfalse;
	}
	if ( shader->numDeforms > 0 ) {
		return qtrue;
	}
	for ( s = 0; s < shader->numStages; s++ ) {
		const shaderStage_t *stage = &shader->stages[s];

		if ( envMappingPossible && stage->tcGen == TCGEN_ENVIRONMENT ) {
			return qtrue;
		}
		for ( m = 0; m < stage->numTexMods; m++ ) {
			if ( stage->texMods[m].type == TMOD_TURBULENT ) {
				return qtrue;
			}
		}
	}
	return qfalse;
}

static qboolean ShaderNeedsEnvMapping( const shader_t *shader ) {
	int s;

	if ( !shader ) {
		return qfalse;
	}
	for ( s = 0; s < shader->numStages; s++ ) {
		if ( shader->stages[s].tcGen == TCGEN_ENVIRONMENT ) {
			return qtrue;
		}
	}
	return qfalse;
}

static qboolean SphereFullyOutsideFrustum( const vec3_t center, float radius, const cullPlane_t frustum[NUM_FRUSTUM_PLANES] ) {
	int i;
	for ( i = 0; i < NUM_FRUSTUM_PLANES; i++ ) {
		if ( DotProduct( frustum[i].normal, center ) - frustum[i].dist < -radius ) {
			return qtrue;
		}
	}
	return qfalse;
}

static qboolean MD3StyleFrameCulled( const refEntity_t *ent, const vec3_t newLocalOrigin, float newRadius,
									   const vec3_t oldLocalOrigin, float oldRadius, const cullPlane_t frustum[NUM_FRUSTUM_PLANES] ) {
	vec3_t worldNew, worldOld;

	if ( ent->nonNormalizedAxes ) {
		return qfalse;
	}

	worldNew[0] = ent->origin[0] + newLocalOrigin[0] * ent->axis[0][0] + newLocalOrigin[1] * ent->axis[1][0] + newLocalOrigin[2] * ent->axis[2][0];
	worldNew[1] = ent->origin[1] + newLocalOrigin[0] * ent->axis[0][1] + newLocalOrigin[1] * ent->axis[1][1] + newLocalOrigin[2] * ent->axis[2][1];
	worldNew[2] = ent->origin[2] + newLocalOrigin[0] * ent->axis[0][2] + newLocalOrigin[1] * ent->axis[1][2] + newLocalOrigin[2] * ent->axis[2][2];

	if ( !SphereFullyOutsideFrustum( worldNew, newRadius, frustum ) ) {
		return qfalse; // new frame alone is potentially visible -- no need to even check the old one
	}

	worldOld[0] = ent->origin[0] + oldLocalOrigin[0] * ent->axis[0][0] + oldLocalOrigin[1] * ent->axis[1][0] + oldLocalOrigin[2] * ent->axis[2][0];
	worldOld[1] = ent->origin[1] + oldLocalOrigin[0] * ent->axis[0][1] + oldLocalOrigin[1] * ent->axis[1][1] + oldLocalOrigin[2] * ent->axis[2][1];
	worldOld[2] = ent->origin[2] + oldLocalOrigin[0] * ent->axis[0][2] + oldLocalOrigin[1] * ent->axis[1][2] + oldLocalOrigin[2] * ent->axis[2][2];

	return SphereFullyOutsideFrustum( worldOld, oldRadius, frustum );
}

static qboolean EntityFrustumCulled_MD3( const refEntity_t *ent, const md3Header_t *header, int frame, int oldframe, const cullPlane_t frustum[NUM_FRUSTUM_PLANES] ) {
	const md3Frame_t *frames = (const md3Frame_t *)( (const byte *)header + header->ofsFrames );
	return MD3StyleFrameCulled( ent, frames[frame].localOrigin, frames[frame].radius, frames[oldframe].localOrigin, frames[oldframe].radius, frustum );
}

static qboolean EntityFrustumCulled_MDC( const refEntity_t *ent, const mdcHeader_t *header, int frame, int oldframe, const cullPlane_t frustum[NUM_FRUSTUM_PLANES] ) {
	const md3Frame_t *frames = (const md3Frame_t *)( (const byte *)header + header->ofsFrames );
	return MD3StyleFrameCulled( ent, frames[frame].localOrigin, frames[frame].radius, frames[oldframe].localOrigin, frames[oldframe].radius, frustum );
}


static qboolean EntityFrustumCulled_MDS( const refEntity_t *ent, const mdsHeader_t *header, int frame, int oldframe, const cullPlane_t frustum[NUM_FRUSTUM_PLANES] ) {
	size_t frameSize = sizeof( mdsFrame_t ) - sizeof( mdsBoneFrameCompressed_t ) + (size_t)header->numBones * sizeof( mdsBoneFrameCompressed_t );
	const mdsFrame_t *newF = (const mdsFrame_t *)( (const byte *)header + header->ofsFrames + (size_t)frame * frameSize );
	const mdsFrame_t *oldF = (const mdsFrame_t *)( (const byte *)header + header->ofsFrames + (size_t)oldframe * frameSize );
	return MD3StyleFrameCulled( ent, newF->localOrigin, newF->radius, oldF->localOrigin, oldF->radius, frustum );
}

static void GetMDSFrameBounds( const mdsHeader_t *header, int frame, vec3_t outLocalOrigin, float *outRadius ) {
	size_t frameSize = sizeof( mdsFrame_t ) - sizeof( mdsBoneFrameCompressed_t ) + (size_t)header->numBones * sizeof( mdsBoneFrameCompressed_t );
	const mdsFrame_t *f = (const mdsFrame_t *)( (const byte *)header + header->ofsFrames + (size_t)frame * frameSize );
	VectorCopy( f->localOrigin, outLocalOrigin );
	*outRadius = f->radius;
}

static cvar_t *r_lodscale;
static cvar_t *r_lodbias;

#define LOD_TRI_SCRATCH 8192
typedef struct { int indexes[3]; } lodTri_t;
static int s_lodCollapse[SKIN_SCRATCH_VERTS];
static lodTri_t s_lodTriScratch[LOD_TRI_SCRATCH];

static float VK_ProjectRadius( const refdef_t *fd, float r, const vec3_t location ) {
	vec3_t delta;
	float dist, py, pr;

	VectorSubtract( location, fd->vieworg, delta );
	dist = DotProduct( fd->viewaxis[0], delta );
	if ( dist <= 0.0f ) {
		return 0.0f;
	}

	py = tanf( fd->fov_y * ( (float)M_PI / 360.0f ) );
	if ( py <= 0.0f ) {
		return 0.0f;
	}

	pr = fabsf( r ) / ( py * dist );
	if ( pr > 1.0f ) {
		pr = 1.0f;
	}
	return pr;
}

static float VK_CalcLodScale( const refEntity_t *ent, const refdef_t *fd, const vec3_t origin, float radius, float modelBias, float modelScale ) {
	float projectedRadius, flod;

	if ( ent->reFlags & REFLAG_FULL_LOD ) {
		return 1.0f;
	}

	projectedRadius = VK_ProjectRadius( fd, radius, origin );
	if ( projectedRadius != 0.0f ) {
		flod = projectedRadius * r_lodscale->value * modelScale;
	} else {
		flod = 1.0f;
	}

	if ( ent->reFlags & REFLAG_FORCE_LOD ) {
		flod *= 0.5f;
	}
	if ( ent->reFlags & REFLAG_DEAD_LOD ) {
		flod *= 0.8f;
	}

	flod -= 0.25f * r_lodbias->value + modelBias;

	if ( flod < 0.0f ) {
		flod = 0.0f;
	} else if ( flod > 1.0f ) {
		flod = 1.0f;
	}

	return flod;
}

static int VK_ComputeRenderCount( const refEntity_t *ent, float lodScale, int numVerts, int minLod ) {
	int renderCount;

	if ( ent->reFlags & REFLAG_DEAD_LOD ) {
		if ( lodScale < 0.35f ) {
			lodScale = 0.35f;
		}
		renderCount = (int)( (float)numVerts * lodScale );
	} else {
		renderCount = (int)( (float)numVerts * lodScale );
		if ( renderCount < minLod ) {
			renderCount = minLod;
		}
	}

	if ( renderCount > numVerts ) {
		renderCount = numVerts;
	}
	if ( renderCount < 1 ) {
		renderCount = 1;
	}

	return renderCount;
}

static int VK_BuildLodTriangles( int numVerts, int renderCount, const int *collapseMap,
		const lodTri_t *triangles, int numTriangles, lodTri_t *outTriangles ) {
	int j, numOut = 0;

	for ( j = 0; j < renderCount; j++ ) {
		s_lodCollapse[j] = j;
	}
	for ( j = renderCount; j < numVerts; j++ ) {
		s_lodCollapse[j] = s_lodCollapse[ collapseMap[j] ];
	}

	for ( j = 0; j < numTriangles; j++ ) {
		int p0 = s_lodCollapse[ triangles[j].indexes[0] ];
		int p1 = s_lodCollapse[ triangles[j].indexes[1] ];
		int p2 = s_lodCollapse[ triangles[j].indexes[2] ];

		if ( p0 == p1 || p1 == p2 || p2 == p0 ) {
			continue;
		}

		outTriangles[numOut].indexes[0] = p0;
		outTriangles[numOut].indexes[1] = p1;
		outTriangles[numOut].indexes[2] = p2;
		numOut++;
	}

	return numOut;
}

#define MAX_INSTANCE_SURFACES 32

static qboolean MD3ModelInstanceEligible( const refEntity_t *ent, const md3Header_t *md3, shader_t *shaders[MAX_INSTANCE_SURFACES] ) {
	const md3Surface_t *surf;
	int s;

	if ( md3->numSurfaces < 1 || md3->numSurfaces > MAX_INSTANCE_SURFACES ) {
		return qfalse;
	}
	surf = (const md3Surface_t *)( (const byte *)md3 + md3->ofsSurfaces );
	for ( s = 0; s < md3->numSurfaces; s++ ) {
		qhandle_t shaderHandle;
		shader_t *shaderPtr;
		int st;

		if ( !Q_stricmp( surf->name, "h_blink" ) ) {
			shaders[s] = NULL;
			surf = (const md3Surface_t *)( (const byte *)surf + surf->ofsEnd );
			continue;
		}
		if ( surf->numVerts > SKIN_SCRATCH_VERTS ) {
			return qfalse;
		}
		shaderHandle = ResolveShader( ent->customShader, ent->customSkin, surf->name, surf->numShaders, (const byte *)surf + surf->ofsShaders );
		shaderPtr = R_GetShaderByHandle( shaderHandle );
		if ( !shaderPtr || shaderPtr->numStages < 1 ) {
			return qfalse;
		}
		for ( st = 0; st < shaderPtr->numStages; st++ ) {
			if ( shaderPtr->stages[st].rgbGen == CGEN_LIGHTING_DIFFUSE || shaderPtr->stages[st].tcGen != TCGEN_BASE ||
				 shaderPtr->stages[st].depthFunc != DFUNC_DEFAULT ) {
				return qfalse;
			}
		}
		shaders[s] = shaderPtr;
		surf = (const md3Surface_t *)( (const byte *)surf + surf->ofsEnd );
	}
	return qtrue;
}

static qboolean MDCModelInstanceEligible( const refEntity_t *ent, const mdcHeader_t *mdc, shader_t *shaders[MAX_INSTANCE_SURFACES] ) {
	const mdcSurface_t *surf;
	int s;

	if ( mdc->numSurfaces < 1 || mdc->numSurfaces > MAX_INSTANCE_SURFACES ) {
		return qfalse;
	}
	surf = (const mdcSurface_t *)( (const byte *)mdc + mdc->ofsSurfaces );
	for ( s = 0; s < mdc->numSurfaces; s++ ) {
		qhandle_t shaderHandle;
		shader_t *shaderPtr;
		int st;

		if ( !Q_stricmp( surf->name, "h_blink" ) ) {
			shaders[s] = NULL;
			surf = (const mdcSurface_t *)( (const byte *)surf + surf->ofsEnd );
			continue;
		}
		if ( surf->numVerts > SKIN_SCRATCH_VERTS ) {
			return qfalse;
		}
		shaderHandle = ResolveShader( ent->customShader, ent->customSkin, surf->name, surf->numShaders, (const byte *)surf + surf->ofsShaders );
		shaderPtr = R_GetShaderByHandle( shaderHandle );
		if ( !shaderPtr || shaderPtr->numStages < 1 ) {
			return qfalse;
		}
		for ( st = 0; st < shaderPtr->numStages; st++ ) {
			if ( shaderPtr->stages[st].rgbGen == CGEN_LIGHTING_DIFFUSE || shaderPtr->stages[st].tcGen != TCGEN_BASE ||
				 shaderPtr->stages[st].depthFunc != DFUNC_DEFAULT ) {
				return qfalse;
			}
		}
		shaders[s] = shaderPtr;
		surf = (const mdcSurface_t *)( (const byte *)surf + surf->ofsEnd );
	}
	return qtrue;
}

static qboolean EntityInstanceMatches( const refEntity_t *a, const refEntity_t *b ) {
	if ( a->hModel != b->hModel || a->frame != b->frame || a->oldframe != b->oldframe ) {
		return qfalse;
	}
	if ( a->customShader != b->customShader || a->customSkin != b->customSkin ) {
		return qfalse;
	}
	if ( ( a->renderfx & ( RF_DEPTHHACK | RF_BLINK ) ) != 0 || ( b->renderfx & ( RF_DEPTHHACK | RF_BLINK ) ) != 0 ) {
		return qfalse;
	}
	if ( memcmp( a->shaderRGBA, b->shaderRGBA, sizeof( a->shaderRGBA ) ) != 0 ) {
		return qfalse;
	}
	if ( a->shaderTexCoord[0] != b->shaderTexCoord[0] || a->shaderTexCoord[1] != b->shaderTexCoord[1] ) {
		return qfalse;
	}
	return qtrue;
}

static void BuildInstancedPushConstants( const float cameraMvp[16], const float fogPush[12], float out[32] ) {
	memset( out, 0, 32 * sizeof( float ) );
	memcpy( out, cameraMvp, 16 * sizeof( float ) );
	out[16] = fogPush[0]; out[17] = fogPush[1]; out[18] = fogPush[2];
	out[20] = fogPush[4]; out[21] = fogPush[5]; out[22] = fogPush[6];
	out[24] = fogPush[8]; out[25] = fogPush[9]; out[26] = fogPush[10]; out[27] = fogPush[11];
}

#define INSTANCE_MIN_GROUP_SIZE 2

static uint32_t WriteInstanceTransforms( const refEntity_t *entities, const int *groupMembers, int numMembers ) {
	uint32_t base = s_instanceWrite;
	int i;

	for ( i = 0; i < numMembers; i++ ) {
		const refEntity_t *member = &entities[groupMembers[i]];
		vkEntityInstanceVert_t *dst = &s_instanceMapped[s_instanceRegionBase + s_instanceWrite++];
		dst->row0[0] = member->axis[0][0]; dst->row0[1] = member->axis[1][0]; dst->row0[2] = member->axis[2][0]; dst->row0[3] = member->origin[0];
		dst->row1[0] = member->axis[0][1]; dst->row1[1] = member->axis[1][1]; dst->row1[2] = member->axis[2][1]; dst->row1[3] = member->origin[1];
		dst->row2[0] = member->axis[0][2]; dst->row2[1] = member->axis[1][2]; dst->row2[2] = member->axis[2][2]; dst->row2[3] = member->origin[2];
	}
	return base;
}

static void DrawInstancedMD3Group( const refEntity_t *ent, const md3Header_t *md3, entityModelAnimData_t *animData,
									 shader_t *const shaders[MAX_INSTANCE_SURFACES],
									 const refEntity_t *entities, const int *groupMembers, int numMembers, qboolean transparentPass ) {
	const md3Surface_t *surf = (const md3Surface_t *)( (const byte *)md3 + md3->ofsSurfaces );
	VkDeviceSize instOffset;
	uint32_t instBase;
	int s;

	instBase = WriteInstanceTransforms( entities, groupMembers, numMembers );
	instOffset = (VkDeviceSize)( s_instanceRegionBase + instBase ) * sizeof( vkEntityInstanceVert_t );

	for ( s = 0; s < md3->numSurfaces; s++ ) {
		shader_t *shaderPtr = shaders[s];
		const entitySurfAnimBuffer_t *animBuf;
		uint32_t idxBase, vertBase;
		VkDeviceSize frameOffset;
		int st;

		if ( !shaderPtr || s >= animData->numSurfaces ) {
			goto nextMD3InstSurf;
		}
		if ( !ShaderHasStageForPhase( shaderPtr, transparentPass ) ) {
			goto nextMD3InstSurf;
		}
		animBuf = &animData->surfaces[s];
		if ( !ReserveLerpSurface( surf->numVerts, shaderPtr->numStages, surf->numTriangles, s_lerpVertWrite, s_idxWrite ) ) {
			goto nextMD3InstSurf;
		}

		LerpSurfaceVerts( ent, surf, ent->frame, ent->frame, 0.0f, s_baseScratch );
		vertBase = s_lerpVertWrite;
		WriteLerpStageVertices( shaderPtr, ent->shaderRGBA, ent->shaderTexCoord, NULL, ent, surf->numVerts, s_baseScratch,
			&s_lerpVertexMapped[s_lerpVertRegionBase + s_lerpVertWrite], qfalse, qfalse );
		idxBase = s_idxWrite;
		WriteIndices( surf->numTriangles, (const byte *)surf + surf->ofsTriangles, s_idxRegionBase + idxBase );
		frameOffset = (VkDeviceSize)ent->frame * animBuf->numVertsPerFrame * sizeof( vkEntityFrameVert_t );

		for ( st = 0; st < shaderPtr->numStages; st++ ) {
			const shaderStage_t *stage = &shaderPtr->stages[st];
			image_t *stageImage = R_GetStageImage( stage );
			VkBuffer buffers[3];
			VkDeviceSize offsets[3];
			VkPipeline pipeline;

			if ( (qboolean)EntityStageBlends( shaderPtr, stage ) != transparentPass ) {
				continue;
			}
			if ( !stageImage || stageImage->vk_descriptor == VK_NULL_HANDLE ) {
				continue;
			}

			buffers[0] = animBuf->buffer;
			buffers[1] = s_lerpVertexBuffer;
			buffers[2] = s_instanceBuffer;
			offsets[0] = frameOffset;
			offsets[1] = (VkDeviceSize)( s_lerpVertRegionBase + vertBase + (uint32_t)st * (uint32_t)surf->numVerts ) * sizeof( vkEntityDynamicVert_t );
			offsets[2] = instOffset;

			pipeline = vk_getPipelineEntityInstanced( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
				vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset );
			vk_bind_pipeline_cached( pipeline );
			qvkCmdBindVertexBuffers( vk.command_buffer, 0, 3, buffers, offsets );
			qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + idxBase ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );
			vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, stageImage->vk_descriptor, 0, NULL );
			qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)surf->numTriangles * 3, (uint32_t)numMembers, 0, 0, 0 );
		}

		s_lerpVertWrite += (uint32_t)surf->numVerts * (uint32_t)shaderPtr->numStages;
		s_idxWrite += (uint32_t)surf->numTriangles * 3;

	nextMD3InstSurf:
		surf = (const md3Surface_t *)( (const byte *)surf + surf->ofsEnd );
	}
}

static void DrawInstancedMDCGroup( const refEntity_t *ent, const mdcHeader_t *mdc, entityModelAnimData_t *animData,
									 shader_t *const shaders[MAX_INSTANCE_SURFACES],
									 const refEntity_t *entities, const int *groupMembers, int numMembers, qboolean transparentPass ) {
	const mdcSurface_t *surf = (const mdcSurface_t *)( (const byte *)mdc + mdc->ofsSurfaces );
	VkDeviceSize instOffset;
	uint32_t instBase;
	int s;

	instBase = WriteInstanceTransforms( entities, groupMembers, numMembers );
	instOffset = (VkDeviceSize)( s_instanceRegionBase + instBase ) * sizeof( vkEntityInstanceVert_t );

	for ( s = 0; s < mdc->numSurfaces; s++ ) {
		shader_t *shaderPtr = shaders[s];
		const entitySurfAnimBuffer_t *animBuf;
		uint32_t idxBase, vertBase;
		VkDeviceSize frameOffset;
		int st;

		if ( !shaderPtr || s >= animData->numSurfaces ) {
			goto nextMDCInstSurf;
		}
		if ( !ShaderHasStageForPhase( shaderPtr, transparentPass ) ) {
			goto nextMDCInstSurf;
		}
		animBuf = &animData->surfaces[s];
		if ( !ReserveLerpSurface( surf->numVerts, shaderPtr->numStages, surf->numTriangles, s_lerpVertWrite, s_idxWrite ) ) {
			goto nextMDCInstSurf;
		}

		LerpMDCSurfaceVerts( ent, surf, ent->frame, ent->frame, 0.0f, s_baseScratch );
		vertBase = s_lerpVertWrite;
		WriteLerpStageVertices( shaderPtr, ent->shaderRGBA, ent->shaderTexCoord, NULL, ent, surf->numVerts, s_baseScratch,
			&s_lerpVertexMapped[s_lerpVertRegionBase + s_lerpVertWrite], qfalse, qfalse );
		idxBase = s_idxWrite;
		WriteIndices( surf->numTriangles, (const byte *)surf + surf->ofsTriangles, s_idxRegionBase + idxBase );
		frameOffset = (VkDeviceSize)ent->frame * animBuf->numVertsPerFrame * sizeof( vkEntityFrameVert_t );

		for ( st = 0; st < shaderPtr->numStages; st++ ) {
			const shaderStage_t *stage = &shaderPtr->stages[st];
			image_t *stageImage = R_GetStageImage( stage );
			VkBuffer buffers[3];
			VkDeviceSize offsets[3];
			VkPipeline pipeline;

			if ( (qboolean)EntityStageBlends( shaderPtr, stage ) != transparentPass ) {
				continue;
			}
			if ( !stageImage || stageImage->vk_descriptor == VK_NULL_HANDLE ) {
				continue;
			}

			buffers[0] = animBuf->buffer;
			buffers[1] = s_lerpVertexBuffer;
			buffers[2] = s_instanceBuffer;
			offsets[0] = frameOffset;
			offsets[1] = (VkDeviceSize)( s_lerpVertRegionBase + vertBase + (uint32_t)st * (uint32_t)surf->numVerts ) * sizeof( vkEntityDynamicVert_t );
			offsets[2] = instOffset;

			pipeline = vk_getPipelineEntityInstanced( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
				vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset );
			vk_bind_pipeline_cached( pipeline );
			qvkCmdBindVertexBuffers( vk.command_buffer, 0, 3, buffers, offsets );
			qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + idxBase ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );
			vk_bind_descriptor_set_cached( vk.pipeline_layout, 0, stageImage->vk_descriptor, 0, NULL );
			qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)surf->numTriangles * 3, (uint32_t)numMembers, 0, 0, 0 );
		}

		s_lerpVertWrite += (uint32_t)surf->numVerts * (uint32_t)shaderPtr->numStages;
		s_idxWrite += (uint32_t)surf->numTriangles * 3;

	nextMDCInstSurf:
		surf = (const mdcSurface_t *)( (const byte *)surf + surf->ofsEnd );
	}
}

// RF_THIRD_PERSON entities exist only for portal/mirror views; RF_FIRST_PERSON ones must not appear in them.
static qboolean EntityHiddenInView( const refEntity_t *ent ) {
	qboolean portal = ( R_InPortalView() || R_InMirrorView() ) ? qtrue : qfalse;

	if ( ( ent->renderfx & RF_THIRD_PERSON ) && !portal ) {
		return qtrue;
	}
	if ( ( ent->renderfx & RF_FIRST_PERSON ) && portal ) {
		return qtrue;
	}
	return qfalse;
}

static void DrawInstancedMD3Groups( const refEntity_t *entities, int numEntities, const float mvp[16], const float fogPush[12], qboolean *handled, qboolean transparentPass ) {
	float push_data[32];
	int groupMembers[MAX_INSTANCED_ENTITIES];
	shader_t *shaders[MAX_INSTANCE_SURFACES];
	qboolean pushedConstants = qfalse;
	int e;

	for ( e = 0; e < numEntities; e++ ) {
		const refEntity_t *ent = &entities[e];
		const model_t *model;
		entityModelAnimData_t *animData;
		int numMembers, i;

		if ( handled[e] ) {
			continue;
		}
		if ( EntityHiddenInView( ent ) ) {
			handled[e] = qtrue;
			continue;
		}
		model = R_GetModelByHandle( ent->hModel );
		if ( !model || model->type != MOD_MD3 || !model->md3 ) {
			continue;
		}
		if ( ent->frame != ent->oldframe || ent->frame < 0 || ent->frame >= model->md3->numFrames ) {
			continue;
		}
		if ( ( ent->renderfx & ( RF_DEPTHHACK | RF_BLINK ) ) != 0 ) {
			continue;
		}
		if ( vk_shadows_entity_casts( ent ) ) {
			continue;
		}
		if ( !MD3ModelInstanceEligible( ent, model->md3, shaders ) ) {
			continue;
		}
		if ( !ShaderListHasStageForPhase( shaders, model->md3->numSurfaces, transparentPass ) ) {
			continue;
		}
		animData = (entityModelAnimData_t *)model->vkAnimData;
		if ( !animData ) {
			continue;
		}

		groupMembers[0] = e;
		numMembers = 1;

		for ( i = e + 1; i < numEntities && numMembers < MAX_INSTANCED_ENTITIES; i++ ) {
			if ( handled[i] ) {
				continue;
			}
			if ( !EntityInstanceMatches( ent, &entities[i] ) ) {
				continue;
			}
			if ( vk_shadows_entity_casts( &entities[i] ) ) {
				continue;
			}
			groupMembers[numMembers++] = i;
		}

		if ( numMembers < INSTANCE_MIN_GROUP_SIZE ) {
			continue;
		}
		if ( s_instanceWrite + (uint32_t)numMembers > (uint32_t)MAX_INSTANCED_ENTITIES ) {
			continue;
		}

		if ( !pushedConstants ) {
			BuildInstancedPushConstants( mvp, fogPush, push_data );
			qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof( float ), push_data );
			pushedConstants = qtrue;
		}

		DrawInstancedMD3Group( ent, model->md3, animData, shaders, entities, groupMembers, numMembers, transparentPass );

		for ( i = 0; i < numMembers; i++ ) {
			handled[groupMembers[i]] = qtrue;
		}
	}
}

static void DrawInstancedMDCGroups( const refEntity_t *entities, int numEntities, const float mvp[16], const float fogPush[12], qboolean *handled, qboolean transparentPass ) {
	float push_data[32];
	int groupMembers[MAX_INSTANCED_ENTITIES];
	shader_t *shaders[MAX_INSTANCE_SURFACES];
	qboolean pushedConstants = qfalse;
	int e;

	for ( e = 0; e < numEntities; e++ ) {
		const refEntity_t *ent = &entities[e];
		const model_t *model;
		entityModelAnimData_t *animData;
		int numMembers, i;

		if ( handled[e] ) {
			continue;
		}
		if ( EntityHiddenInView( ent ) ) {
			handled[e] = qtrue;
			continue;
		}
		model = R_GetModelByHandle( ent->hModel );
		if ( !model || model->type != MOD_MDC || !model->mdc ) {
			continue;
		}
		if ( ent->frame != ent->oldframe || ent->frame < 0 || ent->frame >= model->mdc->numFrames ) {
			continue;
		}
		if ( ( ent->renderfx & ( RF_DEPTHHACK | RF_BLINK ) ) != 0 ) {
			continue;
		}
		if ( vk_shadows_entity_casts( ent ) ) {
			continue;
		}
		if ( !MDCModelInstanceEligible( ent, model->mdc, shaders ) ) {
			continue;
		}
		if ( !ShaderListHasStageForPhase( shaders, model->mdc->numSurfaces, transparentPass ) ) {
			continue;
		}
		animData = (entityModelAnimData_t *)model->vkAnimData;
		if ( !animData ) {
			continue;
		}

		groupMembers[0] = e;
		numMembers = 1;

		for ( i = e + 1; i < numEntities && numMembers < MAX_INSTANCED_ENTITIES; i++ ) {
			if ( handled[i] ) {
				continue;
			}
			if ( !EntityInstanceMatches( ent, &entities[i] ) ) {
				continue;
			}
			if ( vk_shadows_entity_casts( &entities[i] ) ) {
				continue;
			}
			groupMembers[numMembers++] = i;
		}

		if ( numMembers < INSTANCE_MIN_GROUP_SIZE ) {
			continue;
		}
		if ( s_instanceWrite + (uint32_t)numMembers > (uint32_t)MAX_INSTANCED_ENTITIES ) {
			continue;
		}

		if ( !pushedConstants ) {
			BuildInstancedPushConstants( mvp, fogPush, push_data );
			qvkCmdPushConstants( vk.command_buffer, vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof( float ), push_data );
			pushedConstants = qtrue;
		}

		DrawInstancedMDCGroup( ent, model->mdc, animData, shaders, entities, groupMembers, numMembers, transparentPass );

		for ( i = 0; i < numMembers; i++ ) {
			handled[groupMembers[i]] = qtrue;
		}
	}
}

static qboolean MDSModelInstanceEligible( const refEntity_t *ent, const mdsHeader_t *mds, shader_t *shaders[MAX_INSTANCE_SURFACES_SKIN] ) {
	const mdsSurface_t *surf;
	int s;

	if ( mds->numSurfaces < 1 || mds->numSurfaces > MAX_INSTANCE_SURFACES_SKIN ) {
		return qfalse;
	}
	surf = (const mdsSurface_t *)( (const byte *)mds + mds->ofsSurfaces );
	for ( s = 0; s < mds->numSurfaces; s++ ) {
		qhandle_t shaderHandle;
		shader_t *shaderPtr;

		if ( !Q_stricmp( surf->name, "h_blink" ) ) {
			shaders[s] = NULL;
			surf = (const mdsSurface_t *)( (const byte *)surf + surf->ofsEnd );
			continue;
		}
		if ( surf->numVerts > SKIN_SCRATCH_VERTS ) {
			return qfalse;
		}
		shaderHandle = ResolveShaderDirect( ent->customShader, ent->customSkin, surf->name, surf->shaderIndex );
		shaderPtr = R_GetShaderByHandle( shaderHandle );
		if ( !shaderPtr || shaderPtr->numStages < 1 ) {
			return qfalse;
		}
		if ( ShaderNeedsRealVertexPosition( shaderPtr, qtrue ) || ShaderHasCustomDepthFunc( shaderPtr ) ) {
			return qfalse;
		}
		shaders[s] = shaderPtr;
		surf = (const mdsSurface_t *)( (const byte *)surf + surf->ofsEnd );
	}
	return qtrue;
}

static qboolean MDMModelInstanceEligible( const refEntity_t *ent, const mdmHeader_t *mdm, shader_t *shaders[MAX_INSTANCE_SURFACES_SKIN] ) {
	const mdmSurface_t *surf;
	int s;

	if ( mdm->numSurfaces < 1 || mdm->numSurfaces > MAX_INSTANCE_SURFACES_SKIN ) {
		return qfalse;
	}
	surf = (const mdmSurface_t *)( (const byte *)mdm + mdm->ofsSurfaces );
	for ( s = 0; s < mdm->numSurfaces; s++ ) {
		qhandle_t shaderHandle;
		shader_t *shaderPtr;

		if ( !Q_stricmp( surf->name, "h_blink" ) ) {
			shaders[s] = NULL;
			surf = (const mdmSurface_t *)( (const byte *)surf + surf->ofsEnd );
			continue;
		}
		if ( surf->numVerts > SKIN_SCRATCH_VERTS ) {
			return qfalse;
		}
		shaderHandle = ResolveShaderDirect( ent->customShader, ent->customSkin, surf->name, surf->shaderIndex );
		shaderPtr = R_GetShaderByHandle( shaderHandle );
		if ( !shaderPtr || shaderPtr->numStages < 1 ) {
			return qfalse;
		}
		if ( ShaderNeedsRealVertexPosition( shaderPtr, qtrue ) || ShaderHasCustomDepthFunc( shaderPtr ) ) {
			return qfalse;
		}
		shaders[s] = shaderPtr;
		surf = (const mdmSurface_t *)( (const byte *)surf + surf->ofsEnd );
	}
	return qtrue;
}

static uint32_t DrawInstancedMDSGroup( const mdsHeader_t *mds, entityModelAnimData_t *animData,
										 shader_t *const shaders[MAX_INSTANCE_SURFACES_SKIN],
										 const refEntity_t *entities, const int *groupMembers, int numMembers, qboolean transparentPass ) {
	const mdsSurface_t *surf = (const mdsSurface_t *)( (const byte *)mds + mds->ofsSurfaces );
	uint32_t instBase;
	uint32_t numWritten = 0;
	int i, s;

	if ( !vk.bindless ) {
		return 0;
	}

	instBase = 0;
	for ( i = 0; i < numMembers; i++ ) {
		const refEntity_t *member = &entities[groupMembers[i]];
		vec3_t ambient, directed, lightDirWorld;
		uint32_t slot;

		if ( !AllocSkinInstanceSlot( &slot ) ) {
			break;
		}
		if ( numWritten == 0 ) {
			instBase = slot;
		}
		WriteSkinInstanceBonesMDS( mds, member, slot );
		ComputeEntityLighting( member, ambient, directed, lightDirWorld );
		WriteSkinInstanceData( slot, member, ambient, directed, lightDirWorld );
		numWritten++;
	}
	if ( numWritten < INSTANCE_MIN_GROUP_SIZE ) {
		return 0;
	}

	for ( s = 0; s < mds->numSurfaces; s++ ) {
		shader_t *shaderPtr = shaders[s];
		const entitySurfAnimBuffer_t *animBuf;
		VkDeviceSize staticOffset = 0;
		uint32_t idxBase, vertBase;
		int st;

		if ( !shaderPtr || s >= animData->numSurfaces ) {
			goto nextMDSInstSurf;
		}
		if ( !ShaderHasStageForPhase( shaderPtr, transparentPass ) ) {
			goto nextMDSInstSurf;
		}
		animBuf = &animData->surfaces[s];
		if ( !ReserveLerpSurface( surf->numVerts, shaderPtr->numStages, surf->numTriangles, s_lerpBindlessVertWrite, s_idxWrite ) ) {
			goto nextMDSInstSurf;
		}

		WriteMDSSurfaceUVOnly( surf, surf->numVerts, s_baseScratch );
		vertBase = s_lerpBindlessVertWrite;
		WriteLerpStageVerticesBindless( shaderPtr, entities[groupMembers[0]].shaderRGBA, entities[groupMembers[0]].shaderTexCoord, NULL, NULL,
			surf->numVerts, s_baseScratch, &s_lerpBindlessVertexMapped[s_lerpBindlessVertRegionBase + s_lerpBindlessVertWrite] );
		idxBase = s_idxWrite;
		WriteIndices( surf->numTriangles, (const byte *)surf + surf->ofsTriangles, s_idxRegionBase + idxBase );

		for ( st = 0; st < shaderPtr->numStages; st++ ) {
			const shaderStage_t *stage = &shaderPtr->stages[st];
			image_t *stageImage = R_GetStageImage( stage );
			VkDeviceSize dynOffset;
			VkPipeline pipeline;

			if ( (qboolean)EntityStageBlends( shaderPtr, stage ) != transparentPass ) {
				continue;
			}
			if ( !stageImage || stageImage->vk_bindless_index < 0 ) {
				continue;
			}

			dynOffset = (VkDeviceSize)( s_lerpBindlessVertRegionBase + vertBase + (uint32_t)st * (uint32_t)surf->numVerts ) * sizeof( vkEntityDynamicBindlessVert_t );

			pipeline = vk_getPipelineEntitySkinBindlessInstanced( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
				vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset,
				stage->rgbGen == CGEN_LIGHTING_DIFFUSE );

			vk_bind_pipeline_cached( pipeline );
			qvkCmdBindVertexBuffers( vk.command_buffer, 0, 1, &animBuf->buffer, &staticOffset );
			qvkCmdBindVertexBuffers( vk.command_buffer, 1, 1, &s_lerpBindlessVertexBuffer, &dynOffset );
			vk_bind_descriptor_set_cached( vk.entity_skin_bindless_instanced_pipeline_layout, 0, vk.bindless_set, 0, NULL );
			vk_bind_descriptor_set_cached( vk.entity_skin_bindless_instanced_pipeline_layout, 1, s_skinInstDescriptorSet, 0, NULL );
			qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + idxBase ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );
			qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)surf->numTriangles * 3, numWritten, 0, 0, instBase );
		}

		s_lerpBindlessVertWrite += (uint32_t)surf->numVerts * (uint32_t)shaderPtr->numStages;
		s_idxWrite += (uint32_t)surf->numTriangles * 3;

	nextMDSInstSurf:
		surf = (const mdsSurface_t *)( (const byte *)surf + surf->ofsEnd );
	}

	return numWritten;
}

static uint32_t DrawInstancedMDMGroup( entityModelAnimData_t *animData,
										 shader_t *const shaders[MAX_INSTANCE_SURFACES_SKIN],
										 const refEntity_t *entities, const int *groupMembers, int numMembers,
										 const mdmHeader_t *mdm, qboolean transparentPass ) {
	const mdmSurface_t *surf = (const mdmSurface_t *)( (const byte *)mdm + mdm->ofsSurfaces );
	uint32_t instBase;
	uint32_t numWritten = 0;
	int i, s;

	if ( !vk.bindless ) {
		return 0;
	}

	instBase = 0;
	for ( i = 0; i < numMembers; i++ ) {
		const refEntity_t *member = &entities[groupMembers[i]];
		vec3_t ambient, directed, lightDirWorld;
		uint32_t slot;

		if ( !AllocSkinInstanceSlot( &slot ) ) {
			break;
		}
		if ( numWritten == 0 ) {
			instBase = slot;
		}
		WriteSkinInstanceBonesMDM( member, slot );
		ComputeEntityLighting( member, ambient, directed, lightDirWorld );
		WriteSkinInstanceData( slot, member, ambient, directed, lightDirWorld );
		numWritten++;
	}
	if ( numWritten < INSTANCE_MIN_GROUP_SIZE ) {
		return 0;
	}

	for ( s = 0; s < mdm->numSurfaces; s++ ) {
		shader_t *shaderPtr = shaders[s];
		const entitySurfAnimBuffer_t *animBuf;
		VkDeviceSize staticOffset = 0;
		uint32_t idxBase, vertBase;
		int st;

		if ( !shaderPtr || s >= animData->numSurfaces ) {
			goto nextMDMInstSurf;
		}
		if ( !ShaderHasStageForPhase( shaderPtr, transparentPass ) ) {
			goto nextMDMInstSurf;
		}
		animBuf = &animData->surfaces[s];
		if ( !ReserveLerpSurface( surf->numVerts, shaderPtr->numStages, surf->numTriangles, s_lerpBindlessVertWrite, s_idxWrite ) ) {
			goto nextMDMInstSurf;
		}

		WriteMDMSurfaceUVOnly( surf, surf->numVerts, s_baseScratch );
		vertBase = s_lerpBindlessVertWrite;
		WriteLerpStageVerticesBindless( shaderPtr, entities[groupMembers[0]].shaderRGBA, entities[groupMembers[0]].shaderTexCoord, NULL, NULL,
			surf->numVerts, s_baseScratch, &s_lerpBindlessVertexMapped[s_lerpBindlessVertRegionBase + s_lerpBindlessVertWrite] );
		idxBase = s_idxWrite;
		WriteIndices( surf->numTriangles, (const byte *)surf + surf->ofsTriangles, s_idxRegionBase + idxBase );

		for ( st = 0; st < shaderPtr->numStages; st++ ) {
			const shaderStage_t *stage = &shaderPtr->stages[st];
			image_t *stageImage = R_GetStageImage( stage );
			VkDeviceSize dynOffset;
			VkPipeline pipeline;

			if ( (qboolean)EntityStageBlends( shaderPtr, stage ) != transparentPass ) {
				continue;
			}
			if ( !stageImage || stageImage->vk_bindless_index < 0 ) {
				continue;
			}

			dynOffset = (VkDeviceSize)( s_lerpBindlessVertRegionBase + vertBase + (uint32_t)st * (uint32_t)surf->numVerts ) * sizeof( vkEntityDynamicBindlessVert_t );

			pipeline = vk_getPipelineEntitySkinBindlessInstanced( EntityStageBlends( shaderPtr, stage ), stage->srcBlend, stage->dstBlend,
				vk_cullModeForShader( shaderPtr->cullType ), stage->alphaTestFunc, shaderPtr->polygonOffset,
				stage->rgbGen == CGEN_LIGHTING_DIFFUSE );

			vk_bind_pipeline_cached( pipeline );
			qvkCmdBindVertexBuffers( vk.command_buffer, 0, 1, &animBuf->buffer, &staticOffset );
			qvkCmdBindVertexBuffers( vk.command_buffer, 1, 1, &s_lerpBindlessVertexBuffer, &dynOffset );
			vk_bind_descriptor_set_cached( vk.entity_skin_bindless_instanced_pipeline_layout, 0, vk.bindless_set, 0, NULL );
			vk_bind_descriptor_set_cached( vk.entity_skin_bindless_instanced_pipeline_layout, 1, s_skinInstDescriptorSet, 0, NULL );
			qvkCmdBindIndexBuffer( vk.command_buffer, s_indexBuffer, (VkDeviceSize)( s_idxRegionBase + idxBase ) * sizeof( uint32_t ), VK_INDEX_TYPE_UINT32 );
			qvkCmdDrawIndexed( vk.command_buffer, (uint32_t)surf->numTriangles * 3, numWritten, 0, 0, instBase );
		}

		s_lerpBindlessVertWrite += (uint32_t)surf->numVerts * (uint32_t)shaderPtr->numStages;
		s_idxWrite += (uint32_t)surf->numTriangles * 3;

	nextMDMInstSurf:
		surf = (const mdmSurface_t *)( (const byte *)surf + surf->ofsEnd );
	}

	return numWritten;
}

static void DrawInstancedMDSGroups( const refEntity_t *entities, int numEntities, const float mvp[16], const float fogPush[12], qboolean *handled, qboolean transparentPass ) {
	int groupMembers[MAX_SKIN_INSTANCE_SLOTS];
	shader_t *shaders[MAX_INSTANCE_SURFACES_SKIN];
	float push_data[32];
	qboolean pushedConstants = qfalse;
	int e;

	if ( !r_vk_skinInstancing || !r_vk_skinInstancing->integer || !vk.bindless ) {
		return;
	}

	for ( e = 0; e < numEntities; e++ ) {
		const refEntity_t *ent = &entities[e];
		const model_t *model;
		entityModelAnimData_t *animData;
		int numMembers, i, written;

		if ( handled[e] ) {
			continue;
		}
		if ( EntityHiddenInView( ent ) ) {
			handled[e] = qtrue;
			continue;
		}
		model = R_GetModelByHandle( ent->hModel );
		if ( !model || model->type != MOD_MDS || !model->mds ) {
			continue;
		}
		if ( ( ent->renderfx & ( RF_DEPTHHACK | RF_BLINK ) ) != 0 ) {
			continue;
		}
		if ( vk_shadows_entity_casts( ent ) ) {
			continue;
		}
		if ( !MDSModelInstanceEligible( ent, model->mds, shaders ) ) {
			continue;
		}
		if ( !ShaderListHasStageForPhase( shaders, model->mds->numSurfaces, transparentPass ) ) {
			continue;
		}
		animData = (entityModelAnimData_t *)model->vkAnimData;
		if ( !animData ) {
			continue;
		}

		groupMembers[0] = e;
		numMembers = 1;

		for ( i = e + 1; i < numEntities && numMembers < MAX_SKIN_INSTANCE_SLOTS; i++ ) {
			if ( handled[i] ) {
				continue;
			}
			if ( ( entities[i].renderfx & ( RF_DEPTHHACK | RF_BLINK ) ) != 0 ) {
				continue;
			}
			if ( !SkinInstanceMatches( ent, &entities[i] ) ) {
				continue;
			}
			if ( vk_shadows_entity_casts( &entities[i] ) ) {
				continue;
			}
			groupMembers[numMembers++] = i;
		}

		if ( numMembers < INSTANCE_MIN_GROUP_SIZE ) {
			continue;
		}

		if ( !pushedConstants ) {
			BuildInstancedPushConstants( mvp, fogPush, push_data );
			qvkCmdPushConstants( vk.command_buffer, vk.entity_skin_bindless_instanced_pipeline_layout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof( float ), push_data );
			pushedConstants = qtrue;
		}

		written = (int)DrawInstancedMDSGroup( model->mds, animData, shaders, entities, groupMembers, numMembers, transparentPass );
		for ( i = 0; i < written; i++ ) {
			handled[groupMembers[i]] = qtrue;
		}
	}
}

static void DrawInstancedMDMGroups( const refEntity_t *entities, int numEntities, const float mvp[16], const float fogPush[12], qboolean *handled, qboolean transparentPass ) {
	int groupMembers[MAX_SKIN_INSTANCE_SLOTS];
	shader_t *shaders[MAX_INSTANCE_SURFACES_SKIN];
	float push_data[32];
	qboolean pushedConstants = qfalse;
	int e;

	if ( !r_vk_skinInstancing || !r_vk_skinInstancing->integer || !vk.bindless ) {
		return;
	}

	for ( e = 0; e < numEntities; e++ ) {
		const refEntity_t *ent = &entities[e];
		const model_t *model;
		entityModelAnimData_t *animData;
		int numMembers, i, written;

		if ( handled[e] ) {
			continue;
		}
		if ( EntityHiddenInView( ent ) ) {
			handled[e] = qtrue;
			continue;
		}
		model = R_GetModelByHandle( ent->hModel );
		if ( !model || model->type != MOD_MDM || !model->mdm ) {
			continue;
		}
		if ( ( ent->renderfx & ( RF_DEPTHHACK | RF_BLINK ) ) != 0 ) {
			continue;
		}
		if ( vk_shadows_entity_casts( ent ) ) {
			continue;
		}
		if ( !MDMModelInstanceEligible( ent, model->mdm, shaders ) ) {
			continue;
		}
		if ( !ShaderListHasStageForPhase( shaders, model->mdm->numSurfaces, transparentPass ) ) {
			continue;
		}
		animData = (entityModelAnimData_t *)model->vkAnimData;
		if ( !animData ) {
			continue;
		}

		groupMembers[0] = e;
		numMembers = 1;

		for ( i = e + 1; i < numEntities && numMembers < MAX_SKIN_INSTANCE_SLOTS; i++ ) {
			if ( handled[i] ) {
				continue;
			}
			if ( ( entities[i].renderfx & ( RF_DEPTHHACK | RF_BLINK ) ) != 0 ) {
				continue;
			}
			if ( !SkinInstanceMatches( ent, &entities[i] ) ) {
				continue;
			}
			if ( vk_shadows_entity_casts( &entities[i] ) ) {
				continue;
			}
			groupMembers[numMembers++] = i;
		}

		if ( numMembers < INSTANCE_MIN_GROUP_SIZE ) {
			continue;
		}

		if ( !pushedConstants ) {
			BuildInstancedPushConstants( mvp, fogPush, push_data );
			qvkCmdPushConstants( vk.command_buffer, vk.entity_skin_bindless_instanced_pipeline_layout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof( float ), push_data );
			pushedConstants = qtrue;
		}

		written = (int)DrawInstancedMDMGroup( animData, shaders, entities, groupMembers, numMembers, model->mdm, transparentPass );
		for ( i = 0; i < written; i++ ) {
			handled[groupMembers[i]] = qtrue;
		}
	}
}

static cvar_t *r_vk_debugWeapon;
static int s_weaponDbgFrame = 0;

void vk_entity_draw_all( const refEntity_t *entities, int numEntities, const float mvp[16], const float fogPush[12],
						  const cullPlane_t frustum[NUM_FRUSTUM_PLANES], const refdef_t *fd, qboolean transparentPass ) {
	int e, s;
	qboolean dbgFrame;
	qboolean handled[MAX_REFENTITIES];
	// Shared across every entity's immediate lerp/skin draws below, and the final reset at the bottom of this function, so the view-weapon depth hack never goes stale between entities.
	qboolean curDepthHack = qfalse;

	if ( !r_vk_debugWeapon ) {
		r_vk_debugWeapon = ri.Cvar_Get( "r_vk_debugWeapon", "0", 0 );
	}
	if ( !r_lodscale ) {
		r_lodscale = ri.Cvar_Get( "r_lodscale", "5", CVAR_CHEAT );
	}
	if ( !r_lodbias ) {
		r_lodbias = ri.Cvar_Get( "r_lodbias", "0", CVAR_ARCHIVE );
	}
	if ( !r_showtris ) {
		r_showtris = ri.Cvar_Get( "r_showtris", "0", CVAR_CHEAT );
	}
	s_showtrisEntities = r_showtris->integer && vk.pipeline_entity_lerp_wireframe != VK_NULL_HANDLE;
	s_weaponDbgFrame++;
	dbgFrame = r_vk_debugWeapon->integer && ( s_weaponDbgFrame % 10 ) == 0;

	vk_profile_add_count( VKPROF_COUNT_ENTITIES_SUBMITTED, numEntities );

	memset( handled, 0, sizeof( handled ) );
	DrawInstancedMD3Groups( entities, numEntities, mvp, fogPush, handled, transparentPass );
	DrawInstancedMDCGroups( entities, numEntities, mvp, fogPush, handled, transparentPass );
	DrawInstancedMDSGroups( entities, numEntities, mvp, fogPush, handled, transparentPass );
	DrawInstancedMDMGroups( entities, numEntities, mvp, fogPush, handled, transparentPass );

	for ( e = 0; e < numEntities; e++ ) {
		const refEntity_t *ent = &entities[e];
		model_t *model = R_GetModelByHandle( ent->hModel );
		vec3_t ambient, directed, lightDirWorld, localViewOrigin, camDelta;
		qboolean dbgWeapon = dbgFrame; // logs every entity, not just RF_DEPTHHACK ones -- held items like mines don't all set it
		qboolean castsShadow;
		qboolean gpuEnvmapActive;

		if ( handled[e] ) {
			continue;
		}
		if ( EntityHiddenInView( ent ) ) {
			continue;
		}
		if ( !model ) {
			continue;
		}
		ComputeEntityLighting( ent, ambient, directed, lightDirWorld );

		VectorSubtract( fogPush, ent->origin, camDelta );
		localViewOrigin[0] = DotProduct( ent->axis[0], camDelta );
		localViewOrigin[1] = DotProduct( ent->axis[1], camDelta );
		localViewOrigin[2] = DotProduct( ent->axis[2], camDelta );

		castsShadow = !transparentPass && vk_shadows_entity_casts( ent );
		if ( castsShadow ) {
			vk_shadows_begin_entity();
		}

		if ( dbgWeapon ) {
			ri.Printf( PRINT_ALL, "vk_entity dbg: e=%d '%s' type=%d renderfx=%d frame=%d oldframe=%d backlerp=%.2f origin=(%.1f %.1f %.1f) idxWrite=%u\n",
				e, model->name, model->type, ent->renderfx, ent->frame, ent->oldframe, ent->backlerp,
				ent->origin[0], ent->origin[1], ent->origin[2], s_idxWrite );
		}

		if ( model->type == MOD_MD3 && model->md3 ) {
			const md3Surface_t *surf = (const md3Surface_t *)( (const byte *)model->md3 + model->md3->ofsSurfaces );
			entityModelAnimData_t *animData = (entityModelAnimData_t *)model->vkAnimData;
			int frame = ent->frame, oldframe = ent->oldframe;
			float push_data[32];
			if ( frame < 0 || frame >= model->md3->numFrames ) frame = 0;
			if ( oldframe < 0 || oldframe >= model->md3->numFrames ) oldframe = 0;

			if ( !EntityFrustumCulled_MD3( ent, model->md3, frame, oldframe, frustum ) ) {
				if ( animData ) {
					BuildLerpPushConstants( ent, mvp, fogPush, ambient, directed, lightDirWorld, push_data );
				}

				for ( s = 0; s < model->md3->numSurfaces; s++ ) {
					qhandle_t shaderHandle = ResolveShader( ent->customShader, ent->customSkin, surf->name,
						surf->numShaders, (const byte *)surf + surf->ofsShaders );
					shader_t *shaderPtr = R_GetShaderByHandle( shaderHandle );

					if ( surf->numVerts > SKIN_SCRATCH_VERTS ) {
						goto nextMD3;
					}
					if ( !Q_stricmp( surf->name, "h_blink" ) && ( !( ent->renderfx & RF_BLINK ) || shaderHandle == 0 ) ) {
						goto nextMD3;
					}

					if ( dbgWeapon ) {
						ri.Printf( PRINT_ALL, "  MD3 surf '%s' numVerts=%d numTriangles=%d numShaders=%d shader='%s' stages=%d idxWrite=%u needsRealPos=%d castsShadow=%d\n",
							surf->name, surf->numVerts, surf->numTriangles, surf->numShaders,
							shaderPtr ? shaderPtr->name : "(null)", shaderPtr ? shaderPtr->numStages : -1, s_idxWrite,
							ShaderNeedsRealVertexPosition( shaderPtr, qtrue ), castsShadow );
					}

					vk_profile_cpu_zone_begin( VKPROF_ENTITY_LERP );
					gpuEnvmapActive = qfalse;
					if ( ShaderNeedsRealVertexPosition( shaderPtr, qtrue ) ) {
						gpuEnvmapActive = vk.entityEnvmapSupported && vk_entity_lerp_envmap_vs != VK_NULL_HANDLE &&
							ShaderGpuEnvmapEligible( shaderPtr );
						if ( gpuEnvmapActive && castsShadow ) {
							vk_profile_add_count( VKPROF_COUNT_ENTITY_SHADOW_POSLERP, 1 );
							LerpSurfacePositionOnly( ent, surf, frame, oldframe, ent->backlerp, s_baseScratch );
						} else if ( gpuEnvmapActive ) {
							WriteMD3SurfaceUVOnly( surf, s_baseScratch );
						} else {
							vk_profile_add_count( VKPROF_COUNT_ENTITY_FULLLERP_KEYFRAME, 1 );
							LerpSurfaceVerts( ent, surf, frame, oldframe, ent->backlerp, s_baseScratch );
						}
					} else if ( castsShadow ) {
						vk_profile_add_count( VKPROF_COUNT_ENTITY_SHADOW_POSLERP, 1 );
						LerpSurfacePositionOnly( ent, surf, frame, oldframe, ent->backlerp, s_baseScratch );
					} else {
						WriteMD3SurfaceUVOnly( surf, s_baseScratch );
					}
					vk_profile_cpu_zone_end( VKPROF_ENTITY_LERP );

					if ( animData && s < animData->numSurfaces ) {
						const entitySurfAnimBuffer_t *animBuf = &animData->surfaces[s];
						VkDeviceSize frameOffset = (VkDeviceSize)frame * animBuf->numVertsPerFrame * sizeof( vkEntityFrameVert_t );
						VkDeviceSize oldframeOffset = (VkDeviceSize)oldframe * animBuf->numVertsPerFrame * sizeof( vkEntityFrameVert_t );
						DrawLerpSurface( shaderPtr, ent, surf->numVerts, surf->numTriangles,
							(const byte *)surf + surf->ofsTriangles, s_baseScratch, animBuf, frameOffset, oldframeOffset,
							push_data, localViewOrigin, &curDepthHack, gpuEnvmapActive, transparentPass );
					}
					if ( castsShadow && shaderPtr && shaderPtr->numStages >= 1 && !EntityStageBlends( shaderPtr, &shaderPtr->stages[0] ) ) {
						vk_shadows_add_surface( s_baseScratch[0].pos, sizeof( s_baseScratch[0] ), surf->numVerts,
							(const byte *)surf + surf->ofsTriangles, surf->numTriangles );
					}

				nextMD3:
					surf = (const md3Surface_t *)( (const byte *)surf + surf->ofsEnd );
				}
			}
		} else if ( model->type == MOD_MDC && model->mdc ) {
			const mdcSurface_t *surf = (const mdcSurface_t *)( (const byte *)model->mdc + model->mdc->ofsSurfaces );
			entityModelAnimData_t *animData = (entityModelAnimData_t *)model->vkAnimData;
			int frame = ent->frame, oldframe = ent->oldframe;
			float push_data[32];
			if ( frame < 0 || frame >= model->mdc->numFrames ) frame = 0;
			if ( oldframe < 0 || oldframe >= model->mdc->numFrames ) oldframe = 0;

			if ( !EntityFrustumCulled_MDC( ent, model->mdc, frame, oldframe, frustum ) ) {
				if ( animData ) {
					BuildLerpPushConstants( ent, mvp, fogPush, ambient, directed, lightDirWorld, push_data );
				}

				for ( s = 0; s < model->mdc->numSurfaces; s++ ) {
					qhandle_t shaderHandle = ResolveShader( ent->customShader, ent->customSkin, surf->name,
						surf->numShaders, (const byte *)surf + surf->ofsShaders );
					shader_t *shaderPtr = R_GetShaderByHandle( shaderHandle );

					if ( surf->numVerts > SKIN_SCRATCH_VERTS ) {
						goto nextMDC;
					}
					// See the MD3 branch's comment above re: skipping an unresolved blink shader too.
					if ( !Q_stricmp( surf->name, "h_blink" ) && ( !( ent->renderfx & RF_BLINK ) || shaderHandle == 0 ) ) {
						goto nextMDC;
					}

					if ( dbgWeapon ) {
						ri.Printf( PRINT_ALL, "  MDC surf '%s' numVerts=%d numTriangles=%d numShaders=%d numCompFrames=%d shader='%s' stages=%d idxWrite=%u\n",
							surf->name, surf->numVerts, surf->numTriangles, surf->numShaders, surf->numCompFrames,
							shaderPtr ? shaderPtr->name : "(null)", shaderPtr ? shaderPtr->numStages : -1, s_idxWrite );
					}

					vk_profile_cpu_zone_begin( VKPROF_ENTITY_LERP );
					gpuEnvmapActive = qfalse;
					if ( ShaderNeedsRealVertexPosition( shaderPtr, qtrue ) ) {
						gpuEnvmapActive = vk.entityEnvmapSupported && vk_entity_lerp_envmap_vs != VK_NULL_HANDLE &&
							ShaderGpuEnvmapEligible( shaderPtr );
						if ( gpuEnvmapActive && castsShadow ) {
							vk_profile_add_count( VKPROF_COUNT_ENTITY_SHADOW_POSLERP, 1 );
							LerpMDCSurfacePositionOnly( ent, surf, frame, oldframe, ent->backlerp, s_baseScratch );
						} else if ( gpuEnvmapActive ) {
							WriteMDCSurfaceUVOnly( surf, s_baseScratch );
						} else {
							vk_profile_add_count( VKPROF_COUNT_ENTITY_FULLLERP_KEYFRAME, 1 );
							LerpMDCSurfaceVerts( ent, surf, frame, oldframe, ent->backlerp, s_baseScratch );
						}
					} else if ( castsShadow ) {
						vk_profile_add_count( VKPROF_COUNT_ENTITY_SHADOW_POSLERP, 1 );
						LerpMDCSurfacePositionOnly( ent, surf, frame, oldframe, ent->backlerp, s_baseScratch );
					} else {
						WriteMDCSurfaceUVOnly( surf, s_baseScratch );
					}
					vk_profile_cpu_zone_end( VKPROF_ENTITY_LERP );

					if ( animData && s < animData->numSurfaces ) {
						const entitySurfAnimBuffer_t *animBuf = &animData->surfaces[s];
						VkDeviceSize frameOffset = (VkDeviceSize)frame * animBuf->numVertsPerFrame * sizeof( vkEntityFrameVert_t );
						VkDeviceSize oldframeOffset = (VkDeviceSize)oldframe * animBuf->numVertsPerFrame * sizeof( vkEntityFrameVert_t );
						DrawLerpSurface( shaderPtr, ent, surf->numVerts, surf->numTriangles,
							(const byte *)surf + surf->ofsTriangles, s_baseScratch, animBuf, frameOffset, oldframeOffset,
							push_data, localViewOrigin, &curDepthHack, gpuEnvmapActive, transparentPass );
					}
					if ( castsShadow && shaderPtr && shaderPtr->numStages >= 1 && !EntityStageBlends( shaderPtr, &shaderPtr->stages[0] ) ) {
						vk_shadows_add_surface( s_baseScratch[0].pos, sizeof( s_baseScratch[0] ), surf->numVerts,
							(const byte *)surf + surf->ofsTriangles, surf->numTriangles );
					}

				nextMDC:
					surf = (const mdcSurface_t *)( (const byte *)surf + surf->ofsEnd );
				}
			}
		} else if ( model->type == MOD_MDS && model->mds ) {
			const mdsSurface_t *surf = (const mdsSurface_t *)( (const byte *)model->mds + model->mds->ofsSurfaces );
			entityModelAnimData_t *animData = (entityModelAnimData_t *)model->vkAnimData;
			float push_data[32];
			uint32_t boneUboDynOffset = 0;
			qboolean haveBones = qfalse;
			int cullFrame = ent->frame, cullOldframe = ent->oldframe;
			if ( cullFrame < 0 || cullFrame >= model->mds->numFrames ) cullFrame = 0;
			if ( cullOldframe < 0 || cullOldframe >= model->mds->numFrames ) cullOldframe = 0;

			if ( !EntityFrustumCulled_MDS( ent, model->mds, cullFrame, cullOldframe, frustum ) ) {
				vec3_t lodLocalOrigin, lodOrigin;
				float lodRadius, lodScale;

				GetMDSFrameBounds( model->mds, cullFrame, lodLocalOrigin, &lodRadius );
				VectorAdd( ent->origin, lodLocalOrigin, lodOrigin );
				lodScale = VK_CalcLodScale( ent, fd, lodOrigin, lodRadius, model->mds->lodBias, model->mds->lodScale );

				if ( animData ) {
					BuildLerpPushConstants( ent, mvp, fogPush, ambient, directed, lightDirWorld, push_data ); // backlerp (push_data[28]) is unused by entity_skin.vert, harmless
					vk_profile_cpu_zone_begin( VKPROF_ENTITY_BONES );
					haveBones = WriteBoneMatricesMDS( model->mds, ent, &boneUboDynOffset );
					vk_profile_cpu_zone_end( VKPROF_ENTITY_BONES );
				}

				for ( s = 0; s < model->mds->numSurfaces; s++ ) {
					qhandle_t shaderHandle = ResolveShaderDirect( ent->customShader, ent->customSkin, surf->name, surf->shaderIndex );
					shader_t *shaderPtr = R_GetShaderByHandle( shaderHandle );
					int renderCount, renderTriangles;
					const void *trianglesPtr;

					if ( surf->numVerts > SKIN_SCRATCH_VERTS ) {
						goto nextMDS;
					}
					// See the MD3 branch's comment above re: skipping an unresolved blink shader too.
					if ( !Q_stricmp( surf->name, "h_blink" ) && ( !( ent->renderfx & RF_BLINK ) || shaderHandle == 0 ) ) {
						goto nextMDS;
					}

					renderCount = VK_ComputeRenderCount( ent, lodScale, surf->numVerts, surf->minLod );
					renderTriangles = surf->numTriangles;
					trianglesPtr = (const byte *)surf + surf->ofsTriangles;
					if ( renderCount < surf->numVerts && surf->numTriangles <= LOD_TRI_SCRATCH ) {
						const int *collapseMap = (const int *)( (const byte *)surf + surf->ofsCollapseMap );
						renderTriangles = VK_BuildLodTriangles( surf->numVerts, renderCount, collapseMap,
							(const lodTri_t *)( (const byte *)surf + surf->ofsTriangles ), surf->numTriangles, s_lodTriScratch );
						trianglesPtr = s_lodTriScratch;
					} else {
						renderCount = surf->numVerts;
					}

					if ( dbgWeapon ) {
						ri.Printf( PRINT_ALL, "  MDS surf '%s' numVerts=%d numTriangles=%d shader='%s' stages=%d idxWrite=%u\n",
							surf->name, renderCount, renderTriangles,
							shaderPtr ? shaderPtr->name : "(null)", shaderPtr ? shaderPtr->numStages : -1, s_idxWrite );
					}

					vk_profile_cpu_zone_begin( VKPROF_ENTITY_LERP );
					if ( castsShadow || ShaderNeedsRealVertexPosition( shaderPtr, qtrue ) ) {
						vk_profile_add_count( VKPROF_COUNT_ENTITY_FULLLERP_SKELETAL, 1 );
						if ( ShaderNeedsEnvMapping( shaderPtr ) ) {
							LerpMDSSurfaceVertsEnv( ent, model->mds, surf, renderCount, s_baseScratch );
						} else {
							LerpMDSSurfaceVerts( ent, model->mds, surf, renderCount, s_baseScratch );
						}
					} else {
						WriteMDSSurfaceUVOnly( surf, renderCount, s_baseScratch );
					}
					vk_profile_cpu_zone_end( VKPROF_ENTITY_LERP );

					if ( haveBones && s < animData->numSurfaces ) {
						DrawSkinSurface( shaderPtr, ent, renderCount, renderTriangles,
							trianglesPtr, s_baseScratch, &animData->surfaces[s],
							push_data, localViewOrigin, boneUboDynOffset, &curDepthHack, transparentPass );
					}
					if ( castsShadow && shaderPtr && shaderPtr->numStages >= 1 && !EntityStageBlends( shaderPtr, &shaderPtr->stages[0] ) ) {
						vk_shadows_add_surface( s_baseScratch[0].pos, sizeof( s_baseScratch[0] ), renderCount,
							trianglesPtr, renderTriangles );
					}

				nextMDS:
					surf = (const mdsSurface_t *)( (const byte *)surf + surf->ofsEnd );
				}
			}
		} else if ( model->type == MOD_MDM && model->mdm ) {
			const mdmSurface_t *surf = (const mdmSurface_t *)( (const byte *)model->mdm + model->mdm->ofsSurfaces );
			entityModelAnimData_t *animData = (entityModelAnimData_t *)model->vkAnimData;
			float push_data[32];
			uint32_t boneUboDynOffset = 0;
			qboolean haveBones = qfalse;
			vec3_t mdmNewOrigin, mdmOldOrigin;
			float mdmNewRadius, mdmOldRadius;
			qboolean mdmCulled = qfalse;
			qboolean haveFrameBounds = R_MDM_GetFrameBounds( ent, mdmNewOrigin, &mdmNewRadius, mdmOldOrigin, &mdmOldRadius );

			if ( haveFrameBounds ) {
				mdmCulled = MD3StyleFrameCulled( ent, mdmNewOrigin, mdmNewRadius, mdmOldOrigin, mdmOldRadius, frustum );
			}

			if ( !mdmCulled ) {
				float lodScale = 1.0f;

				if ( haveFrameBounds ) {
					vec3_t lodOrigin;
					VectorAdd( ent->origin, mdmNewOrigin, lodOrigin );
					lodScale = VK_CalcLodScale( ent, fd, lodOrigin, mdmNewRadius, model->mdm->lodBias, model->mdm->lodScale );
				}

				if ( animData ) {
					BuildLerpPushConstants( ent, mvp, fogPush, ambient, directed, lightDirWorld, push_data );
					vk_profile_cpu_zone_begin( VKPROF_ENTITY_BONES );
					haveBones = WriteBoneMatricesMDM( ent, &boneUboDynOffset ); // identity bones (bind pose) if no MDX skeleton is linked yet -- see WriteBoneMatricesMDM
					vk_profile_cpu_zone_end( VKPROF_ENTITY_BONES );
				}

				for ( s = 0; s < model->mdm->numSurfaces; s++ ) {
					qhandle_t shaderHandle = ResolveShaderDirect( ent->customShader, ent->customSkin, surf->name, surf->shaderIndex );
					shader_t *shaderPtr = R_GetShaderByHandle( shaderHandle );
					int renderCount, renderTriangles;
					const void *trianglesPtr;

					if ( surf->numVerts > SKIN_SCRATCH_VERTS ) {
						goto nextMDM;
					}
					// See the MD3 branch's comment above re: skipping an unresolved blink shader too.
					if ( !Q_stricmp( surf->name, "h_blink" ) && ( !( ent->renderfx & RF_BLINK ) || shaderHandle == 0 ) ) {
						goto nextMDM;
					}

					renderCount = VK_ComputeRenderCount( ent, lodScale, surf->numVerts, surf->minLod );
					renderTriangles = surf->numTriangles;
					trianglesPtr = (const byte *)surf + surf->ofsTriangles;
					if ( renderCount < surf->numVerts && surf->numTriangles <= LOD_TRI_SCRATCH ) {
						const int *collapseMap = (const int *)( (const byte *)surf + surf->ofsCollapseMap );
						renderTriangles = VK_BuildLodTriangles( surf->numVerts, renderCount, collapseMap,
							(const lodTri_t *)( (const byte *)surf + surf->ofsTriangles ), surf->numTriangles, s_lodTriScratch );
						trianglesPtr = s_lodTriScratch;
					} else {
						renderCount = surf->numVerts;
					}

					if ( dbgWeapon ) {
						ri.Printf( PRINT_ALL, "  MDM surf '%s' numVerts=%d numTriangles=%d shader='%s' stages=%d idxWrite=%u\n",
							surf->name, renderCount, renderTriangles,
							shaderPtr ? shaderPtr->name : "(null)", shaderPtr ? shaderPtr->numStages : -1, s_idxWrite );
					}

					vk_profile_cpu_zone_begin( VKPROF_ENTITY_LERP );
					if ( castsShadow || ShaderNeedsRealVertexPosition( shaderPtr, qtrue ) ) {
						vk_profile_add_count( VKPROF_COUNT_ENTITY_FULLLERP_SKELETAL, 1 );
						if ( ShaderNeedsEnvMapping( shaderPtr ) ) {
							LerpMDMSurfaceVertsEnv( ent, surf, renderCount, s_baseScratch );
						} else {
							LerpMDMSurfaceVerts( ent, surf, renderCount, s_baseScratch ); // see the MDS branch's comment above
						}
					} else {
						WriteMDMSurfaceUVOnly( surf, renderCount, s_baseScratch );
					}
					vk_profile_cpu_zone_end( VKPROF_ENTITY_LERP );

					if ( haveBones && s < animData->numSurfaces ) {
						DrawSkinSurface( shaderPtr, ent, renderCount, renderTriangles,
							trianglesPtr, s_baseScratch, &animData->surfaces[s],
							push_data, localViewOrigin, boneUboDynOffset, &curDepthHack, transparentPass );
					}
					if ( castsShadow && shaderPtr && shaderPtr->numStages >= 1 && !EntityStageBlends( shaderPtr, &shaderPtr->stages[0] ) ) {
						vk_shadows_add_surface( s_baseScratch[0].pos, sizeof( s_baseScratch[0] ), renderCount,
							trianglesPtr, renderTriangles );
					}

				nextMDM:
					surf = (const mdmSurface_t *)( (const byte *)surf + surf->ofsEnd );
				}
			}
		} else if ( model->type == MOD_BRUSH ) {
			// Geometry lives in tr_world, so draw it directly instead.
			vk_world_draw_brushmodel( ent, model->bmodelIndex, mvp, fogPush, frustum, transparentPass );
		}

		if ( castsShadow ) {
			vk_shadows_finish_entity( ent, mvp, fogPush );
		}
	}

	// All 4 model types now draw immediately (DrawLerpSurface/DrawSkinSurface above), so there's nothing deferred left to flush here -- just leave the viewport normal for whatever draws next (polys, 2D) if an immediate draw left it in the weapon-hack range.
	if ( curDepthHack ) {
		SetDepthRange( qfalse );
	}
}
