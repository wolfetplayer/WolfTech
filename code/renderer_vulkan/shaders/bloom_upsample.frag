#version 450

layout(set = 0, binding = 0) uniform sampler2D uSrc;

layout(push_constant) uniform Params {
	vec2 texelSize;
};

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

void main() {
	vec2 o = texelSize;
	vec3 c = texture( uSrc, frag_uv ).rgb * 4.0;
	c += texture( uSrc, frag_uv + vec2( -o.x, 0.0 ) ).rgb * 2.0;
	c += texture( uSrc, frag_uv + vec2(  o.x, 0.0 ) ).rgb * 2.0;
	c += texture( uSrc, frag_uv + vec2( 0.0, -o.y ) ).rgb * 2.0;
	c += texture( uSrc, frag_uv + vec2( 0.0,  o.y ) ).rgb * 2.0;
	c += texture( uSrc, frag_uv + vec2( -o.x, -o.y ) ).rgb;
	c += texture( uSrc, frag_uv + vec2(  o.x, -o.y ) ).rgb;
	c += texture( uSrc, frag_uv + vec2( -o.x,  o.y ) ).rgb;
	c += texture( uSrc, frag_uv + vec2(  o.x,  o.y ) ).rgb;
	out_color = vec4( c / 16.0, 1.0 );
}
