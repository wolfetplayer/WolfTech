#version 450

struct DlightData {
    vec4 originRadius;
    vec4 color;
};

layout(set = 0, binding = 0) uniform sampler2D texture0;

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
    uvec4 lightCount;
};

layout(std430, set = 1, binding = 0) readonly buffer DlightBuf {
    DlightData lights[];
};

layout(location = 0) in vec2 frag_tex_coord;
layout(location = 1) in float frag_fogFactor;
layout(location = 2) in vec3 frag_world_pos;
layout(location = 3) in vec3 frag_normal;

layout(location = 0) out vec4 out_color;

layout(constant_id = 0) const int alpha_test_func = 0;

void main() {
    vec4 diffuse = texture( texture0, frag_tex_coord );

    if ( alpha_test_func == 1 ) {
        if ( diffuse.a == 0.0 ) discard;
    } else if ( alpha_test_func == 2 ) {
        if ( diffuse.a >= 0.5 ) discard;
    } else if ( alpha_test_func == 3 ) {
        if ( diffuse.a < 0.5 ) discard;
    }

    float nlen2 = dot( frag_normal, frag_normal );
    vec3 n = ( nlen2 > 1e-8 ) ? frag_normal * inversesqrt( nlen2 ) : vec3( 0.0 );

    if ( !gl_FrontFacing ) {
        n = -n;
    }

    vec3 sum = vec3( 0.0 );
    uint numLights = lightCount.x;

    for ( uint i = 0u; i < numLights; i++ ) {
        vec3 toLight = lights[i].originRadius.xyz - frag_world_pos;
        float radius = lights[i].originRadius.w;
        float cullRadius = radius * 8.0;
        float cullRadius2 = cullRadius * cullRadius;
        float dist2 = dot( toLight, toLight );

        if ( dist2 > cullRadius2 ) {
            continue;
        }

        float dist = sqrt( max( dist2, 1e-6 ) );
        float atten = ( 16.0 * radius * radius ) / ( dist2 + 256.0 );
        float window = dist2 / cullRadius2;

        atten *= clamp( 1.0 - window * window, 0.0, 1.0 );

        float nl = ( nlen2 > 1e-8 ) ? clamp( dot( n, toLight / dist ), 0.0, 1.0 ) : 1.0;

        sum += atten * nl * lights[i].color.rgb;
    }

    vec3 lit = diffuse.rgb * ( clamp( sum, 0.0, 255.0 ) / 255.0 );
    out_color = vec4( lit * frag_fogFactor, diffuse.a );
}
