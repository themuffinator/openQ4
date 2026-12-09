// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * visionOS CompositorServices foveated stereo panel compositor.
 *
 * Consumes atomic L/R eye pairs + virtual screen layer published by openQ4's
 * shared Vulkan external stereo seam (OpenQ4_VK_StereoPanelSnapshot in
 * src/renderer/Vulkan/vk_VRPresentation.cpp) and composites them onto a
 * world-locked 3D panel with:
 *   - Dedicated AND layered (render_target_array_index + Triangle topology)
 *     eye-tracked foveation Metal pipelines
 *   - Per-eye mipmapped sampling copies (16x anisotropic) + sRGB linearization
 *   - Per-eye surroundings dimming with perceptual 2.2 gamma curve
 *   - Fidelity / supersample diagnostic log (Documents/oq4-3d-fidelity.log)
 *
 * Adapted from rebelancap/openQ4-ios.
 */
#import "openq4_immersive.h"

#import <ARKit/ARKit.h>
#import <Metal/Metal.h>
#import <simd/simd.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#import "../shell/openq4_apple_blackbox.h"

// Must mirror openq4::vk::StereoPanelSnapshot in src/renderer/Vulkan/VulkanStereoPanel.h.
typedef struct openq4StereoPanelSnapshot_s {
	bool		valid;
	uint64_t	generation;
	uint64_t	completedPairs;
	int			width;
	int			height;
	uintptr_t	leftTexture;
	uintptr_t	rightTexture;
	uintptr_t	screenTexture;
	bool		hasScreenLayer;
} openq4StereoPanelSnapshot_t;

extern bool OpenQ4_VK_StereoPanelSnapshot(openq4StereoPanelSnapshot_t *out);
extern void OpenQ4_Vision3D_ImmersiveEnded(void);

volatile int openq4_immStop = 0;
volatile int openq4_immRunning = 0;

static float g_screenDist = 3.6f;
static float g_screenHalfW = 2.75f;
static float g_screenHalfH = 1.55f;
static float g_screenHeight = 0.0f;
static float g_dimSetting = 0.0f;
static float g_dimLevel = 0.0f;
static bool g_haveAnchor = false;
static simd_float4x4 g_frozenHead;
static openq4ImmersiveStats_t g_stats;

void OpenQ4_Immersive_SetPanel(float distMeters, float halfWidthMeters, float halfHeightMeters) {
	if (distMeters >= 1.0f && distMeters <= 8.0f) { g_screenDist = distMeters; }
	if (halfWidthMeters >= 0.6f && halfWidthMeters <= 4.0f) { g_screenHalfW = halfWidthMeters; }
	if (halfHeightMeters >= 0.4f && halfHeightMeters <= 3.0f) { g_screenHalfH = halfHeightMeters; }
}

void OpenQ4_Immersive_SetHeight(float heightMeters) {
	if (heightMeters >= -1.5f && heightMeters <= 10.0f) { g_screenHeight = heightMeters; }
}

void OpenQ4_Immersive_GetPanel(float *distMeters, float *halfWidthMeters,
							   float *halfHeightMeters, float *heightMeters) {
	if (distMeters != NULL) { *distMeters = g_screenDist; }
	if (halfWidthMeters != NULL) { *halfWidthMeters = g_screenHalfW; }
	if (halfHeightMeters != NULL) { *halfHeightMeters = g_screenHalfH; }
	if (heightMeters != NULL) { *heightMeters = g_screenHeight; }
}

void OpenQ4_Immersive_SetDim(float dim01) {
	if (dim01 < 0.0f) { dim01 = 0.0f; }
	if (dim01 > 1.0f) { dim01 = 1.0f; }
	g_dimSetting = dim01;
	// Perceptual 2.2 curve so the surroundings-dimming slider feels uniform.
	g_dimLevel = 1.0f - powf(1.0f - dim01, 2.2f);
}

float OpenQ4_Immersive_GetDim(void) {
	return g_dimSetting;
}

void OpenQ4_Immersive_Recenter(void) {
	g_haveAnchor = false;
}

void OpenQ4_Immersive_GetStats(openq4ImmersiveStats_t *out) {
	if (out != NULL) {
		*out = g_stats;
		out->dimSetting = g_dimSetting;
	}
}

static simd_float4x4 MakeTranslate(float x, float y, float z) {
	simd_float4x4 m = matrix_identity_float4x4;
	m.columns[3] = simd_make_float4(x, y, z, 1.0f);
	return m;
}

static simd_float4x4 MakeScale(float x, float y, float z) {
	simd_float4x4 m = matrix_identity_float4x4;
	m.columns[0].x = x;
	m.columns[1].y = y;
	m.columns[2].z = z;
	return m;
}

static simd_float4x4 MakeScreenAnchor(simd_float4x4 originFromDevice) {
	simd_float3 headPos = originFromDevice.columns[3].xyz;
	simd_float3 fwd = -originFromDevice.columns[2].xyz;
	fwd.y = 0.0f;
	const float len = simd_length(fwd);
	fwd = (len < 1e-4f) ? simd_make_float3(0.0f, 0.0f, -1.0f) : (fwd / len);

	simd_float3 pos = headPos + fwd * g_screenDist;
	pos.y += g_screenHeight;
	simd_float3 normal = simd_normalize(headPos - pos);
	simd_float3 up = simd_make_float3(0.0f, 1.0f, 0.0f);
	simd_float3 right = simd_normalize(simd_cross(up, normal));
	up = simd_cross(normal, right);

	simd_float4x4 m;
	m.columns[0] = simd_make_float4(right, 0.0f);
	m.columns[1] = simd_make_float4(up, 0.0f);
	m.columns[2] = simd_make_float4(normal, 0.0f);
	m.columns[3] = simd_make_float4(pos, 1.0f);
	return m;
}

static NSString *const kOpenQ4PanelShaders =
	@"#include <metal_stdlib>\n"
	 "using namespace metal;\n"
	 "struct PanelParams { float srgbDecode; float hasScreen; };\n"
	 "struct VOut { float4 pos [[position]]; float2 uv; };\n"
	 "vertex VOut oq4_vs(uint vid [[vertex_id]], constant float4x4& mvp [[buffer(0)]]) {\n"
	 "  const float2 p[4] = { float2(-1,-1), float2(1,-1), float2(-1,1), float2(1,1) };\n"
	 "  VOut o; o.pos = mvp * float4(p[vid], 0.0, 1.0);\n"
	 "  o.uv = float2((p[vid].x + 1.0) * 0.5, 1.0 - (p[vid].y + 1.0) * 0.5);\n"
	 "  return o;\n"
	 "}\n"
	 "fragment float4 oq4_fs(VOut in [[stage_in]],\n"
	 "                       texture2d<float> eyeTex [[texture(0)]],\n"
	 "                       texture2d<float> screenTex [[texture(1)]],\n"
	 "                       constant PanelParams& params [[buffer(0)]]) {\n"
	 "  constexpr sampler s(filter::linear, mip_filter::linear, max_anisotropy(16));\n"
	 "  float4 c = eyeTex.sample(s, in.uv);\n"
	 "  if (params.hasScreen > 0.5) {\n"
	 "    float4 ui = screenTex.sample(s, in.uv);\n"
	 "    c.rgb = ui.rgb + c.rgb * (1.0 - ui.a);\n"
	 "  }\n"
	 "  if (params.srgbDecode > 0.5) c.rgb = pow(max(c.rgb, 0.0), float3(2.2));\n"
	 "  return float4(c.rgb, 1.0);\n"
	 "}\n"
	 "vertex float4 oq4_dim_vs(uint vid [[vertex_id]]) {\n"
	 "  const float2 p[3] = { float2(-1,-3), float2(3,1), float2(-1,1) };\n"
	 "  return float4(p[vid], 0.9999, 1.0);\n"
	 "}\n"
	 "fragment float4 oq4_dim_fs(constant float& dim [[buffer(0)]]) {\n"
	 "  return float4(0.0, 0.0, 0.0, dim);\n"
	 "}\n"
	 "struct VOutL { float4 pos [[position]]; float2 uv; uint layer [[render_target_array_index]]; };\n"
	 "vertex VOutL oq4_vs_layered(uint vid [[vertex_id]],\n"
	 "                            constant float4x4& mvp [[buffer(0)]],\n"
	 "                            constant uint& layer [[buffer(1)]]) {\n"
	 "  const float2 p[4] = { float2(-1,-1), float2(1,-1), float2(-1,1), float2(1,1) };\n"
	 "  VOutL o; o.pos = mvp * float4(p[vid], 0.0, 1.0);\n"
	 "  o.uv = float2((p[vid].x + 1.0) * 0.5, 1.0 - (p[vid].y + 1.0) * 0.5);\n"
	 "  o.layer = layer;\n"
	 "  return o;\n"
	 "}\n"
	 "fragment float4 oq4_fs_layered(VOutL in [[stage_in]],\n"
	 "                               texture2d<float> eyeTex [[texture(0)]],\n"
	 "                               texture2d<float> screenTex [[texture(1)]],\n"
	 "                               constant PanelParams& params [[buffer(0)]]) {\n"
	 "  constexpr sampler s(filter::linear, mip_filter::linear, max_anisotropy(16));\n"
	 "  float4 c = eyeTex.sample(s, in.uv);\n"
	 "  if (params.hasScreen > 0.5) {\n"
	 "    float4 ui = screenTex.sample(s, in.uv);\n"
	 "    c.rgb = ui.rgb + c.rgb * (1.0 - ui.a);\n"
	 "  }\n"
	 "  if (params.srgbDecode > 0.5) c.rgb = pow(max(c.rgb, 0.0), float3(2.2));\n"
	 "  return float4(c.rgb, 1.0);\n"
	 "}\n"
	 "struct DOutL { float4 pos [[position]]; uint layer [[render_target_array_index]]; };\n"
	 "vertex DOutL oq4_dim_vs_layered(uint vid [[vertex_id]], constant uint& layer [[buffer(1)]]) {\n"
	 "  const float2 p[3] = { float2(-1,-3), float2(3,1), float2(-1,1) };\n"
	 "  DOutL o; o.pos = float4(p[vid], 0.9999, 1.0); o.layer = layer;\n"
	 "  return o;\n"
	 "}\n"
	 "fragment float4 oq4_dim_fs_layered(DOutL in [[stage_in]], constant float& dim [[buffer(0)]]) {\n"
	 "  (void)in;\n"
	 "  return float4(0.0, 0.0, 0.0, dim);\n"
	 "}\n";

static id<MTLRenderPipelineState> g_pipeDedicated;
static id<MTLRenderPipelineState> g_pipeDimDedicated;
static id<MTLRenderPipelineState> g_pipeLayered;
static id<MTLRenderPipelineState> g_pipeDimLayered;
static id<MTLDepthStencilState> g_depthPanel;
static id<MTLDepthStencilState> g_depthDim;
static id<MTLTexture> g_eyeCopy[2];
static id<MTLTexture> g_screenCopy;
static bool g_fidelityLogged = false;

static void BuildPipelines(id<MTLDevice> dev, MTLPixelFormat colorFmt, MTLPixelFormat depthFmt) {
	NSError *err = nil;
	id<MTLLibrary> lib = [dev newLibraryWithSource:kOpenQ4PanelShaders options:nil error:&err];
	if (lib == nil) {
		OpenQ4_Apple_BlackBoxLog("xr3d: panel Metal shader compile failed: %s",
								 err.localizedDescription.UTF8String);
		return;
	}

	MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
	pd.vertexFunction = [lib newFunctionWithName:@"oq4_vs"];
	pd.fragmentFunction = [lib newFunctionWithName:@"oq4_fs"];
	pd.colorAttachments[0].pixelFormat = colorFmt;
	pd.depthAttachmentPixelFormat = depthFmt;
	g_pipeDedicated = [dev newRenderPipelineStateWithDescriptor:pd error:&err];

	MTLRenderPipelineDescriptor *dp = [MTLRenderPipelineDescriptor new];
	dp.vertexFunction = [lib newFunctionWithName:@"oq4_dim_vs"];
	dp.fragmentFunction = [lib newFunctionWithName:@"oq4_dim_fs"];
	dp.colorAttachments[0].pixelFormat = colorFmt;
	dp.colorAttachments[0].blendingEnabled = YES;
	dp.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
	dp.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
	dp.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
	dp.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOne;
	dp.depthAttachmentPixelFormat = depthFmt;
	g_pipeDimDedicated = [dev newRenderPipelineStateWithDescriptor:dp error:&err];

	// Layered foveation pipelines MUST specify inputPrimitiveTopology = Triangle
	// whenever vertex shaders write [[render_target_array_index]].
	MTLRenderPipelineDescriptor *lp = [MTLRenderPipelineDescriptor new];
	lp.vertexFunction = [lib newFunctionWithName:@"oq4_vs_layered"];
	lp.fragmentFunction = [lib newFunctionWithName:@"oq4_fs_layered"];
	lp.colorAttachments[0].pixelFormat = colorFmt;
	lp.depthAttachmentPixelFormat = depthFmt;
	lp.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
	g_pipeLayered = [dev newRenderPipelineStateWithDescriptor:lp error:&err];

	MTLRenderPipelineDescriptor *ldp = [MTLRenderPipelineDescriptor new];
	ldp.vertexFunction = [lib newFunctionWithName:@"oq4_dim_vs_layered"];
	ldp.fragmentFunction = [lib newFunctionWithName:@"oq4_dim_fs_layered"];
	ldp.colorAttachments[0].pixelFormat = colorFmt;
	ldp.colorAttachments[0].blendingEnabled = YES;
	ldp.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
	ldp.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
	ldp.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
	ldp.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOne;
	ldp.depthAttachmentPixelFormat = depthFmt;
	ldp.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
	g_pipeDimLayered = [dev newRenderPipelineStateWithDescriptor:ldp error:&err];

	MTLDepthStencilDescriptor *dd = [MTLDepthStencilDescriptor new];
	dd.depthCompareFunction = MTLCompareFunctionAlways;
	dd.depthWriteEnabled = YES;
	g_depthPanel = [dev newDepthStencilStateWithDescriptor:dd];
	g_depthDim = [dev newDepthStencilStateWithDescriptor:dd];
}

static id<MTLTexture> EnsureMipmappedCopy(id<MTLTexture> current, id<MTLTexture> source) {
	if (source == nil) {
		return current;
	}
	if (current != nil && current.width == source.width &&
		current.height == source.height && current.pixelFormat == source.pixelFormat) {
		return current;
	}
	MTLTextureDescriptor *td =
		[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:source.pixelFormat
														   width:source.width
														  height:source.height
													   mipmapped:YES];
	td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
	td.storageMode = MTLStorageModePrivate;
	return [source.device newTextureWithDescriptor:td];
}

static void LogFidelityOnce(cp_drawable_t drawable, id<MTLTexture> gameTex) {
	if (g_fidelityLogged || gameTex == nil) {
		return;
	}
	g_fidelityLogged = true;

	cp_view_t view = cp_drawable_get_view(drawable, 0);
	const MTLViewport vp = cp_view_texture_map_get_viewport(cp_view_get_view_texture_map(view));
	simd_float4x4 proj = matrix_identity_float4x4;
	if (__builtin_available(visionOS 2.0, *)) {
		proj = cp_drawable_compute_projection(drawable, cp_axis_direction_convention_right_up_back, 0);
	}
	const double m00 = fabs((double)proj.columns[0].x);
	const double m11 = fabs((double)proj.columns[1].y);
	if (m00 < 1e-6 || m11 < 1e-6 || vp.width < 1.0 || vp.height < 1.0) {
		return;
	}
	const double fovH = 2.0 * atan(1.0 / m00);
	const double fovV = 2.0 * atan(1.0 / m11);
	const double footH = (2.0 * atan(g_screenHalfW / g_screenDist)) * (vp.width / fovH);
	const double footV = (2.0 * atan(g_screenHalfH / g_screenDist)) * (vp.height / fovV);
	const double ssH = footH > 1.0 ? (double)gameTex.width / footH : 0.0;
	const double ssV = footV > 1.0 ? (double)gameTex.height / footV : 0.0;

	NSString *docs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
	if (docs != nil) {
		NSString *report = [NSString stringWithFormat:
			@"openQ4 visionOS 3D Fidelity Report\n"
			 "Drawable logical per eye: %.0fx%.0f\n"
			 "Game panel render target: %lux%lu\n"
			 "Panel footprint: %.0fx%.0f\n"
			 "Supersample ratio: %.2fx H, %.2fx V\n",
			vp.width, vp.height,
			(unsigned long)gameTex.width, (unsigned long)gameTex.height,
			footH, footV, ssH, ssV];
		[report writeToFile:[docs stringByAppendingPathComponent:@"oq4-3d-fidelity.log"]
				 atomically:YES encoding:NSUTF8StringEncoding error:NULL];
	}
	OpenQ4_Apple_BlackBoxLog("xr3d: fidelity supersample %.2fx/%.2fx (%lux%lu)",
							 ssH, ssV, (unsigned long)gameTex.width, (unsigned long)gameTex.height);
}

static void DrawPanelView(
	id<MTLRenderCommandEncoder> enc,
	cp_drawable_t drawable,
	cp_view_t view,
	size_t viewIndex,
	MTLViewport vp,
	simd_float4x4 model,
	simd_float4x4 originFromDevice,
	float srgbDecode,
	bool hasScreenLayer,
	BOOL layered,
	uint32_t layer) {
	[enc setViewport:vp];

	const float dimNow = g_dimLevel;
	id<MTLRenderPipelineState> dimPipe = layered ? g_pipeDimLayered : g_pipeDimDedicated;
	if (dimNow > 0.003f && dimPipe != nil) {
		[enc setRenderPipelineState:dimPipe];
		[enc setDepthStencilState:g_depthDim];
		if (layered) { [enc setVertexBytes:&layer length:sizeof(layer) atIndex:1]; }
		[enc setFragmentBytes:&dimNow length:sizeof(dimNow) atIndex:0];
		[enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
	}

	id<MTLTexture> eyeTex = g_eyeCopy[(viewIndex == 1) ? 1 : 0] ?: g_eyeCopy[0];
	id<MTLRenderPipelineState> pipe = layered ? g_pipeLayered : g_pipeDedicated;
	if (eyeTex != nil && pipe != nil) {
		const simd_float4x4 deviceFromEye = cp_view_get_transform(view);
		const simd_float4x4 eyeFromOrigin = simd_inverse(simd_mul(originFromDevice, deviceFromEye));
		simd_float4x4 proj = matrix_identity_float4x4;
		if (__builtin_available(visionOS 2.0, *)) {
			proj = cp_drawable_compute_projection(drawable, cp_axis_direction_convention_right_up_back, viewIndex);
		}
		const simd_float4x4 mvp = simd_mul(proj, simd_mul(eyeFromOrigin, model));

		struct { float srgbDecode; float hasScreen; } params = {
			srgbDecode, (hasScreenLayer && g_screenCopy != nil) ? 1.0f : 0.0f
		};
		[enc setRenderPipelineState:pipe];
		[enc setDepthStencilState:g_depthPanel];
		[enc setVertexBytes:&mvp length:sizeof(mvp) atIndex:0];
		if (layered) { [enc setVertexBytes:&layer length:sizeof(layer) atIndex:1]; }
		[enc setFragmentBytes:&params length:sizeof(params) atIndex:0];
		[enc setFragmentTexture:eyeTex atIndex:0];
		[enc setFragmentTexture:(g_screenCopy ?: eyeTex) atIndex:1];
		[enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
	}
}

void OpenQ4_Immersive_Run(cp_layer_renderer_t layer_renderer) {
	openq4_immStop = 0;
	openq4_immRunning = 1;
	int notifyEnded = 0;

	id<MTLCommandQueue> queue = nil;
	g_eyeCopy[0] = nil;
	g_eyeCopy[1] = nil;
	g_screenCopy = nil;
	g_haveAnchor = false;
	g_fidelityLogged = false;
	memset(&g_stats, 0, sizeof(g_stats));
	uint64_t lastPairId = 0;

	ar_world_tracking_configuration_t wtc = ar_world_tracking_configuration_create();
	ar_world_tracking_provider_t wtp = ar_world_tracking_provider_create(wtc);
	ar_session_t arSession = ar_session_create();
	ar_data_providers_t providers = ar_data_providers_create_with_data_providers(wtp, NULL);
	ar_session_run(arSession, providers);

	OpenQ4_Apple_BlackBoxLog("xr3d: compositor loop started");

	while (!openq4_immStop) {
		switch (cp_layer_renderer_get_state(layer_renderer)) {
			case cp_layer_renderer_state_paused:
				cp_layer_renderer_wait_until_running(layer_renderer);
				continue;
			case cp_layer_renderer_state_invalidated:
				g_stats.invalidated++;
				notifyEnded = 1;
				openq4_immStop = 1;
				continue;
			case cp_layer_renderer_state_running:
			default:
				break;
		}

		@autoreleasepool {
			cp_frame_t frame = cp_layer_renderer_query_next_frame(layer_renderer);
			if (frame == NULL) { continue; }
			cp_frame_timing_t timing = cp_frame_predict_timing(frame);
			if (timing == NULL) { continue; }
			cp_frame_start_update(frame);
			cp_frame_end_update(frame);
			cp_time_wait_until(cp_frame_timing_get_optimal_input_time(timing));

			cp_frame_start_submission(frame);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
			cp_drawable_t drawable = cp_frame_query_drawable(frame);
#pragma clang diagnostic pop
			if (drawable == NULL) {
				// Abandon invalidated/withheld frame without calling end_submission.
				g_stats.withheldDrawables++;
				continue;
			}

			if (queue == nil) {
				id<MTLTexture> t0 = cp_drawable_get_color_texture(drawable, 0);
				queue = [t0.device newCommandQueue];
				BuildPipelines(t0.device, t0.pixelFormat,
							   cp_drawable_get_depth_texture(drawable, 0).pixelFormat);
				g_stats.drawableWidth = (int)t0.width;
				g_stats.drawableHeight = (int)t0.height;
			}

			const CFTimeInterval presTime = cp_time_to_cf_time_interval(
				cp_frame_timing_get_presentation_time(cp_drawable_get_frame_timing(drawable)));
			ar_device_anchor_t anchor = ar_device_anchor_create();
			const ar_device_anchor_query_status_t anchorStatus =
				ar_world_tracking_provider_query_device_anchor_at_timestamp(wtp, presTime, anchor);
			cp_drawable_set_device_anchor(drawable, anchor);

			if (!g_haveAnchor && anchorStatus == ar_device_anchor_query_status_success && g_stats.frames > 30) {
				g_frozenHead = ar_device_anchor_get_origin_from_anchor_transform(anchor);
				g_haveAnchor = true;
			}

			id<MTLCommandBuffer> cb = [queue commandBuffer];
			openq4StereoPanelSnapshot_t snap;
			memset(&snap, 0, sizeof(snap));
			bool hasScreen = false;
			if (OpenQ4_VK_StereoPanelSnapshot(&snap) && snap.valid) {
				id<MTLTexture> srcL = (__bridge id<MTLTexture>)(void *)snap.leftTexture;
				id<MTLTexture> srcR = (__bridge id<MTLTexture>)(void *)snap.rightTexture;
				id<MTLTexture> srcScreen = snap.hasScreenLayer
					? (__bridge id<MTLTexture>)(void *)snap.screenTexture : nil;
				hasScreen = (srcScreen != nil && srcScreen != srcL);

				id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
				id<MTLTexture> eyes[2] = { srcL, srcR };
				for (int e = 0; e < 2; ++e) {
					if (eyes[e] == nil) { continue; }
					g_eyeCopy[e] = EnsureMipmappedCopy(g_eyeCopy[e], eyes[e]);
					[blit copyFromTexture:eyes[e] toTexture:g_eyeCopy[e]];
					if (g_eyeCopy[e].mipmapLevelCount > 1) {
						[blit generateMipmapsForTexture:g_eyeCopy[e]];
					}
				}
				if (hasScreen) {
					g_screenCopy = EnsureMipmappedCopy(g_screenCopy, srcScreen);
					[blit copyFromTexture:srcScreen toTexture:g_screenCopy];
					if (g_screenCopy.mipmapLevelCount > 1) {
						[blit generateMipmapsForTexture:g_screenCopy];
					}
				}
				[blit endEncoding];
				g_stats.panelWidth = snap.width;
				g_stats.panelHeight = snap.height;
				if (snap.completedPairs != lastPairId) {
					lastPairId = snap.completedPairs;
					g_stats.consumedPairs++;
				}
				LogFidelityOnce(drawable, srcL);
			}

			const size_t views = cp_drawable_get_view_count(drawable);
			const size_t rmCount = cp_drawable_get_rasterization_rate_map_count(drawable);
			g_stats.views = (int)views;
			g_stats.rateMaps = (int)rmCount;

			BOOL layeredDrawable = NO;
			if (views > 1) {
				const size_t t0 = cp_view_texture_map_get_texture_index(
					cp_view_get_view_texture_map(cp_drawable_get_view(drawable, 0)));
				const size_t t1 = cp_view_texture_map_get_texture_index(
					cp_view_get_view_texture_map(cp_drawable_get_view(drawable, 1)));
				layeredDrawable = (t0 == t1);
			}
			g_stats.dedicatedLayout = layeredDrawable ? 0 : 1;
			const BOOL useLayeredPass = layeredDrawable && rmCount > 0 &&
				g_pipeLayered != nil && g_pipeDimLayered != nil;
			g_stats.foveatedLayered = useLayeredPass ? 1 : 0;

			const simd_float4x4 originFromDevice = (anchorStatus == ar_device_anchor_query_status_success)
				? ar_device_anchor_get_origin_from_anchor_transform(anchor)
				: matrix_identity_float4x4;
			const simd_float4x4 placement = g_haveAnchor
				? MakeScreenAnchor(g_frozenHead)
				: MakeTranslate(0.0f, 0.0f, -g_screenDist);
			const simd_float4x4 model = simd_mul(placement, MakeScale(g_screenHalfW, g_screenHalfH, 1.0f));
			const MTLPixelFormat colorFmt = cp_drawable_get_color_texture(drawable, 0).pixelFormat;
			const float srgbDecode = (colorFmt == MTLPixelFormatBGRA8Unorm_sRGB ||
									  colorFmt == MTLPixelFormatRGBA8Unorm_sRGB) ? 1.0f : 0.0f;

			if (useLayeredPass) {
				MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
				rpd.colorAttachments[0].texture = cp_drawable_get_color_texture(drawable, 0);
				rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
				rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
				rpd.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
				rpd.depthAttachment.texture = cp_drawable_get_depth_texture(drawable, 0);
				rpd.depthAttachment.loadAction = MTLLoadActionClear;
				rpd.depthAttachment.storeAction = MTLStoreActionStore;
				rpd.depthAttachment.clearDepth = 0.0;
				rpd.rasterizationRateMap = cp_drawable_get_rasterization_rate_map(drawable, 0);
				rpd.renderTargetArrayLength = views;

				id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rpd];
				for (size_t v = 0; v < views; ++v) {
					cp_view_t view = cp_drawable_get_view(drawable, v);
					cp_view_texture_map_t map = cp_view_get_view_texture_map(view);
					DrawPanelView(enc, drawable, view, v, cp_view_texture_map_get_viewport(map),
								  model, originFromDevice, srgbDecode, hasScreen,
								  YES, (uint32_t)cp_view_texture_map_get_slice_index(map));
				}
				[enc endEncoding];
			} else {
				for (size_t v = 0; v < views; ++v) {
					cp_view_t view = cp_drawable_get_view(drawable, v);
					cp_view_texture_map_t map = cp_view_get_view_texture_map(view);
					const size_t texIdx = cp_view_texture_map_get_texture_index(map);
					const size_t slice = cp_view_texture_map_get_slice_index(map);

					MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
					rpd.colorAttachments[0].texture = cp_drawable_get_color_texture(drawable, texIdx);
					rpd.colorAttachments[0].slice = slice;
					rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
					rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
					rpd.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
					rpd.depthAttachment.texture = cp_drawable_get_depth_texture(drawable, texIdx);
					rpd.depthAttachment.slice = slice;
					rpd.depthAttachment.loadAction = MTLLoadActionClear;
					rpd.depthAttachment.storeAction = MTLStoreActionStore;
					rpd.depthAttachment.clearDepth = 0.0;
					if (v < rmCount) {
						rpd.rasterizationRateMap = cp_drawable_get_rasterization_rate_map(drawable, v);
					}
					id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rpd];
					DrawPanelView(enc, drawable, view, v, cp_view_texture_map_get_viewport(map),
								  model, originFromDevice, srgbDecode, hasScreen, NO, 0);
					[enc endEncoding];
				}
			}

			cp_drawable_encode_present(drawable, cb);
			[cb commit];
			cp_frame_end_submission(frame);
			g_stats.frames++;
		}
	}

	ar_session_stop(arSession);
	g_eyeCopy[0] = nil;
	g_eyeCopy[1] = nil;
	g_screenCopy = nil;
	openq4_immRunning = 0;
	if (notifyEnded) {
		OpenQ4_Vision3D_ImmersiveEnded();
	}
	OpenQ4_Apple_BlackBoxLog("xr3d: compositor loop exited (frames=%d)", g_stats.frames);
}
