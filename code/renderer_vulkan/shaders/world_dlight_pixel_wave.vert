#version 450

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
    uvec4 lightCount;
    vec4 waveParams;
};

layout(location = 0) in vec3 in_position;
layout(location = 2) in vec2 in_tex_coord;
layout(location = 4) in vec4 in_normal;

layout(location = 0) out vec2 frag_tex_coord;
layout(location = 1) out float frag_fogFactor;
layout(location = 2) out vec3 frag_world_pos;
layout(location = 3) out vec3 frag_normal;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    vec3 worldPos = in_position;

    {
        float wavePhase = waveParams.w + waveParams.x * ( worldPos.x + worldPos.y + worldPos.z );
        float scale = waveParams.y + waveParams.z * sin( wavePhase * 6.283185307179586 );
        worldPos += in_normal.xyz * scale;
    }

    gl_Position = mvp * vec4( worldPos, 1.0 );
    frag_tex_coord = in_tex_coord;
    frag_world_pos = worldPos;
    frag_normal = in_normal.xyz;

    if ( fogParams.w != 0.0 ) {
        float dist = distance( worldPos, camPos.xyz );
        frag_fogFactor = ( fogParams.z != 0.0 )
            ? clamp( exp( -fogParams.x * dist ), 0.0, 1.0 )
            : clamp( ( fogParams.y - dist ) / max( fogParams.y - fogParams.x, 1.0 ), 0.0, 1.0 );
    } else {
        frag_fogFactor = 1.0;
    }
}
