uniform sampler2D Scene;
uniform vec2 invTexSize;
uniform float exactEvenDownsample;

vec3 FilteredScene( vec2 uv ) {
	vec2 texel = invTexSize;
	// For even source dimensions (2N x 2M -> N x M), four bilinear taps at
	// (+/-0.75, +/-0.75) texels reproduce the exact 4x4 kernel of the 9-tap
	// 3x3 binomial filter at half the texture fetches.
	if ( exactEvenDownsample > 0.5 ) {
		vec2 o = texel * 0.75;
		vec3 color = texture2D( Scene, uv + vec2( -o.x, -o.y ) ).rgb;
		color += texture2D( Scene, uv + vec2(  o.x, -o.y ) ).rgb;
		color += texture2D( Scene, uv + vec2( -o.x,  o.y ) ).rgb;
		color += texture2D( Scene, uv + vec2(  o.x,  o.y ) ).rgb;
		return color * 0.25;
	}

	vec3 color = texture2D( Scene, uv ).rgb * 0.25;

	color += texture2D( Scene, uv + vec2( texel.x, 0.0 ) ).rgb * 0.125;
	color += texture2D( Scene, uv - vec2( texel.x, 0.0 ) ).rgb * 0.125;
	color += texture2D( Scene, uv + vec2( 0.0, texel.y ) ).rgb * 0.125;
	color += texture2D( Scene, uv - vec2( 0.0, texel.y ) ).rgb * 0.125;

	color += texture2D( Scene, uv + vec2( texel.x, texel.y ) ).rgb * 0.0625;
	color += texture2D( Scene, uv + vec2( -texel.x, texel.y ) ).rgb * 0.0625;
	color += texture2D( Scene, uv + vec2( texel.x, -texel.y ) ).rgb * 0.0625;
	color += texture2D( Scene, uv - vec2( texel.x, texel.y ) ).rgb * 0.0625;

	return color;
}

void main() {
	gl_FragColor = vec4( max( FilteredScene( gl_TexCoord[0].st ), vec3( 0.0 ) ), 1.0 );
}
