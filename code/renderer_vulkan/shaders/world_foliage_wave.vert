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
layout(location = 1) in vec2 in_tex_coord;
layout(location = 2) in vec3 in_inst_origin;
layout(location = 3) in vec4 in_inst_color;
layout(location = 4) in vec3 in_normal;

layout(location = 0) out vec4 frag_color;
layout(location = 1) out vec2 frag_tex_coord;
layout(location = 2) out float frag_fogFactor;
layout(location = 3) out float frag_clip_dist;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    vec3 worldPos = in_position + in_inst_origin;

    {
        float wavePhase = waveParams.w + waveParams.x * (worldPos.x + worldPos.y + worldPos.z);
        float scale = waveParams.y + waveParams.z * sin(wavePhase * 6.283185307179586);
        worldPos += in_normal * scale;
    }

    vec4 baseColor = in_inst_color;
    float outer = clipPlane.w;

    if (outer > 0.0) {
        float fovScale = camPos.w;
        float inner = fogColor.a;
        vec3 toInst = in_inst_origin - camPos.xyz;
        float z = fovScale * dot(toInst, clipPlane.xyz);

        if (z < -64.0) {
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
            frag_color = vec4(0.0);
            frag_tex_coord = vec2(0.0);
            frag_fogFactor = 0.0;
            frag_clip_dist = 1.0;
            return;
        }

        mat4 mt = transpose(mvp);
        vec4 rowX = mt[0];
        vec4 rowY = mt[1];
        vec4 rowW = mt[3];
        vec4 planes[4];
        planes[0] = rowW + rowX;
        planes[1] = rowW - rowX;
        planes[2] = rowW + rowY;
        planes[3] = rowW - rowY;

        for (int i = 0; i < 4; i++) {
            float invLen = inversesqrt(dot(planes[i].xyz, planes[i].xyz));
            float planeDist = (dot(planes[i].xyz, in_inst_origin) + planes[i].w) * invLen;
            if (planeDist < -64.0) {
                gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
                frag_color = vec4(0.0);
                frag_tex_coord = vec2(0.0);
                frag_fogFactor = 0.0;
                frag_clip_dist = 1.0;
                return;
            }
        }

        float ditherZ = z;
        uint radix = uint(gl_InstanceIndex) & 3u;
        if ((radix & 1u) != 0u) {
            ditherZ *= 1.25;
            if ((radix & 2u) != 0u) {
                ditherZ *= 1.25;
            }
        }

        float invRange = 1.0 / max(outer - inner, 0.0001);
        baseColor.a = clamp((outer - ditherZ) * invRange, 0.0, 1.0);
    }

    gl_Position = mvp * vec4(worldPos, 1.0);
    frag_tex_coord = in_tex_coord;
    frag_clip_dist = 1.0;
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
