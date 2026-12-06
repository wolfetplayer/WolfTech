#version 450

layout(set = 0, binding = 0) uniform sampler2D uBloom;

layout(push_constant) uniform Params {
	float intensity;
};

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

void main() {
	out_color = vec4( texture( uBloom, frag_uv ).rgb * intensity, 1.0 );
}
