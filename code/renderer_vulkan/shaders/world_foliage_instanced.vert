#version 450

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;     // xyz = world camera position, w = fovScale
    vec4 fogColor;   // rgb = fog color, a = inner fade threshold
    vec4 fogParams;  // x = start(linear)/density(exp), y = end(linear only), z = mode, w = enabled
    vec4 clipPlane;  // xyz = view forward axis, w = outer fade threshold (<= 0 disables fade)
    vec4 colorMul;
    vec4 colorAdd;
};

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec2 in_tex_coord;
layout(location = 2) in vec3 in_inst_origin;
layout(location = 3) in vec4 in_inst_color;

layout(location = 0) out vec4 frag_color;
layout(location = 1) out vec2 frag_tex_coord;
layout(location = 2) out float frag_fogFactor;
layout(location = 3) out float frag_clip_dist;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    vec3 worldPos = in_position + in_inst_origin;
    gl_Position = mvp * vec4(worldPos, 1.0);
    frag_tex_coord = in_tex_coord;
    frag_clip_dist = 1.0;

    vec4 baseColor = in_inst_color;
    float outer = clipPlane.w;
    if (outer > 0.0) {
        float fovScale = camPos.w;
        float inner = fogColor.a;
        vec3 toInst = in_inst_origin - camPos.xyz;
        float z = fovScale * dot(toInst, clipPlane.xyz);
        float invRange = 1.0 / max(outer - inner, 0.0001);
        baseColor.a = clamp((outer - z) * invRange, 0.0, 1.0);
    }

    frag_color = baseColor * colorMul + colorAdd;

    if (fogParams.w != 0.0) {
        float dist = distance(worldPos, camPos.xyz);
        frag_fogFactor = (fogParams.z != 0.0)
            ? clamp(exp(-fogParams.x * dist), 0.0, 1.0)
            : clamp((fogParams.y - dist) / max(fogParams.y - fogParams.x, 1.0), 0.0, 1.0);
    } else {
        frag_fogFactor = 1.0;
    }
}
