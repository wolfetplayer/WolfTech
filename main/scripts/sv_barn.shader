textures/sv_barn/terrain_0
{
	surfaceparm snowsteps
	q3map_lightmapsamplesize 64
	q3map_lightmapaxis z
	q3map_texturesize 256 256
	q3map_tcGen ivector ( 170 0 0 ) ( 0 209 0 )
	{
		map textures/snow/s_dirt_m03i_2.jpg
		tcmod scale 0.062500 0.062500
	}
	{
		map $lightmap
		blendFunc GL_DST_COLOR GL_ZERO
		tcGen lightmap
	}
}

textures/sv_barn/terrain_1
{
	surfaceparm gravelsteps
	q3map_lightmapsamplesize 64
	q3map_lightmapaxis z
	q3map_texturesize 256 256
	q3map_tcGen ivector ( 170 0 0 ) ( 0 209 0 )
	{
		map textures/stone/mxsnow0.jpg
		tcmod scale 0.031250 0.031250
	}
	{
		map $lightmap
		blendFunc GL_DST_COLOR GL_ZERO
		tcGen lightmap
	}
}

textures/sv_barn/terrain_2
{
	surfaceparm snowsteps
	q3map_lightmapsamplesize 64
	q3map_lightmapaxis z
	q3map_texturesize 256 256
	q3map_tcGen ivector ( 170 0 0 ) ( 0 209 0 )
	{
		map textures/snow/s_grass_ml03a_s.jpg
		tcmod scale 0.062500 0.062500
	}
	{
		map $lightmap
		blendFunc GL_DST_COLOR GL_ZERO
		tcGen lightmap
	}
}

textures/sv_barn/terrain_0to1
{
	surfaceparm gravelsteps
	q3map_lightmapsamplesize 64
	q3map_lightmapaxis z
	q3map_texturesize 256 256
	q3map_tcGen ivector ( 170 0 0 ) ( 0 209 0 )
	{
		map textures/snow/s_dirt_m03i_2.jpg
		tcmod scale 0.062500 0.062500
	}
	{
		map textures/stone/mxsnow0.jpg
		tcmod scale 0.031250 0.031250
		alphaGen vertex
		blendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
	}
	{
		map $lightmap
		blendFunc GL_DST_COLOR GL_ZERO
		tcGen lightmap
	}
}

textures/sv_barn/terrain_0to2
{
	surfaceparm snowsteps
	q3map_lightmapsamplesize 64
	q3map_lightmapaxis z
	q3map_texturesize 256 256
	q3map_tcGen ivector ( 170 0 0 ) ( 0 209 0 )
	{
		map textures/snow/s_dirt_m03i_2.jpg
		tcmod scale 0.062500 0.062500
	}
	{
		map textures/snow/s_grass_ml03a_s.jpg
		tcmod scale 0.062500 0.062500
		alphaGen vertex
		blendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
	}
	{
		map $lightmap
		blendFunc GL_DST_COLOR GL_ZERO
		tcGen lightmap
	}
}

textures/sv_barn/terrain_1to2
{
	surfaceparm snowsteps
	q3map_lightmapsamplesize 64
	q3map_lightmapaxis z
	q3map_texturesize 256 256
	q3map_tcGen ivector ( 170 0 0 ) ( 0 209 0 )
	{
		map textures/stone/mxsnow0.jpg
		tcmod scale 0.031250 0.031250
	}
	{
		map textures/snow/s_grass_ml03a_s.jpg
		tcmod scale 0.062500 0.062500
		alphaGen vertex
		blendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
	}
	{
		map $lightmap
		blendFunc GL_DST_COLOR GL_ZERO
		tcGen lightmap
	}
}

textures/sv_barn/terrain.vertex
{
	surfaceparm snowsteps
	{
		map textures/snow/s_dirt_m03i_2.jpg
		tcmod scale 0.062500 0.062500
		rgbGen vertex
	}
}
