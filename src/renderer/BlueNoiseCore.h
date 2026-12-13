/*
===========================================================================

openQ4 GPL Source Code
Copyright (C) 2026 DarkMatter Productions

This file is part of the openQ4 GPL Source Code.

openQ4 is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

===========================================================================
*/

#ifndef __RENDERER_BLUE_NOISE_CORE_H__
#define __RENDERER_BLUE_NOISE_CORE_H__

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Shared clean-room periodic Void-and-Cluster blue-noise generator (Ulichney
// 1993) and golden-angle Vogel-disk sampling helpers for OpenGL and Vulkan
// shadow filtering (REN-17), ray tracing (RT-08), and output dithering (REN-15).

static const int OPENQ4_BLUE_NOISE_SIZE = 64;
static const int OPENQ4_BLUE_NOISE_TEXELS = OPENQ4_BLUE_NOISE_SIZE * OPENQ4_BLUE_NOISE_SIZE;
static const int OPENQ4_BLUE_NOISE_CHANNELS = 4;

// Golden angle: pi * (3 - sqrt(5)) radians (~137.507764 degrees).
static const float OPENQ4_BLUE_NOISE_GOLDEN_ANGLE = 2.39996322972865332f;
static const float OPENQ4_BLUE_NOISE_GOLDEN_COS = -0.7373688780783200f;
static const float OPENQ4_BLUE_NOISE_GOLDEN_SIN = 0.6754902942615237f;
// Golden ratio conjugate: (sqrt(5) - 1) / 2, for low-discrepancy temporal turns.
static const float OPENQ4_BLUE_NOISE_GOLDEN_RATIO_CONJUGATE = 0.6180339887498949f;
static const float OPENQ4_BLUE_NOISE_TWO_PI = 6.28318530717958648f;
static const int OPENQ4_BLUE_NOISE_TEMPORAL_PERIOD = 64;

// The generator's row arithmetic (idx >> 6, py << 6) and its power-of-two
// index masks assume a 64-texel tile.
static_assert( OPENQ4_BLUE_NOISE_SIZE == 64, "BlueNoiseCore_GenerateRGBA16 assumes a 64x64 tile" );

// The generator chain below has external linkage so that the cached tables
// (BlueNoiseCore_CachedRGBA16/RGBA8) are one copy per module.
inline int BlueNoiseCore_ClampInt( int value, int minVal, int maxVal ) {
	if ( value < minVal ) {
		return minVal;
	}
	if ( value > maxVal ) {
		return maxVal;
	}
	return value;
}

// Generates a deterministic 64x64x4 RGBA16_UNORM periodic Void-and-Cluster
// blue-noise tile. Each channel is an independent permutation of ranks
// 0..4095 mapped to (rank + 0.5) / 4096 in [0, 65535]. Each channel runs
// thousands of whole-tile cluster and void searches; the whole table takes
// about a tenth of a second in an optimized build, so renderer code reads the
// cached tables.
inline void BlueNoiseCore_GenerateRGBA16( std::vector<uint16_t> &outRgba ) {
	static const int N = OPENQ4_BLUE_NOISE_SIZE;
	static const int M = OPENQ4_BLUE_NOISE_TEXELS;
	static const int R = 6;
	static const float SIGMA = 1.9f;
	static const float INV_2SIG2 = 1.0f / ( 2.0f * SIGMA * SIGMA );

	float kern[ 2 * R + 1 ][ 2 * R + 1 ];
	float kernSum = 0.0f;
	for ( int dy = -R; dy <= R; ++dy ) {
		for ( int dx = -R; dx <= R; ++dx ) {
			const float w = std::exp( -static_cast<float>( dx * dx + dy * dy ) * INV_2SIG2 );
			kern[ dy + R ][ dx + R ] = w;
			kernSum += w;
		}
	}

	outRgba.assign( static_cast<size_t>( M ) * static_cast<size_t>( OPENQ4_BLUE_NOISE_CHANNELS ), 0u );

	std::vector<uint8_t> initMask( M );
	std::vector<uint8_t> workMask( M );
	std::vector<float> initEnergy( M );
	std::vector<float> workEnergy( M );
	std::vector<uint16_t> ranks( M );

	auto splatEnergy = [&]( std::vector<float> &e, int idx, float sign ) {
		const int cx = idx & ( N - 1 );
		const int cy = idx >> 6;
		for ( int dy = -R; dy <= R; ++dy ) {
			const int py = ( cy + dy ) & ( N - 1 );
			const int rowOff = py << 6;
			const float *kRow = kern[ dy + R ];
			for ( int dx = -R; dx <= R; ++dx ) {
				const int px = ( cx + dx ) & ( N - 1 );
				e[ rowOff | px ] += sign * kRow[ dx + R ];
			}
		}
	};

	for ( int ch = 0; ch < OPENQ4_BLUE_NOISE_CHANNELS; ++ch ) {
		uint32_t rng = 0x9E3779B9u ^ ( static_cast<uint32_t>( ch + 1 ) * 0x85EBCA6Bu );
		auto nextU32 = [&]() -> uint32_t {
			rng = rng * 747796405u + 2891336453u;
			const uint32_t word = ( ( rng >> ( ( rng >> 28u ) + 4u ) ) ^ rng ) * 277803737u;
			return ( word >> 22u ) ^ word;
		};

		std::fill( initMask.begin(), initMask.end(), 0u );
		std::fill( initEnergy.begin(), initEnergy.end(), 0.0f );
		const int initOnes = M / 10; // ~409 ones
		int placed = 0;
		while ( placed < initOnes ) {
			const int idx = static_cast<int>( nextU32() & ( M - 1 ) );
			if ( initMask[ idx ] == 0u ) {
				initMask[ idx ] = 1u;
				splatEnergy( initEnergy, idx, 1.0f );
				++placed;
			}
		}

		// Phase 0: relax initial binary pattern by swapping tightest cluster with largest void
		for ( int iter = 0; iter < 512; ++iter ) {
			int hiIdx = -1;
			float hiVal = -1e30f;
			for ( int i = 0; i < M; ++i ) {
				if ( initMask[ i ] != 0u && initEnergy[ i ] > hiVal ) {
					hiVal = initEnergy[ i ];
					hiIdx = i;
				}
			}
			if ( hiIdx < 0 ) {
				break;
			}
			initMask[ hiIdx ] = 0u;
			splatEnergy( initEnergy, hiIdx, -1.0f );

			int loIdx = -1;
			float loVal = 1e30f;
			for ( int i = 0; i < M; ++i ) {
				if ( initMask[ i ] == 0u && initEnergy[ i ] < loVal ) {
					loVal = initEnergy[ i ];
					loIdx = i;
				}
			}
			initMask[ loIdx ] = 1u;
			splatEnergy( initEnergy, loIdx, 1.0f );
			if ( loIdx == hiIdx ) {
				break;
			}
		}

		// Phase 1: assign ranks (initOnes - 1) down to 0 by removing tightest cluster
		workMask = initMask;
		workEnergy = initEnergy;
		for ( int r = initOnes - 1; r >= 0; --r ) {
			int hiIdx = 0;
			float hiVal = -1e30f;
			for ( int i = 0; i < M; ++i ) {
				if ( workMask[ i ] != 0u && workEnergy[ i ] > hiVal ) {
					hiVal = workEnergy[ i ];
					hiIdx = i;
				}
			}
			workMask[ hiIdx ] = 0u;
			splatEnergy( workEnergy, hiIdx, -1.0f );
			ranks[ hiIdx ] = static_cast<uint16_t>( r );
		}

		// Phase 2: assign ranks initOnes .. (M/2 - 1) by filling largest void
		workMask = initMask;
		workEnergy = initEnergy;
		for ( int r = initOnes; r < M / 2; ++r ) {
			int loIdx = 0;
			float loVal = 1e30f;
			for ( int i = 0; i < M; ++i ) {
				if ( workMask[ i ] == 0u && workEnergy[ i ] < loVal ) {
					loVal = workEnergy[ i ];
					loIdx = i;
				}
			}
			workMask[ loIdx ] = 1u;
			splatEnergy( workEnergy, loIdx, 1.0f );
			ranks[ loIdx ] = static_cast<uint16_t>( r );
		}

		// Phase 3: assign ranks M/2 .. (M - 1) by removing tightest cluster of zeros
		for ( int i = 0; i < M; ++i ) {
			workEnergy[ i ] = kernSum - workEnergy[ i ];
		}
		for ( int r = M / 2; r < M; ++r ) {
			int hiIdx = 0;
			float hiVal = -1e30f;
			for ( int i = 0; i < M; ++i ) {
				if ( workMask[ i ] == 0u && workEnergy[ i ] > hiVal ) {
					hiVal = workEnergy[ i ];
					hiIdx = i;
				}
			}
			workMask[ hiIdx ] = 1u;
			splatEnergy( workEnergy, hiIdx, -1.0f );
			ranks[ hiIdx ] = static_cast<uint16_t>( r );
		}

		for ( int i = 0; i < M; ++i ) {
			const float norm = ( static_cast<float>( ranks[ i ] ) + 0.5f ) / static_cast<float>( M );
			const int q = BlueNoiseCore_ClampInt( static_cast<int>( norm * 65535.0f + 0.5f ), 0, 65535 );
			outRgba[ static_cast<size_t>( i ) * 4u + static_cast<size_t>( ch ) ] = static_cast<uint16_t>( q );
		}
	}
}

// Quantizes RGBA16_UNORM blue-noise texels to RGBA8_UNORM bytes.
inline void BlueNoiseCore_QuantizeRGBA8( const std::vector<uint16_t> &rgba16, std::vector<uint8_t> &outRgba ) {
	outRgba.resize( rgba16.size() );
	for ( size_t i = 0; i < rgba16.size(); ++i ) {
		const float norm = static_cast<float>( rgba16[ i ] ) * ( 1.0f / 65535.0f );
		outRgba[ i ] = static_cast<uint8_t>( BlueNoiseCore_ClampInt( static_cast<int>( norm * 255.0f + 0.5f ), 0, 255 ) );
	}
}

// Quantizes the 64x64x4 Void-and-Cluster table to RGBA8_UNORM bytes (16 KiB)
// for universal OpenGL and Vulkan 2D nearest-repeat sampling.
inline void BlueNoiseCore_GenerateRGBA8( std::vector<uint8_t> &outRgba ) {
	std::vector<uint16_t> rgba16;
	BlueNoiseCore_GenerateRGBA16( rgba16 );
	BlueNoiseCore_QuantizeRGBA8( rgba16, outRgba );
}

// The same tables, generated once per module on first use and kept until it
// unloads. The output never changes, so image reloads, video restarts and
// every Vulkan shadow or ray-tracing start share one generation instead of
// each running the generator again. Initialization is thread-safe.
inline const std::vector<uint16_t> &BlueNoiseCore_CachedRGBA16() {
	static const std::vector<uint16_t> table = [] {
		std::vector<uint16_t> rgba16;
		BlueNoiseCore_GenerateRGBA16( rgba16 );
		return rgba16;
	}();
	return table;
}

inline const std::vector<uint8_t> &BlueNoiseCore_CachedRGBA8() {
	static const std::vector<uint8_t> table = [] {
		std::vector<uint8_t> rgba8;
		BlueNoiseCore_QuantizeRGBA8( BlueNoiseCore_CachedRGBA16(), rgba8 );
		return rgba8;
	}();
	return table;
}

// Golden-ratio low-discrepancy phase in [0, 1) over a 64-frame cycle.
static inline float BlueNoiseCore_TemporalPhase( int frameCount ) {
	const int slot = frameCount & ( OPENQ4_BLUE_NOISE_TEMPORAL_PERIOD - 1 );
	const float raw = static_cast<float>( slot ) * OPENQ4_BLUE_NOISE_GOLDEN_RATIO_CONJUGATE;
	const float phase = raw - std::floor( raw );
	return ( phase >= 0.0f && phase < 1.0f ) ? phase : 0.0f;
}

// Shadow PCF temporal rotation phase: strictly 0.0 when TAA jitter is inactive
// (deterministic static spatial blue noise), and golden-ratio rotated while
// TAA is active so lower tap counts accumulate cleanly across frames.
static inline float BlueNoiseCore_ShadowTemporalPhase( bool temporalJitterEnabled, int frameCount ) {
	return temporalJitterEnabled ? BlueNoiseCore_TemporalPhase( frameCount ) : 0.0f;
}

// Equal-area golden-angle Vogel disk sample offset in the unit disk.
static inline void BlueNoiseCore_VogelDiskOffset( int sampleIndex, int sampleCount, float rotationRadians,
		float &outX, float &outY, float &outRadius ) {
	const int n = sampleCount > 0 ? sampleCount : 1;
	const int i = BlueNoiseCore_ClampInt( sampleIndex, 0, n - 1 );
	const float radius = std::sqrt( ( static_cast<float>( i ) + 0.5f ) / static_cast<float>( n ) );
	const float theta = static_cast<float>( i ) * OPENQ4_BLUE_NOISE_GOLDEN_ANGLE + rotationRadians;
	outRadius = radius;
	outX = std::cos( theta ) * radius;
	outY = std::sin( theta ) * radius;
}

#endif // __RENDERER_BLUE_NOISE_CORE_H__
