// tr_shade_calc.c -- see tr_shade_calc.h. Wave tables and formulas match code/renderer/tr_init.c and vkQuake3's tr_shade_calc.c.

#include <math.h>

#include "tr_local.h"
#include "tr_shade_calc.h"

#define FUNCTABLE_SIZE 1024
#define FUNCTABLE_MASK ( FUNCTABLE_SIZE - 1 )

static float s_sinTable[FUNCTABLE_SIZE];
static float s_squareTable[FUNCTABLE_SIZE];
static float s_triangleTable[FUNCTABLE_SIZE];
static float s_sawToothTable[FUNCTABLE_SIZE];
static float s_inverseSawToothTable[FUNCTABLE_SIZE];
static qboolean s_tablesBuilt = qfalse;

static float s_shaderTime; // seconds

#define NOISE_SIZE 256
#define NOISE_MASK ( NOISE_SIZE - 1 )
#define NOISE_VAL(a) s_noisePerm[(a) & NOISE_MASK]
#define NOISE_INDEX(x, y, z, t) NOISE_VAL( (x) + NOISE_VAL( (y) + NOISE_VAL( (z) + NOISE_VAL(t) ) ) )

static float s_noiseTable[NOISE_SIZE];
static int s_noisePerm[NOISE_SIZE];

static void BuildTables( void ) {
	int i;

	if ( s_tablesBuilt ) {
		return;
	}

	for ( i = 0; i < FUNCTABLE_SIZE; i++ ) {
		s_sinTable[i] = sinf( DEG2RAD( i * 360.0f / (float)( FUNCTABLE_SIZE - 1 ) ) );
		s_squareTable[i] = ( i < FUNCTABLE_SIZE / 2 ) ? 1.0f : -1.0f;
		s_sawToothTable[i] = (float)i / FUNCTABLE_SIZE;
		s_inverseSawToothTable[i] = 1.0f - s_sawToothTable[i];

		if ( i < FUNCTABLE_SIZE / 2 ) {
			s_triangleTable[i] = ( i < FUNCTABLE_SIZE / 4 ) ?
				(float)i / ( FUNCTABLE_SIZE / 4 ) : 1.0f - s_triangleTable[i - FUNCTABLE_SIZE / 4];
		} else {
			s_triangleTable[i] = -s_triangleTable[i - FUNCTABLE_SIZE / 2];
		}
	}

	{
		unsigned int seed = 1001;
		for ( i = 0; i < NOISE_SIZE; i++ ) {
			seed = seed * 1103515245u + 12345u;
			s_noiseTable[i] = ( (float)( ( seed >> 8 ) & 0xFFFF ) / 65535.0f ) * 2.0f - 1.0f;
			seed = seed * 1103515245u + 12345u;
			s_noisePerm[i] = (int)( ( seed >> 8 ) & 0xFF );
		}
	}

	s_tablesBuilt = qtrue;
}

static float GetNoiseValue( int x, int y, int z, int t ) {
	return s_noiseTable[ NOISE_INDEX( x, y, z, t ) ];
}

static float R_NoiseGet4f( float x, float y, float z, float t ) {
	int ix, iy, iz, it, i;
	float fx, fy, fz, ft;
	float front[4], back[4];
	float fvalue, bvalue, value[2];

	ix = (int)floorf( x ); fx = x - (float)ix;
	iy = (int)floorf( y ); fy = y - (float)iy;
	iz = (int)floorf( z ); fz = z - (float)iz;
	it = (int)floorf( t ); ft = t - (float)it;

	for ( i = 0; i < 2; i++ ) {
		front[0] = GetNoiseValue( ix, iy, iz, it + i );
		front[1] = GetNoiseValue( ix + 1, iy, iz, it + i );
		front[2] = GetNoiseValue( ix, iy + 1, iz, it + i );
		front[3] = GetNoiseValue( ix + 1, iy + 1, iz, it + i );

		back[0] = GetNoiseValue( ix, iy, iz + 1, it + i );
		back[1] = GetNoiseValue( ix + 1, iy, iz + 1, it + i );
		back[2] = GetNoiseValue( ix, iy + 1, iz + 1, it + i );
		back[3] = GetNoiseValue( ix + 1, iy + 1, iz + 1, it + i );

		fvalue = LERP( LERP( front[0], front[1], fx ), LERP( front[2], front[3], fx ), fy );
		bvalue = LERP( LERP( back[0], back[1], fx ), LERP( back[2], back[3], fx ), fy );

		value[i] = LERP( fvalue, bvalue, fz );
	}

	return LERP( value[0], value[1], ft );
}

void R_SetShaderTime( int timeMs ) {
	BuildTables();
	s_shaderTime = timeMs * 0.001f;
}

float R_GetShaderTimeSeconds( void ) {
	return s_shaderTime;
}

image_t *R_GetStageImage( const shaderStage_t *stage ) {
	int index;

	if ( stage->numAnimImages <= 1 ) {
		return stage->image;
	}

	index = (int)floorf( s_shaderTime * stage->animFrequency );
	index %= stage->numAnimImages;
	if ( index < 0 ) {
		index += stage->numAnimImages;
	}
	return stage->animImages[index];
}

static const float *TableForFunc( genFunc_t func ) {
	switch ( func ) {
	case GF_SIN: return s_sinTable;
	case GF_TRIANGLE: return s_triangleTable;
	case GF_SQUARE: return s_squareTable;
	case GF_SAWTOOTH: return s_sawToothTable;
	case GF_INVERSE_SAWTOOTH: return s_inverseSawToothTable;
	case GF_NOISE: return s_sinTable;
	default: return s_sinTable;
	}
}

float EvalWaveForm( const waveForm_t *wf ) {
	float phase = wf->phase + s_shaderTime * wf->frequency;
	if ( wf->func == GF_NOISE ) {
		return wf->base + R_NoiseGet4f( 0.0f, 0.0f, 0.0f, phase ) * wf->amplitude;
	}
	{
		const float *table = TableForFunc( wf->func );
		return wf->base + table[ (int)( phase * FUNCTABLE_SIZE ) & FUNCTABLE_MASK ] * wf->amplitude;
	}
}

static float EvalWaveFormClamped( const waveForm_t *wf ) {
	float v = EvalWaveForm( wf );
	return ( v < 0.0f ) ? 0.0f : ( v > 1.0f ) ? 1.0f : v;
}

static byte ByteFromUnit( float v ) {
	if ( v < 0.0f ) v = 0.0f;
	else if ( v > 1.0f ) v = 1.0f;
	return (byte)( v * 255.0f );
}

void R_CalcStageColorAlpha( const shaderStage_t *stage, const byte *entityColor,
							 const byte baseColor[4], byte outColor[4] ) {
	byte rgb[3];
	byte alpha;

	switch ( stage->rgbGen ) {
	default:
	case CGEN_IDENTITY_LIGHTING: // tr.identityLight -- a global brightness scalar (always 1.0 here), not per-entity lighting
	case CGEN_IDENTITY:
	case CGEN_FOG: // fallback -- no fog-volume integration here
	case CGEN_LIGHTING_DIFFUSE: // real per-vertex diffuse lighting is a GPU-side entity shader job now (vk_entity.c's ComputeEntityLighting); this CPU color stays flat white so the GPU's own multiply isn't double-applied
		rgb[0] = rgb[1] = rgb[2] = 255;
		break;
	case CGEN_ENTITY:
		if ( entityColor ) { rgb[0] = entityColor[0]; rgb[1] = entityColor[1]; rgb[2] = entityColor[2]; }
		else { rgb[0] = rgb[1] = rgb[2] = 255; }
		break;
	case CGEN_ONE_MINUS_ENTITY:
		if ( entityColor ) { rgb[0] = 255 - entityColor[0]; rgb[1] = 255 - entityColor[1]; rgb[2] = 255 - entityColor[2]; }
		else { rgb[0] = rgb[1] = rgb[2] = 255; }
		break;
	case CGEN_EXACT_VERTEX:
	case CGEN_VERTEX: // tr.identityLight is always 1.0 here (no overbright bits), so this matches EXACT_VERTEX
		rgb[0] = baseColor[0]; rgb[1] = baseColor[1]; rgb[2] = baseColor[2];
		break;
	case CGEN_ONE_MINUS_VERTEX:
		rgb[0] = 255 - baseColor[0]; rgb[1] = 255 - baseColor[1]; rgb[2] = 255 - baseColor[2];
		break;
	case CGEN_WAVEFORM: {
		byte v = ByteFromUnit( EvalWaveForm( &stage->rgbWave ) ); // tr.identityLight == 1.0
		rgb[0] = rgb[1] = rgb[2] = v;
		break;
	}
	case CGEN_CONST:
		rgb[0] = stage->constantColor[0]; rgb[1] = stage->constantColor[1]; rgb[2] = stage->constantColor[2];
		break;
	}

	switch ( stage->alphaGen ) {
	default:
	case AGEN_IDENTITY:
		alpha = 255;
		break;
	case AGEN_SKIP:
		alpha = baseColor[3];
		break;
	case AGEN_ENTITY:
		alpha = entityColor ? entityColor[3] : 255;
		break;
	case AGEN_ONE_MINUS_ENTITY:
		alpha = entityColor ? (byte)( 255 - entityColor[3] ) : 255;
		break;
	case AGEN_VERTEX:
		alpha = baseColor[3];
		break;
	case AGEN_ONE_MINUS_VERTEX:
		alpha = (byte)( 255 - baseColor[3] );
		break;
	case AGEN_WAVEFORM:
		alpha = ByteFromUnit( EvalWaveFormClamped( &stage->alphaWave ) );
		break;
	case AGEN_LIGHTING_SPECULAR: // fallback -- needs a normal + view vector
	case AGEN_PORTAL:            // fallback -- no portal/mirror views here
		alpha = 255;
		break;
	case AGEN_CONST:
		alpha = stage->constantColor[3];
		break;
	}

	outColor[0] = rgb[0]; outColor[1] = rgb[1]; outColor[2] = rgb[2]; outColor[3] = alpha;
}

qboolean R_StageColorAlphaIsVertexInvariant( const shaderStage_t *stage ) {
	switch ( stage->rgbGen ) {
	case CGEN_EXACT_VERTEX:
	case CGEN_VERTEX:
	case CGEN_ONE_MINUS_VERTEX:
		return qfalse;
	default:
		break;
	}
	switch ( stage->alphaGen ) {
	case AGEN_SKIP:
	case AGEN_VERTEX:
	case AGEN_ONE_MINUS_VERTEX:
	case AGEN_NORMALZFADE:
		return qfalse;
	default:
		break;
	}
	return qtrue;
}

qboolean R_StageColorAlphaIsVertexInvariantForEntity( const shaderStage_t *stage ) {
	return stage->alphaGen != AGEN_NORMALZFADE;
}

byte R_CalcNormalZFadeAlpha( const shaderStage_t *stage, const float normal[3], const float fireRiseDir[3], const byte *entityColor ) {
	float alpha, range, lowest, highest, dot;

	if ( !normal || !fireRiseDir ) {
		return 255;
	}

	lowest = stage->zFadeBounds[0];
	highest = stage->zFadeBounds[1];
	if ( lowest <= -999.0f || highest <= -999.0f ) {
		lowest = -1.0f;
		highest = 1.0f;
	}
	range = highest - lowest;
	if ( range <= 0.0f ) {
		return 255;
	}

	dot = DotProduct( normal, fireRiseDir );

	if ( dot >= highest || dot <= lowest ) {
		return 0;
	}

	if ( dot < lowest + range * 0.5f ) {
		alpha = (float)stage->constantColor[3] * ( ( dot - lowest ) / ( range * 0.5f ) );
	} else {
		alpha = (float)stage->constantColor[3] * ( 1.0f - ( ( dot - lowest - range * 0.5f ) / ( range * 0.5f ) ) );
	}

	if ( entityColor ) {
		alpha *= (float)entityColor[3] / 255.0f;
	}

	return ByteFromUnit( alpha / 255.0f );
}

void R_CalcStageTexCoord( const shaderStage_t *stage, float baseS, float baseT, const float worldPos[3],
						   const float entityTranslate[2], float outST[2] ) {
	float s = baseS, t = baseT;
	int m;

	for ( m = 0; m < stage->numTexMods; m++ ) {
		const texModInfo_t *tmi = &stage->texMods[m];
		float s0, t0;

		switch ( tmi->type ) {
		default:
		case TMOD_NONE:
			break;

		case TMOD_ENTITY_TRANSLATE:
			if ( entityTranslate ) {
				s += entityTranslate[0];
				t += entityTranslate[1];
			}
			break;

		case TMOD_TRANSFORM:
			s0 = s; t0 = t;
			s = s0 * tmi->matrix[0][0] + t0 * tmi->matrix[1][0] + tmi->translate[0];
			t = s0 * tmi->matrix[0][1] + t0 * tmi->matrix[1][1] + tmi->translate[1];
			break;

		case TMOD_TURBULENT: {
			float now = tmi->wave.phase + s_shaderTime * tmi->wave.frequency;
			s += s_sinTable[ (int)( ( ( worldPos[0] + worldPos[2] ) * ( 1.0f / 128.0f ) * 0.125f + now ) * FUNCTABLE_SIZE ) & FUNCTABLE_MASK ] * tmi->wave.amplitude;
			t += s_sinTable[ (int)( ( worldPos[1] * ( 1.0f / 128.0f ) * 0.125f + now ) * FUNCTABLE_SIZE ) & FUNCTABLE_MASK ] * tmi->wave.amplitude;
			break;
		}

		case TMOD_SCROLL: {
			float ss = tmi->scroll[0] * s_shaderTime;
			float tt = tmi->scroll[1] * s_shaderTime;
			ss -= floorf( ss );
			tt -= floorf( tt );
			s += ss; t += tt;
			break;
		}

		case TMOD_SCALE:
			s *= tmi->scale[0]; t *= tmi->scale[1];
			break;

		case TMOD_STRETCH: {
			float p = 1.0f / EvalWaveForm( &tmi->wave );
			s0 = s; t0 = t;
			s = s0 * p + ( 0.5f - 0.5f * p );
			t = t0 * p + ( 0.5f - 0.5f * p );
			break;
		}

		case TMOD_ROTATE: {
			float degs = -tmi->rotateSpeed * s_shaderTime;
			int index = (int)( degs * ( FUNCTABLE_SIZE / 360.0f ) );
			float sinValue = s_sinTable[ index & FUNCTABLE_MASK ];
			float cosValue = s_sinTable[ ( index + FUNCTABLE_SIZE / 4 ) & FUNCTABLE_MASK ];
			s0 = s; t0 = t;
			s = s0 * cosValue + t0 * ( -sinValue ) + ( 0.5f - 0.5f * cosValue + 0.5f * sinValue );
			t = s0 * sinValue + t0 * cosValue + ( 0.5f - 0.5f * sinValue - 0.5f * cosValue );
			break;
		}
		}
	}

	outST[0] = s; outST[1] = t;
}

void R_CalcEnvironmentTexCoord( const float normal[3], const float viewerOrigin[3], const float pos[3], float outST[2] ) {
	vec3_t viewer, reflected;
	float d;

	VectorSubtract( viewerOrigin, pos, viewer );
	VectorNormalize( viewer );

	d = DotProduct( normal, viewer );

	reflected[0] = normal[0] * 2.0f * d - viewer[0];
	reflected[1] = normal[1] * 2.0f * d - viewer[1];
	reflected[2] = normal[2] * 2.0f * d - viewer[2];

	outST[0] = 0.5f + reflected[1] * 0.5f;
	outST[1] = 0.5f - reflected[2] * 0.5f;
}

void R_DeformPosition( const shader_t *shader, const float basePos[3], const float normal[3], float texS,
						const float fireRiseDir[3], const deformShadowCtx_t *shadowCtx, float outPos[3] ) {
	int i;

	outPos[0] = basePos[0]; outPos[1] = basePos[1]; outPos[2] = basePos[2];

	for ( i = 0; i < shader->numDeforms; i++ ) {
		const deformStage_t *ds = &shader->deforms[i];

		switch ( ds->deformation ) {
		case DEFORM_MOVE: {
			float scale = EvalWaveForm( &ds->deformationWave );
			outPos[0] += ds->moveVector[0] * scale;
			outPos[1] += ds->moveVector[1] * scale;
			outPos[2] += ds->moveVector[2] * scale;
			break;
		}

		case DEFORM_WAVE: {
			float scale;

			if ( ds->deformationWave.frequency < 0.0f ) {
				waveForm_t wf;
				float off, dot;

				if ( !normal || !fireRiseDir ) break;

				wf = ds->deformationWave;
				wf.frequency = -wf.frequency;
				off = ( outPos[0] + outPos[1] + outPos[2] ) * ds->deformationSpread;
				wf.phase += off;
				scale = EvalWaveForm( &wf );

				dot = DotProduct( normal, fireRiseDir );
				if ( dot * scale > 0.0f ) {
					outPos[0] += fireRiseDir[0] * dot * scale;
					outPos[1] += fireRiseDir[1] * dot * scale;
					outPos[2] += fireRiseDir[2] * dot * scale;
				}
				break;
			}

			if ( !normal ) break;
			if ( ds->deformationWave.frequency == 0.0f ) {
				scale = EvalWaveForm( &ds->deformationWave );
			} else {
				waveForm_t wf = ds->deformationWave;
				wf.phase += ( outPos[0] + outPos[1] + outPos[2] ) * ds->deformationSpread;
				scale = EvalWaveForm( &wf );
			}
			outPos[0] += normal[0] * scale;
			outPos[1] += normal[1] * scale;
			outPos[2] += normal[2] * scale;
			break;
		}

		case DEFORM_BULGE: {
			// Matches code/renderer's RB_CalcBulgeVertexes: a traveling ripple along S, keyed off time.
			float now, scale;
			int64_t off;
			if ( !normal ) break;
			now = s_shaderTime * ds->bulgeSpeed;
			off = (int64_t)( ( (float)FUNCTABLE_SIZE / ( (float)M_PI * 2.0f ) ) * ( texS * ds->bulgeWidth + now ) );
			scale = s_sinTable[ off & FUNCTABLE_MASK ] * ds->bulgeHeight;
			outPos[0] += normal[0] * scale;
			outPos[1] += normal[1] * scale;
			outPos[2] += normal[2] * scale;
			break;
		}

		case DEFORM_PROJECTION_SHADOW: {
			vec3_t lightDir, light;
			float d, h;

			if ( !shadowCtx || !shadowCtx->groundNormal || !shadowCtx->lightDirLocal ) {
				break;
			}

			VectorCopy( shadowCtx->lightDirLocal, lightDir );
			d = DotProduct( lightDir, shadowCtx->groundNormal );
			if ( d < 0.5f ) {
				VectorMA( lightDir, 0.5f - d, shadowCtx->groundNormal, lightDir );
				d = DotProduct( lightDir, shadowCtx->groundNormal );
			}
			d = 1.0f / d;
			VectorScale( lightDir, d, light );

			h = DotProduct( outPos, shadowCtx->groundNormal ) + shadowCtx->groundDist;
			outPos[0] -= light[0] * h;
			outPos[1] -= light[1] * h;
			outPos[2] -= light[2] * h;
			break;
		}

		case DEFORM_AUTOSPRITE:
		case DEFORM_AUTOSPRITE2:
			break;

		case DEFORM_TEXT:
			break;

		default:
			break;
		}
	}
}

void R_DeformNormal( const shader_t *shader, const float basePos[3], float normal[3] ) {
	int i;

	for ( i = 0; i < shader->numDeforms; i++ ) {
		const deformStage_t *ds = &shader->deforms[i];
		float scale;

		if ( ds->deformation != DEFORM_NORMALS ) {
			continue;
		}

		scale = 0.98f;
		scale = R_NoiseGet4f( basePos[0] * scale, basePos[1] * scale, basePos[2] * scale,
							   s_shaderTime * ds->deformationWave.frequency );
		normal[0] += ds->deformationWave.amplitude * scale;

		scale = 0.98f;
		scale = R_NoiseGet4f( 100.0f + basePos[0] * scale, basePos[1] * scale, basePos[2] * scale,
							   s_shaderTime * ds->deformationWave.frequency );
		normal[1] += ds->deformationWave.amplitude * scale;

		scale = 0.98f;
		scale = R_NoiseGet4f( 200.0f + basePos[0] * scale, basePos[1] * scale, basePos[2] * scale,
							   s_shaderTime * ds->deformationWave.frequency );
		normal[2] += ds->deformationWave.amplitude * scale;

		VectorNormalize( normal );
	}
}

void R_AutospriteDeform( const float viewLeft[3], const float viewUp[3], qboolean isMirror, int numVerts, float positions[][3], float outST[][2] ) {
	int i;

	for ( i = 0; i + 3 < numVerts; i += 4 ) {
		vec3_t mid, delta, left, up;
		float radius;

		mid[0] = 0.25f * ( positions[i][0] + positions[i + 1][0] + positions[i + 2][0] + positions[i + 3][0] );
		mid[1] = 0.25f * ( positions[i][1] + positions[i + 1][1] + positions[i + 2][1] + positions[i + 3][1] );
		mid[2] = 0.25f * ( positions[i][2] + positions[i + 1][2] + positions[i + 2][2] + positions[i + 3][2] );

		VectorSubtract( positions[i], mid, delta );
		radius = VectorLength( delta ) * 0.707f;

		VectorScale( viewLeft, radius, left );
		VectorScale( viewUp, radius, up );
		if ( isMirror ) {
			VectorSubtract( vec3_origin, left, left );
		}

		positions[i + 0][0] = mid[0] + left[0] + up[0];
		positions[i + 0][1] = mid[1] + left[1] + up[1];
		positions[i + 0][2] = mid[2] + left[2] + up[2];

		positions[i + 1][0] = mid[0] - left[0] + up[0];
		positions[i + 1][1] = mid[1] - left[1] + up[1];
		positions[i + 1][2] = mid[2] - left[2] + up[2];

		positions[i + 2][0] = mid[0] - left[0] - up[0];
		positions[i + 2][1] = mid[1] - left[1] - up[1];
		positions[i + 2][2] = mid[2] - left[2] - up[2];

		positions[i + 3][0] = mid[0] + left[0] - up[0];
		positions[i + 3][1] = mid[1] + left[1] - up[1];
		positions[i + 3][2] = mid[2] + left[2] - up[2];

		if ( outST ) {
			outST[i + 0][0] = 0.0f; outST[i + 0][1] = 0.0f;
			outST[i + 1][0] = 1.0f; outST[i + 1][1] = 0.0f;
			outST[i + 2][0] = 1.0f; outST[i + 2][1] = 1.0f;
			outST[i + 3][0] = 0.0f; outST[i + 3][1] = 1.0f;
		}
	}
}

void R_Autosprite2Deform( const float viewForward[3], int numVerts, float positions[][3] ) {
	static const int edgeVerts[6][2] = { { 0, 1 }, { 0, 2 }, { 0, 3 }, { 1, 2 }, { 1, 3 }, { 2, 3 } };
	static const int quadIndexes[6] = { 0, 1, 2, 0, 2, 3 };
	int i, j, k;

	for ( i = 0; i + 3 < numVerts; i += 4 ) {
		float *xyz = positions[i];
		float lengths[2];
		int nums[2];
		vec3_t mid[2];
		vec3_t major, minor;
		float *v1, *v2;

		nums[0] = nums[1] = 0;
		lengths[0] = lengths[1] = 999999.0f;

		for ( j = 0; j < 6; j++ ) {
			vec3_t temp;
			float l;

			v1 = xyz + 3 * edgeVerts[j][0];
			v2 = xyz + 3 * edgeVerts[j][1];
			VectorSubtract( v1, v2, temp );

			l = DotProduct( temp, temp );
			if ( l < lengths[0] ) {
				nums[1] = nums[0]; lengths[1] = lengths[0];
				nums[0] = j; lengths[0] = l;
			} else if ( l < lengths[1] ) {
				nums[1] = j; lengths[1] = l;
			}
		}

		for ( j = 0; j < 2; j++ ) {
			v1 = xyz + 3 * edgeVerts[nums[j]][0];
			v2 = xyz + 3 * edgeVerts[nums[j]][1];
			mid[j][0] = 0.5f * ( v1[0] + v2[0] );
			mid[j][1] = 0.5f * ( v1[1] + v2[1] );
			mid[j][2] = 0.5f * ( v1[2] + v2[2] );
		}

		VectorSubtract( mid[1], mid[0], major );
		CrossProduct( major, viewForward, minor );
		VectorNormalize( minor );

		for ( j = 0; j < 2; j++ ) {
			float l;

			v1 = xyz + 3 * edgeVerts[nums[j]][0];
			v2 = xyz + 3 * edgeVerts[nums[j]][1];
			l = 0.5f * sqrtf( lengths[j] );

			for ( k = 0; k < 5; k++ ) {
				if ( quadIndexes[k] == edgeVerts[nums[j]][0] && quadIndexes[k + 1] == edgeVerts[nums[j]][1] ) {
					break;
				}
			}

			if ( k == 5 ) {
				VectorMA( mid[j], l, minor, v1 );
				VectorMA( mid[j], -l, minor, v2 );
			} else {
				VectorMA( mid[j], -l, minor, v1 );
				VectorMA( mid[j], l, minor, v2 );
			}
		}
	}
}
