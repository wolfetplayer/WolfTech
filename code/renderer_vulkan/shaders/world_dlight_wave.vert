#version 450

struct DlightData {
    vec4 originRadius;
    vec4 color;
};

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
    uvec4 lightCount;
    vec4 waveParams;
};

layout(std430, set = 1, binding = 0) readonly buffer DlightBuf {
    DlightData lights[];
};

layout(location = 0) in vec3 in_position;
layout(location = 2) in vec2 in_tex_coord;
layout(location = 4) in vec4 in_normal;

layout(location = 0) out vec4 frag_color;
layout(location = 1) out vec2 frag_tex_coord;
layout(location = 2) out float frag_fogFactor;
layout(location = 3) out float frag_clip_dist;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    vec3 worldPos = in_position;

    {
        float wavePhase = waveParams.w + waveParams.x * (worldPos.x + worldPos.y + worldPos.z);
        float scale = waveParams.y + waveParams.z * sin(wavePhase * 6.283185307179586);
        worldPos += in_normal.xyz * scale;
    }

    vec3 sum = vec3( 0.0 );
    uint numLights = lightCount.x;
    uint i;

    for ( i = 0u; i < numLights; i++ ) {
        vec3 toLight = lights[i].originRadius.xyz - worldPos;
        float radius = lights[i].originRadius.w;
        float cullRadius = radius * 8.0;
        float dist2 = dot( toLight, toLight );

        if ( dist2 > cullRadius * cullRadius ) {
            continue;
        }

        float dist = max( sqrt( dist2 ), 16.0 );
        float power = 16.0 * radius * radius;
        float atten = power / ( dist * dist );
        sum += atten * lights[i].color.rgb;
    }

    gl_Position = mvp * vec4( worldPos, 1.0 );
    frag_color = vec4( clamp( sum, 0.0, 255.0 ) / 255.0, 1.0 );
    frag_tex_coord = in_tex_coord;

    if ( fogParams.w != 0.0 ) {
        float dist = distance( worldPos, camPos.xyz );
        frag_fogFactor = ( fogParams.z != 0.0 )
            ? clamp( exp( -fogParams.x * dist ), 0.0, 1.0 )
            : clamp( ( fogParams.y - dist ) / max( fogParams.y - fogParams.x, 1.0 ), 0.0, 1.0 );
    } else {
        frag_fogFactor = 1.0;
    }

    frag_clip_dist = 1.0;
}
