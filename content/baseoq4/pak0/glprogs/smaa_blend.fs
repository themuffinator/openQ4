#version 130

uniform sampler2D ColorTex;
uniform sampler2D BlendTex;
uniform vec2 invTexSize;

in vec2 v_TexCoord;

out vec4 fragColor;

void main() {
	vec2 texcoord = v_TexCoord;

	vec4 a;
	a.x = textureLod( BlendTex, texcoord + vec2( invTexSize.x, 0.0 ), 0.0 ).a;
	a.y = textureLod( BlendTex, texcoord + vec2( 0.0, invTexSize.y ), 0.0 ).g;
	a.wz = textureLod( BlendTex, texcoord, 0.0 ).xz;

	if ( dot( a, vec4( 1.0, 1.0, 1.0, 1.0 ) ) < 0.00001 ) {
		fragColor = textureLod( ColorTex, texcoord, 0.0 );
		return;
	}

	bool horizontal = max( a.x, a.z ) > max( a.y, a.w );
	vec4 blendingOffset = vec4( 0.0, a.y, 0.0, a.w );
	vec2 blendingWeight = a.yw;

	if ( horizontal ) {
		blendingOffset = vec4( a.x, 0.0, a.z, 0.0 );
		blendingWeight = a.xz;
	}

	blendingWeight /= max( dot( blendingWeight, vec2( 1.0, 1.0 ) ), 0.00001 );

	vec4 blendingCoord = blendingOffset * vec4( invTexSize.xy, -invTexSize.xy ) + texcoord.xyxy;
	vec4 color = blendingWeight.x * textureLod( ColorTex, blendingCoord.xy, 0.0 );
	color += blendingWeight.y * textureLod( ColorTex, blendingCoord.zw, 0.0 );

	fragColor = color;
}
