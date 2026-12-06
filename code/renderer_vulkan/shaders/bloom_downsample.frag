#version 450

layout(set = 0, binding = 0) uniform sampler2D uSrc;

layout(push_constant) uniform Params {
	vec2 texelSize;
};

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

void main() {
	vec2 h = texelSize * 0.5;
	vec3 c0 = texture( uSrc, frag_uv + vec2( -h.x, -h.y ) ).rgb;
	vec3 c1 = texture( uSrc, frag_uv + vec2(  h.x, -h.y ) ).rgb;
	vec3 c2 = texture( uSrc, frag_uv + vec2( -h.x,  h.y ) ).rgb;
	vec3 c3 = texture( uSrc, frag_uv + vec2(  h.x,  h.y ) ).rgb;
	out_color = vec4( ( c0 + c1 + c2 + c3 ) * 0.25, 1.0 );
}
