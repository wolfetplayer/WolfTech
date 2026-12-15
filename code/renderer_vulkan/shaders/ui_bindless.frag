#version 450
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform texture2D uTextures[4096];
layout(set = 0, binding = 1) uniform sampler uSamplers[4];

layout(push_constant) uniform PushConstants {
	vec2 scale;
	vec2 offset;
	float invGamma;
	float greyscale;
} pc;

layout(location = 0) in vec4 frag_color;
layout(location = 1) in vec2 frag_tex_coord;
layout(location = 2) flat in uint frag_texture;

layout(location = 0) out vec4 out_color;

const vec3 LUMA = vec3(0.2125, 0.7154, 0.0721);

vec3 rgb2hsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));

    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 hsv2rgb(vec3 c) {
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

vec3 ApplyGreyscale(vec3 color, float amount) {
    if (amount >= 1.5) {
        vec3 hsv = rgb2hsv(color);
        float hueDist = min(hsv.x, 1.0 - hsv.x);

        float hueMask = 1.0 - smoothstep(0.05, 0.09, hueDist);
        float satMask = smoothstep(0.15, 0.35, hsv.y);
        float redMask = hueMask * satMask;

        vec3 greyed = vec3(dot(color, LUMA));
        vec3 punchedRed = hsv2rgb(vec3(hsv.x, clamp(hsv.y * 1.4, 0.0, 1.0), hsv.z));

        return mix(greyed, punchedRed, redMask);
    } else if (amount > 0.0) {
        return mix(color, vec3(dot(color, LUMA)), clamp(amount, 0.0, 1.0));
    }

    return color;
}

void main() {
    vec4 texel = texture(nonuniformEXT(sampler2D(uTextures[nonuniformEXT(frag_texture & 4095u)], uSamplers[nonuniformEXT(frag_texture >> 12)])), frag_tex_coord);
    out_color = texel * frag_color;
    out_color.rgb = pow(max(out_color.rgb, vec3(0.0)), vec3(pc.invGamma));
    out_color.rgb = ApplyGreyscale(out_color.rgb, pc.greyscale);
}
