#version 450
layout(set = 0, binding = 0) uniform sampler2D texture0;
layout(set = 1, binding = 0) uniform sampler2DMS uSceneDepth;

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
    vec4 soft0;
    vec4 soft1;
};

layout(location = 0) in vec4 frag_color;
layout(location = 1) in vec2 frag_tex_coord;
layout(location = 2) in float frag_fogFactor;
layout(location = 3) in float frag_clip_dist;

layout(location = 0) out vec4 out_color;

layout (constant_id = 0) const int alpha_test_func = 0;
layout (constant_id = 2) const int clip_plane = 0;

void main() {
    if (clip_plane != 0 && frag_clip_dist < 0.0) discard;

    out_color = frag_color * texture(texture0, frag_tex_coord);

    if (alpha_test_func == 1) {
        if (out_color.a == 0.0f) discard;
    } else if (alpha_test_func == 2) {
        if (out_color.a >= 0.5f) discard;
    } else if (alpha_test_func == 3) {
        if (out_color.a < 0.5f) discard;
    }

    out_color.rgb = mix(fogColor.rgb, out_color.rgb, frag_fogFactor);

    // MSAA depth attachment copy keeps every sample plane; sample 0 is a fine approximation for the fade test
    // (same NEAREST-style single-texel lookup the non-MSAA path does), not worth resolving/averaging all samples for.
    float sceneDepth = texelFetch(uSceneDepth, ivec2(gl_FragCoord.xy), 0).r;
    float sceneDist  = soft0.x / (sceneDepth + soft0.y);
    float fragDist   = soft0.x / (gl_FragCoord.z + soft0.y);
    float fade       = clamp((sceneDist - fragDist) * soft0.z, 0.0, 1.0) *
                        clamp((fragDist - soft1.x) * soft1.y, 0.0, 1.0);

    if (soft0.w < 0.5) {
        out_color.a *= fade;
    } else if (soft0.w < 1.5) {
        out_color *= fade;
    } else {
        out_color.rgb = mix(vec3(1.0), out_color.rgb, fade);
    }
}
