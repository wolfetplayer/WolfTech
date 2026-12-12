#version 450

layout(set = 0, binding = 0) uniform sampler2D uScene;

layout(push_constant) uniform TonemapParams {
    float exposure;
    float invGamma;
    int tonemapMode;
    int pad;
};

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

const float KNEE = 0.8;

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

    out_color = vec4(pow(max(color, vec3(0.0)), vec3(invGamma)), 1.0);
}
