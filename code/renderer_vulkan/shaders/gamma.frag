#version 450

layout(set = 0, binding = 0) uniform sampler2D uScene;

layout(push_constant) uniform GammaParams {
    float invGamma;
};

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

void main() {
    out_color = vec4(pow(texture(uScene, frag_uv).rgb, vec3(invGamma)), 1.0);
}
