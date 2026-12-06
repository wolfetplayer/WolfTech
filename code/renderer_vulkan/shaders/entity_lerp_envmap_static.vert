#version 450

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
    vec4 affineRow;
    vec4 affineTrans;
    vec4 pushColor;
};

layout (constant_id = 4) const int lighting_diffuse = 0;
layout (constant_id = 5) const int tcgen_environment = 0;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_position2;
layout(location = 2) in vec2 in_tex_coord;
layout(location = 3) in vec3 in_normal;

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
    frag_color = pushColor;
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
