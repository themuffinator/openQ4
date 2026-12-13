#include "src/renderer/BlueNoiseCore.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

int gFailures = 0;

void Check( bool cond, const char *label ) {
	if ( !cond ) {
		std::fprintf( stderr, "FAIL: %s\n", label );
		++gFailures;
	}
}

void TestBlueNoiseDeterminismAndDistribution() {
	// A fresh generation against the cached table the renderer reads, which
	// runs the generator on its own: two independent runs that must agree.
	std::vector<uint16_t> a16;
	BlueNoiseCore_GenerateRGBA16( a16 );
	const std::vector<uint16_t> &b16 = BlueNoiseCore_CachedRGBA16();
	Check( a16.size() == static_cast<size_t>( OPENQ4_BLUE_NOISE_TEXELS * 4 ), "rgba16 size" );
	Check( a16 == b16, "rgba16 deterministic" );
	Check( &BlueNoiseCore_CachedRGBA16() == &b16, "rgba16 table is generated once" );

	std::vector<uint8_t> a8;
	BlueNoiseCore_GenerateRGBA8( a8 );
	const std::vector<uint8_t> &b8 = BlueNoiseCore_CachedRGBA8();
	Check( a8.size() == static_cast<size_t>( OPENQ4_BLUE_NOISE_TEXELS * 4 ), "rgba8 size" );
	Check( a8 == b8, "rgba8 deterministic" );
	Check( &BlueNoiseCore_CachedRGBA8() == &b8, "rgba8 table is generated once" );

	// Each channel should have uniform mean ~0.5 and variance ~1/12,
	// with low-frequency power strongly suppressed relative to white noise.
	const int N = OPENQ4_BLUE_NOISE_SIZE;
	for ( int ch = 0; ch < 4; ++ch ) {
		double sum = 0.0;
		double sumSq = 0.0;
		int minV = 255;
		int maxV = 0;
		for ( int i = 0; i < OPENQ4_BLUE_NOISE_TEXELS; ++i ) {
			const int v = static_cast<int>( a8[ static_cast<size_t>( i ) * 4u + static_cast<size_t>( ch ) ] );
			minV = v < minV ? v : minV;
			maxV = v > maxV ? v : maxV;
			const double f = static_cast<double>( v ) / 255.0;
			sum += f;
			sumSq += f * f;
		}
		const double mean = sum / static_cast<double>( OPENQ4_BLUE_NOISE_TEXELS );
		const double var = sumSq / static_cast<double>( OPENQ4_BLUE_NOISE_TEXELS ) - mean * mean;
		Check( minV == 0 && maxV == 255, "rgba8 channel spans full 0..255 range" );
		Check( std::fabs( mean - 0.5 ) < 0.005, "rgba8 channel mean near 0.5" );
		Check( std::fabs( var - ( 1.0 / 12.0 ) ) < 0.005, "rgba8 channel variance near 1/12" );

		// Toroidal 3x3 local average variance is drastically smaller for blue noise
		// than for uncorrelated white noise (~var / 9 = 0.00926).
		double blurSumSq = 0.0;
		for ( int y = 0; y < N; ++y ) {
			for ( int x = 0; x < N; ++x ) {
				double acc = 0.0;
				for ( int dy = -1; dy <= 1; ++dy ) {
					const int py = ( y + dy ) & ( N - 1 );
					for ( int dx = -1; dx <= 1; ++dx ) {
						const int px = ( x + dx ) & ( N - 1 );
						const int idx = ( py * N + px ) * 4 + ch;
						acc += static_cast<double>( a8[ static_cast<size_t>( idx ) ] ) / 255.0;
					}
				}
				const double diff = acc / 9.0 - mean;
				blurSumSq += diff * diff;
			}
		}
		const double blurVar = blurSumSq / static_cast<double>( OPENQ4_BLUE_NOISE_TEXELS );
		Check( blurVar < 0.0025, "blue-noise 3x3 toroidal low-frequency energy suppressed vs white noise" );
	}

	// Channels 0..3 must be decorrelated.
	for ( int c0 = 0; c0 < 4; ++c0 ) {
		for ( int c1 = c0 + 1; c1 < 4; ++c1 ) {
			double cov = 0.0;
			for ( int i = 0; i < OPENQ4_BLUE_NOISE_TEXELS; ++i ) {
				const double v0 = static_cast<double>( a8[ static_cast<size_t>( i ) * 4u + static_cast<size_t>( c0 ) ] ) / 255.0 - 0.5;
				const double v1 = static_cast<double>( a8[ static_cast<size_t>( i ) * 4u + static_cast<size_t>( c1 ) ] ) / 255.0 - 0.5;
				cov += v0 * v1;
			}
			const double corr = ( cov / static_cast<double>( OPENQ4_BLUE_NOISE_TEXELS ) ) / ( 1.0 / 12.0 );
			Check( std::fabs( corr ) < 0.08, "blue-noise channels decorrelated" );
		}
	}
}

void TestVogelDiskAndIncrementalStepping() {
	const int tapCounts[] = { 1, 5, 9, 13 };
	const float testAngles[] = { 0.0f, 0.73f, 2.51f, 5.99f };
	for ( int tapCount : tapCounts ) {
		for ( float phi : testAngles ) {
			float dirX = std::cos( phi );
			float dirY = std::sin( phi );
			double meanX = 0.0;
			double meanY = 0.0;
			const float invCount = 1.0f / static_cast<float>( tapCount );
			for ( int i = 0; i < tapCount; ++i ) {
				float rx = 0.0f, ry = 0.0f, rr = 0.0f;
				BlueNoiseCore_VogelDiskOffset( i, tapCount, phi, rx, ry, rr );
				const float r = std::sqrt( ( static_cast<float>( i ) + 0.5f ) * invCount );
				const float ix = dirX * r;
				const float iy = dirY * r;
				Check( rr > 0.0f && rr < 1.0f, "vogel tap strictly inside unit disk" );
				Check( std::fabs( rx - ix ) < 1e-5f && std::fabs( ry - iy ) < 1e-5f,
					"incremental golden-angle rotation matches trig reference" );
				meanX += ix;
				meanY += iy;

				const float nextX = dirX * OPENQ4_BLUE_NOISE_GOLDEN_COS - dirY * OPENQ4_BLUE_NOISE_GOLDEN_SIN;
				const float nextY = dirX * OPENQ4_BLUE_NOISE_GOLDEN_SIN + dirY * OPENQ4_BLUE_NOISE_GOLDEN_COS;
				dirX = nextX;
				dirY = nextY;
			}
			meanX /= static_cast<double>( tapCount );
			meanY /= static_cast<double>( tapCount );
			if ( tapCount >= 5 ) {
				const double centroidShift = std::sqrt( meanX * meanX + meanY * meanY );
				Check( centroidShift < 0.15, "vogel disk centroid balanced near origin" );
			}
		}
	}
}

void TestTemporalPhase() {
	for ( int f = 0; f < 128; ++f ) {
		Check( BlueNoiseCore_ShadowTemporalPhase( false, f ) == 0.0f,
			"temporal phase is strictly zero when TAA is inactive" );
		const float p = BlueNoiseCore_ShadowTemporalPhase( true, f );
		Check( p >= 0.0f && p < 1.0f, "temporal phase in [0, 1) when TAA is active" );
	}
	Check( BlueNoiseCore_ShadowTemporalPhase( true, 0 ) == BlueNoiseCore_ShadowTemporalPhase( true, 64 ),
		"temporal phase repeats with 64-frame period" );
	// Consecutive frames must be distinct and well-separated.
	for ( int f = 0; f < 63; ++f ) {
		const float p0 = BlueNoiseCore_ShadowTemporalPhase( true, f );
		const float p1 = BlueNoiseCore_ShadowTemporalPhase( true, f + 1 );
		float delta = std::fabs( p1 - p0 );
		if ( delta > 0.5f ) {
			delta = 1.0f - delta;
		}
		Check( delta > 0.35f, "consecutive temporal phases well separated by golden ratio" );
	}
}

} // namespace

int main() {
	TestBlueNoiseDeterminismAndDistribution();
	TestVogelDiskAndIncrementalStepping();
	TestTemporalPhase();
	if ( gFailures != 0 ) {
		std::fprintf( stderr, "BlueNoiseCoreTest: %d failure(s)\n", gFailures );
		return 1;
	}
	std::printf( "BlueNoiseCoreTest: all checks passed\n" );
	return 0;
}
