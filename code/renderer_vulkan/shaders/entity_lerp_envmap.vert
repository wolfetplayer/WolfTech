#version 450

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;         // xyz = camera position in this entity's local space; w = packed ambient color (unorm4x8 bits)
    vec4 fogColor;       // a = packed directed color (unorm4x8 bits)
    vec4 fogParams;
    vec4 clipPlane;      // x = backlerp; y/z = light direction as (lat, long) radians; w unused
    vec4 affineRow;      // a00, a01, a10, a11 -- the stage's folded tcMod chain, s_out = a00*s + a01*t + b0, t_out = a10*s + a11*t + b1
    vec4 affineTrans;    // b0, b1; zw unused (padding)
};

layout (constant_id = 4) const int lighting_diffuse = 0;
layout (constant_id = 5) const int tcgen_environment = 0;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_position2;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec2 in_tex_coord; // TCGEN_BASE only -- the CPU path copies the model's base UV through unchanged (see vk_entity.c's WriteLerpStageVertices); ignored when tcgen_environment != 0
layout(location = 4) in vec3 in_normal;    // current frame only, local space -- same simplification as entity_lerp.vert

layout(location = 0) out vec4 frag_color;
layout(location = 1) out vec2 frag_tex_coord;
layout(location = 2) out float frag_fogFactor;
layout(location = 3) out float frag_clip_dist;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    vec3 position = mix(in_position, in_position2, clipPlane.x);
    vec2 baseST;

    if (tcgen_environment != 0) {
        vec3 normal = normalize(in_normal);
        vec3 viewer = normalize(camPos.xyz - position);
        float d = dot(normal, viewer);
        vec3 reflected = normal * 2.0 * d - viewer;
        baseST = vec2(0.5 + reflected.y * 0.5, 0.5 - reflected.z * 0.5);
    } else {
        baseST = in_tex_coord;
    }

    gl_Position = mvp * vec4(position, 1.0);
    frag_color = in_color;
    frag_tex_coord = vec2(affineRow.x * baseST.x + affineRow.y * baseST.y + affineTrans.x,
                           affineRow.z * baseST.x + affineRow.w * baseST.y + affineTrans.y);

    if (lighting_diffuse != 0) {
        vec3 normal = normalize(in_normal);
        vec3 ambient = unpackUnorm4x8(floatBitsToUint(camPos.w)).rgb * 255.0;
        vec3 directed = unpackUnorm4x8(floatBitsToUint(fogColor.a)).rgb * 255.0;
        vec3 lightDir = vec3(cos(clipPlane.y) * sin(clipPlane.z), sin(clipPlane.y) * sin(clipPlane.z), cos(clipPlane.z));
        float incoming = max(dot(normal, lightDir), 0.0);
        vec3 diffuse = clamp(ambient + incoming * directed, 0.0, 255.0) * (1.0 / 255.0);
        frag_color.rgb *= diffuse;
    }

    if (fogParams.w != 0.0) {
        float dist = distance(position, camPos.xyz);
        frag_fogFactor = (fogParams.z != 0.0)
            ? clamp(exp(-fogParams.x * dist), 0.0, 1.0)
            : clamp((fogParams.y - dist) / max(fogParams.y - fogParams.x, 1.0), 0.0, 1.0);
    } else {
        frag_fogFactor = 1.0;
    }

    frag_clip_dist = 1.0;
}
