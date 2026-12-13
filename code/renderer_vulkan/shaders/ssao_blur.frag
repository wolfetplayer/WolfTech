#version 450

layout(set = 0, binding = 0) uniform sampler2D uAO;

layout(push_constant) uniform Params {
	vec4 proj;
	vec4 params;
} pc;

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

const float kWeight[9] = float[9](
	0.028, 0.065, 0.121, 0.176, 0.220, 0.176, 0.121, 0.065, 0.028
);

void main() {
	vec2 step = vec2( pc.params.z, pc.params.w );
	float sum = 0.0;

	for ( int i = 0; i < 9; i++ ) {
		sum += texture( uAO, frag_uv + step * float( i - 4 ) ).r * kWeight[i];
	}

	out_color = vec4( sum, 0.0, 0.0, 1.0 );
}
