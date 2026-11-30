#version 450

layout(push_constant) uniform Transform {
    mat4 viewProj;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
};

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec4 in_color;
layout(location = 2) in vec2 in_tex_coord;
layout(location = 3) in vec4 in_inst_row0;
layout(location = 4) in vec4 in_inst_row1;
layout(location = 5) in vec4 in_inst_row2;

layout(location = 0) out vec4 frag_color;
layout(location = 1) out vec2 frag_tex_coord;
layout(location = 2) out float frag_fogFactor;
layout(location = 3) out float frag_clip_dist;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    vec3 worldPos;
    worldPos.x = dot(in_inst_row0.xyz, in_position) + in_inst_row0.w;
    worldPos.y = dot(in_inst_row1.xyz, in_position) + in_inst_row1.w;
    worldPos.z = dot(in_inst_row2.xyz, in_position) + in_inst_row2.w;

    gl_Position = viewProj * vec4(worldPos, 1.0);
    frag_color = in_color;
    frag_tex_coord = in_tex_coord;

    if (fogParams.w != 0.0) {
        float dist = distance(worldPos, camPos.xyz);
        frag_fogFactor = (fogParams.z != 0.0)
            ? clamp(exp(-fogParams.x * dist), 0.0, 1.0)
            : clamp((fogParams.y - dist) / max(fogParams.y - fogParams.x, 1.0), 0.0, 1.0);
    } else {
        frag_fogFactor = 1.0;
    }

    frag_clip_dist = 1.0;
}
