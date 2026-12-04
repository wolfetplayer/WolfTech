#version 450

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
    vec4 colorMul;
    vec4 colorAdd;
    vec4 waveParams;
};

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec4 in_color;
layout(location = 2) in vec2 in_tex_coord;
layout(location = 3) in vec2 in_lightmap_coord;
layout(location = 4) in vec4 in_normal;
layout(location = 5) in vec4 in_tangent;
layout(location = 6) in vec4 in_lightdir;

layout(location = 0) out vec4 frag_color;
layout(location = 1) out vec2 frag_tex_coord;
layout(location = 2) out vec2 frag_lightmap_coord;
layout(location = 3) out float frag_fogFactor;
layout(location = 4) out float frag_clip_dist;

layout (constant_id = 0) const int clip_plane = 0;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    vec3 worldPos = in_position;

    // DEFORM_WAVE (tr_shade_calc.c's R_DeformPosition, positive-frequency branch), ported to the
    // GPU exactly like world_foliage_wave.vert already does for instanced foliage: waveParams =
    // (spread, base, amplitude, phase + shaderTime * frequency), offset along the baked normal.
    {
        float wavePhase = waveParams.w + waveParams.x * (worldPos.x + worldPos.y + worldPos.z);
        float scale = waveParams.y + waveParams.z * sin(wavePhase * 6.283185307179586);
        worldPos += in_normal.xyz * scale;
    }

    gl_Position = mvp * vec4(worldPos, 1.0);
    frag_color = in_color * colorMul + colorAdd;
    frag_tex_coord = in_tex_coord;
    frag_lightmap_coord = in_lightmap_coord;

    if (fogParams.w != 0.0) {
        float dist = distance(worldPos, camPos.xyz);
        frag_fogFactor = (fogParams.z != 0.0)
            ? clamp(exp(-fogParams.x * dist), 0.0, 1.0)
            : clamp((fogParams.y - dist) / max(fogParams.y - fogParams.x, 1.0), 0.0, 1.0);
    } else {
        frag_fogFactor = 1.0;
    }

    frag_clip_dist = (clip_plane != 0) ? (dot(worldPos, clipPlane.xyz) - clipPlane.w) : 1.0;
}
