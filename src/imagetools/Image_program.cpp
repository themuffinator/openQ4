/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company.

This file is part of the Doom 3 BFG Edition GPL Source Code ("Doom 3 BFG Edition Source Code").

Doom 3 BFG Edition Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 BFG Edition Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 BFG Edition Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 BFG Edition Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 BFG Edition Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

/*

all uncompressed
uncompressed normal maps

downsample images

16 meg Dynamic cache

Anisotropic texturing

Trilinear on all
Trilinear on normal maps, bilinear on others
Bilinear on all


Manager

->List
->Print
->Reload( bool force )

*/





// tr_imageprogram.c

// relocated from src/renderer in the Phase B closure: image programs are
// CPU-only image math shared by the engine and the renderer modules
#include "../renderer/Image.h"
#include "ImageTools.h"

/*

Anywhere that an image name is used (diffusemaps, bumpmaps, specularmaps, lights, etc),
an imageProgram can be specified.

This allows load time operations, like heightmap-to-normalmap conversion and image
composition, to be automatically handled in a way that supports timestamped reloads.

*/

/*
=================
R_HeightmapToNormalMap

it is not possible to convert a heightmap into a normal map
properly without knowing the texture coordinate stretching.
We can assume constant and equal ST vectors for walls, but not for characters.
=================
*/
static void R_HeightmapToNormalMap(byte* data, int width, int height, float scale) {
	if (data == NULL || width <= 0 || height <= 0 || (int64)width * height * 4 > 0x7FFFFFFF) {
		return;
	}
	int		i, j;
	byte* depth;

	scale = scale / 256;

	// copy and convert to grey scale
	j = width * height;
	depth = (byte*)R_StaticAlloc(j);
	if (depth == NULL) {
		return;
	}
	for (i = 0; i < j; i++) {
		depth[i] = (data[i * 4] + data[i * 4 + 1] + data[i * 4 + 2]) / 3;
	}

	idVec3	dir, dir2;
	for (i = 0; i < height; i++) {
		const int nextI = (i + 1 < height) ? (i + 1) : 0;
		for (j = 0; j < width; j++) {
			const int nextJ = (j + 1 < width) ? (j + 1) : 0;
			int		d1, d2, d3, d4;
			int		a1, a2, a3, a4;

			// FIXME: look at five points?

			// look at three points to estimate the gradient
			a1 = d1 = depth[i * width + j];
			a2 = d2 = depth[i * width + nextJ];
			a3 = d3 = depth[nextI * width + j];
			a4 = d4 = depth[nextI * width + nextJ];

			d2 -= d1;
			d3 -= d1;

			dir[0] = -d2 * scale;
			dir[1] = -d3 * scale;
			dir[2] = 1;
			dir.NormalizeFast();

			a1 -= a3;
			a4 -= a3;

			dir2[0] = -a4 * scale;
			dir2[1] = a1 * scale;
			dir2[2] = 1;
			dir2.NormalizeFast();

			dir += dir2;
			dir.NormalizeFast();

			a1 = (i * width + j) * 4;
			data[a1 + 0] = (byte)(dir[0] * 127 + 128);
			data[a1 + 1] = (byte)(dir[1] * 127 + 128);
			data[a1 + 2] = (byte)(dir[2] * 127 + 128);
			data[a1 + 3] = 255;
		}
	}


	R_StaticFree(depth);
}


/*
=================
R_ImageScale
=================
*/
static void R_ImageScale(byte* data, int width, int height, float scale[4]) {
	if (data == NULL || width <= 0 || height <= 0 || (int64)width * height * 4 > 0x7FFFFFFF) {
		return;
	}
	int		i, j;
	int		c;

	c = width * height * 4;

	for (i = 0; i < c; i++) {
		const float scaled = data[i] * scale[i & 3];
		if (scaled <= 0.0f) {
			j = 0;
		}
		else if (scaled >= 255.0f) {
			j = 255;
		}
		else {
			j = (int)scaled;
		}
		data[i] = (byte)j;
	}
}

/*
=================
R_InvertAlpha
=================
*/
static void R_InvertAlpha(byte* data, int width, int height) {
	if (data == NULL || width <= 0 || height <= 0 || (int64)width * height * 4 > 0x7FFFFFFF) {
		return;
	}
	int		i;
	int		c;

	c = width * height * 4;

	for (i = 0; i < c; i += 4) {
		data[i + 3] = 255 - data[i + 3];
	}
}

/*
=================
R_InvertColor
=================
*/
static void R_InvertColor(byte* data, int width, int height) {
	if (data == NULL || width <= 0 || height <= 0 || (int64)width * height * 4 > 0x7FFFFFFF) {
		return;
	}
	int		i;
	int		c;

	c = width * height * 4;

	for (i = 0; i < c; i += 4) {
		data[i + 0] = 255 - data[i + 0];
		data[i + 1] = 255 - data[i + 1];
		data[i + 2] = 255 - data[i + 2];
	}
}


/*
===================
R_AddNormalMaps

===================
*/
static void R_AddNormalMaps(byte* data1, int width1, int height1, byte* data2, int width2, int height2) {
	if (data1 == NULL || data2 == NULL || width1 <= 0 || height1 <= 0 || width2 <= 0 || height2 <= 0 ||
		(int64)width1 * height1 * 4 > 0x7FFFFFFF) {
		return;
	}
	int		i, j;
	byte* newMap;

	// resample pic2 to the same size as pic1
	if (width2 != width1 || height2 != height1) {
		newMap = R_Dropsample(data2, width2, height2, width1, height1);
		if (newMap == NULL) {
			return;
		}
		data2 = newMap;
	}
	else {
		newMap = NULL;
	}

	// add the normal change from the second and renormalize
	for (i = 0; i < height1; i++) {
		for (j = 0; j < width1; j++) {
			byte* d1, * d2;
			idVec3	n;
			float   len;

			d1 = data1 + (i * width1 + j) * 4;
			d2 = data2 + (i * width1 + j) * 4;

			n[0] = (d1[0] - 128) / 127.0;
			n[1] = (d1[1] - 128) / 127.0;
			n[2] = (d1[2] - 128) / 127.0;

			// There are some normal maps that blend to 0,0,0 at the edges
			// this screws up compression, so we try to correct that here by instead fading it to 0,0,1
			len = n.LengthFast();
			if (len < 1.0f) {
// jmarshall - prevent negative values going into the square root.
				n[2] = idMath::Sqrt(idMath::ClampFloat(0.0f, 1.0f, 1.0 - (n[0] * n[0]) - (n[1] * n[1])));
// jmarshall end
			}

			n[0] += (d2[0] - 128) / 127.0;
			n[1] += (d2[1] - 128) / 127.0;
			n.Normalize();

			d1[0] = (byte)(n[0] * 127 + 128);
			d1[1] = (byte)(n[1] * 127 + 128);
			d1[2] = (byte)(n[2] * 127 + 128);
			d1[3] = 255;
		}
	}

	if (newMap) {
		R_StaticFree(newMap);
	}
}

/*
================
R_SmoothNormalMap
================
*/
static void R_SmoothNormalMap(byte* data, int width, int height) {
	if (data == NULL || width <= 0 || height <= 0 || (int64)width * height * 4 > 0x7FFFFFFF) {
		return;
	}
	byte* orig;
	int		i, j, k, l;
	idVec3	normal;
	byte* out;
	static float	factors[3][3] = {
		{ 1, 1, 1 },
		{ 1, 1, 1 },
		{ 1, 1, 1 }
	};

	orig = (byte*)R_StaticAlloc(width * height * 4);
	if (orig == NULL) {
		return;
	}
	memcpy(orig, data, width * height * 4);

	for (j = 0; j < height; j++) {
		for (i = 0; i < width; i++) {
			normal = vec3_origin;
			for (l = -1; l < 2; l++) {
				int sy = j + l;
				if (sy < 0) {
					sy += height;
				} else if (sy >= height) {
					sy -= height;
				}
				const byte* rowIn = orig + sy * width * 4;
				for (k = -1; k < 2; k++) {
					int sx = i + k;
					if (sx < 0) {
						sx += width;
					} else if (sx >= width) {
						sx -= width;
					}
					const byte* in = rowIn + sx * 4;

					// ignore 000 and -1 -1 -1
					if (in[0] == 0 && in[1] == 0 && in[2] == 0) {
						continue;
					}
					if (in[0] == 128 && in[1] == 128 && in[2] == 128) {
						continue;
					}

					normal[0] += factors[k + 1][l + 1] * (in[0] - 128);
					normal[1] += factors[k + 1][l + 1] * (in[1] - 128);
					normal[2] += factors[k + 1][l + 1] * (in[2] - 128);
				}
			}
			normal.Normalize();
			out = data + (j * width + i) * 4;
			out[0] = (byte)(128 + 127 * normal[0]);
			out[1] = (byte)(128 + 127 * normal[1]);
			out[2] = (byte)(128 + 127 * normal[2]);
		}
	}

	R_StaticFree(orig);
}


/*
===================
R_ImageAdd

===================
*/
static void R_ImageAdd(byte* data1, int width1, int height1, byte* data2, int width2, int height2) {
	if (data1 == NULL || data2 == NULL || width1 <= 0 || height1 <= 0 || width2 <= 0 || height2 <= 0 ||
		(int64)width1 * height1 * 4 > 0x7FFFFFFF) {
		return;
	}
	int		i, j;
	int		c;
	byte* newMap;

	// resample pic2 to the same size as pic1
	if (width2 != width1 || height2 != height1) {
		newMap = R_Dropsample(data2, width2, height2, width1, height1);
		if (newMap == NULL) {
			return;
		}
		data2 = newMap;
	}
	else {
		newMap = NULL;
	}


	c = width1 * height1 * 4;

	for (i = 0; i < c; i++) {
		j = data1[i] + data2[i];
		if (j > 255) {
			j = 255;
		}
		data1[i] = j;
	}

	if (newMap) {
		R_StaticFree(newMap);
	}
}


// we build a canonical token form of the image program here
// One per thread: image workers parse image programs while the main thread
// parses others (see idImageFileTape).
static thread_local char parseBuffer[MAX_IMAGE_NAME];

/*
===================
AppendToken
===================
*/
static void AppendToken(idToken& token) {
	// add a leading space if not at the beginning
	if (parseBuffer[0]) {
		idStr::Append(parseBuffer, MAX_IMAGE_NAME, " ");
	}
	idStr::Append(parseBuffer, MAX_IMAGE_NAME, token.c_str());
}

/*
===================
MatchAndAppendToken
===================
*/
static void MatchAndAppendToken(idLexer& src, const char* match) {
	if (!src.ExpectTokenString(match)) {
		return;
	}
	// a matched token won't need a leading space
	idStr::Append(parseBuffer, MAX_IMAGE_NAME, match);
}

/*
===================
R_ParseImageProgram_r

If pic is NULL, the timestamps will be filled in, but no image will be generated
If both pic and timestamps are NULL, it will just advance past it, which can be
used to parse an image program from a text stream.
===================
*/
static const int MAX_IMAGE_PROGRAM_DEPTH = 32;
static thread_local int imageProgramParseDepth = 0;

static bool R_ParseImageProgram_r(idLexer& src, byte** pic, int* width, int* height,
	ID_TIME_T* timestamps, textureUsage_t* usage) {
	if (imageProgramParseDepth >= MAX_IMAGE_PROGRAM_DEPTH) {
		common->Warning("R_ParseImageProgram_r: exceeded maximum nesting depth (%d)", MAX_IMAGE_PROGRAM_DEPTH);
		return false;
	}
	struct ScopedImageProgramDepth {
		ScopedImageProgramDepth() { imageProgramParseDepth++; }
		~ScopedImageProgramDepth() { imageProgramParseDepth--; }
	} depthGuard;

	idToken		token;
	float		scale;
	ID_TIME_T		timestamp;

	if (!src.ReadToken(&token)) {
		return false;
	}

	AppendToken(token);

	if (!token.Icmp("heightmap")) {
		MatchAndAppendToken(src, "(");

		if (!R_ParseImageProgram_r(src, pic, width, height, timestamps, usage)) {
			return false;
		}

		MatchAndAppendToken(src, ",");

		src.ReadToken(&token);
		AppendToken(token);
		scale = token.GetFloatValue();

		// process it
		if (pic && *pic && width && height) {
			R_HeightmapToNormalMap(*pic, *width, *height, scale);
			if (usage) {
				*usage = TD_BUMP;
			}
		}

		MatchAndAppendToken(src, ")");
		return true;
	}

	if (!token.Icmp("addnormals")) {
		byte* pic2 = NULL;
		int		width2, height2;

		MatchAndAppendToken(src, "(");

		if (!R_ParseImageProgram_r(src, pic, width, height, timestamps, usage)) {
			return false;
		}

		MatchAndAppendToken(src, ",");

		if (!R_ParseImageProgram_r(src, pic ? &pic2 : NULL, &width2, &height2, timestamps, usage)) {
			if (pic) {
				R_StaticFree(*pic);
				*pic = NULL;
			}
			return false;
		}

		// process it
		if (pic) {
			if (*pic && pic2 && width && height) {
				R_AddNormalMaps(*pic, *width, *height, pic2, width2, height2);
			}
			if (pic2) {
				R_StaticFree(pic2);
			}
			if (usage) {
				*usage = TD_BUMP;
			}
		}

		MatchAndAppendToken(src, ")");
		return true;
	}

	if (!token.Icmp("smoothnormals")) {
		MatchAndAppendToken(src, "(");

		if (!R_ParseImageProgram_r(src, pic, width, height, timestamps, usage)) {
			return false;
		}

		if (pic && *pic && width && height) {
			R_SmoothNormalMap(*pic, *width, *height);
			if (usage) {
				*usage = TD_BUMP;
			}
		}

		MatchAndAppendToken(src, ")");
		return true;
	}

	if (!token.Icmp("add")) {
		byte* pic2 = NULL;
		int		width2, height2;

		MatchAndAppendToken(src, "(");

		if (!R_ParseImageProgram_r(src, pic, width, height, timestamps, usage)) {
			return false;
		}

		MatchAndAppendToken(src, ",");

		if (!R_ParseImageProgram_r(src, pic ? &pic2 : NULL, &width2, &height2, timestamps, usage)) {
			if (pic) {
				R_StaticFree(*pic);
				*pic = NULL;
			}
			return false;
		}

		// process it
		if (pic) {
			if (*pic && pic2 && width && height) {
				R_ImageAdd(*pic, *width, *height, pic2, width2, height2);
			}
			if (pic2) {
				R_StaticFree(pic2);
			}
		}

		MatchAndAppendToken(src, ")");
		return true;
	}

	// openQ4: in the five operations below the inner program can fail and leave
	// *pic NULL with the first image's size still in *width and *height (add
	// and addnormals do, when their second image is missing), and each went on
	// to write through it. They skip the work then, as they always have when
	// the size came back zero.
	if (!token.Icmp("scale")) {
		float	scale[4];
		int		i;

		MatchAndAppendToken(src, "(");

		const bool loaded = R_ParseImageProgram_r(src, pic, width, height, timestamps, usage);

		for (i = 0; i < 4; i++) {
			MatchAndAppendToken(src, ",");
			src.ReadToken(&token);
			AppendToken(token);
			scale[i] = token.GetFloatValue();
		}

		// process it
		if (loaded && pic && *pic) {
			R_ImageScale(*pic, *width, *height, scale);
		}

		MatchAndAppendToken(src, ")");
		return loaded;
	}

	if (!token.Icmp("invertAlpha")) {
		MatchAndAppendToken(src, "(");

		const bool loaded = R_ParseImageProgram_r(src, pic, width, height, timestamps, usage);

		// process it
		if (loaded && pic && *pic) {
			R_InvertAlpha(*pic, *width, *height);
		}

		MatchAndAppendToken(src, ")");
		return loaded;
	}

	if (!token.Icmp("invertColor")) {
		MatchAndAppendToken(src, "(");

		const bool loaded = R_ParseImageProgram_r(src, pic, width, height, timestamps, usage);

		// process it
		if (loaded && pic && *pic) {
			R_InvertColor(*pic, *width, *height);
		}

		MatchAndAppendToken(src, ")");
		return loaded;
	}

	if (!token.Icmp("makeIntensity")) {
		int		i;

		MatchAndAppendToken(src, "(");

		const bool loaded = R_ParseImageProgram_r(src, pic, width, height, timestamps, usage);

		// copy red to green, blue, and alpha
		if (loaded && pic && *pic) {
			if (width && height && *width > 0 && *height > 0 && (int64)*width * *height * 4 <= 0x7FFFFFFF) {
				int		c;
				c = *width * *height * 4;
				for (i = 0; i < c; i += 4) {
					(*pic)[i + 1] =
						(*pic)[i + 2] =
						(*pic)[i + 3] = (*pic)[i];
				}
			}
		}

		MatchAndAppendToken(src, ")");
		return loaded;
	}

	// jmarshall - quake 4 support
	if (!token.Icmp("downsize")) {
		MatchAndAppendToken(src, "(");
		const bool loaded = R_ParseImageProgram_r(src, pic, width, height, timestamps, usage);

		MatchAndAppendToken(src, ",");
		src.ReadToken(&token);
		AppendToken(token);

		MatchAndAppendToken(src, ")");
		return loaded;
	}
	// jmarshall end

	// openQ4: one material-data image from three single-channel maps, so a PBR
	// material with separate occlusion, roughness and metallic maps shades
	// from one texture on every backend. Red = occlusion, green = roughness,
	// blue = metallic, each from its source's red channel, at the largest
	// source size; _white stands for a missing map.
	if (!token.Icmp("packORM")) {
		byte* sources[3] = { NULL, NULL, NULL };
		int		widths[3] = { 0, 0, 0 };
		int		heights[3] = { 0, 0, 0 };
		bool	parsed = true;

		MatchAndAppendToken(src, "(");
		for (int i = 0; parsed && i < 3; i++) {
			if (i > 0) {
				MatchAndAppendToken(src, ",");
			}
			idToken source;
			source.type = 0;
			if (src.ReadToken(&source) && !source.Icmp("_white")) {
				AppendToken(source);
				continue;
			}
			if (source.type == 0) {
				parsed = false;
				break;
			}
			src.UnreadToken(&source);
			parsed = R_ParseImageProgram_r(src, pic ? &sources[i] : NULL, &widths[i], &heights[i], timestamps, usage);
		}

		if (parsed && pic) {
			int outWidth = 0, outHeight = 0;
			for (int i = 0; i < 3; i++) {
				if (sources[i] != NULL) {
					outWidth = Max(outWidth, widths[i]);
					outHeight = Max(outHeight, heights[i]);
				}
			}
			for (int i = 0; parsed && i < 3; i++) {
				if (sources[i] != NULL && (widths[i] != outWidth || heights[i] != outHeight)) {
					byte* resampled = R_ResampleTexture(sources[i], widths[i], heights[i], outWidth, outHeight);
					R_StaticFree(sources[i]);
					sources[i] = resampled;
					parsed = resampled != NULL;
				}
			}
			if (parsed && outWidth > 0 && outHeight > 0 && (int64)outWidth * outHeight * 4 <= 0x7FFFFFFF) {
				*pic = (byte*)R_StaticAlloc(outWidth * outHeight * 4);
				if (*pic != NULL) {
					for (int p = 0; p < outWidth * outHeight; p++) {
						for (int c = 0; c < 3; c++) {
							(*pic)[p * 4 + c] = sources[c] != NULL ? sources[c][p * 4] : 255;
						}
						(*pic)[p * 4 + 3] = 255;
					}
					if (width) {
						*width = outWidth;
					}
					if (height) {
						*height = outHeight;
					}
				} else {
					parsed = false;
				}
			} else {
				// three _white maps carry nothing to pack; the caller keeps them
				parsed = false;
			}
		}
		for (int i = 0; i < 3; i++) {
			if (sources[i] != NULL) {
				R_StaticFree(sources[i]);
			}
		}
		if (!parsed) {
			return false;
		}

		MatchAndAppendToken(src, ")");
		return true;
	}

	// openQ4: a material-data image that carries a height in its alpha, for
	// parallax occlusion mapping. Red, green and blue come from the first
	// source (an ORM image, or _white for scalar-only material data), alpha
	// from the second source's red channel, at the larger source size. Every
	// backend's per-light layout already binds the ORM image, so the height
	// needs no slot of its own.
	if (!token.Icmp("packORMH")) {
		byte* sources[2] = { NULL, NULL };
		int		widths[2] = { 0, 0 };
		int		heights[2] = { 0, 0 };
		bool	parsed = true;

		MatchAndAppendToken(src, "(");
		for (int i = 0; parsed && i < 2; i++) {
			if (i > 0) {
				MatchAndAppendToken(src, ",");
			}
			if (i == 0) {
				idToken source;
				if (!src.ReadToken(&source)) {
					parsed = false;
					break;
				}
				if (!source.Icmp("_white")) {
					AppendToken(source);
					continue;
				}
				src.UnreadToken(&source);
			}
			parsed = R_ParseImageProgram_r(src, pic ? &sources[i] : NULL, &widths[i], &heights[i], timestamps, usage);
		}

		if (parsed && pic) {
			// the height is required; without it there is nothing to pack
			parsed = sources[1] != NULL;
			const int outWidth = Max(widths[1], sources[0] != NULL ? widths[0] : 0);
			const int outHeight = Max(heights[1], sources[0] != NULL ? heights[0] : 0);
			for (int i = 0; parsed && i < 2; i++) {
				if (sources[i] != NULL && (widths[i] != outWidth || heights[i] != outHeight)) {
					byte* resampled = R_ResampleTexture(sources[i], widths[i], heights[i], outWidth, outHeight);
					R_StaticFree(sources[i]);
					sources[i] = resampled;
					parsed = resampled != NULL;
				}
			}
			if (parsed && outWidth > 0 && outHeight > 0 && (int64)outWidth * outHeight * 4 <= 0x7FFFFFFF) {
				*pic = (byte*)R_StaticAlloc(outWidth * outHeight * 4);
				if (*pic != NULL) {
					for (int p = 0; p < outWidth * outHeight; p++) {
						for (int c = 0; c < 3; c++) {
							(*pic)[p * 4 + c] = sources[0] != NULL ? sources[0][p * 4 + c] : 255;
						}
						(*pic)[p * 4 + 3] = sources[1][p * 4];
					}
					if (width) {
						*width = outWidth;
					}
					if (height) {
						*height = outHeight;
					}
				} else {
					parsed = false;
				}
			} else {
				parsed = false;
			}
		}
		for (int i = 0; i < 2; i++) {
			if (sources[i] != NULL) {
				R_StaticFree(sources[i]);
			}
		}
		if (!parsed) {
			return false;
		}

		MatchAndAppendToken(src, ")");
		return true;
	}

	if (!token.Icmp("makeAlpha")) {
		int		i;

		MatchAndAppendToken(src, "(");

		const bool loaded = R_ParseImageProgram_r(src, pic, width, height, timestamps, usage);

		// average RGB into alpha, then set RGB to white
		if (loaded && pic && *pic) {
			if (width && height && *width > 0 && *height > 0 && (int64)*width * *height * 4 <= 0x7FFFFFFF) {
				int		c;
				c = *width * *height * 4;
				for (i = 0; i < c; i += 4) {
					(*pic)[i + 3] = ((*pic)[i + 0] + (*pic)[i + 1] + (*pic)[i + 2]) / 3;
					(*pic)[i + 0] =
						(*pic)[i + 1] =
						(*pic)[i + 2] = 255;
				}
			}
		}

		MatchAndAppendToken(src, ")");
		return loaded;
	}

	// if we are just parsing instead of loading or checking,
	// don't do the R_LoadImage
	if (!timestamps && !pic) {
		return true;
	}

	// load it as an image
	R_LoadImageForUsage(token.c_str(), pic, width, height, &timestamp, true, usage ? *usage : TD_DEFAULT);

	if (timestamp == -1 || (pic != NULL && (*pic == NULL || (width != NULL && *width <= 0) || (height != NULL && *height <= 0)))) {
		if (pic != NULL && *pic != NULL) {
			R_StaticFree(*pic);
			*pic = NULL;
		}
		return false;
	}

	// add this to the timestamp: the newest loose time, or a hash of every
	// part once a pk4 member is involved (FS_CombineContentStamps)
	if (timestamps) {
		*timestamps = FS_CombineContentStamps(*timestamps, timestamp);
	}

	return true;
}


/*
===================
R_LoadImageProgram
===================
*/
bool R_LoadImageProgram(const char* name, byte** pic, int* width, int* height, ID_TIME_T* timestamps, textureUsage_t* usage) {
	if (name == NULL || name[0] == '\0') {
		if (pic) {
			*pic = NULL;
		}
		if (timestamps) {
			*timestamps = FILE_NOT_FOUND_TIMESTAMP;
		}
		return false;
	}
	idLexer src;

	src.LoadMemory(name, idLib::SizeToInt(strlen(name), "R_LoadImageProgram"), name);
	src.SetFlags(LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS | LEXFL_ALLOWPATHNAMES);

	parseBuffer[0] = 0;
	if (timestamps) {
		*timestamps = 0;
	}

	const bool loaded = R_ParseImageProgram_r(src, pic, width, height, timestamps, usage);
	if (!loaded && timestamps) {
		*timestamps = FILE_NOT_FOUND_TIMESTAMP;
	}

	src.FreeSource();
	return loaded;
}

/*
===================
R_ParsePastImageProgram
===================
*/
const char* R_ParsePastImageProgram(idLexer& src) {
	parseBuffer[0] = 0;
	R_ParseImageProgram_r(src, NULL, NULL, NULL, NULL, NULL);
	return parseBuffer;
}
