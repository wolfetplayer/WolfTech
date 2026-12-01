#version 450

layout(push_constant) uniform Transform {
    mat4 viewProj;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
};

layout (constant_id = 4) const int lighting_diffuse = 0;

struct SkinInstanceData {
    vec4 row0;
    vec4 row1;
    vec4 row2;
    vec4 misc0;
    vec4 misc1;
    vec4 misc2;
};

layout(std430, set = 1, binding = 0) readonly buffer BoneArena {
    mat4 bones[];
};

layout(std430, set = 1, binding = 1) readonly buffer InstanceBuf {
    SkinInstanceData instances[];
};

layout(location = 0) in vec3 in_offset0;
layout(location = 1) in vec3 in_offset1;
layout(location = 2) in vec3 in_offset2;
layout(location = 3) in vec3 in_offset3;
layout(location = 4) in uvec4 in_boneIndex;
layout(location = 5) in vec4 in_boneWeight;
layout(location = 6) in vec3 in_normal;
layout(location = 7) in vec4 in_color;
layout(location = 8) in vec2 in_tex_coord;
layout(location = 9) in uint in_texture;

layout(location = 0) out vec4 frag_color;
layout(location = 1) out vec2 frag_tex_coord;
layout(location = 2) out float frag_fogFactor;
layout(location = 3) flat out uint frag_texture;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    SkinInstanceData inst = instances[gl_InstanceIndex];
    uint boneBase = floatBitsToUint(inst.misc0.x) * 128u;

    mat4 m0 = bones[boneBase + in_boneIndex.x];
    mat4 m1 = bones[boneBase + in_boneIndex.y];
    mat4 m2 = bones[boneBase + in_boneIndex.z];
    mat4 m3 = bones[boneBase + in_boneIndex.w];

    vec3 localPos =
        in_boneWeight.x * (mat3(m0) * in_offset0 + m0[3].xyz) +
        in_boneWeight.y * (mat3(m1) * in_offset1 + m1[3].xyz) +
        in_boneWeight.z * (mat3(m2) * in_offset2 + m2[3].xyz) +
        in_boneWeight.w * (mat3(m3) * in_offset3 + m3[3].xyz);

    vec3 worldPos;
    worldPos.x = dot(inst.row0.xyz, localPos) + inst.row0.w;
    worldPos.y = dot(inst.row1.xyz, localPos) + inst.row1.w;
    worldPos.z = dot(inst.row2.xyz, localPos) + inst.row2.w;

    gl_Position = viewProj * vec4(worldPos, 1.0);
    frag_color = in_color;
    frag_tex_coord = in_tex_coord;
    frag_texture = in_texture;

    if (lighting_diffuse != 0) {
        vec3 localNormal = normalize(
            in_boneWeight.x * (mat3(m0) * in_normal) +
            in_boneWeight.y * (mat3(m1) * in_normal) +
            in_boneWeight.z * (mat3(m2) * in_normal) +
            in_boneWeight.w * (mat3(m3) * in_normal));
        vec3 worldNormal;
        worldNormal.x = dot(inst.row0.xyz, localNormal);
        worldNormal.y = dot(inst.row1.xyz, localNormal);
        worldNormal.z = dot(inst.row2.xyz, localNormal);
        worldNormal = normalize(worldNormal);

        vec3 ambient = inst.misc0.yzw;
        vec3 directed = inst.misc1.xyz;
        vec3 lightDir = vec3(inst.misc1.w, inst.misc2.x, inst.misc2.y);

        float incoming = max(dot(worldNormal, lightDir), 0.0);
        vec3 diffuse = clamp(ambient + incoming * directed, 0.0, 255.0) * (1.0 / 255.0);
        frag_color.rgb *= diffuse;
    }

    if (fogParams.w != 0.0) {
        float dist = distance(worldPos, camPos.xyz);
        frag_fogFactor = (fogParams.z != 0.0)
            ? clamp(exp(-fogParams.x * dist), 0.0, 1.0)
            : clamp((fogParams.y - dist) / max(fogParams.y - fogParams.x, 1.0), 0.0, 1.0);
    } else {
        frag_fogFactor = 1.0;
    }
}
