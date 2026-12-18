// tr_shader.c -- trimmed shader-script parser, see tr_shader.h.

#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>

#include "tr_local.h"
#include "tr_shader.h"
#include "tr_bsp.h"
#include "tr_fog.h"
#include "glConfig.h"

static shader_t shaders[MAX_SHADERS];
static int numShaders;
static cvar_t *r_detailTextures;

#define SHADER_HASH_SIZE 16384
static int shaderHashTable[SHADER_HASH_SIZE];

static long ShaderHashValue( const char *name ) {
	long hash = 0;
	int i = 0;
	while ( name[i] != '\0' ) {
		char letter = (char)tolower( (unsigned char)name[i] );
		if ( letter == '\\' ) {
			letter = '/';
		}
		hash += (long)letter * ( i + 119 );
		i++;
	}
	return hash & ( SHADER_HASH_SIZE - 1 );
}

static void InsertShaderHash( int index ) {
	long hash = ShaderHashValue( shaders[index].name );
	while ( shaderHashTable[hash] != -1 ) {
		hash = ( hash + 1 ) & ( SHADER_HASH_SIZE - 1 );
	}
	shaderHashTable[hash] = index;
}

// Indexes every top-level "name { ... }" block's position; a shader is only parsed (and its image loaded) on first use.
#define MAX_SHADER_INDEX 32768
typedef struct {
	char name[MAX_QPATH];
	char *textAfterBrace;
} shaderIndexEntry_t;

static shaderIndexEntry_t shaderIndex[MAX_SHADER_INDEX];
static int numShaderIndex;

#define MAX_SHADER_FILES 512
static void *loadedShaderFiles[MAX_SHADER_FILES];
static int numLoadedShaderFiles;

static VkBlendFactor NameToBlendFactor( const char *name, qboolean isSrc ) {
	if ( !Q_stricmp( name, "GL_ONE" ) ) return VK_BLEND_FACTOR_ONE;
	if ( !Q_stricmp( name, "GL_ZERO" ) ) return VK_BLEND_FACTOR_ZERO;
	if ( !Q_stricmp( name, "GL_SRC_ALPHA" ) ) return VK_BLEND_FACTOR_SRC_ALPHA;
	if ( !Q_stricmp( name, "GL_ONE_MINUS_SRC_ALPHA" ) ) return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	if ( !Q_stricmp( name, "GL_SRC_COLOR" ) ) return VK_BLEND_FACTOR_SRC_COLOR;
	if ( !Q_stricmp( name, "GL_ONE_MINUS_SRC_COLOR" ) ) return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
	if ( !Q_stricmp( name, "GL_DST_COLOR" ) ) return VK_BLEND_FACTOR_DST_COLOR;
	if ( !Q_stricmp( name, "GL_ONE_MINUS_DST_COLOR" ) ) return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
	if ( !Q_stricmp( name, "GL_DST_ALPHA" ) ) return VK_BLEND_FACTOR_DST_ALPHA;
	if ( !Q_stricmp( name, "GL_ONE_MINUS_DST_ALPHA" ) ) return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
	if ( !Q_stricmp( name, "GL_SRC_ALPHA_SATURATE" ) ) return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
	return isSrc ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO;
}

// Matches single_texture.frag's alpha_test_func encoding.
static int NameToAlphaTestFunc( const char *name ) {
	if ( !Q_stricmp( name, "GT0" ) ) return 1;
	if ( !Q_stricmp( name, "LT128" ) ) return 2;
	if ( !Q_stricmp( name, "GE128" ) ) return 3;
	return 0;
}

static genFunc_t NameToGenFunc( const char *name ) {
	if ( !Q_stricmp( name, "sin" ) ) return GF_SIN;
	if ( !Q_stricmp( name, "square" ) ) return GF_SQUARE;
	if ( !Q_stricmp( name, "triangle" ) ) return GF_TRIANGLE;
	if ( !Q_stricmp( name, "sawtooth" ) ) return GF_SAWTOOTH;
	if ( !Q_stricmp( name, "inversesawtooth" ) ) return GF_INVERSE_SAWTOOTH;
	if ( !Q_stricmp( name, "noise" ) ) return GF_NOISE;
	return GF_NONE;
}

// func base amplitude phase frequency
static void ParseWaveForm( char **text, waveForm_t *wave ) {
	wave->func = NameToGenFunc( COM_ParseExt( text, qfalse ) );
	wave->base = (float)atof( COM_ParseExt( text, qfalse ) );
	wave->amplitude = (float)atof( COM_ParseExt( text, qfalse ) );
	wave->phase = (float)atof( COM_ParseExt( text, qfalse ) );
	wave->frequency = (float)atof( COM_ParseExt( text, qfalse ) );
}

// tcMod turb|scale|scroll|stretch|transform|rotate|entityTranslate <...>; appends to stage->texMods.
static void ParseTexMod( char **text, shaderStage_t *stage ) {
	char *token;
	texModInfo_t *tmi;

	if ( stage->numTexMods >= TR_MAX_TEXMODS ) {
		ri.Printf( PRINT_WARNING, "WARNING: too many tcMod stages\n" );
		SkipRestOfLine( text );
		return;
	}
	tmi = &stage->texMods[stage->numTexMods];

	token = COM_ParseExt( text, qfalse );
	if ( !Q_stricmp( token, "turb" ) ) {
		tmi->wave.base = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->wave.amplitude = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->wave.phase = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->wave.frequency = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->type = TMOD_TURBULENT;
	} else if ( !Q_stricmp( token, "scale" ) ) {
		tmi->scale[0] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->scale[1] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->type = TMOD_SCALE;
	} else if ( !Q_stricmp( token, "scroll" ) ) {
		tmi->scroll[0] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->scroll[1] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->type = TMOD_SCROLL;
	} else if ( !Q_stricmp( token, "stretch" ) ) {
		tmi->wave.func = NameToGenFunc( COM_ParseExt( text, qfalse ) );
		tmi->wave.base = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->wave.amplitude = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->wave.phase = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->wave.frequency = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->type = TMOD_STRETCH;
	} else if ( !Q_stricmp( token, "transform" ) ) {
		tmi->matrix[0][0] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->matrix[0][1] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->matrix[1][0] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->matrix[1][1] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->translate[0] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->translate[1] = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->type = TMOD_TRANSFORM;
	} else if ( !Q_stricmp( token, "rotate" ) ) {
		tmi->rotateSpeed = (float)atof( COM_ParseExt( text, qfalse ) );
		tmi->type = TMOD_ROTATE;
	} else if ( !Q_stricmp( token, "entitytranslate" ) ) {
		tmi->type = TMOD_ENTITY_TRANSLATE;
	} else {
		ri.Printf( PRINT_WARNING, "WARNING: unknown tcMod '%s'\n", token );
		SkipRestOfLine( text );
		return;
	}
	stage->numTexMods++;
	SkipRestOfLine( text );
}

static void ParseStage( shaderStage_t *stage, char **text ) {
	char *token;
	char imageName[MAX_QPATH];
	char animImageNames[MAX_IMAGE_ANIMATIONS][MAX_QPATH];
	int numAnimImageNames = 0;
	float animFrequency = 0.0f;
	qboolean hasBlend = qfalse;
	VkBlendFactor srcBlend = VK_BLEND_FACTOR_ONE;
	VkBlendFactor dstBlend = VK_BLEND_FACTOR_ZERO;
	int alphaTestFunc = 0;
	qboolean depthWriteExplicit = qfalse;
	depthFunc_t depthFunc = DFUNC_DEFAULT;
	qboolean noDepthTest = qfalse;
	colorGen_t rgbGen = CGEN_IDENTITY_LIGHTING;
	qboolean rgbGenExplicit = qfalse;
	waveForm_t rgbWave;
	alphaGen_t alphaGen = AGEN_IDENTITY;
	waveForm_t alphaWave;
	byte constantColor[4];
	qboolean isLightmapStage = qfalse;
	qboolean isDetailStage = qfalse;
	qboolean isWhiteImageStage = qfalse;
	qboolean clampToEdge = qfalse;
	qboolean isFogged = qtrue;
	glconfig_t config;
	qboolean compressionAvailable;

	R_GetGlConfig( &config );
	compressionAvailable = ( config.textureCompression != TC_NONE );

	imageName[0] = '\0';
	memset( &rgbWave, 0, sizeof( rgbWave ) );
	memset( &alphaWave, 0, sizeof( alphaWave ) );
	memset( constantColor, 0, sizeof( constantColor ) );
	memset( stage, 0, sizeof( *stage ) ); // numTexMods must start at 0 -- ParseTexMod writes stage->texMods directly as it parses

	while ( 1 ) {
		token = COM_ParseExt( text, qtrue );
		if ( !token[0] ) {
			ri.Printf( PRINT_WARNING, "WARNING: no concluding '}' in shader stage\n" );
			break;
		}
		if ( token[0] == '}' ) {
			break;
		}

		if ( !Q_stricmp( token, "mapcomp" ) ) {
			if ( compressionAvailable ) {
				token = "map";
			} else {
				COM_ParseExt( text, qfalse );
				SkipRestOfLine( text );
				continue;
			}
		} else if ( !Q_stricmp( token, "mapnocomp" ) ) {
			if ( !compressionAvailable ) {
				token = "map";
			} else {
				COM_ParseExt( text, qfalse );
				SkipRestOfLine( text );
				continue;
			}
		} else if ( !Q_stricmp( token, "animmapcomp" ) ) {
			if ( compressionAvailable ) {
				token = "animmap";
			} else {
				while ( token[0] ) {
					token = COM_ParseExt( text, qfalse );
				}
				continue;
			}
		} else if ( !Q_stricmp( token, "animmapnocomp" ) ) {
			if ( !compressionAvailable ) {
				token = "animmap";
			} else {
				while ( token[0] ) {
					token = COM_ParseExt( text, qfalse );
				}
				continue;
			}
		}

		if ( !Q_stricmp( token, "map" ) || !Q_stricmp( token, "clampmap" ) ) {
			qboolean isClampMap = !Q_stricmp( token, "clampmap" );

			token = COM_ParseExt( text, qfalse );
			if ( !Q_stricmp( token, "$lightmap" ) ) {
				isLightmapStage = qtrue;
			} else if ( !Q_stricmp( token, "$whiteimage" ) || !Q_stricmp( token, "*white" ) ) {
				isWhiteImageStage = qtrue;
			} else {
				Q_strncpyz( imageName, token, sizeof( imageName ) );
				clampToEdge = isClampMap;
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "animmap" ) ) {
			// animmap <frequency> <image1> <image2> ...
			token = COM_ParseExt( text, qfalse );
			animFrequency = (float)atof( token );
			numAnimImageNames = 0;
			while ( 1 ) {
				token = COM_ParseExt( text, qfalse );
				if ( !token[0] ) {
					break;
				}
				if ( numAnimImageNames < MAX_IMAGE_ANIMATIONS ) {
					Q_strncpyz( animImageNames[numAnimImageNames], token, sizeof( animImageNames[0] ) );
					numAnimImageNames++;
				}
			}
			if ( numAnimImageNames > 0 ) {
				Q_strncpyz( imageName, animImageNames[0], sizeof( imageName ) );
			}
		} else if ( !Q_stricmp( token, "blendfunc" ) ) {
			token = COM_ParseExt( text, qfalse );
			hasBlend = qtrue;
			if ( !Q_stricmp( token, "add" ) ) {
				srcBlend = VK_BLEND_FACTOR_ONE;
				dstBlend = VK_BLEND_FACTOR_ONE;
			} else if ( !Q_stricmp( token, "blend" ) ) {
				srcBlend = VK_BLEND_FACTOR_SRC_ALPHA;
				dstBlend = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			} else if ( !Q_stricmp( token, "filter" ) ) {
				srcBlend = VK_BLEND_FACTOR_DST_COLOR;
				dstBlend = VK_BLEND_FACTOR_ZERO;
			} else {
				srcBlend = NameToBlendFactor( token, qtrue );
				token = COM_ParseExt( text, qfalse );
				dstBlend = NameToBlendFactor( token, qfalse );
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "alphaFunc" ) ) {
			token = COM_ParseExt( text, qfalse );
			alphaTestFunc = NameToAlphaTestFunc( token );
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "rgbGen" ) ) {
			token = COM_ParseExt( text, qfalse );
			rgbGenExplicit = qtrue;
			if ( !Q_stricmp( token, "wave" ) ) {
				ParseWaveForm( text, &rgbWave );
				rgbGen = CGEN_WAVEFORM;
			} else if ( !Q_stricmp( token, "const" ) ) {
				constantColor[0] = (byte)( 255 * atof( COM_ParseExt( text, qfalse ) ) );
				constantColor[1] = (byte)( 255 * atof( COM_ParseExt( text, qfalse ) ) );
				constantColor[2] = (byte)( 255 * atof( COM_ParseExt( text, qfalse ) ) );
				rgbGen = CGEN_CONST;
			} else if ( !Q_stricmp( token, "identity" ) ) {
				rgbGen = CGEN_IDENTITY;
			} else if ( !Q_stricmp( token, "identitylighting" ) ) {
				rgbGen = CGEN_IDENTITY_LIGHTING;
			} else if ( !Q_stricmp( token, "entity" ) ) {
				rgbGen = CGEN_ENTITY;
			} else if ( !Q_stricmp( token, "oneminusentity" ) ) {
				rgbGen = CGEN_ONE_MINUS_ENTITY;
			} else if ( !Q_stricmp( token, "vertex" ) ) {
				rgbGen = CGEN_VERTEX;
				if ( alphaGen == AGEN_IDENTITY ) {
					alphaGen = AGEN_VERTEX;
				}
			} else if ( !Q_stricmp( token, "exactvertex" ) ) {
				rgbGen = CGEN_EXACT_VERTEX;
			} else if ( !Q_stricmp( token, "lightingdiffuse" ) ) {
				rgbGen = CGEN_LIGHTING_DIFFUSE;
			} else if ( !Q_stricmp( token, "oneminusvertex" ) ) {
				rgbGen = CGEN_ONE_MINUS_VERTEX;
			} else {
				ri.Printf( PRINT_WARNING, "WARNING: unknown rgbGen '%s'\n", token );
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "alphaGen" ) ) {
			token = COM_ParseExt( text, qfalse );
			if ( !Q_stricmp( token, "wave" ) ) {
				ParseWaveForm( text, &alphaWave );
				alphaGen = AGEN_WAVEFORM;
			} else if ( !Q_stricmp( token, "const" ) ) {
				constantColor[3] = (byte)( 255 * atof( COM_ParseExt( text, qfalse ) ) );
				alphaGen = AGEN_CONST;
			} else if ( !Q_stricmp( token, "identity" ) ) {
				alphaGen = AGEN_IDENTITY;
			} else if ( !Q_stricmp( token, "entity" ) ) {
				alphaGen = AGEN_ENTITY;
			} else if ( !Q_stricmp( token, "oneminusentity" ) ) {
				alphaGen = AGEN_ONE_MINUS_ENTITY;
			} else if ( !Q_stricmp( token, "vertex" ) ) {
				alphaGen = AGEN_VERTEX;
			} else if ( !Q_stricmp( token, "lightingspecular" ) ) {
				alphaGen = AGEN_LIGHTING_SPECULAR;
			} else if ( !Q_stricmp( token, "oneminusvertex" ) ) {
				alphaGen = AGEN_ONE_MINUS_VERTEX;
			} else if ( !Q_stricmp( token, "portal" ) ) {
				alphaGen = AGEN_PORTAL;
				COM_ParseExt( text, qfalse ); // range value -- not wired, see the shader-level "portal" keyword (tr_portal.c) for the actual trigger
			} else if ( !Q_stricmp( token, "normalzfade" ) ) {
				alphaGen = AGEN_NORMALZFADE;
				token = COM_ParseExt( text, qfalse );
				constantColor[3] = token[0] ? (byte)( 255 * atof( token ) ) : 255;
				token = COM_ParseExt( text, qfalse );
				if ( token[0] ) {
					stage->zFadeBounds[0] = (float)atof( token );
					stage->zFadeBounds[1] = (float)atof( COM_ParseExt( text, qfalse ) );
				} else {
					stage->zFadeBounds[0] = -1.0f;
					stage->zFadeBounds[1] = 1.0f;
				}
			} else {
				ri.Printf( PRINT_WARNING, "WARNING: unknown alphaGen '%s'\n", token );
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "tcMod" ) ) {
			ParseTexMod( text, stage );
		} else if ( !Q_stricmp( token, "tcGen" ) ) {
			token = COM_ParseExt( text, qfalse );
			if ( !Q_stricmp( token, "environment" ) ) {
				stage->tcGen = TCGEN_ENVIRONMENT;
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "depthwrite" ) ) {
			depthWriteExplicit = qtrue;
		} else if ( !Q_stricmp( token, "depthfunc" ) ) {
			token = COM_ParseExt( text, qfalse );
			if ( !token[0] ) {
				ri.Printf( PRINT_WARNING, "WARNING: missing parameter for 'depthfunc' keyword\n" );
			} else if ( !Q_stricmp( token, "lequal" ) ) {
				depthFunc = DFUNC_DEFAULT;
			} else if ( !Q_stricmp( token, "equal" ) ) {
				depthFunc = DFUNC_EQUAL;
			} else if ( !Q_stricmp( token, "greater" ) ) {
				depthFunc = DFUNC_GREATER;
			} else if ( !Q_stricmp( token, "always" ) ) {
				depthFunc = DFUNC_ALWAYS;
			} else {
				ri.Printf( PRINT_WARNING, "WARNING: unknown depthfunc '%s'\n", token );
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "nodepthtest" ) ) {
			depthFunc = DFUNC_ALWAYS;
			noDepthTest = qtrue;
		} else if ( !Q_stricmp( token, "detail" ) ) {
			isDetailStage = qtrue;
		} else if ( !Q_stricmp( token, "fog" ) ) {
			token = COM_ParseExt( text, qfalse );
			isFogged = Q_stricmp( token, "off" ) ? qtrue : qfalse;
			SkipRestOfLine( text );
		} else {
			// other unhandled keywords -- parsed-and-discarded.
			SkipRestOfLine( text );
		}
	}

	if ( srcBlend == VK_BLEND_FACTOR_ONE && dstBlend == VK_BLEND_FACTOR_ZERO ) {
		hasBlend = qfalse;
	}
	if ( noDepthTest ) {
		depthFunc = DFUNC_ALWAYS;
	}

	stage->blendEnabled = hasBlend;
	stage->srcBlend = srcBlend;
	stage->dstBlend = dstBlend;
	stage->alphaTestFunc = alphaTestFunc;
	stage->depthFunc = depthFunc;
	stage->isLightmap = isLightmapStage;
	stage->isDetail = isDetailStage;
	stage->isFogged = isFogged;

	stage->depthWrite = depthWriteExplicit || ( !hasBlend && !noDepthTest );

	// If rgbGen wasn't given explicitly, default depends on blend (matches code/renderer's ParseStage).
	if ( !rgbGenExplicit ) {
		rgbGen = ( !hasBlend || srcBlend == VK_BLEND_FACTOR_ONE || srcBlend == VK_BLEND_FACTOR_SRC_ALPHA ) ?
			CGEN_IDENTITY_LIGHTING : CGEN_IDENTITY;
	}
	if ( alphaGen == AGEN_IDENTITY && ( rgbGen == CGEN_IDENTITY || rgbGen == CGEN_LIGHTING_DIFFUSE ) ) {
		alphaGen = AGEN_SKIP;
	}
	stage->rgbGen = rgbGen;
	stage->rgbWave = rgbWave;
	stage->alphaGen = alphaGen;
	stage->alphaWave = alphaWave;
	memcpy( stage->constantColor, constantColor, 4 );

	if ( isWhiteImageStage ) {
		stage->image = R_GetWhiteImage();
	} else {
		stage->image = imageName[0] ? R_FindImageFile( imageName, clampToEdge ? IMGFLAG_CLAMPTOEDGE : IMGFLAG_NONE ) : NULL;
		if ( !stage->image ) {
			stage->image = R_GetDefaultImage();
		}
	}

	if ( numAnimImageNames > 0 ) {
		int i;
		stage->animImages[0] = stage->image; // already resolved above, and R_FindImageFile caches by name anyway
		for ( i = 1; i < numAnimImageNames; i++ ) {
			stage->animImages[i] = R_FindImageFile( animImageNames[i], IMGFLAG_NONE );
			if ( !stage->animImages[i] ) {
				stage->animImages[i] = R_GetDefaultImage();
			}
		}
		stage->numAnimImages = numAnimImageNames;
		stage->animFrequency = animFrequency;
	}
}

static void ParseSkyParms( shader_t *shader, char **text ) {
	static const char *suf[6] = { "rt", "lf", "bk", "ft", "up", "dn" };
	char pathBase[MAX_QPATH];
	char *token;
	int i;

	token = COM_ParseExt( text, qfalse ); // outerbox
	if ( token[0] && Q_stricmp( token, "-" ) ) {
		Q_strncpyz( pathBase, token, sizeof( pathBase ) );
		for ( i = 0; i < 6; i++ ) {
			char facePath[MAX_QPATH];
			Com_sprintf( facePath, sizeof( facePath ), "%s_%s", pathBase, suf[i] );
			shader->skyOuterBox[i] = R_FindImageFile( facePath, IMGFLAG_CLAMPTOEDGE );
			if ( !shader->skyOuterBox[i] ) {
				shader->skyOuterBox[i] = R_GetDefaultImage();
			}
		}
	}
	
	shader->isSky = qtrue;

	token = COM_ParseExt( text, qfalse ); // cloudheight
	if ( token[0] && Q_stricmp( token, "-" ) ) {
		shader->skyCloudHeight = (float)atof( token );
	}

	SkipRestOfLine( text ); // innerbox
}

// deformVertexes wave|normal|bulge|move|autosprite|autosprite2|projectionShadow|text[0-7]; appends to shader->deforms.
static void ParseDeform( shader_t *shader, char **text ) {
	char *token;
	deformStage_t *ds;

	if ( shader->numDeforms >= MAX_SHADER_DEFORMS ) {
		ri.Printf( PRINT_WARNING, "WARNING: MAX_SHADER_DEFORMS hit in shader '%s'\n", shader->name );
		SkipRestOfLine( text );
		return;
	}
	ds = &shader->deforms[shader->numDeforms];

	token = COM_ParseExt( text, qfalse );
	if ( !Q_stricmp( token, "projectionshadow" ) ) {
		ds->deformation = DEFORM_PROJECTION_SHADOW;
	} else if ( !Q_stricmp( token, "autosprite" ) ) {
		ds->deformation = DEFORM_AUTOSPRITE;
	} else if ( !Q_stricmp( token, "autosprite2" ) ) {
		ds->deformation = DEFORM_AUTOSPRITE2;
	} else if ( !Q_stricmpn( token, "text", 4 ) ) {
		ds->deformation = DEFORM_TEXT;
	} else if ( !Q_stricmp( token, "bulge" ) ) {
		ds->bulgeWidth = (float)atof( COM_ParseExt( text, qfalse ) );
		ds->bulgeHeight = (float)atof( COM_ParseExt( text, qfalse ) );
		ds->bulgeSpeed = (float)atof( COM_ParseExt( text, qfalse ) );
		ds->deformation = DEFORM_BULGE;
	} else if ( !Q_stricmp( token, "wave" ) ) {
		float div = (float)atof( COM_ParseExt( text, qfalse ) );
		ds->deformationSpread = ( div != 0.0f ) ? 1.0f / div : 100.0f;
		ParseWaveForm( text, &ds->deformationWave );
		ds->deformation = DEFORM_WAVE;
	} else if ( !Q_stricmp( token, "normal" ) ) {
		ds->deformationWave.amplitude = (float)atof( COM_ParseExt( text, qfalse ) );
		ds->deformationWave.frequency = (float)atof( COM_ParseExt( text, qfalse ) );
		ds->deformation = DEFORM_NORMALS;
	} else if ( !Q_stricmp( token, "move" ) ) {
		int i;
		for ( i = 0; i < 3; i++ ) {
			ds->moveVector[i] = (float)atof( COM_ParseExt( text, qfalse ) );
		}
		ParseWaveForm( text, &ds->deformationWave );
		ds->deformation = DEFORM_MOVE;
	} else {
		ri.Printf( PRINT_WARNING, "WARNING: unknown deformVertexes '%s' in shader '%s'\n", token, shader->name );
		SkipRestOfLine( text );
		return;
	}
	shader->numDeforms++;
	SkipRestOfLine( text );
}

typedef struct {
	const char *name;
	int surfaceFlags;
	int contents;
} infoParm_t;

static const infoParm_t infoParms[] = {
	{ "clipmissile", 0, CONTENTS_MISSILECLIP },
	{ "ai_nosight", 0, CONTENTS_AI_NOSIGHT },
	{ "clipshot", 0, CONTENTS_CLIPSHOT },
	{ "water", 0, CONTENTS_WATER },
	{ "slag", 0, CONTENTS_SLIME },
	{ "lava", 0, CONTENTS_LAVA },
	{ "playerclip", 0, CONTENTS_PLAYERCLIP },
	{ "monsterclip", 0, CONTENTS_MONSTERCLIP },
	{ "nodrop", 0, CONTENTS_NODROP },
	{ "nonsolid", SURF_NONSOLID, 0 },
	{ "origin", 0, CONTENTS_ORIGIN },
	{ "trans", 0, CONTENTS_TRANSLUCENT },
	{ "detail", 0, CONTENTS_DETAIL },
	{ "structural", 0, CONTENTS_STRUCTURAL },
	{ "areaportal", 0, CONTENTS_AREAPORTAL },
	{ "clusterportal", 0, CONTENTS_CLUSTERPORTAL },
	{ "donotenter", 0, CONTENTS_DONOTENTER },
	{ "donotenterlarge", 0, CONTENTS_DONOTENTER_LARGE },
	{ "fog", 0, CONTENTS_FOG },
	{ "playerclip2", 0, CONTENTS_PLAYERCLIP2 },
	{ "friendlyclip", 0, CONTENTS_FRIENDLYCLIP },
	{ "sky", SURF_SKY, 0 },
	{ "lightfilter", SURF_LIGHTFILTER, 0 },
	{ "alphashadow", SURF_ALPHASHADOW, 0 },
	{ "hint", SURF_HINT, 0 },
	{ "slick", SURF_SLICK, 0 },
	{ "noimpact", SURF_NOIMPACT, 0 },
	{ "nomarks", SURF_NOMARKS, 0 },
	{ "ladder", SURF_LADDER, 0 },
	{ "nodamage", SURF_NODAMAGE, 0 },
	{ "monsterslick", SURF_MONSTERSLICK, 0 },
	{ "glass", SURF_GLASS, 0 },
	{ "ceramic", SURF_CERAMIC, 0 },
	{ "metal", SURF_METAL, 0 },
	{ "metalsteps", SURF_METAL, 0 },
	{ "nosteps", SURF_NOSTEPS, 0 },
	{ "woodsteps", SURF_WOOD, 0 },
	{ "grasssteps", SURF_GRASS, 0 },
	{ "gravelsteps", SURF_GRAVEL, 0 },
	{ "carpetsteps", SURF_CARPET, 0 },
	{ "snowsteps", SURF_SNOW, 0 },
	{ "roofsteps", SURF_ROOF, 0 },
	{ "rubble", SURF_RUBBLE, 0 },
	{ "nodraw", SURF_NODRAW, 0 },
	{ "pointlight", SURF_POINTLIGHT, 0 },
	{ "nolightmap", SURF_NOLIGHTMAP, 0 },
	{ "nodlight", SURF_NODLIGHT, 0 },
	{ "monsterslicknorth", SURF_MONSLICK_N, 0 },
	{ "monsterslickeast", SURF_MONSLICK_E, 0 },
	{ "monsterslicksouth", SURF_MONSLICK_S, 0 },
	{ "monsterslickwest", SURF_MONSLICK_W, 0 }
};

static void ParseSurfaceParm( shader_t *shader, char **text ) {
	const char *token = COM_ParseExt( text, qfalse );
	int numInfoParms = ARRAY_LEN( infoParms );
	int i;

	for ( i = 0; i < numInfoParms; i++ ) {
		if ( !Q_stricmp( token, infoParms[i].name ) ) {
			shader->surfaceFlags |= infoParms[i].surfaceFlags;
			shader->contentFlags |= infoParms[i].contents;
			break;
		}
	}
}

static int FilterDetailStages( shader_t *shader, int numStages ) {
	int in, out;

	if ( !r_detailTextures || r_detailTextures->integer ) {
		return numStages;
	}

	for ( in = 0, out = 0; in < numStages; in++ ) {
		if ( shader->stages[in].isDetail ) {
			continue;
		}
		if ( out != in ) {
			shader->stages[out] = shader->stages[in];
		}
		out++;
	}
	if ( out < numStages ) {
		memset( &shader->stages[out], 0, (size_t)( numStages - out ) * sizeof( shader->stages[0] ) );
	}
	return out;
}

// qfalse if the shader had no usable stage (e.g. sky/portal-only).
static qboolean ParseShader( const char *name, char **text ) {
	char *token;
	shader_t tempShader;
	shaderStage_t throwaway;
	int rawStageCount = 0;

	memset( &tempShader, 0, sizeof( tempShader ) );
	Q_strncpyz( tempShader.name, name, sizeof( tempShader.name ) );
	tempShader.explicitlyDefined = qtrue;
	tempShader.sort = SS_OPAQUE;

	while ( 1 ) {
		token = COM_ParseExt( text, qtrue );
		if ( !token[0] ) {
			ri.Printf( PRINT_WARNING, "WARNING: no concluding '}' in shader %s\n", name );
			return qfalse;
		}

		if ( token[0] == '}' ) {
			break;
		} else if ( token[0] == '{' ) {
			if ( rawStageCount < MAX_SHADER_STAGES ) {
				ParseStage( &tempShader.stages[rawStageCount], text );
			} else {
				ParseStage( &throwaway, text );
				ri.Printf( PRINT_WARNING, "WARNING: too many stages in shader %s (max is %i)\n", name, MAX_SHADER_STAGES );
			}
			rawStageCount++;
		} else if ( !Q_stricmp( token, "nomipmaps" ) ) {
			tempShader.noMipMaps = qtrue;
		} else if ( !Q_stricmp( token, "nopicmip" ) ) {
			tempShader.noPicMip = qtrue;
		} else if ( !Q_stricmp( token, "cull" ) ) {
			// Default (no keyword) stays CT_FRONT_SIDED.
			token = COM_ParseExt( text, qfalse );
			if ( !Q_stricmp( token, "none" ) || !Q_stricmp( token, "disable" ) || !Q_stricmp( token, "twosided" ) ) {
				tempShader.cullType = CT_TWO_SIDED;
			} else if ( !Q_stricmp( token, "back" ) || !Q_stricmp( token, "backside" ) || !Q_stricmp( token, "backsided" ) ) {
				tempShader.cullType = CT_BACK_SIDED;
			} else if ( token[0] ) {
				ri.Printf( PRINT_WARNING, "WARNING: invalid cull parm '%s' in shader '%s'\n", token, name );
			}
		} else if ( !Q_stricmp( token, "polygonOffset" ) ) {
			tempShader.polygonOffset = qtrue;
		} else if ( !Q_stricmp( token, "surfaceparm" ) ) {
			ParseSurfaceParm( &tempShader, text );
		} else if ( !Q_stricmp( token, "skyparms" ) ) {
			ParseSkyParms( &tempShader, text );
		} else if ( !Q_stricmp( token, "sunshader" ) ) {
			token = COM_ParseExt( text, qfalse );
			if ( token[0] && Q_stricmp( token, name ) ) {
				tr_world.sunShader = RE_RegisterShaderInternal( token, qfalse );
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "q3map_sun" ) || !Q_stricmp( token, "q3map_sunExt" ) ) {
			float angle, elevation;
			int i;

			for ( i = 0; i < 4; i++ ) {
				COM_ParseExt( text, qfalse );
			}
			token = COM_ParseExt( text, qfalse );
			angle = (float)atof( token ) / 180.0f * (float)M_PI;
			token = COM_ParseExt( text, qfalse );
			elevation = (float)atof( token ) / 180.0f * (float)M_PI;

			tr_world.sunDirection[0] = cosf( angle ) * cosf( elevation );
			tr_world.sunDirection[1] = sinf( angle ) * cosf( elevation );
			tr_world.sunDirection[2] = sinf( elevation );

			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "deformVertexes" ) ) {
			ParseDeform( &tempShader, text );
		} else if ( !Q_stricmp( token, "portal" ) ) {
			// Bare "portal" keyword -- shorthand for "sort portal", see tr_portal.c.
			tempShader.isPortal = qtrue;
			if ( tempShader.portalRange <= 0.0f ) {
				tempShader.portalRange = 256.0f;
			}
		} else if ( !Q_stricmp( token, "sort" ) ) {
			token = COM_ParseExt( text, qfalse );
			if ( !token[0] ) {
				ri.Printf( PRINT_WARNING, "WARNING: missing sort parameter\n" );
			} else if ( !Q_stricmp( token, "portal" ) ) {
				tempShader.isPortal = qtrue;
				tempShader.sort = SS_PORTAL;
				if ( tempShader.portalRange <= 0.0f ) {
					tempShader.portalRange = 256.0f;
				}
			} else if ( !Q_stricmp( token, "sky" ) ) {
				tempShader.sort = SS_ENVIRONMENT;
			} else if ( !Q_stricmp( token, "opaque" ) ) {
				tempShader.sort = SS_OPAQUE;
			} else if ( !Q_stricmp( token, "decal" ) ) {
				tempShader.sort = SS_DECAL;
			} else if ( !Q_stricmp( token, "seethrough" ) ) {
				tempShader.sort = SS_SEE_THROUGH;
			} else if ( !Q_stricmp( token, "banner" ) ) {
				tempShader.sort = SS_BANNER;
			} else if ( !Q_stricmp( token, "additive" ) ) {
				tempShader.sort = SS_BLEND1;
			} else if ( !Q_stricmp( token, "nearest" ) ) {
				tempShader.sort = SS_NEAREST;
			} else if ( !Q_stricmp( token, "underwater" ) ) {
				tempShader.sort = SS_UNDERWATER;
			} else {
				tempShader.sort = (float)atof( token );
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "distanceCull" ) ) {
			int di;
			for ( di = 0; di < 3; di++ ) {
				token = COM_ParseExt( text, qfalse );
				if ( !token[0] ) {
					ri.Printf( PRINT_WARNING, "WARNING: missing distanceCull parms in shader '%s'\n", name );
					break;
				}
				tempShader.distanceCull[di] = (float)atof( token );
			}
			if ( tempShader.distanceCull[1] - tempShader.distanceCull[0] > 0.0f ) {
				tempShader.distanceCull[3] = 1.0f / ( tempShader.distanceCull[1] - tempShader.distanceCull[0] );
			} else {
				tempShader.distanceCull[0] = tempShader.distanceCull[1] = tempShader.distanceCull[2] = tempShader.distanceCull[3] = 0.0f;
			}
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "fogvars" ) ) {
			int i;
			token = COM_ParseExt( text, qfalse );
			for ( i = 0; i < 3; i++ ) {
				token = COM_ParseExt( text, qfalse );
				tempShader.fogVarsColor[i] = (float)atof( token );
			}
			token = COM_ParseExt( text, qfalse );
			token = COM_ParseExt( text, qfalse );
			tempShader.fogVarsDensity = (float)atof( token );
			tempShader.hasFogVars = qtrue;
			SkipRestOfLine( text );
		} else if ( !Q_stricmp( token, "fogParms" ) ) {
			int i;
			token = COM_ParseExt( text, qfalse ); // opening '('
			for ( i = 0; i < 3; i++ ) {
				token = COM_ParseExt( text, qfalse );
				tempShader.fogParms.color[i] = (float)atof( token );
			}
			token = COM_ParseExt( text, qfalse ); // closing ')'
			token = COM_ParseExt( text, qfalse );
			tempShader.fogParms.depthForOpaque = (float)atof( token );
			SkipRestOfLine( text ); // old gradient-direction parm, unused since RTCW
		} else if ( !Q_stricmp( token, "nofog" ) ) {
			tempShader.noFog = qtrue;
			SkipRestOfLine( text );
		} else {
			// other unhandled keywords -- parsed-and-discarded.
			SkipRestOfLine( text );
		}
	}

	if ( rawStageCount == 0 && !tempShader.isSky && !( tempShader.contentFlags & CONTENTS_FOG ) ) {
		return qfalse;
	}
	if ( rawStageCount == 0 && tempShader.isSky ) {
		tempShader.stages[0].image = R_GetDefaultImage(); // sky-only shader -- stages[0] is unused but kept non-null
		tempShader.numStages = 1;
	} else {
		tempShader.numStages = ( rawStageCount < MAX_SHADER_STAGES ) ? rawStageCount : MAX_SHADER_STAGES;
	}
	tempShader.numStages = FilterDetailStages( &tempShader, tempShader.numStages );

	if ( numShaders >= MAX_SHADERS ) {
		ri.Printf( PRINT_WARNING, "MAX_SHADERS hit, dropping shader '%s'\n", name );
		return qfalse;
	}

	tempShader.index = numShaders;
	shaders[numShaders] = tempShader;
	InsertShaderHash( numShaders );
	numShaders++;
	return qtrue;
}

// Walks balanced braces to the matching '}', ignoring contents.
static void SkipBracedBlock( char **text ) {
	char *token;
	int depth = 1;

	while ( depth > 0 ) {
		token = COM_ParseExt( text, qtrue );
		if ( !token[0] ) {
			return; // EOF on a malformed file -- nothing more to skip anyway
		}
		if ( token[0] == '{' ) {
			depth++;
		} else if ( token[0] == '}' ) {
			depth--;
		}
	}
}

static void IndexShaderFile( char *text ) {
	char *p = text;
	char *token;
	char shaderName[MAX_QPATH];

	while ( 1 ) {
		token = COM_ParseExt( &p, qtrue );
		if ( !token[0] ) {
			break; // EOF
		}
		Q_strncpyz( shaderName, token, sizeof( shaderName ) );

		token = COM_ParseExt( &p, qtrue );
		if ( token[0] != '{' ) {
			ri.Printf( PRINT_WARNING, "WARNING: expecting '{', found '%s' for shader '%s'\n", token, shaderName );
			continue;
		}

		if ( numShaderIndex < MAX_SHADER_INDEX ) {
			Q_strncpyz( shaderIndex[numShaderIndex].name, shaderName, sizeof( shaderIndex[numShaderIndex].name ) );
			shaderIndex[numShaderIndex].textAfterBrace = p;
			numShaderIndex++;
		} else {
			ri.Printf( PRINT_WARNING, "MAX_SHADER_INDEX hit, '%s' won't be registerable\n", shaderName );
		}

		SkipBracedBlock( &p );
	}
}


static void ScanAndLoadShaderFilesWithExt( const char *ext ) {
	char **shaderFiles;
	int numShaderFiles;
	int i;

	shaderFiles = ri.FS_ListFiles( "scripts", ext, &numShaderFiles );
	if ( !shaderFiles ) {
		return;
	}

	for ( i = 0; i < numShaderFiles; i++ ) {
		char filename[MAX_QPATH];
		void *buffer;
		long len;

		Com_sprintf( filename, sizeof( filename ), "scripts/%s", shaderFiles[i] );
		len = ri.FS_ReadFile( filename, &buffer );
		if ( len <= 0 || !buffer ) {
			continue;
		}

		if ( numLoadedShaderFiles < MAX_SHADER_FILES ) {
			loadedShaderFiles[numLoadedShaderFiles++] = buffer;
		} else {
			ri.Printf( PRINT_WARNING, "MAX_SHADER_FILES hit, '%s' not indexed\n", filename );
			ri.FS_FreeFile( buffer );
			continue;
		}

		IndexShaderFile( (char *)buffer ); // freed later in R_ShutdownShaders
	}

	ri.FS_FreeFileList( shaderFiles );
}

static void ScanAndLoadShaderFiles( void ) {
	ScanAndLoadShaderFilesWithExt( ".shader" );
	ScanAndLoadShaderFilesWithExt( ".mtr" );
}

void R_InitShaders( void ) {
	shader_t *def;

	r_detailTextures = ri.Cvar_Get( "r_detailTextures", "1", CVAR_ARCHIVE | CVAR_LATCH );

	memset( shaders, 0, sizeof( shaders ) );
	numShaders = 0;
	numShaderIndex = 0;
	numLoadedShaderFiles = 0;
	memset( shaderHashTable, 0xFF, sizeof( shaderHashTable ) );

	def = &shaders[numShaders++];
	Q_strncpyz( def->name, "*default", sizeof( def->name ) );
	def->index = 0;
	def->sort = SS_OPAQUE;
	def->numStages = 1;
	def->stages[0].image = R_GetDefaultImage();
	// alpha-blended, not opaque -- stands in for the engine's "*white" too
	def->stages[0].blendEnabled = qtrue;
	def->stages[0].srcBlend = VK_BLEND_FACTOR_SRC_ALPHA;
	def->stages[0].dstBlend = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	InsertShaderHash( 0 );

	ScanAndLoadShaderFiles();

	ri.Printf( PRINT_ALL, "Indexed %d shaders from %d files\n", numShaderIndex, numLoadedShaderFiles );
}

void R_ShutdownShaders( void ) {
	int i;

	for ( i = 0; i < numLoadedShaderFiles; i++ ) {
		ri.FS_FreeFile( loadedShaderFiles[i] );
	}
	numLoadedShaderFiles = 0;
	numShaderIndex = 0;
	numShaders = 0;
	memset( shaderHashTable, 0xFF, sizeof( shaderHashTable ) );
}

static shader_t *R_FindShaderInList( const char *name ) {
	long hash = ShaderHashValue( name );
	while ( shaderHashTable[hash] != -1 ) {
		int idx = shaderHashTable[hash];
		if ( !Q_stricmp( shaders[idx].name, name ) ) {
			return &shaders[idx];
		}
		hash = ( hash + 1 ) & ( SHADER_HASH_SIZE - 1 );
	}
	return NULL;
}

static shaderIndexEntry_t *R_FindShaderIndexEntry( const char *name ) {
	int i;
	for ( i = 0; i < numShaderIndex; i++ ) {
		if ( !Q_stricmp( shaderIndex[i].name, name ) ) {
			return &shaderIndex[i];
		}
	}
	return NULL;
}

static qhandle_t R_CreateSingleStageShader( const char *name, image_t *image );

qhandle_t RE_RegisterShaderInternal( const char *name, qboolean noMip ) {
	shader_t *shader;
	shaderIndexEntry_t *entry;
	image_t *image;
	int imgFlags;
	char strippedName[MAX_QPATH];

	if ( !name || !name[0] ) {
		return 0;
	}

	if ( name[0] == '*' ) {
		return 0; // procedural shaders (*white, *black, ...) aren't file-backed
	}

	COM_StripExtension( name, strippedName, sizeof( strippedName ) );

	shader = R_FindShaderInList( strippedName );
	if ( shader ) {
		return shader->index;
	}

	// first use of this name: parse it from the index now, lazily
	entry = R_FindShaderIndexEntry( strippedName );
	if ( entry ) {
		char *textCursor = entry->textAfterBrace;
		if ( ParseShader( strippedName, &textCursor ) ) {
			return shaders[numShaders - 1].index;
		}
	}

	// not a .shader script name -- try it directly as an image path
	imgFlags = noMip ? IMGFLAG_NOMIPMAP : IMGFLAG_NONE;
	image = R_FindImageFile( name, imgFlags );
	if ( !image ) {
		ri.Printf( PRINT_WARNING, "WARNING: couldn't find shader or image for '%s'\n", name );
		return 0;
	}

	return R_CreateSingleStageShader( strippedName, image );
}

static qhandle_t R_CreateSingleStageShader( const char *name, image_t *image ) {
	shader_t *s;

	if ( numShaders >= MAX_SHADERS ) {
		return 0;
	}

	s = &shaders[numShaders];
	memset( s, 0, sizeof( *s ) );
	Q_strncpyz( s->name, name, sizeof( s->name ) );
	s->index = numShaders;
	s->sort = SS_OPAQUE;
	s->numStages = 1;
	s->stages[0].image = image;
	s->stages[0].blendEnabled = qtrue;
	s->stages[0].srcBlend = VK_BLEND_FACTOR_SRC_ALPHA;
	s->stages[0].dstBlend = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	s->stages[0].rgbGen = CGEN_LIGHTING_DIFFUSE;
	InsertShaderHash( numShaders );
	numShaders++;

	return s->index;
}

qhandle_t RE_RegisterShaderFromImage( const char *name, image_t *image ) {
	return R_CreateSingleStageShader( name, image );
}

qhandle_t R_GetShaderWithoutLightmap( qhandle_t source ) {
	shader_t *src;
	shader_t *out;
	char name[MAX_QPATH];
	int i, s, numStages;

	if ( source <= 0 || source >= numShaders ) {
		return source;
	}

	src = &shaders[source];
	for ( i = 0; i < src->numStages; i++ ) {
		if ( src->stages[i].isLightmap ) {
			break;
		}
	}
	if ( i >= src->numStages ) {
		return source;
	}

	Com_sprintf( name, sizeof( name ), "*nolm%i", (int)source );
	out = R_FindShaderInList( name );
	if ( out ) {
		return out->index;
	}

	if ( numShaders >= MAX_SHADERS ) {
		return source;
	}

	out = &shaders[numShaders];
	memset( out, 0, sizeof( *out ) );
	Q_strncpyz( out->name, name, sizeof( out->name ) );
	out->index = numShaders;
	out->noMipMaps = src->noMipMaps;
	out->noPicMip = src->noPicMip;
	out->explicitlyDefined = src->explicitlyDefined;
	out->cullType = src->cullType;
	out->polygonOffset = src->polygonOffset;
	out->surfaceFlags = src->surfaceFlags;
	out->contentFlags = src->contentFlags;
	out->sort = src->sort;
	out->fogParms = src->fogParms;
	out->hasFogVars = src->hasFogVars;
	VectorCopy( src->fogVarsColor, out->fogVarsColor );
	out->fogVarsDensity = src->fogVarsDensity;
	memcpy( out->distanceCull, src->distanceCull, sizeof( out->distanceCull ) );

	out->numDeforms = src->numDeforms;
	for ( i = 0; i < src->numDeforms; i++ ) {
		out->deforms[i] = src->deforms[i];
	}

	numStages = 0;
	for ( s = 0; s < src->numStages && numStages < MAX_SHADER_STAGES; s++ ) {
		if ( src->stages[s].isLightmap ) {
			continue;
		}
		out->stages[numStages] = src->stages[s];
		out->stages[numStages].isLightmap = qfalse;
		numStages++;
	}
	out->numStages = numStages;

	if ( out->numStages > 0 ) {
		out->stages[0].rgbGen = CGEN_LIGHTING_DIFFUSE;
	}

	InsertShaderHash( out->index );
	numShaders++;
	return out->index;
}

shader_t *R_GetShaderByHandle( qhandle_t hShader ) {
	shader_t *shader;
	int guard;

	if ( hShader < 0 || hShader >= numShaders ) {
		return &shaders[0];
	}

	shader = &shaders[hShader];
	// Bounded, not recursive: a remap cycle (A->B->A) stops here instead of looping forever.
	for ( guard = 0; guard < 8 && shader->remappedShader; guard++ ) {
		shader = &shaders[shader->remappedShader];
	}
	return shader;
}

shader_t *R_GetDefaultShader( void ) {
	return &shaders[0];
}

void R_RemapShader( const char *oldShaderName, const char *newShaderName, const char *offsetTime ) {
	shader_t *oldShader = R_FindShaderInList( oldShaderName );
	qhandle_t newHandle;

	(void)offsetTime;

	if ( !oldShader ) {
		ri.Printf( PRINT_WARNING, "WARNING: R_RemapShader: shader '%s' not found\n", oldShaderName );
		return;
	}

	newHandle = RE_RegisterShaderInternal( newShaderName, qfalse );
	// Remapping a shader to itself clears any existing remap, instead of making remappedShader self-referential.
	oldShader->remappedShader = ( newHandle == oldShader->index ) ? 0 : newHandle;
}
