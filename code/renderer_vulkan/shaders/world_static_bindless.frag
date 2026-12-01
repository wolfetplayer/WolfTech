#version 450
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform texture2D uTextures[4096];
layout(set = 0, binding = 1) uniform sampler uSamplers[4];

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
};

layout(location = 0) in vec4 frag_color;
layout(location = 1) in vec2 frag_tex_coord;
layout(location = 2) in vec2 frag_lightmap_coord;
layout(location = 3) in float frag_fogFactor;
layout(location = 4) flat in uint frag_diffuseIdx;
layout(location = 5) flat in uint frag_lightmapIdx;

layout(location = 0) out vec4 out_color;

layout (constant_id = 0) const int alpha_test_func = 0;

void main() {
    vec4 diffuse = frag_color * texture(nonuniformEXT(sampler2D(uTextures[nonuniformEXT(frag_diffuseIdx & 4095u)], uSamplers[nonuniformEXT(frag_diffuseIdx >> 12)])), frag_tex_coord);

    if (alpha_test_func == 1) {
        if (diffuse.a == 0.0f) discard;
    } else if (alpha_test_func == 2) {
        if (diffuse.a >= 0.5f) discard;
    } else if (alpha_test_func == 3) {
        if (diffuse.a < 0.5f) discard;
    }

    vec3 light = texture(nonuniformEXT(sampler2D(uTextures[nonuniformEXT(frag_lightmapIdx & 4095u)], uSamplers[nonuniformEXT(frag_lightmapIdx >> 12)])), frag_lightmap_coord).rgb;
    vec3 lit = diffuse.rgb * light;
    out_color = vec4(mix(fogColor.rgb, lit, frag_fogFactor), diffuse.a);
}
