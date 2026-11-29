// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#include "src/bse/ParticleMath.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)

// Units in the last place between two floats of the same sign region.
static std::int64_t Ulps(float a, float b) {
	std::int32_t x, y;
	std::memcpy(&x, &a, 4);
	std::memcpy(&y, &b, 4);
	const std::int64_t lx = x < 0 ? std::int64_t(INT32_MIN) - x : x, ly = y < 0 ? std::int64_t(INT32_MIN) - y : y;
	return lx > ly ? lx - ly : ly - lx;
}

static bool SameBits(float a, float b) { return std::memcmp(&a, &b, 4) == 0; }

struct Vert { float xyz[3]; unsigned char color[4]; float rest[12]; };

int main() {
	using namespace openq4::bse;
	std::mt19937 random(1234);

	// Sine and cosine against the library, over a particle's rotation in radians:
	// 2 units in the last place with Visual C++, one more allowed for libraries
	// that round differently, and never further than half a unit of 1.
	std::int64_t worst = 0;
	double worstAbs = 0.0;
	for (const float range : {8.0f, 200.0f, SIN_COS_KERNEL_LIMIT - 1.0f}) {
		std::uniform_real_distribution<float> angle(-range, range);
		for (int i = 0; i < 2000000; ++i) {
			const float a = angle(random);
			float s, c;
			SinCos(a, s, c);
			const float rs = std::sin(a), rc = std::cos(a);
			worstAbs = std::fmax(worstAbs, std::fmax(std::fabs(double(s) - rs), std::fabs(double(c) - rc)));
			// near a zero crossing the value is tiny and the error is the reduction's
			if (std::fabs(rs) > 1e-3f) worst = std::max(worst, Ulps(s, rs));
			if (std::fabs(rc) > 1e-3f) worst = std::max(worst, Ulps(c, rc));
		}
	}
	CHECK(worst <= 3);
	CHECK(worstAbs <= 6.0e-8);
	// past the kernel's range, and for values that are not angles, the library answers
	for (const float a : {SIN_COS_KERNEL_LIMIT, -SIN_COS_KERNEL_LIMIT, 123456.0f, -1.0e9f}) {
		float s, c;
		SinCos(a, s, c);
		CHECK(SameBits(s, std::sin(a)) && SameBits(c, std::cos(a)));
	}
	{
		float s, c;
		SinCos(std::numeric_limits<float>::quiet_NaN(), s, c);
		CHECK(std::isnan(s) && std::isnan(c));
		SinCos(0.0f, s, c);
		CHECK(s == 0.0f && c == 1.0f);
	}

	// Colour bytes: the low byte of lrintf for every value, including halves
	// (ties to even), negatives, and values a byte or a long cannot hold.
	for (std::uint32_t bits = 0; bits < 0xFF800000u; bits += 4099) {
		float x;
		std::memcpy(&x, &bits, 4);
		CHECK(RoundToByte(x) == static_cast<unsigned char>(std::lrint(x)));
	}
	const float edges[] = {0.5f, 1.5f, 2.5f, -0.5f, -1.5f, 126.5f, 254.5f, 255.5f, 256.0f, 637.5f, -3.0f, 2147483648.0f,
		-2147483648.0f, 3.0e9f, -3.0e9f, 1.0e30f, -1.0e30f, std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()};
	for (const float x : edges) CHECK(RoundToByte(x) == static_cast<unsigned char>(std::lrint(x)));
	CHECK(RoundToByte(2.5f * 255.0f) == 126);	// 637.5 rounds to 638: a colour past 1 wraps, it is not clamped

	// Bounds: the same bits as adding every point in turn to cleared bounds,
	// including points that are not numbers and signed zeros.
	const float INF = 1.0e30f;	// idMath::INFINITY
	std::uniform_real_distribution<float> coord(-4096.0f, 4096.0f);
	for (const int count : {0, 1, 2, 3, 4, 5, 7, 64, 1000}) {
		for (int round = 0; round < 20; ++round) {
			std::vector<Vert> verts(count + 1);
			for (int i = 0; i < count; ++i) {
				for (int axis = 0; axis < 3; ++axis) {
					const int kind = random() % 40;
					verts[i].xyz[axis] = kind == 0 ? std::numeric_limits<float>::quiet_NaN() : kind == 1 ? -0.0f : kind == 2 ? 0.0f : coord(random);
				}
				for (unsigned char &b : verts[i].color) b = static_cast<unsigned char>(random());
			}
			float mins[3] = {INF, INF, INF}, maxs[3] = {-INF, -INF, -INF};
			float wantMins[3] = {INF, INF, INF}, wantMaxs[3] = {-INF, -INF, -INF};
			for (int i = 0; i < count; ++i) {
				for (int axis = 0; axis < 3; ++axis) {
					if (verts[i].xyz[axis] < wantMins[axis]) wantMins[axis] = verts[i].xyz[axis];
					if (verts[i].xyz[axis] > wantMaxs[axis]) wantMaxs[axis] = verts[i].xyz[axis];
				}
			}
			BoundPositions(verts[0].xyz, sizeof(Vert), count, mins, maxs);
			for (int axis = 0; axis < 3; ++axis) CHECK(SameBits(mins[axis], wantMins[axis]) && SameBits(maxs[axis], wantMaxs[axis]));
		}
	}
	std::printf("BSE particle math: sine and cosine within %d ulp, colour bytes and bounds identical to the scalar code\n", int(worst));
}
