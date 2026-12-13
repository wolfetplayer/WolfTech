#version 450

layout(set = 0, binding = 0) uniform sampler2D uDepth;

layout(push_constant) uniform Params {
	vec4 proj;
	vec4 params;
} pc;

layout(location = 0) in vec2 frag_uv;

layout(location = 0) out vec4 out_color;

const vec2 kDisc[9] = vec2[9](
	vec2( -0.7055767, 0.196515 ),
	vec2( 0.3524343, -0.7791386 ),
	vec2( 0.2391056, 0.9189604 ),
	vec2( -0.07580382, -0.09224417 ),
	vec2( 0.5784913, -0.002528916 ),
	vec2( 0.192888, 0.4064181 ),
	vec2( -0.6335801, -0.5247476 ),
	vec2( -0.5579782, 0.7491854 ),
	vec2( 0.7320465, 0.6317794 )
);

vec3 view_pos( vec2 uv, float depth ) {
	float dist = pc.proj.x / ( depth + pc.proj.y );
	return vec3( ( 2.0 * uv.x - 1.0 ) * dist / pc.proj.z,
	             ( 1.0 - 2.0 * uv.y ) * dist / pc.proj.w,
	             dist );
}

void main() {
	float depth = texture( uDepth, frag_uv ).r;
	vec3 P = view_pos( frag_uv, depth );
	vec3 N = normalize( cross( dFdx( P ), dFdy( P ) ) );

	if ( dot( N, P ) > 0.0 ) {
		N = -N;
	}

	if ( depth <= 1e-6 ) {
		out_color = vec4( 1.0, 0.0, 0.0, 1.0 );
		return;
	}

	float dist = P.z;
	vec2 scale = min( vec2( pc.proj.z, pc.proj.w ) * ( pc.params.x / ( 2.0 * dist ) ), vec2( 0.06 ) );

	float angle = fract( 52.9829189 * fract( dot( gl_FragCoord.xy, vec2( 0.06711056, 0.00583715 ) ) ) ) * 6.2831853;
	float cs = cos( angle );
	float sn = sin( angle );

	float occluded = 0.0;

	for ( int i = 0; i < 9; i++ ) {
		vec2 disc = kDisc[i];
		vec2 offset = vec2( cs * disc.x - sn * disc.y, sn * disc.x + cs * disc.y ) * scale;
		vec3 S = view_pos( frag_uv + offset, texture( uDepth, frag_uv + offset ).r );
		vec3 v = S - P;
		float len = length( v );
		float fade = clamp( ( pc.params.x - len ) / ( pc.params.x * 0.25 ), 0.0, 1.0 );
		occluded += clamp( dot( v, N ) / max( len, 1e-5 ), 0.0, 1.0 ) * fade;
	}

	occluded = occluded / 9.0;

	out_color = vec4( mix( 1.0, 1.0 - occluded, pc.params.y ), 0.0, 0.0, 1.0 );
}
