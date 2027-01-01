textures/sv_barn/terrain_0
{
	surfaceparm nolightmap
	q3map_novertexshadows
	q3map_forcesunlight
	{
		map textures/snow/s_dirt_m03i_2.jpg
		rgbGen vertex
		tcmod scale 0.062500 0.062500
	}
}

textures/sv_barn/terrain_1
{
	surfaceparm nolightmap
	q3map_novertexshadows
	q3map_forcesunlight
	{
		map textures/stone/mxsnow0.jpg
		rgbGen vertex
		tcmod scale 0.125000 0.125000
	}
}

textures/sv_barn/terrain_2
{
	surfaceparm nolightmap
	q3map_novertexshadows
	q3map_forcesunlight
	{
		map textures/snow/s_grass_ml03a_s.jpg
		rgbGen vertex
		tcmod scale 0.062500 0.062500
	}
}

textures/sv_barn/terrain_0to1
{
	surfaceparm nolightmap
	q3map_novertexshadows
	q3map_forcesunlight
	{
		map textures/snow/s_dirt_m03i_2.jpg
		rgbGen vertex
		alphaGen vertex
		tcmod scale 0.062500 0.062500
	}
	{
		map textures/stone/mxsnow0.jpg
		rgbGen vertex
		alphaGen vertex
		tcmod scale 0.125000 0.125000
		blendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
	}
}

textures/sv_barn/terrain_0to2
{
	surfaceparm nolightmap
	q3map_novertexshadows
	q3map_forcesunlight
	{
		map textures/snow/s_dirt_m03i_2.jpg
		rgbGen vertex
		alphaGen vertex
		tcmod scale 0.062500 0.062500
	}
	{
		map textures/snow/s_grass_ml03a_s.jpg
		rgbGen vertex
		alphaGen vertex
		tcmod scale 0.062500 0.062500
		blendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
	}
}

textures/sv_barn/terrain_1to2
{
	surfaceparm nolightmap
	q3map_novertexshadows
	q3map_forcesunlight
	{
		map textures/stone/mxsnow0.jpg
		rgbGen vertex
		alphaGen vertex
		tcmod scale 0.125000 0.125000
	}
	{
		map textures/snow/s_grass_ml03a_s.jpg
		rgbGen vertex
		alphaGen vertex
		tcmod scale 0.062500 0.062500
		blendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
	}
}

textures/sv_barn/terrain.vertex
{
	surfaceparm nolightmap
	q3map_novertexshadows
	q3map_forcesunlight
	{
		map textures/snow/s_dirt_m03i_2.jpg
		rgbGen vertex
		tcmod scale 0.062500 0.062500
	}
}
