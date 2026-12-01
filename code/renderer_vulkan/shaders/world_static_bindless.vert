#version 450

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
};

struct WorldStaticInstance {
    vec4 colorMul;
    vec4 colorAdd;
    uvec4 misc;
};

layout(std430, set = 1, binding = 0) readonly buffer WorldInstanceBuf {
    WorldStaticInstance instances[];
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
layout(location = 4) flat out uint frag_diffuseIdx;
layout(location = 5) flat out uint frag_lightmapIdx;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    WorldStaticInstance inst = instances[gl_InstanceIndex];

    gl_Position = mvp * vec4(in_position, 1.0);
    frag_color = in_color * inst.colorMul + inst.colorAdd;
    frag_tex_coord = in_tex_coord;
    frag_lightmap_coord = in_lightmap_coord;
    frag_diffuseIdx = inst.misc.x;
    frag_lightmapIdx = inst.misc.y;

    if (fogParams.w != 0.0) {
        float dist = distance(in_position, camPos.xyz);
        frag_fogFactor = (fogParams.z != 0.0)
            ? clamp(exp(-fogParams.x * dist), 0.0, 1.0)
            : clamp((fogParams.y - dist) / max(fogParams.y - fogParams.x, 1.0), 0.0, 1.0);
    } else {
        frag_fogFactor = 1.0;
    }
}
