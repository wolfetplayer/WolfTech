#version 450

layout(set = 0, binding = 0) uniform sampler2D texture0;

layout(location = 0) in vec4 frag_color;
layout(location = 1) in vec2 frag_tex_coord;

layout(location = 0) out vec4 out_color;

void main() {
    vec4 color = frag_color * texture(texture0, frag_tex_coord);
    float lum = dot(color.rgb, vec3(0.299, 0.587, 0.114));
    out_color = vec4(lum, lum, lum, color.a);
}
