#version 450

layout(set = 0, binding = 0) uniform sampler2D uAO;
layout(set = 0, binding = 1) uniform sampler2D uDepth;

layout(push_constant) uniform Params {
	vec4 proj;
	vec4 params;
} pc;

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

const float kWeight[9] = float[9](
	0.028, 0.065, 0.121, 0.176, 0.220, 0.176, 0.121, 0.065, 0.028
);

float linear_dist( vec2 uv ) {
	float depth = texture( uDepth, uv ).r;
	return pc.proj.x / ( depth + pc.proj.y );
}

void main() {
	vec2 step = vec2( pc.params.z, pc.params.w );
	float centerDist = linear_dist( frag_uv );
	float limit = max( centerDist * 0.1, 4.0 );
	float sum = 0.0;
	float total = 0.0;

	for ( int i = 0; i < 9; i++ ) {
		vec2 uv = frag_uv + step * float( i - 4 );
		float w = kWeight[i] * clamp( 1.0 - abs( linear_dist( uv ) - centerDist ) / limit, 0.0, 1.0 );

		sum += texture( uAO, uv ).r * w;
		total += w;
	}

	out_color = vec4( sum / max( total, 1e-4 ), 0.0, 0.0, 1.0 );
}
