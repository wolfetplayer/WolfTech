#version 450

// Adapted from vkQuake3's original (GPLv2-or-later). clip_plane is the fragment-discard fallback for mirror/portal world draws -- see single_texture.vert.
layout(set = 0, binding = 0) uniform sampler2D texture0;

layout(push_constant) uniform Transform {
    mat4 mvp;
    vec4 camPos;
    vec4 fogColor;
    vec4 fogParams;
    vec4 clipPlane;
};

layout(location = 0) in vec4 frag_color;
layout(location = 1) in vec2 frag_tex_coord;
layout(location = 2) in float frag_fogFactor;
layout(location = 3) in float frag_clip_dist;

layout(location = 0) out vec4 out_color;

layout (constant_id = 0) const int alpha_test_func = 0;
layout (constant_id = 2) const int clip_plane = 0;
layout (constant_id = 6) const int apply_gamma = 0;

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

    if (apply_gamma != 0) {
        out_color.rgb = pow(max(out_color.rgb, vec3(0.0)), vec3(fogParams.x));
        out_color.rgb = ApplyGreyscale(out_color.rgb, fogParams.y);
    }
}
