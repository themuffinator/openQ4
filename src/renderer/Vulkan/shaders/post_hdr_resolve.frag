#version 450

// Reversible Karis HDR MSAA resolve (matching OpenGL R_GL_ResolveHDRMSAATexture).
// Preserves linear averaging bit-for-bit on LDR pixels (maxPeak <= 1.0) and
// exact HDR energy on uniform bright surfaces while preventing overbright PBR
// specular subsamples from blowing out antialiased silhouette edges.
layout(set = 0, binding = 0) uniform sampler2DMS uSource;

layout(std140, set = 6, binding = 0) uniform HDRResolveBlock {
	vec4 params; // x: viewport.x1, y: yStart, z: yStep (+1 lower-origin, -1 top-down), w: sampleCount
} block;

layout(location = 0) out vec4 outColor;

void main() {
	ivec2 texSize = textureSize( uSource );
	int ix = int( block.params.x + 0.5 ) + int( gl_FragCoord.x );
	int yStep = block.params.z < 0.0 ? -1 : 1;
	int iy = int( block.params.y + 0.5 ) + yStep * int( gl_FragCoord.y );
	ivec2 coord = clamp( ivec2( ix, iy ), ivec2( 0 ), max( texSize - ivec2( 1 ), ivec2( 0 ) ) );

	int count = max( int( block.params.w + 0.5 ), 1 );
	vec4 sumLinear = vec4( 0.0 );
	vec3 sumKaris = vec3( 0.0 );
	float maxPeak = 0.0;
	for ( int i = 0; i < count; ++i ) {
		vec4 s = texelFetch( uSource, coord, i );
		vec3 c = s.rgb;
		if ( any( isnan( c ) ) || any( isinf( c ) ) ) {
			c = vec3( 0.0 );
		}
		c = clamp( c, vec3( 0.0 ), vec3( 65504.0 ) );
		float peak = max( max( c.r, c.g ), c.b );
		maxPeak = max( maxPeak, peak );
		sumLinear += vec4( c, s.a );
		sumKaris += c / ( 1.0 + peak );
	}
	float invCount = 1.0 / float( count );
	vec3 linearAvg = sumLinear.rgb * invCount;
	float alphaAvg = sumLinear.a * invCount;
	float hdrBlend = clamp( ( maxPeak - 1.0 ) * 2.0, 0.0, 1.0 );
	if ( hdrBlend <= 0.0 ) {
		outColor = vec4( linearAvg, alphaAvg );
		return;
	}
	vec3 karisCompressed = sumKaris * invCount;
	float karisPeak = max( max( karisCompressed.r, karisCompressed.g ), karisCompressed.b );
	vec3 karisAvg = karisCompressed / max( 1.0 - karisPeak, 1.0 / 65504.0 );
	outColor = vec4( mix( linearAvg, karisAvg, hdrBlend ), alphaAvg );
}
