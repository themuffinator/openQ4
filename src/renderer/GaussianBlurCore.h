// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __GAUSSIANBLURCORE_H__
#define __GAUSSIANBLURCORE_H__

/*
===============================================================================

	Stock Quake 4 GLSL Gaussian blur sample tables shared by the OpenGL and
	Vulkan backends (RB_BindGLSLShaderParm / VK_Exec_BuildAuthoredMaterialUniforms).

===============================================================================
*/

static const int RB_STOCK_GAUSSIAN_SAMPLE_COUNT = 15;

typedef struct rbStockGaussianTables_s {
	int		viewportWidth;
	int		viewportHeight;
	idVec4	sampleOffsets[ RB_STOCK_GAUSSIAN_SAMPLE_COUNT ];
	idVec4	sampleWeights[ RB_STOCK_GAUSSIAN_SAMPLE_COUNT ];
	idVec4	sampleOffsetsHorizontal[ RB_STOCK_GAUSSIAN_SAMPLE_COUNT ];
	idVec4	sampleOffsetsVertical[ RB_STOCK_GAUSSIAN_SAMPLE_COUNT ];
	idVec4	sampleWeights2[ RB_STOCK_GAUSSIAN_SAMPLE_COUNT ];
} rbStockGaussianTables_t;

static ID_INLINE float RB_StockGaussian1D( float offset, float deviation ) {
	const float variance = deviation * deviation;
	const float normalization = 1.0f / idMath::Sqrt( 2.0f * idMath::PI * variance );
	return normalization * idMath::Exp( -( offset * offset ) / ( 2.0f * variance ) );
}

static ID_INLINE void RB_CalculateStockGaussianCoefficients2D( int width, int height, float multiplier,
		idVec4 *sampleOffsets, idVec4 *sampleWeights ) {
	memset( sampleOffsets, 0, sizeof( idVec4 ) * RB_STOCK_GAUSSIAN_SAMPLE_COUNT );
	memset( sampleWeights, 0, sizeof( idVec4 ) * RB_STOCK_GAUSSIAN_SAMPLE_COUNT );

	float totalWeight = 0.0f;
	int count = 0;
	for ( int y = -2; y <= 2 && count < RB_STOCK_GAUSSIAN_SAMPLE_COUNT; y++ ) {
		for ( int x = -2; x <= 2 && count < RB_STOCK_GAUSSIAN_SAMPLE_COUNT; x++ ) {
			if ( abs( x ) + abs( y ) > 2 ) {
				continue;
			}

			const float weight = RB_StockGaussian1D( idMath::Sqrt( static_cast<float>( x * x + y * y ) ), 1.0f );
			sampleOffsets[ count ].Set(
				static_cast<float>( x ) / static_cast<float>( width ),
				static_cast<float>( y ) / static_cast<float>( height ),
				0.0f,
				0.0f );
			sampleWeights[ count ].Set( weight, weight, weight, weight );
			totalWeight += weight;
			count++;
		}
	}

	if ( totalWeight <= 0.0f ) {
		return;
	}

	const float scale = multiplier / totalWeight;
	for ( int i = 0; i < RB_STOCK_GAUSSIAN_SAMPLE_COUNT; i++ ) {
		sampleWeights[ i ] *= scale;
	}
}

static ID_INLINE void RB_CalculateStockGaussianCoefficients1D( int size, float multiplier, float deviation,
		idVec4 *sampleOffsets, idVec4 *sampleWeights ) {
	const int halfSampleCount = ( RB_STOCK_GAUSSIAN_SAMPLE_COUNT + 1 ) / 2;

	memset( sampleOffsets, 0, sizeof( idVec4 ) * RB_STOCK_GAUSSIAN_SAMPLE_COUNT );
	if ( sampleWeights != NULL ) {
		memset( sampleWeights, 0, sizeof( idVec4 ) * RB_STOCK_GAUSSIAN_SAMPLE_COUNT );
	}

	for ( int i = 0; i < halfSampleCount; i++ ) {
		const float offset = static_cast<float>( i ) / static_cast<float>( size );
		sampleOffsets[ i ].Set( offset, 0.0f, 0.0f, 0.0f );

		if ( sampleWeights != NULL ) {
			const float weight = RB_StockGaussian1D( static_cast<float>( i ), deviation ) * multiplier;
			sampleWeights[ i ].Set( weight, weight, weight, 1.0f );
		}
	}

	for ( int i = halfSampleCount; i < RB_STOCK_GAUSSIAN_SAMPLE_COUNT; i++ ) {
		const int mirrorIndex = RB_STOCK_GAUSSIAN_SAMPLE_COUNT - i;
		sampleOffsets[ i ].Set( -sampleOffsets[ mirrorIndex ].x, 0.0f, 0.0f, 0.0f );
		if ( sampleWeights != NULL ) {
			sampleWeights[ i ] = sampleWeights[ mirrorIndex ];
		}
	}
}

static ID_INLINE void RB_UpdateStockGaussianTables( int viewportWidth, int viewportHeight, rbStockGaussianTables_t &tables ) {
	const int width = Max( 1, viewportWidth );
	const int height = Max( 1, viewportHeight );
	if ( width == tables.viewportWidth && height == tables.viewportHeight ) {
		return;
	}

	tables.viewportWidth = width;
	tables.viewportHeight = height;

	RB_CalculateStockGaussianCoefficients2D( width, height, 1.0f,
		tables.sampleOffsets, tables.sampleWeights );
	RB_CalculateStockGaussianCoefficients1D( width, 1.0f, 3.0f,
		tables.sampleOffsetsHorizontal, tables.sampleWeights2 );
	RB_CalculateStockGaussianCoefficients1D( height, 1.0f, 3.0f,
		tables.sampleOffsetsVertical, NULL );

	for ( int i = 0; i < RB_STOCK_GAUSSIAN_SAMPLE_COUNT; i++ ) {
		tables.sampleOffsetsVertical[ i ].y = tables.sampleOffsetsVertical[ i ].x;
		tables.sampleOffsetsVertical[ i ].x = 0.0f;
	}
}

#endif /* !__GAUSSIANBLURCORE_H__ */
