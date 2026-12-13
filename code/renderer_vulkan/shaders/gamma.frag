#version 450

layout(set = 0, binding = 0) uniform sampler2D uScene;

layout(push_constant) uniform GammaParams {
    float exposure;
    float invGamma;
    int tonemapMode;
    float greyscale;
};

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

const float KNEE = 0.8;

const vec3 LUMA = vec3(0.2125, 0.7154, 0.0721);

vec3 SoftKnee(vec3 c) {
    vec3 over = max(c - vec3(KNEE), vec3(0.0));
    vec3 under = min(c, vec3(KNEE));
    return under + (1.0 - KNEE) * (1.0 - exp(-over / (1.0 - KNEE)));
}

vec3 Reinhard(vec3 c) {
    return c / (c + vec3(1.0));
}

vec3 ACESFilm(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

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
    vec3 color = texture(uScene, frag_uv).rgb;

    if (tonemapMode != 0) {
        color = max(color * exposure, vec3(0.0));

        if (tonemapMode == 1) {
            color = SoftKnee(color);
        } else if (tonemapMode == 2) {
            color = Reinhard(color);
        } else {
            color = ACESFilm(color);
        }
    }

    color = pow(max(color, vec3(0.0)), vec3(invGamma));

    out_color = vec4(ApplyGreyscale(color, greyscale), 1.0);
}
