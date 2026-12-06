#version 450

layout(set = 0, binding = 0) uniform sampler2D uScene;

layout(push_constant) uniform Params {
	vec2 texelSize;
	float threshold;
};

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

void main() {
	vec2 h = texelSize * 0.5;
	vec3 c0 = texture( uScene, frag_uv + vec2( -h.x, -h.y ) ).rgb;
	vec3 c1 = texture( uScene, frag_uv + vec2(  h.x, -h.y ) ).rgb;
	vec3 c2 = texture( uScene, frag_uv + vec2( -h.x,  h.y ) ).rgb;
	vec3 c3 = texture( uScene, frag_uv + vec2(  h.x,  h.y ) ).rgb;
	vec3 avg = ( c0 + c1 + c2 + c3 ) * 0.25;
	float luma = dot( avg, vec3( 0.299, 0.587, 0.114 ) );
	float scale = max( luma - threshold, 0.0 ) / max( luma, 1e-4 );
	out_color = vec4( avg * scale, 1.0 );
}
