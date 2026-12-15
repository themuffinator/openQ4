// Copyright (C) 2026 DarkMatter Productions
//

/*
===============================================================================

	Vulkan idImage backend (Phase D,
	docs/dev/archive/2026-10-18/plans/2026-07-18-vulkan-phase-d.md).

	Implements the idImage GPU half the GL build keeps in
	OpenGL/gl_Image.cpp. texnum indexes a module-side image table; every
	mip level arrives pre-generated from the CPU side (imagetools), so the
	upload path is staging-buffer copies only. Sampler-side component
	swizzles (fonts' green-alpha, the R8-backed alpha/intensity formats)
	are expressed on the VkImageView.

===============================================================================
*/

#ifdef OPENQ4_RENDERER_VK_MODULE

#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "../RendererResourceSettings.h"

#include "../tr_local.h"
#include "../RenderModuleAPI.h"

#undef snprintf
#undef vsnprintf
#ifndef INT_MAX
#define INT_MAX		2147483647
#endif
#ifndef INT_MIN
#define INT_MIN		( -2147483647 - 1 )
#endif
#ifndef UINT_MAX
#define UINT_MAX	0xffffffffu
#endif
#include <cstdio>
#include "volk.h"
#include "vk_mem_alloc.h"

#include "VulkanDevice.h"
#include "vk_Image.h"
#include "vk_ExecutorHooks.h"

// RGBA16F images (the backend-owned temporal history) read back clamped to
// [0,1], as OpenGL's unsigned-byte readback does.
bool idImage::ReadPixelsRGBA8( idList<byte> &pixels ) {
	pixels.Clear();
	if ( !IsLoaded() || opts.textureType != TT_2D
			|| ( opts.format != FMT_RGBA8 && opts.format != FMT_RGBA16F )
			|| opts.numMSAASamples != 0 || opts.width < 1 || opts.height < 1
			|| opts.width > 8192 || opts.height > 8192 ) {
		return false;
	}
	if ( opts.format == FMT_RGBA8 ) {
		return VK_Exec_ReadImageScreenshot( this, pixels );
	}
	idList<float> values;
	if ( !VK_Exec_ReadLinearScreenshot( this, values ) || values.Num() != opts.width * opts.height * 4 ) {
		return false;
	}
	pixels.SetNum( values.Num() );
	for ( int i = 0; i < values.Num(); i++ ) {
		pixels[i] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, values[i] ) * 255.0f + 0.5f );
	}
	return true;
}

extern idCVar image_anisotropy;
extern idCVar r_vkAnisotropicLodBias;

/*
====================
Image table
====================
*/
static vkImageEntry_t vkImages[ VK_MAX_IMAGES ];
static unsigned int vkImageGenerationCounter = 1;
static bool vkImageTableWarned = false;

int VK_Image_GetResidentCount( void ) {
	int count = 0;
	for ( int i = 0; i < VK_MAX_IMAGES; ++i ) {
		if ( vkImages[ i ].inUse ) { ++count; }
	}
	return count;
}

vkImageEntry_t *VK_Image_GetEntry( unsigned int texnum ) {
	if ( texnum == 0xFFFFFFFFu /* TEXTURE_NOT_LOADED */ || texnum >= VK_MAX_IMAGES || !vkImages[ texnum ].inUse ) {
		return NULL;
	}
	return &vkImages[ texnum ];
}

static int VK_Image_AllocSlot( void ) {
	for ( int i = 0; i < VK_MAX_IMAGES; i++ ) {
		if ( !vkImages[ i ].inUse ) {
			vkImageTableWarned = false;
			return i;
		}
	}
	if ( !vkImageTableWarned ) {
		vkImageTableWarned = true;
		common->Warning( "Vulkan: image table exhausted (%d)", VK_MAX_IMAGES );
	}
	return -1;
}

/*
====================
Format mapping

CPU-side packing (imagetools BinaryImage) is authoritative; this table only
selects the matching VkFormat and the view swizzle that reproduces the GL
sampler-side component mappings.
====================
*/
typedef struct vkFormatInfo_s {
	VkFormat			format;
	int					bytesPerBlock;	// compressed block or texel size
	int					blockDim;		// 1 for uncompressed, 4 for BC
	VkComponentMapping	swizzle;
	// FMT_RGB565 has no Metal equivalent on Intel/AMD Macs, so the upload
	// expands the CPU-side 16-bit texels to RGBA8 instead. Source data stays
	// 2 bytes per texel; bytesPerBlock describes the destination.
	bool				expandRgb565;
} vkFormatInfo_t;

static const VkComponentMapping VK_SWIZZLE_IDENTITY = {
	VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
	VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };

static bool VK_Image_GetFormatInfo( const idImageOpts &opts,
		textureUsage_t usage, vkFormatInfo_t &info ) {
	info.format = VK_FORMAT_UNDEFINED;
	info.bytesPerBlock = 4;
	info.blockDim = 1;
	info.swizzle = VK_SWIZZLE_IDENTITY;
	info.expandRgb565 = false;

	switch ( opts.format ) {
		case FMT_SRGBA8:
			info.format = VK_FORMAT_R8G8B8A8_SRGB;
			info.bytesPerBlock = 4;
			break;
		case FMT_RGBA8:
		case FMT_XRGB8:
			info.format = VK_FORMAT_R8G8B8A8_UNORM;
			info.bytesPerBlock = 4;
			break;
		case FMT_DXT1:
			info.format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
			info.bytesPerBlock = 8;
			info.blockDim = 4;
			break;
		case FMT_DXT5:
			info.format = VK_FORMAT_BC3_UNORM_BLOCK;
			info.bytesPerBlock = 16;
			info.blockDim = 4;
			break;
		case FMT_BC7:
			info.format = VK_FORMAT_BC7_UNORM_BLOCK;
			info.bytesPerBlock = 16;
			info.blockDim = 4;
			break;
		case FMT_BC6H_UF16:
		case FMT_BC6H_SF16:
			// textureCompressionBC covers BC6H with BC7, so the loaders' BPTC
			// gates (glConfig.bptcTextureCompressionAvailable) apply unchanged;
			// alpha samples as 1.0, as RGBA16F's opaque alpha does
			info.format = opts.format == FMT_BC6H_SF16 ? VK_FORMAT_BC6H_SFLOAT_BLOCK : VK_FORMAT_BC6H_UFLOAT_BLOCK;
			info.bytesPerBlock = 16;
			info.blockDim = 4;
			break;
		case FMT_ALPHA:
			// alpha in the red channel: RGB=1, A=R
			info.format = VK_FORMAT_R8_UNORM;
			info.bytesPerBlock = 1;
			info.swizzle.r = VK_COMPONENT_SWIZZLE_ONE;
			info.swizzle.g = VK_COMPONENT_SWIZZLE_ONE;
			info.swizzle.b = VK_COMPONENT_SWIZZLE_ONE;
			info.swizzle.a = VK_COMPONENT_SWIZZLE_R;
			break;
		case FMT_LUM8:
			// luminance: RGB=R, A=1
			info.format = VK_FORMAT_R8_UNORM;
			info.bytesPerBlock = 1;
			info.swizzle.r = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.g = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.b = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.a = VK_COMPONENT_SWIZZLE_ONE;
			break;
		case FMT_INT8:
			// intensity: RGBA=R
			info.format = VK_FORMAT_R8_UNORM;
			info.bytesPerBlock = 1;
			info.swizzle.r = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.g = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.b = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.a = VK_COMPONENT_SWIZZLE_R;
			break;
		case FMT_L8A8:
			// luminance + alpha: RGB=R, A=G
			info.format = VK_FORMAT_R8G8_UNORM;
			info.bytesPerBlock = 2;
			info.swizzle.r = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.g = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.b = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.a = VK_COMPONENT_SWIZZLE_G;
			break;
		case FMT_RGBA16F:
			info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
			info.bytesPerBlock = 8;
			break;
		case FMT_DEPTH:
			info.format = VK_FORMAT_D32_SFLOAT;
			info.bytesPerBlock = 4;
			// Match OpenGL's default GL_DEPTH_TEXTURE_MODE = GL_LUMINANCE
			// (d, d, d, 1) when sampled in colour material stages (e.g.
			// _currentDepth). Attachment views keep identity swizzle below.
			info.swizzle.r = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.g = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.b = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.a = VK_COMPONENT_SWIZZLE_ONE;
			break;
		case FMT_DEPTH_STENCIL:
			// Match the device-selected attachment format. Some Vulkan
			// implementations expose D32S8 but not D24S8; render-target
			// creation must follow the same probe as the swapchain depth.
			info.format = vkCtx.depthFormat != VK_FORMAT_UNDEFINED
					? vkCtx.depthFormat : VK_FORMAT_D24_UNORM_S8_UINT;
			info.bytesPerBlock = 4;
			info.swizzle.r = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.g = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.b = VK_COMPONENT_SWIZZLE_R;
			info.swizzle.a = VK_COMPONENT_SWIZZLE_ONE;
			break;
		case FMT_RGB565:
			// CPU packs big-endian byte pairs (GL compensates with
			// UNPACK_SWAP_BYTES); gameplay-only format, byte-swap when the
			// upload path first meets it (Phase E lightgrid work).
			// Packed 16-bit formats are an Apple-GPU-only Metal feature, so
			// portability implementations without R5G6B5 expand to RGBA8
			// rather than losing every colored light cookie.
			if ( vkCtx.packed565Supported ) {
				info.format = VK_FORMAT_R5G6B5_UNORM_PACK16;
				info.bytesPerBlock = 2;
			} else {
				info.format = VK_FORMAT_R8G8B8A8_UNORM;
				info.bytesPerBlock = 4;
				info.expandRgb565 = true;
			}
			break;
		default:
			common->Warning( "Vulkan: unsupported textureFormat_t %d", (int)opts.format );
			return false;
	}

	// colorFormat refinements
	if ( opts.colorFormat == CFM_GREEN_ALPHA ) {
		// RGB=1, A=G (fonts and green-alpha DXT content)
		info.swizzle.r = VK_COMPONENT_SWIZZLE_ONE;
		info.swizzle.g = VK_COMPONENT_SWIZZLE_ONE;
		info.swizzle.b = VK_COMPONENT_SWIZZLE_ONE;
		info.swizzle.a = VK_COMPONENT_SWIZZLE_G;
	} else if ( usage == TD_BUMP && opts.colorFormat != CFM_NORMAL_DXT5 ) {
		// Legacy interaction programs decode Nx from alpha. Match the GL
		// backend by exposing the authored red channel through alpha for
		// bump maps that were not already packed as RXGB/DXT5 normals.
		info.swizzle.a = VK_COMPONENT_SWIZZLE_R;
	}
	return true;
}

/*
====================
Sampler cache
====================
*/
typedef struct vkSamplerKey_s {
	textureFilter_t	filter;
	textureRepeat_t	repeat;
	bool			mips;
	int				anisotropy;
	int				defaultFilterMode;
	bool			explicitMipChain;
	int				lodBiasStep;	// quarter mips: image_lodbias plus the temporal-upscaling bias
	int				driverBiasMillis;	// thousandths of a mip: the anisotropic driver correction
} vkSamplerKey_t;

/*
====================
VK_Image_AnisotropicDriverBiasMillis

NVIDIA's Vulkan driver filters an anisotropic sampler from blurrier mips than
its OpenGL driver does on the same GPU, and than its own trilinear filter
does for a footprint with no anisotropy at all: with identical sampler state
the frame loses detail as soon as maxAnisotropy passes 1, where OpenGL and
Intel's Vulkan driver gain it (REN-04; docs/dev/temporal-presentation.md).
The top mip and trilinear filtering match OpenGL exactly, so the difference is
the driver's level selection under anisotropy. A negative mip bias on those
samplers restores the OpenGL result; r_vkAnisotropicLodBias scales it, 0 off.
====================
*/
static int VK_Image_AnisotropicDriverBiasMillis( int anisotropy ) {
	if ( anisotropy <= 1 || vkCtx.driverID != (int)VK_DRIVER_ID_NVIDIA_PROPRIETARY ) {
		return 0;
	}
	// Thousandths of a mip at 2x, 4x, 8x and 16x: the bias at which a view
	// straight down onto textured ground holds the detail OpenGL's holds
	// (GeForce RTX 4060 Laptop GPU, 23 November 2026).
	static const int measured[] = { -150, -210, -250, -250 };
	const int level = anisotropy >= 16 ? 3 : anisotropy >= 8 ? 2 : anisotropy >= 4 ? 1 : 0;
	return static_cast<int>( measured[ level ] * idMath::ClampFloat( 0.0f, 2.0f, r_vkAnisotropicLodBias.GetFloat() ) );
}

// Each upscaling LOD-bias step adds a sampler per default-filter address mode,
// and so does each anisotropy, filter mode and driver bias tried in a session:
// nothing evicts, and 160 was within reach of a few texture-filter changes
// with dynamic resolution moving the bias. A sampler is a few bytes of device
// state (maxSamplerAllocationCount is at least 4000).
static const int VK_MAX_SAMPLERS = 1024;
static vkSamplerKey_t vkSamplerKeys[ VK_MAX_SAMPLERS ];
static VkSampler vkSamplers[ VK_MAX_SAMPLERS ];
static int vkNumSamplers = 0;

static VkSampler VK_Image_GetSampler( textureFilter_t filter, textureRepeat_t repeat, bool mips,
		bool explicitMipChain = false, int lodBiasStep = 0 ) {
	const imageFilterState_t defaultFilter = R_GetDefaultImageFilterState();
	const int defaultFilterMode = filter == TF_DEFAULT ? static_cast<int>( defaultFilter.mode ) : -1;
	// Explicit linear/nearest filters select the base level even if the image
	// was uploaded with a mip chain before its sampler state changed. Match
	// GL_LINEAR/GL_NEAREST so reloadImages cannot change which level is used.
	// A generated data chain read with explicit LODs is the exception: its
	// levels are separate data (prefiltered radiance), never a minification.
	explicitMipChain = explicitMipChain && mips && filter == TF_LINEAR;
	if ( !explicitMipChain && ( filter != TF_DEFAULT || !defaultFilter.usesMipmaps ) ) {
		mips = false;
	}
	if ( filter != TF_DEFAULT || !mips ) {
		lodBiasStep = 0;
	}
	int anisotropy = 0;
	if ( vkCtx.samplerAnisotropySupported && filter == TF_DEFAULT && mips && defaultFilter.minLinear ) {
		anisotropy = image_anisotropy.GetInteger();
		if ( anisotropy < 0 ) {
			anisotropy = 0;
		}
		if ( anisotropy > (int)vkCtx.deviceProperties.limits.maxSamplerAnisotropy ) {
			anisotropy = (int)vkCtx.deviceProperties.limits.maxSamplerAnisotropy;
		}
	}

	const int driverBiasMillis = VK_Image_AnisotropicDriverBiasMillis( anisotropy );

	for ( int i = 0; i < vkNumSamplers; i++ ) {
		if ( vkSamplerKeys[ i ].filter == filter && vkSamplerKeys[ i ].repeat == repeat
				&& vkSamplerKeys[ i ].mips == mips && vkSamplerKeys[ i ].anisotropy == anisotropy
				&& vkSamplerKeys[ i ].defaultFilterMode == defaultFilterMode
				&& vkSamplerKeys[ i ].explicitMipChain == explicitMipChain
				&& vkSamplerKeys[ i ].lodBiasStep == lodBiasStep
				&& vkSamplerKeys[ i ].driverBiasMillis == driverBiasMillis ) {
			return vkSamplers[ i ];
		}
	}
	if ( vkNumSamplers >= VK_MAX_SAMPLERS ) {
		// Full: answer with the sampler that differs least. The filter and the
		// address mode decide what a texture looks like at all (the first
		// sampler made, which this used to return, could wrap a clamped image
		// or blur a nearest one); anisotropy and the biases only tune it.
		int best = 0, bestScore = -1;
		for ( int i = 0; i < vkNumSamplers; i++ ) {
			const vkSamplerKey_t &key = vkSamplerKeys[ i ];
			const int score = ( key.repeat == repeat ? 16 : 0 ) + ( key.filter == filter ? 8 : 0 )
				+ ( key.mips == mips ? 4 : 0 ) + ( key.explicitMipChain == explicitMipChain ? 2 : 0 )
				+ ( key.defaultFilterMode == defaultFilterMode ? 1 : 0 );
			if ( score > bestScore ) {
				bestScore = score;
				best = i;
			}
		}
		static bool warned = false;
		if ( !warned ) {
			warned = true;
			R_ImagePolicyObserveError( "Vulkan sampler cache exhausted" );
			common->Warning( "Vulkan: sampler cache exhausted (%d samplers); new filter settings reuse the nearest existing sampler until the renderer restarts", VK_MAX_SAMPLERS );
		}
		return vkSamplers[ best ];
	}

	VkSamplerCreateInfo sci;
	memset( &sci, 0, sizeof( sci ) );
	sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	switch ( filter ) {
		case TF_NEAREST:
			sci.magFilter = VK_FILTER_NEAREST;
			sci.minFilter = VK_FILTER_NEAREST;
			sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			break;
		case TF_LINEAR:
			sci.magFilter = VK_FILTER_LINEAR;
			sci.minFilter = VK_FILTER_LINEAR;
			sci.mipmapMode = explicitMipChain ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
			break;
		default:	// TF_DEFAULT
			sci.magFilter = defaultFilter.magLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
			sci.minFilter = defaultFilter.minLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
			sci.mipmapMode = defaultFilter.mipLinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
			break;
	}
	sci.maxLod = mips ? VK_LOD_CLAMP_NONE : 0.25f;
	if ( ( lodBiasStep != 0 || driverBiasMillis != 0 )
			&& ( !vkCtx.portabilitySubset || vkCtx.portabilitySamplerMipLodBias ) ) {
		const float maxBias = vkCtx.deviceProperties.limits.maxSamplerLodBias;
		sci.mipLodBias = idMath::ClampFloat( -maxBias, maxBias,
			static_cast<float>( lodBiasStep ) / TEMPORAL_LOD_BIAS_STEPS_PER_MIP
			+ static_cast<float>( driverBiasMillis ) * 0.001f );
	}

	VkSamplerAddressMode addressMode = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	switch ( repeat ) {
		case TR_CLAMP:
			addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			break;
		case TR_CLAMP_TO_BORDER:
			addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
			sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
			break;
		case TR_CLAMP_TO_ZERO:
			addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
			sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
			break;
		case TR_CLAMP_TO_ZERO_ALPHA:
			addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
			sci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
			break;
		default:	// TR_REPEAT / TR_MIRRORED_REPEAT
			addressMode = ( repeat == TR_MIRRORED_REPEAT ) ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_REPEAT;
			break;
	}
	sci.addressModeU = addressMode;
	sci.addressModeV = addressMode;
	sci.addressModeW = addressMode;

	if ( vkCtx.samplerAnisotropySupported && anisotropy > 1 ) {
		sci.anisotropyEnable = VK_TRUE;
		sci.maxAnisotropy = (float)anisotropy;
	}

	VkSampler sampler = VK_NULL_HANDLE;
	const VkResult samplerResult = vkCreateSampler( vkCtx.device, &sci, NULL, &sampler );
	if ( samplerResult != VK_SUCCESS ) {
		R_ImagePolicyObserveError( "Vulkan sampler creation failed", samplerResult );
		common->Warning( "Vulkan: sampler creation failed" );
		return vkNumSamplers > 0 ? vkSamplers[ 0 ] : VK_NULL_HANDLE;
	}
	vkSamplerKeys[ vkNumSamplers ].filter = filter;
	vkSamplerKeys[ vkNumSamplers ].repeat = repeat;
	vkSamplerKeys[ vkNumSamplers ].mips = mips;
	vkSamplerKeys[ vkNumSamplers ].anisotropy = anisotropy;
	vkSamplerKeys[ vkNumSamplers ].defaultFilterMode = defaultFilterMode;
	vkSamplerKeys[ vkNumSamplers ].explicitMipChain = explicitMipChain;
	vkSamplerKeys[ vkNumSamplers ].lodBiasStep = lodBiasStep;
	vkSamplerKeys[ vkNumSamplers ].driverBiasMillis = driverBiasMillis;
	vkSamplers[ vkNumSamplers ] = sampler;
	vkNumSamplers++;
	return sampler;
}

/*
====================
VK_Image_AcquireResolveScratch

vkCmdBlitImage cannot read a multisampled source, so a _currentRender capture
taken while the scene renders into an MSAA target has to be resolved first.
vkCmdResolveImage demands a destination of the source's exact format with one
sample, while the capture destination is the front-end's own format, so the
resolve needs its own storage: this image. It is also the blit's source, hence
TRANSFER_SRC as well as TRANSFER_DST. One image, reused every frame, recreated
through the deferred-destroy queue when the render target changes size or
format, and never entered in the image table because it is never sampled.
====================
*/
static vkImageEntry_t vkResolveScratch;

static void VK_Image_ReleaseResolveScratch( bool deferred ) {
	if ( vkResolveScratch.image != VK_NULL_HANDLE ) {
		if ( deferred ) {
			// an in-flight frame may still be reading it
			VK_Device_DeferDestroy( vkResolveScratch.image, vkResolveScratch.attachmentView,
					VK_NULL_HANDLE, vkResolveScratch.allocation );
		} else {
			if ( vkResolveScratch.attachmentView != VK_NULL_HANDLE && vkCtx.device != VK_NULL_HANDLE ) {
				vkDestroyImageView( vkCtx.device, vkResolveScratch.attachmentView, NULL );
			}
			if ( vkCtx.allocator != NULL ) {
				vmaDestroyImage( vkCtx.allocator, vkResolveScratch.image,
						vkResolveScratch.allocation );
			}
		}
	}
	memset( &vkResolveScratch, 0, sizeof( vkResolveScratch ) );
}

/*
====================
VK_Image_AcquireDepthResolveScratch

The depth counterpart of the resolve scratch. A multisampled depth attachment
cannot be blitted or copied into single-sample storage; it has to be resolved
by a render pass (VK_Exec_ResolveDepthImage), so this image is a depth
attachment in the source's exact format, and the source of the flipped blit
into the capture after that. The resolve leaves it shader-readable, hence
SAMPLED.
====================
*/
static vkImageEntry_t vkDepthResolveScratch;

static void VK_Image_ReleaseDepthResolveScratch( bool deferred ) {
	if ( vkDepthResolveScratch.image != VK_NULL_HANDLE ) {
		if ( deferred ) {
			VK_Device_DeferDestroy( vkDepthResolveScratch.image,
					vkDepthResolveScratch.attachmentView, VK_NULL_HANDLE,
					vkDepthResolveScratch.allocation );
		} else {
			if ( vkDepthResolveScratch.attachmentView != VK_NULL_HANDLE ) {
				vkDestroyImageView( vkCtx.device, vkDepthResolveScratch.attachmentView, NULL );
			}
			if ( vkCtx.allocator != NULL ) {
				vmaDestroyImage( vkCtx.allocator, vkDepthResolveScratch.image,
						vkDepthResolveScratch.allocation );
			}
		}
	}
	memset( &vkDepthResolveScratch, 0, sizeof( vkDepthResolveScratch ) );
}

vkImageEntry_t *VK_Image_AcquireDepthResolveScratch( int width, int height,
		VkFormat format ) {
	if ( !vkCtx.initialized || width <= 0 || height <= 0
			|| format == VK_FORMAT_UNDEFINED ) {
		return NULL;
	}
	if ( vkDepthResolveScratch.image != VK_NULL_HANDLE
			&& vkDepthResolveScratch.width == width
			&& vkDepthResolveScratch.height == height
			&& vkDepthResolveScratch.format == format ) {
		return &vkDepthResolveScratch;
	}
	VK_Image_ReleaseDepthResolveScratch( true );

	const VkImageUsageFlags usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
			| VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	const bool hasStencil = format == VK_FORMAT_D16_UNORM_S8_UINT
			|| format == VK_FORMAT_D24_UNORM_S8_UINT
			|| format == VK_FORMAT_D32_SFLOAT_S8_UINT;

	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = format;
	ici.extent.width = (uint32_t)width;
	ici.extent.height = (uint32_t)height;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = usage;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;

	VkImage newImage = VK_NULL_HANDLE;
	VmaAllocation newAllocation = NULL;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci,
			&newImage, &newAllocation, NULL ) != VK_SUCCESS ) {
		static bool warnedCreate = false;
		if ( !warnedCreate ) {
			warnedCreate = true;
			common->Warning( "Vulkan: depth resolve scratch creation failed (%dx%d fmt %d)",
					width, height, (int)format );
		}
		memset( &vkDepthResolveScratch, 0, sizeof( vkDepthResolveScratch ) );
		return NULL;
	}

	VkImageViewCreateInfo vci;
	memset( &vci, 0, sizeof( vci ) );
	vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	vci.image = newImage;
	vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vci.format = format;
	vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT
			| ( hasStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0 );
	vci.subresourceRange.levelCount = 1;
	vci.subresourceRange.layerCount = 1;
	VkImageView attachmentView = VK_NULL_HANDLE;
	if ( vkCreateImageView( vkCtx.device, &vci, NULL, &attachmentView ) != VK_SUCCESS ) {
		vmaDestroyImage( vkCtx.allocator, newImage, newAllocation );
		memset( &vkDepthResolveScratch, 0, sizeof( vkDepthResolveScratch ) );
		return NULL;
	}

	vkDepthResolveScratch.image = newImage;
	vkDepthResolveScratch.allocation = newAllocation;
	vkDepthResolveScratch.view = VK_NULL_HANDLE;
	vkDepthResolveScratch.attachmentView = attachmentView;
	vkDepthResolveScratch.sampler = VK_NULL_HANDLE;
	vkDepthResolveScratch.format = format;
	vkDepthResolveScratch.usage = usage;
	vkDepthResolveScratch.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	vkDepthResolveScratch.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	vkDepthResolveScratch.samples = VK_SAMPLE_COUNT_1_BIT;
	vkDepthResolveScratch.width = width;
	vkDepthResolveScratch.height = height;
	vkDepthResolveScratch.numMips = 1;
	vkDepthResolveScratch.numLayers = 1;
	vkDepthResolveScratch.isCube = false;
	vkDepthResolveScratch.everUploaded = false;
	vkDepthResolveScratch.inUse = false;
	vkDepthResolveScratch.generation = 0;
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE, (uint64_t)newImage, "vk.depthResolveScratch" );
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)attachmentView, "vk.depthResolveScratch.view" );
	return &vkDepthResolveScratch;
}

vkImageEntry_t *VK_Image_AcquireResolveScratch( int width, int height,
		VkFormat format ) {
	if ( !vkCtx.initialized || width <= 0 || height <= 0
			|| format == VK_FORMAT_UNDEFINED ) {
		return NULL;
	}
	if ( vkResolveScratch.image != VK_NULL_HANDLE
			&& vkResolveScratch.width == width
			&& vkResolveScratch.height == height
			&& vkResolveScratch.format == format ) {
		return &vkResolveScratch;
	}
	VK_Image_ReleaseResolveScratch( true );

	VkImageUsageFlags usage =
			VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	const bool wantAttachmentView = ( format == VK_FORMAT_R8G8B8A8_UNORM );
	if ( wantAttachmentView ) {
		usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	}

	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = format;
	ici.extent.width = (uint32_t)width;
	ici.extent.height = (uint32_t)height;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = usage;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;

	VkImage newImage = VK_NULL_HANDLE;
	VmaAllocation newAllocation = NULL;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci,
			&newImage, &newAllocation, NULL ) != VK_SUCCESS ) {
		static bool warnedCreate = false;
		if ( !warnedCreate ) {
			warnedCreate = true;
			common->Warning( "Vulkan: capture resolve scratch creation failed (%dx%d fmt %d)",
					width, height, (int)format );
		}
		memset( &vkResolveScratch, 0, sizeof( vkResolveScratch ) );
		return NULL;
	}

	VkImageView newAttachmentView = VK_NULL_HANDLE;
	if ( wantAttachmentView ) {
		VkImageViewCreateInfo vci;
		memset( &vci, 0, sizeof( vci ) );
		vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		vci.image = newImage;
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = format;
		vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		vci.subresourceRange.levelCount = 1;
		vci.subresourceRange.layerCount = 1;
		if ( vkCreateImageView( vkCtx.device, &vci, NULL, &newAttachmentView ) != VK_SUCCESS ) {
			newAttachmentView = VK_NULL_HANDLE;
		}
	}

	vkResolveScratch.image = newImage;
	vkResolveScratch.allocation = newAllocation;
	vkResolveScratch.view = VK_NULL_HANDLE;
	vkResolveScratch.attachmentView = newAttachmentView;
	vkResolveScratch.sampler = VK_NULL_HANDLE;
	vkResolveScratch.format = format;
	vkResolveScratch.usage = usage;
	vkResolveScratch.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	vkResolveScratch.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	vkResolveScratch.samples = VK_SAMPLE_COUNT_1_BIT;
	vkResolveScratch.width = width;
	vkResolveScratch.height = height;
	vkResolveScratch.numMips = 1;
	vkResolveScratch.numLayers = 1;
	vkResolveScratch.isCube = false;
	vkResolveScratch.everUploaded = false;
	vkResolveScratch.inUse = false;
	vkResolveScratch.generation = 0;
	return &vkResolveScratch;
}

/*
====================
VK_Image_ShutdownAll

Device-shutdown hook: destroys every live image and sampler immediately
(the device is idle by contract when this runs).
====================
*/
static void VK_Image_ReleaseCubeAttachmentViews( vkImageEntry_t &entry, bool defer ) {
	for ( int face = 0; face < 6; face++ ) {
		if ( entry.cubeAttachmentViews[ face ] == VK_NULL_HANDLE ) {
			continue;
		}
		if ( defer ) {
			VK_Device_DeferDestroy( VK_NULL_HANDLE, entry.cubeAttachmentViews[ face ],
					VK_NULL_HANDLE, NULL );
		} else {
			vkDestroyImageView( vkCtx.device, entry.cubeAttachmentViews[ face ], NULL );
		}
		entry.cubeAttachmentViews[ face ] = VK_NULL_HANDLE;
	}
}

VkImageView VK_Image_GetAttachmentView( vkImageEntry_t *entry, int cubeFace ) {
	if ( entry == NULL || !entry->inUse || entry->image == VK_NULL_HANDLE
			|| cubeFace < 0 || cubeFace >= 6 ) {
		return VK_NULL_HANDLE;
	}
	if ( !entry->isCube ) {
		return entry->attachmentView;
	}
	if ( entry->cubeAttachmentViews[ cubeFace ] == VK_NULL_HANDLE ) {
		VkImageViewCreateInfo info;
		memset( &info, 0, sizeof( info ) );
		info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		info.image = entry->image;
		info.viewType = VK_IMAGE_VIEW_TYPE_2D;
		info.format = entry->format;
		info.subresourceRange.aspectMask = entry->aspectMask;
		info.subresourceRange.levelCount = 1;
		info.subresourceRange.baseArrayLayer = (uint32_t)cubeFace;
		info.subresourceRange.layerCount = 1;
		if ( vkCreateImageView( vkCtx.device, &info, NULL,
				&entry->cubeAttachmentViews[ cubeFace ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: cubemap attachment view creation failed (face %d)", cubeFace );
			return VK_NULL_HANDLE;
		}
	}
	return entry->cubeAttachmentViews[ cubeFace ];
}

bool VK_Image_GetRenderTargetAttachments( const idRenderTexture *target, int cubeFace,
		vkRenderTargetAttachments_t &attachments ) {
	memset( &attachments, 0, sizeof( attachments ) );
	if ( !vkCtx.initialized || target == NULL || cubeFace < 0 || cubeFace >= 6
			|| target->GetNumColorImages() > VK_MAX_COLOR_ATTACHMENTS
			|| (uint32_t)target->GetNumColorImages() > vkCtx.deviceProperties.limits.maxColorAttachments
			|| ( target->GetNumColorImages() == 0 && target->GetDepthImage() == NULL ) ) {
		return false;
	}
	attachments.colorCount = (uint32_t)target->GetNumColorImages();
	for ( uint32_t i = 0; i <= attachments.colorCount; i++ ) {
		const bool isDepth = i == attachments.colorCount;
		idImage *image = isDepth ? target->GetDepthImage() : target->GetColorImage( (int)i );
		if ( isDepth && image == NULL ) {
			continue;
		}
		vkImageEntry_t *entry = image != NULL ? VK_Image_GetEntry( image->GetDeviceHandle() ) : NULL;
		const VkImageUsageFlags usage = isDepth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
				: VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		if ( entry == NULL || ( entry->usage & usage ) == 0 || entry->width <= 0 || entry->height <= 0 ) {
			return false;
		}
		if ( i == 0 ) {
			attachments.extent.width = (uint32_t)entry->width;
			attachments.extent.height = (uint32_t)entry->height;
			attachments.samples = entry->samples;
		} else if ( attachments.extent.width != (uint32_t)entry->width
				|| attachments.extent.height != (uint32_t)entry->height
				|| attachments.samples != entry->samples ) {
			return false;
		}
		for ( uint32_t previous = 0; previous < i; previous++ ) {
			if ( attachments.colors[ previous ]->image == entry->image ) {
				return false;
			}
		}
		const VkImageView view = VK_Image_GetAttachmentView( entry, cubeFace );
		if ( view == VK_NULL_HANDLE ) {
			return false;
		}
		if ( isDepth ) {
			attachments.depth = entry;
			attachments.depthView = view;
		} else {
			attachments.colors[ i ] = entry;
			attachments.colorViews[ i ] = view;
		}
	}
	return true;
}

// Textures reduced to fit video memory on this device (see AllocImage).
typedef struct vkTextureBudgetStats_s {
	int			reducedImages;
	uint64_t	requestedBytes;		// what the reduced textures would have used
	uint64_t	allocatedBytes;		// what they use
	bool		warned;				// once per device
} vkTextureBudgetStats_t;

static vkTextureBudgetStats_t vkTextureBudgetStats;

void VK_Image_ShutdownAll( void ) {
	R_RenderThread_Sync( "image" );
	for ( int i = 0; i < VK_MAX_IMAGES; i++ ) {
		if ( !vkImages[ i ].inUse ) {
			continue;
		}
		VK_Image_ReleaseCubeAttachmentViews( vkImages[ i ], false );
		if ( vkImages[ i ].view != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkImages[ i ].view, NULL );
		}
		if ( vkImages[ i ].attachmentView != VK_NULL_HANDLE
				&& vkImages[ i ].attachmentView != vkImages[ i ].view ) {
			vkDestroyImageView( vkCtx.device, vkImages[ i ].attachmentView, NULL );
		}
		if ( vkImages[ i ].image != VK_NULL_HANDLE && vkCtx.allocator != NULL ) {
			vmaDestroyImage( vkCtx.allocator, vkImages[ i ].image, vkImages[ i ].allocation );
		}
		memset( &vkImages[ i ], 0, sizeof( vkImages[ i ] ) );
	}
	VK_Image_ReleaseResolveScratch( false );
	VK_Image_ReleaseDepthResolveScratch( false );
	// the next device counts its own reductions and warns once again
	memset( &vkTextureBudgetStats, 0, sizeof( vkTextureBudgetStats ) );
	for ( int i = 0; i < vkNumSamplers; i++ ) {
		vkDestroySampler( vkCtx.device, vkSamplers[ i ], NULL );
	}
	vkNumSamplers = 0;
}

/*
====================
idImage::PurgeImage
====================
*/
void idImage::PurgeImage( void ) {
	if ( !R_ImagePolicyContentMutation() ) return;
	R_RenderThread_Sync( "image" );
	vkImageEntry_t *entry = VK_Image_GetEntry( texnum );
	if ( entry != NULL ) {
		// the image may still be referenced by an in-flight frame
		VK_Image_ReleaseCubeAttachmentViews( *entry, true );
		VK_Device_DeferDestroy( entry->image, entry->view, VK_NULL_HANDLE, entry->allocation,
				entry->attachmentView != entry->view ? entry->attachmentView : VK_NULL_HANDLE );
		memset( entry, 0, sizeof( *entry ) );
	}
	texnum = TEXTURE_NOT_LOADED;
}

static VkSampleCountFlagBits VK_Image_SelectSampleCount( const idImageOpts &imageOpts,
		VkFormat format, VkImageAspectFlags aspectMask, VkImageUsageFlags usage,
		VkImageCreateFlags flags, bool attachmentCapable ) {
	if ( !attachmentCapable || imageOpts.textureType != TT_2D
			|| imageOpts.numMSAASamples <= 1 ) {
		return VK_SAMPLE_COUNT_1_BIT;
	}

	// Color and depth/stencil images form one forward render target and must
	// receive an identical count. The game retries lower tiers if the exact
	// color and depth formats disagree, while this global intersection avoids
	// selecting a tier no framebuffer combination can support.
	VkSampleCountFlags supported =
			vkCtx.deviceProperties.limits.framebufferColorSampleCounts
			& vkCtx.deviceProperties.limits.framebufferDepthSampleCounts;
	if ( ( aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT ) != 0 ) {
		supported &= vkCtx.deviceProperties.limits.framebufferStencilSampleCounts;
	}

	VkPhysicalDeviceImageFormatInfo2 formatInfo;
	memset( &formatInfo, 0, sizeof( formatInfo ) );
	formatInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
	formatInfo.format = format;
	formatInfo.type = VK_IMAGE_TYPE_2D;
	formatInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	formatInfo.usage = usage;
	formatInfo.flags = flags;

	VkImageFormatProperties2 imageProperties;
	memset( &imageProperties, 0, sizeof( imageProperties ) );
	imageProperties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
	if ( vkGetPhysicalDeviceImageFormatProperties2(
			vkCtx.physicalDevice, &formatInfo, &imageProperties ) != VK_SUCCESS ) {
		return VK_SAMPLE_COUNT_1_BIT;
	}
	supported &= imageProperties.imageFormatProperties.sampleCounts;

	static const struct {
		int samples;
		VkSampleCountFlagBits bit;
	} choices[] = {
		{ 8, VK_SAMPLE_COUNT_8_BIT },
		{ 4, VK_SAMPLE_COUNT_4_BIT },
		{ 2, VK_SAMPLE_COUNT_2_BIT },
	};
	for ( int i = 0; i < (int)( sizeof( choices ) / sizeof( choices[ 0 ] ) ); i++ ) {
		if ( choices[ i ].samples <= imageOpts.numMSAASamples && ( supported & choices[ i ].bit ) != 0 ) {
			return choices[ i ].bit;
		}
	}
	return VK_SAMPLE_COUNT_1_BIT;
}

static int VK_Image_SampleCountInteger( VkSampleCountFlagBits samples ) {
	switch ( samples ) {
		case VK_SAMPLE_COUNT_64_BIT: return 64;
		case VK_SAMPLE_COUNT_32_BIT: return 32;
		case VK_SAMPLE_COUNT_16_BIT: return 16;
		case VK_SAMPLE_COUNT_8_BIT: return 8;
		case VK_SAMPLE_COUNT_4_BIT: return 4;
		case VK_SAMPLE_COUNT_2_BIT: return 2;
		default: return 0;
	}
}

/*
====================
Texture video-memory budget (#217, #231)

An OpenGL driver quietly moves textures that do not fit in video memory to
system memory. Vulkan leaves that to the application: past the device-local
budget, allocations fail or land in memory the driver must keep paging, and
an uncompressed high-resolution texture pack (16 GB of textures on a 12 GB
NVIDIA card) lost the device in the upload batch that followed. So a
file-backed, mipmapped material texture is allocated without its top levels
once the device-local heap fills up. The levels it keeps are the lower mips
the loader decoded anyway, so it is the same texture at a lower resolution;
SubImageUpload drops the uploads of the levels the image does not hold.

The reduction ramps up with pressure instead of waiting for a full heap. A
level load allocates hundreds of textures in name order, and leaving the first
ones whole while cutting the last ones to a few texels would look far worse
than taking a level or two off many of them.
====================
*/
static idCVar r_vkTextureMemoryLimit( "r_vkTextureMemoryLimit", "0", CVAR_RENDERER | CVAR_INTEGER,
	"MiB of device-local video memory Vulkan fills before it loads textures at reduced resolution; "
	"0 uses 90% of the driver's budget", 0, 1048576 );

static VkDeviceSize VK_Image_EstimateBytes( const vkFormatInfo_t &info, int width, int height, int levels, int layers ) {
	VkDeviceSize bytes = 0;
	for ( int level = 0; level < levels; level++ ) {
		const VkDeviceSize blocksWide = (VkDeviceSize)( ( Max( 1, width >> level ) + info.blockDim - 1 ) / info.blockDim );
		const VkDeviceSize blocksHigh = (VkDeviceSize)( ( Max( 1, height >> level ) + info.blockDim - 1 ) / info.blockDim );
		bytes += blocksWide * blocksHigh * (VkDeviceSize)info.bytesPerBlock;
	}
	return bytes * (VkDeviceSize)layers;
}

// Top levels to leave out of a texture, given the device-local heap's usage and
// the limit textures may fill it to. From 80% of the limit a texture loses one
// level, from 90% two and from 97% three, while it stays at least 256 texels on
// its longer side; one that would still not fit loses more, down to 64 texels.
// The last level always stays.
static int VK_Image_ChooseDroppedLevels( VkDeviceSize usage, VkDeviceSize limit, const vkFormatInfo_t &info,
		int width, int height, int levels, int layers ) {
	const int pressureFloor = 256;
	const int fitFloor = 64;
	if ( limit == 0 || levels <= 1 ) {
		return 0;
	}
	const double pressure = (double)usage / (double)limit;
	const int wanted = pressure < 0.80 ? 0 : pressure < 0.90 ? 1 : pressure < 0.97 ? 2 : 3;
	int dropped = 0;
	while ( dropped + 1 < levels ) {
		const int nextDimension = Max( width, height ) >> ( dropped + 1 );
		const bool fits = usage + VK_Image_EstimateBytes( info, Max( 1, width >> dropped ), Max( 1, height >> dropped ),
				levels - dropped, layers ) <= limit;
		if ( !( ( dropped < wanted && nextDimension >= pressureFloor ) || ( !fits && nextDimension >= fitFloor ) ) ) {
			break;
		}
		dropped++;
	}
	return dropped;
}

// The largest device-local heap, which is where VMA places sampled images.
// With VK_EXT_memory_budget the usage and budget come from the driver and
// count every allocation the process made; without it VMA reports its own
// allocations against 80% of the heap.
static bool VK_Image_DeviceLocalBudget( VkDeviceSize &usage, VkDeviceSize &limit, VkDeviceSize &budget ) {
	const VkPhysicalDeviceMemoryProperties *properties = NULL;
	if ( vkCtx.allocator == NULL ) {
		return false;
	}
	vmaGetMemoryProperties( vkCtx.allocator, &properties );
	if ( properties == NULL ) {
		return false;
	}
	VmaBudget budgets[ VK_MAX_MEMORY_HEAPS ];
	memset( budgets, 0, sizeof( budgets ) );
	vmaGetHeapBudgets( vkCtx.allocator, budgets );
	int heap = -1;
	for ( uint32_t i = 0; i < properties->memoryHeapCount && i < VK_MAX_MEMORY_HEAPS; i++ ) {
		if ( ( properties->memoryHeaps[ i ].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ) != 0
				&& ( heap < 0 || properties->memoryHeaps[ i ].size > properties->memoryHeaps[ heap ].size ) ) {
			heap = (int)i;
		}
	}
	if ( heap < 0 ) {
		return false;
	}
	usage = budgets[ heap ].usage;
	budget = budgets[ heap ].budget;
	const int limitMiB = r_vkTextureMemoryLimit.GetInteger();
	limit = limitMiB > 0 ? (VkDeviceSize)limitMiB << 20 : budget / 10 * 9;
	return true;
}

bool VK_Image_GetDeviceLocalBudget( VkDeviceSize &usage, VkDeviceSize &limit, VkDeviceSize &budget, bool &explicitLimit ) {
	explicitLimit = r_vkTextureMemoryLimit.GetInteger() > 0;
	return VK_Image_DeviceLocalBudget( usage, limit, budget );
}

static int VK_Image_BudgetDroppedLevels( const vkFormatInfo_t &info, int width, int height, int levels, int layers ) {
	VkDeviceSize usage = 0, limit = 0, budget = 0;
	if ( !VK_Image_DeviceLocalBudget( usage, limit, budget ) ) {
		return 0;
	}
	return VK_Image_ChooseDroppedLevels( usage, limit, info, width, height, levels, layers );
}

static void VK_Image_NoteBudgetReduction( const vkFormatInfo_t &info, int width, int height, int levels,
		int layers, int droppedLevels ) {
	vkTextureBudgetStats.reducedImages++;
	vkTextureBudgetStats.requestedBytes += VK_Image_EstimateBytes( info, width, height, levels, layers );
	vkTextureBudgetStats.allocatedBytes += VK_Image_EstimateBytes( info, Max( 1, width >> droppedLevels ),
			Max( 1, height >> droppedLevels ), levels - droppedLevels, layers );
	if ( vkTextureBudgetStats.warned ) {
		return;
	}
	vkTextureBudgetStats.warned = true;
	VkDeviceSize usage = 0, limit = 0, budget = 0;
	VK_Image_DeviceLocalBudget( usage, limit, budget );
	common->Warning( "Vulkan: textures do not fit in video memory (%u of %u MiB in use); loading them at reduced "
			"resolution to fit. Compressed textures (image_usePrecompressedTextures 1) or image_downSize avoid this; "
			"rendererVulkanMemoryInfo counts the reduced textures",
			(unsigned int)( usage >> 20 ), (unsigned int)( limit >> 20 ) );
}

void VK_Image_PrintTextureBudget( void ) {
	VkDeviceSize usage = 0, limit = 0, budget = 0;
	if ( !VK_Image_DeviceLocalBudget( usage, limit, budget ) ) {
		return;
	}
	common->Printf( "Vulkan textures: device-local %.1f of %.1f MiB limit (%s, budget %.1f MiB); %d reduced to fit "
			"video memory (%.1f MiB instead of %.1f MiB)\n",
			(double)usage / ( 1024.0 * 1024.0 ), (double)limit / ( 1024.0 * 1024.0 ),
			r_vkTextureMemoryLimit.GetInteger() > 0 ? "r_vkTextureMemoryLimit" : "90% of budget",
			(double)budget / ( 1024.0 * 1024.0 ), vkTextureBudgetStats.reducedImages,
			(double)vkTextureBudgetStats.allocatedBytes / ( 1024.0 * 1024.0 ),
			(double)vkTextureBudgetStats.requestedBytes / ( 1024.0 * 1024.0 ) );
}

// One level of a volume or array, as the GPU holds it.
bool R_ImageFormatAllowedInVolume( textureFormat_t format ) {
	if ( !vkCtx.initialized ) {
		return false;
	}
	idImageOpts probe;
	probe.textureType = TT_3D;
	probe.format = format;
	vkFormatInfo_t info;
	if ( !VK_Image_GetFormatInfo( probe, TD_DEFAULT, info ) ) {
		return false;
	}
	VkImageFormatProperties properties;
	memset( &properties, 0, sizeof( properties ) );
	return vkGetPhysicalDeviceImageFormatProperties( vkCtx.physicalDevice, info.format, VK_IMAGE_TYPE_3D, VK_IMAGE_TILING_OPTIMAL,
			VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0, &properties ) == VK_SUCCESS;
}

bool idImage::ReadLevelBytes( int level, idList<byte> &bytes, bool decodeRGBA8 ) {
	bytes.Clear();
	if ( !IsLoaded() || ( opts.textureType != TT_3D && opts.textureType != TT_2D_ARRAY )
			|| level < 0 || level >= opts.numLevels || decodeRGBA8 ) {
		return false;
	}
	vkFormatInfo_t info;
	if ( !VK_Image_GetFormatInfo( opts, usage, info ) || info.expandRgb565 ) {
		return false;
	}
	const int width = Max( 1, opts.width >> level ), height = Max( 1, opts.height >> level );
	const int depth = R_ImageLevelDepth( opts.textureType, opts.depth, level );
	const int64 levelBytes = (int64)( ( width + info.blockDim - 1 ) / info.blockDim ) *
			( ( height + info.blockDim - 1 ) / info.blockDim ) * info.bytesPerBlock * depth;
	if ( levelBytes <= 0 || levelBytes > 0x7fffffff ) {
		return false;
	}
	return VK_Exec_ReadImageLevel( this, level, (int)levelBytes, bytes );
}

/*
====================
idImage::AllocImage

Creates the VkImage + view + sampler from opts. Before the device exists
(engine boots decls/materials first) the image stays TEXTURE_NOT_LOADED,
exactly like the GL half without a context; the InitOpenGL seam reloads.
====================
*/
void idImage::AllocImage( void ) {
	renderImageOperation_t imageOperation( this );
	if ( !imageOperation.Allowed() ) return;
	R_RenderThread_Sync( "image" );

	PurgeImage();
	storageGeneration++;

	if ( !vkCtx.initialized ) {
		return;
	}
	// A device that failed and waits for its queued renderer restart takes no
	// new file textures: nothing will draw them, and the restart reloads every
	// image. A level load that went on for minutes after the device was lost
	// (#231) otherwise kept filling both heaps until even 4-byte staging failed.
	// Render targets are few and small, and refusing them only made their
	// owners report a failed creation the restart then repaired.
	if ( vkCtx.presentationBlocked && IsFileBacked() ) {
		return;
	}
	if ( opts.width <= 0 || opts.height <= 0 ) {
		return;
	}

	vkFormatInfo_t info;
	if ( !VK_Image_GetFormatInfo( opts, usage, info ) ) {
		return;
	}

	const bool isCube = opts.textureType == TT_CUBIC;
	// A volume is a 3D image, an array a 2D image with
	// opts.depth layers; both are sampled only, never rendered to.
	const bool isVolume = opts.textureType == TT_3D;
	const bool isArray = opts.textureType == TT_2D_ARRAY;
	const bool isLayered = isVolume || isArray;
	const int layeredDepth = isLayered ? Max( 1, opts.depth ) : 1;
	const bool isDepth = opts.format == FMT_DEPTH || opts.format == FMT_DEPTH_STENCIL;
	const VkImageAspectFlags sampledAspect = isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	const VkImageAspectFlags attachmentAspect = opts.format == FMT_DEPTH_STENCIL
			? ( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT ) : sampledAspect;

	VkFormatProperties formatProperties;
	memset( &formatProperties, 0, sizeof( formatProperties ) );
	vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, info.format, &formatProperties );
	const VkFormatFeatureFlags optimalFeatures = formatProperties.optimalTilingFeatures;
	const bool attachmentCapable = !isLayered && ( isDepth
			? ( optimalFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT ) != 0
			: ( optimalFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT ) != 0 );

	VkImageUsageFlags imageUsage =
			VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	if ( optimalFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT ) {
		imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	}
	if ( attachmentCapable ) {
		imageUsage |= isDepth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
				: VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	}
	VkImageCreateFlags imageFlags =
			isCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
	const VkSampleCountFlagBits samples = VK_Image_SelectSampleCount(
			opts, info.format, attachmentAspect, imageUsage, imageFlags,
			attachmentCapable );
	if ( isDepth && ( vkCtx.sampleLocationCounts & samples ) != 0 ) {
		imageFlags |= VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT;
	}
	opts.numMSAASamples = VK_Image_SampleCountInteger( samples );
	const int numMips = samples == VK_SAMPLE_COUNT_1_BIT
			? ( opts.numLevels > 0 ? opts.numLevels : 1 ) : 1;
	const int numLayers = isCube ? 6 : isArray ? layeredDepth : 1;
	if ( isLayered ) {
		// Block formats in 3D images are optional in Vulkan; ask before creating.
		VkImageFormatProperties layeredProperties;
		memset( &layeredProperties, 0, sizeof( layeredProperties ) );
		const VkResult supported = vkGetPhysicalDeviceImageFormatProperties( vkCtx.physicalDevice, info.format,
				isVolume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, imageUsage, 0, &layeredProperties );
		if ( supported != VK_SUCCESS || layeredProperties.maxMipLevels < (uint32_t)numMips
				|| layeredProperties.maxExtent.width < (uint32_t)opts.width || layeredProperties.maxExtent.height < (uint32_t)opts.height
				|| layeredProperties.maxExtent.depth < (uint32_t)( isVolume ? layeredDepth : 1 )
				|| layeredProperties.maxArrayLayers < (uint32_t)numLayers ) {
			R_ImagePolicyObserveError( "Requested Vulkan layered image format is unsupported" );
			common->Warning( "Vulkan: %s: this device has no %dx%dx%d %s of format %d", GetName(), opts.width, opts.height,
					layeredDepth, isVolume ? "volume" : "array", (int)opts.format );
			return;
		}
	}

	// A mipmapped material texture loaded from a file may give up its top
	// levels to fit video memory (see VK_Image_ChooseDroppedLevels). Fonts,
	// lookup tables, lighting data, render targets and anything that opts out
	// of downsizing (nopicmip, the GUI and font namespaces) keep their size.
	const bool budgetReducible = IsFileBacked() && allowDownSize && !isDepth && samples == VK_SAMPLE_COUNT_1_BIT
			&& numMips > 1 && ( opts.textureType == TT_2D || opts.textureType == TT_CUBIC )
			&& ( usage == TD_DIFFUSE || usage == TD_SPECULAR || usage == TD_BUMP || usage == TD_DEFAULT
				|| usage == TD_HIGH_QUALITY || usage == TD_PBR_COLOR || usage == TD_MATERIAL_DATA );
	int droppedLevels = budgetReducible
			? VK_Image_BudgetDroppedLevels( info, opts.width, opts.height, numMips, numLayers ) : 0;

	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = isVolume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
	ici.format = info.format;
	ici.extent.width = (uint32_t)opts.width;
	ici.extent.height = (uint32_t)opts.height;
	ici.extent.depth = (uint32_t)( isVolume ? layeredDepth : 1 );
	ici.mipLevels = (uint32_t)numMips;
	ici.arrayLayers = (uint32_t)numLayers;
	ici.samples = samples;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = imageUsage;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	ici.flags = imageFlags;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;

	const int slot = VK_Image_AllocSlot();
	if ( slot < 0 ) {
		return;
	}
	vkImageEntry_t &entry = vkImages[ slot ];
	memset( &entry, 0, sizeof( entry ) );

	VkResult imageResult;
	while ( true ) {
		if ( droppedLevels > 0 ) {
			// A reduced texture is only ever sampled: it is never a render
			// target, and a readback of it would not match its declared size.
			ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
			ici.extent.width = (uint32_t)Max( 1, opts.width >> droppedLevels );
			ici.extent.height = (uint32_t)Max( 1, opts.height >> droppedLevels );
			ici.mipLevels = (uint32_t)( numMips - droppedLevels );
		}
		imageResult = vmaCreateImage( vkCtx.allocator, &ici, &vaci, &entry.image, &entry.allocation, NULL );
		// Out of memory: a reducible texture tries again one level smaller.
		if ( imageResult == VK_SUCCESS || !budgetReducible || droppedLevels + 1 >= numMips
				|| ( imageResult != VK_ERROR_OUT_OF_DEVICE_MEMORY && imageResult != VK_ERROR_OUT_OF_HOST_MEMORY ) ) {
			break;
		}
		droppedLevels++;
	}
	if ( imageResult != VK_SUCCESS ) {
		R_ImagePolicyObserveError( "Vulkan image resource creation failed", imageResult );
		common->Warning( "Vulkan: image creation failed (%dx%d fmt %d)", opts.width, opts.height, (int)opts.format );
		return;
	}

	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = entry.image;
	const VkImageViewType viewType = isCube ? VK_IMAGE_VIEW_TYPE_CUBE : isVolume ? VK_IMAGE_VIEW_TYPE_3D
			: isArray ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
	ivci.viewType = viewType;
	ivci.format = info.format;
	ivci.components = info.swizzle;
	ivci.subresourceRange.aspectMask = sampledAspect;
	ivci.subresourceRange.levelCount = ici.mipLevels;
	ivci.subresourceRange.layerCount = (uint32_t)numLayers;
	const VkResult viewResult = vkCreateImageView( vkCtx.device, &ivci, NULL, &entry.view );
	if ( viewResult != VK_SUCCESS ) {
		R_ImagePolicyObserveError( "Vulkan image resource creation failed", viewResult );
		common->Warning( "Vulkan: image view creation failed" );
		vmaDestroyImage( vkCtx.allocator, entry.image, entry.allocation );
		memset( &entry, 0, sizeof( entry ) );
		return;
	}
	entry.attachmentView = entry.view;
	const bool nonIdentitySwizzle = info.swizzle.r != VK_COMPONENT_SWIZZLE_IDENTITY
			|| info.swizzle.g != VK_COMPONENT_SWIZZLE_IDENTITY
			|| info.swizzle.b != VK_COMPONENT_SWIZZLE_IDENTITY
			|| info.swizzle.a != VK_COMPONENT_SWIZZLE_IDENTITY;
	const bool canBeAttachment = ( ici.usage
			& ( VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT ) ) != 0;
	if ( attachmentAspect != sampledAspect || ( nonIdentitySwizzle && canBeAttachment ) ) {
		ivci.components = VK_SWIZZLE_IDENTITY;
		ivci.subresourceRange.aspectMask = attachmentAspect;
		const VkResult attachmentResult = vkCreateImageView( vkCtx.device, &ivci, NULL, &entry.attachmentView );
		if ( attachmentResult != VK_SUCCESS ) {
			R_ImagePolicyObserveError( "Vulkan image resource creation failed", attachmentResult );
			common->Warning( "Vulkan: attachment view creation failed" );
			vkDestroyImageView( vkCtx.device, entry.view, NULL );
			vmaDestroyImage( vkCtx.allocator, entry.image, entry.allocation );
			memset( &entry, 0, sizeof( entry ) );
			return;
		}
	}

	entry.inUse = true;
	entry.format = info.format;
	entry.usage = ici.usage;
	entry.aspectMask = attachmentAspect;
	entry.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	entry.samples = samples;
	entry.width = (int)ici.extent.width;
	entry.height = (int)ici.extent.height;
	entry.numMips = (int)ici.mipLevels;
	entry.droppedLevels = droppedLevels;
	entry.numLayers = numLayers;
	entry.isCube = isCube;
	entry.viewType = viewType;
	entry.depth = isVolume ? layeredDepth : 1;
	if ( vkCtx.debugUtilsEnabled && imgName.Length() > 0 ) {
		VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE, (uint64_t)entry.image, va( "img:%s", imgName.c_str() ) );
		VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)entry.view, va( "view:%s", imgName.c_str() ) );
		if ( entry.attachmentView != entry.view ) {
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)entry.attachmentView, va( "attach:%s", imgName.c_str() ) );
		}
	}
	entry.everUploaded = false;
	entry.generation = vkImageGenerationCounter++;
	entry.sampler = VK_Image_GetSampler( filter, repeat, entry.numMips > 1, false, SamplerLodBiasStep() );
	if ( entry.sampler == VK_NULL_HANDLE ) R_ImagePolicyObserveError( "Vulkan image sampler creation failed" );
	if ( droppedLevels > 0 ) {
		VK_Image_NoteBudgetReduction( info, opts.width, opts.height, numMips, numLayers, droppedLevels );
	}

	texnum = (unsigned int)slot;

	imageOperation.Succeeded();
}

/*
====================
VK_Image_MakeDepthCopyTarget

Depth copies cannot rely on image blits: Vulkan only guarantees a direct
depth copy when source and destination formats match exactly. Keep the
front-end idImage dimensions current, then replace its backing with a
single-sample sampled/transfer-destination image in the device depth format.
====================
*/
bool VK_Image_MakeDepthCopyTarget( idImage *image, int width, int height,
		VkFormat depthFormat ) {
	if ( image == NULL || !vkCtx.initialized || width <= 0 || height <= 0
			|| depthFormat == VK_FORMAT_UNDEFINED ) {
		return false;
	}
	const idImageOpts &imageOpts = image->GetOpts();
	const bool isCube = imageOpts.textureType == TT_CUBIC;
	if ( imageOpts.textureType != TT_2D && !isCube ) {
		return false;
	}
	const uint32_t numLayers = isCube ? 6u : 1u;

	if ( image->GetUploadWidth() != width || image->GetUploadHeight() != height ) {
		image->Resize( width, height );
	}
	if ( !image->IsLoaded() ) {
		idImageOpts imageOpts = image->GetOpts();
		imageOpts.width = width;
		imageOpts.height = height;
		imageOpts.numLevels = 1;
		imageOpts.numMSAASamples = 0;
		image->AllocImage( imageOpts, image->GetFilter(), image->GetRepeat() );
		if ( !image->IsLoaded() ) {
			return false;
		}
	}

	vkImageEntry_t *entry = VK_Image_GetEntry( image->GetDeviceHandle() );
	if ( entry == NULL ) {
		return false;
	}
	const bool hasStencil = depthFormat == VK_FORMAT_D16_UNORM_S8_UINT
			|| depthFormat == VK_FORMAT_D24_UNORM_S8_UINT
			|| depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT;
	VkFormatProperties formatProperties;
	memset( &formatProperties, 0, sizeof( formatProperties ) );
	vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, depthFormat, &formatProperties );
	const bool canResolveAttachment = !isCube
			&& ( formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT ) != 0;
	const VkImageUsageFlags requiredUsage =
			VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
			| ( canResolveAttachment ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : 0 );
	if ( entry->format == depthFormat
			&& entry->width == width && entry->height == height
			&& entry->view != VK_NULL_HANDLE
			&& ( !canResolveAttachment || entry->attachmentView != VK_NULL_HANDLE )
			&& entry->samples == VK_SAMPLE_COUNT_1_BIT
			&& entry->aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT
			&& entry->isCube == isCube && entry->numLayers == (int)numLayers
			&& ( entry->usage & requiredUsage ) == requiredUsage ) {
		return true;
	}

	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.flags = isCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
	ici.format = depthFormat;
	ici.extent.width = (uint32_t)width;
	ici.extent.height = (uint32_t)height;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = numLayers;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = requiredUsage;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;

	VkImage newImage = VK_NULL_HANDLE;
	VmaAllocation newAllocation = NULL;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci,
			&newImage, &newAllocation, NULL ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: depth-copy target image creation failed (%dx%d)",
				width, height );
		return false;
	}

	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = newImage;
	ivci.viewType = isCube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = depthFormat;
	// Match OpenGL's default GL_DEPTH_TEXTURE_MODE = GL_LUMINANCE when sampled.
	ivci.components.r = VK_COMPONENT_SWIZZLE_R;
	ivci.components.g = VK_COMPONENT_SWIZZLE_R;
	ivci.components.b = VK_COMPONENT_SWIZZLE_R;
	ivci.components.a = VK_COMPONENT_SWIZZLE_ONE;
	ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = numLayers;

	VkImageView newView = VK_NULL_HANDLE;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &newView ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: depth-copy target view creation failed" );
		vmaDestroyImage( vkCtx.allocator, newImage, newAllocation );
		return false;
	}

	// Dynamic rendering requires identity component swizzle on attachment views.
	VkImageView newAttachmentView = newView;
	if ( canResolveAttachment ) {
		VkImageViewCreateInfo avci = ivci;
		avci.components = VK_SWIZZLE_IDENTITY;
		avci.subresourceRange.aspectMask = hasStencil
				? ( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT )
				: VK_IMAGE_ASPECT_DEPTH_BIT;
		if ( vkCreateImageView( vkCtx.device, &avci, NULL, &newAttachmentView ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: depth-copy attachment view creation failed" );
			vkDestroyImageView( vkCtx.device, newView, NULL );
			vmaDestroyImage( vkCtx.allocator, newImage, newAllocation );
			return false;
		}
	}

	VK_Image_ReleaseCubeAttachmentViews( *entry, true );
	VK_Device_DeferDestroy( entry->image, entry->view, VK_NULL_HANDLE,
			entry->allocation,
			entry->attachmentView != entry->view ? entry->attachmentView : VK_NULL_HANDLE );

	entry->image = newImage;
	entry->allocation = newAllocation;
	entry->view = newView;
	entry->attachmentView = newAttachmentView;
	entry->sampler = VK_Image_GetSampler( TF_NEAREST, TR_CLAMP, false );
	entry->format = depthFormat;
	entry->usage = requiredUsage;
	entry->aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	entry->layout = VK_IMAGE_LAYOUT_UNDEFINED;
	entry->samples = VK_SAMPLE_COUNT_1_BIT;
	entry->width = width;
	entry->height = height;
	entry->numMips = 1;
	entry->numLayers = (int)numLayers;
	entry->isCube = isCube;
	entry->viewType = isCube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
	entry->depth = 1;
	entry->everUploaded = false;
	entry->generation = vkImageGenerationCounter++;
	if ( vkCtx.debugUtilsEnabled && image->GetName() != NULL && image->GetName()[ 0 ] != '\0' ) {
		VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE, (uint64_t)newImage, va( "img:%s", image->GetName() ) );
		VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)newView, va( "view:%s", image->GetName() ) );
		if ( newAttachmentView != newView ) {
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)newAttachmentView, va( "attach:%s", image->GetName() ) );
		}
	}
	return true;
}

/*
====================
idImage::SubImageUpload

Staging-buffer copy of one mip/face region, immediate-submitted so the data
is resident before the recording frame is submitted.
====================
*/
typedef struct vkUploadContext_s {
	vkImageEntry_t *entry;
	VkBuffer		staging;
	VkDeviceSize	bufferOffset;
	int				mipLevel;
	int				layer;
	int				z;				// a volume's slice; 0 otherwise
	int				x, y;
	int				width, height;
	uint32_t		bufferRowLengthTexels;
	VkImageLayout	oldLayout;
} vkUploadContext_t;

static void VK_Image_RecordUpload( VkCommandBuffer cmd, void *user ) {
	const vkUploadContext_t *ctx = (const vkUploadContext_t *)user;

	VkImageMemoryBarrier2 toTransfer;
	memset( &toTransfer, 0, sizeof( toTransfer ) );
	toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	switch ( ctx->oldLayout ) {
		case VK_IMAGE_LAYOUT_UNDEFINED:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
			toTransfer.srcAccessMask = 0;
			break;
		case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
				| VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
				| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			toTransfer.srcAccessMask = 0;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			toTransfer.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			toTransfer.srcAccessMask = 0;
			break;
		case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			toTransfer.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			break;
		default:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
			toTransfer.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
			break;
	}
	toTransfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	toTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	toTransfer.oldLayout = ctx->oldLayout;
	toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toTransfer.image = ctx->entry->image;
	toTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	toTransfer.subresourceRange.baseMipLevel = 0;
	toTransfer.subresourceRange.levelCount = (uint32_t)ctx->entry->numMips;
	toTransfer.subresourceRange.baseArrayLayer = 0;
	toTransfer.subresourceRange.layerCount = (uint32_t)ctx->entry->numLayers;

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &toTransfer;
	vkCmdPipelineBarrier2( cmd, &dep );

	VkBufferImageCopy region;
	memset( &region, 0, sizeof( region ) );
	region.bufferOffset = ctx->bufferOffset;
	region.bufferRowLength = ctx->bufferRowLengthTexels;
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.mipLevel = (uint32_t)ctx->mipLevel;
	region.imageSubresource.baseArrayLayer = (uint32_t)ctx->layer;
	region.imageSubresource.layerCount = 1;
	region.imageOffset.x = ctx->x;
	region.imageOffset.y = ctx->y;
	region.imageOffset.z = ctx->z;
	region.imageExtent.width = (uint32_t)ctx->width;
	region.imageExtent.height = (uint32_t)ctx->height;
	region.imageExtent.depth = 1;
	vkCmdCopyBufferToImage( cmd, ctx->staging, ctx->entry->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );

	VkImageMemoryBarrier2 toShader = toTransfer;
	toShader.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	toShader.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	toShader.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
		| VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
		| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	toShader.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
	toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	dep.pImageMemoryBarriers = &toShader;
	vkCmdPipelineBarrier2( cmd, &dep );
}

void idImage::SubImageUpload( int mipLevel, int x, int y, int z, int width, int height, const void *pic, int pixelPitch ) const {
	renderImageOperation_t imageOperation( this, true, mipLevel, z, x == 0 && y == 0 ? width : 0, height );
	if ( !imageOperation.Allowed() ) return;
	R_RenderThread_Sync( "image" );

	vkImageEntry_t *entry = VK_Image_GetEntry( texnum );
	if ( entry != NULL ) {
		entry->lastUploadSucceeded = false;
	}
	if ( entry == NULL || pic == NULL || width <= 0 || height <= 0
			|| entry->samples != VK_SAMPLE_COUNT_1_BIT
			|| ( entry->aspectMask & VK_IMAGE_ASPECT_COLOR_BIT ) == 0 ) {
		return;
	}
	// A device awaiting its restart takes no uploads (see AllocImage), so no
	// staging buffer is made for a copy that can never run.
	if ( vkCtx.presentationBlocked ) return;
	// Levels AllocImage left out to fit video memory are not stored, and the
	// kept ones sit that many levels higher in the smaller image.
	if ( mipLevel < entry->droppedLevels ) {
		return;
	}
	mipLevel -= entry->droppedLevels;
	// Reject malformed regions before allocating or recording a GPU copy.
	// In particular, a sixth-face admission bit must never come from a copy
	// to a nonexistent layer, mip, or a region outside that mip's storage.
	// A volume's z is a slice of the level, whose slice count halves with it.
	const int zLimit = entry->viewType == VK_IMAGE_VIEW_TYPE_3D
			? Max( 1, entry->depth >> Max( 0, mipLevel ) ) : entry->numLayers;
	if ( mipLevel < 0 || mipLevel >= entry->numMips || mipLevel >= 31
			|| z < 0 || z >= zLimit || x < 0 || y < 0
			|| pixelPitch < 0 || ( pixelPitch != 0 && pixelPitch < width ) ) {
		return;
	}
	const int mipWidth = Max( 1, entry->width >> mipLevel );
	const int mipHeight = Max( 1, entry->height >> mipLevel );
	if ( x >= mipWidth || y >= mipHeight ) {
		return;
	}

	vkFormatInfo_t info;
	if ( !VK_Image_GetFormatInfo( opts, usage, info ) ) {
		return;
	}
	int copyWidth = width, copyHeight = height;
	if ( info.blockDim > 1 ) {
		// BinaryImage supplies whole compressed blocks, including padded 4x4
		// tails for a 2x2/1x1 cube mip. The byte payload includes that padding;
		// VkBufferImageCopy's extent must still stay inside the physical mip.
		const int block = info.blockDim;
		const int remainingWidth = mipWidth - x, remainingHeight = mipHeight - y;
		const int paddedWidth = ( remainingWidth + block - 1 ) / block * block;
		const int paddedHeight = ( remainingHeight + block - 1 ) / block * block;
		if ( x % block != 0 || y % block != 0 || pixelPitch != 0
				|| width > paddedWidth || height > paddedHeight
				|| ( width % block != 0 && width != remainingWidth )
				|| ( height % block != 0 && height != remainingHeight ) ) {
			return;
		}
		copyWidth = Min( width, remainingWidth );
		copyHeight = Min( height, remainingHeight );
	} else if ( width > mipWidth - x || height > mipHeight - y ) {
		return;
	}

	// data size: compressed rows are block rows padded to block alignment.
	// A pitched source (a rectangle of a larger image) stages only its own
	// rows, packed: the staging holds width x height texels, and no read
	// reaches past the rectangle's last pixel.
	size_t dataBytes;
	const uint32_t rowLengthTexels = 0;
	if ( info.blockDim > 1 ) {
		const int blocksWide = ( width + info.blockDim - 1 ) / info.blockDim;
		const int blocksHigh = ( height + info.blockDim - 1 ) / info.blockDim;
		dataBytes = (size_t)blocksWide * blocksHigh * info.bytesPerBlock;
	} else {
		dataBytes = (size_t)width * height * info.bytesPerBlock;
	}

	// Prefer the persistent upload staging ring so dynamic UI atlas/glyph/video
	// uploads avoid per-call VMA buffer create/flush/destroy churn; fall back to
	// a transient staging buffer only if the ring cannot accommodate this slice.
	VkDeviceSize align = (VkDeviceSize)Max( 4, info.bytesPerBlock );
	const VkDeviceSize optimalAlign = vkCtx.deviceProperties.limits.optimalBufferCopyOffsetAlignment;
	if ( optimalAlign > align ) {
		const VkDeviceSize bpb = (VkDeviceSize)Max( 1, info.bytesPerBlock );
		align = ( ( optimalAlign + bpb - 1 ) / bpb ) * bpb;
	}
	VkBuffer staging = VK_NULL_HANDLE;
	VmaAllocation stagingAlloc = NULL;
	VkDeviceSize stagingBaseOffset = 0;
	void *stagingMapped = NULL;
	const bool usedRing = VK_Device_AllocUploadStaging( (VkDeviceSize)dataBytes, align,
			staging, stagingBaseOffset, stagingMapped );
	if ( !usedRing ) {
		VkBufferCreateInfo bci;
		memset( &bci, 0, sizeof( bci ) );
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = dataBytes;
		bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		VmaAllocationCreateInfo vaci;
		memset( &vaci, 0, sizeof( vaci ) );
		vaci.usage = VMA_MEMORY_USAGE_AUTO;
		vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

		VmaAllocationInfo stagingInfo;
		const VkResult stagingResult = vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &staging, &stagingAlloc, &stagingInfo );
		if ( stagingResult != VK_SUCCESS ) {
			R_ImagePolicyObserveError( "Vulkan image resource creation failed", stagingResult );
			common->Warning( "Vulkan: staging buffer creation failed (%d bytes)", (int)dataBytes );
			return;
		}
		stagingMapped = stagingInfo.pMappedData;
		stagingBaseOffset = 0;
	}
	// Uncompressed sources are read row by row at their pitch; compressed ones
	// (never pitched) are one run of whole blocks.
	const size_t sourceTexelBytes = opts.format == FMT_RGB565 ? 2 : (size_t)info.bytesPerBlock;
	const size_t sourcePitch = (size_t)( pixelPitch > 0 ? pixelPitch : width ) * sourceTexelBytes;
	const int stagedRows = info.blockDim > 1 ? 1 : height;
	const size_t stagedRowBytes = dataBytes / (size_t)stagedRows;
	for ( int row = 0; row < stagedRows; row++ ) {
		const uint8_t *src = (const uint8_t *)pic + row * sourcePitch;
		uint8_t *dst = (uint8_t *)stagingMapped + row * stagedRowBytes;
		if ( opts.format == FMT_RGB565 && info.expandRgb565 ) {
			// No packed 16-bit format on this implementation: widen to RGBA8 with
			// the same big-endian source unpacking, replicating the high bits into
			// the low ones so full-scale values stay full-scale.
			const size_t texels = stagedRowBytes / 4;
			for ( size_t i = 0; i < texels; i++ ) {
				const uint16_t packed = (uint16_t)( ( (uint16_t)src[ i * 2 + 0 ] << 8 ) | src[ i * 2 + 1 ] );
				const uint8_t r5 = (uint8_t)( ( packed >> 11 ) & 0x1f );
				const uint8_t g6 = (uint8_t)( ( packed >> 5 ) & 0x3f );
				const uint8_t b5 = (uint8_t)( packed & 0x1f );
				dst[ i * 4 + 0 ] = (uint8_t)( ( r5 << 3 ) | ( r5 >> 2 ) );
				dst[ i * 4 + 1 ] = (uint8_t)( ( g6 << 2 ) | ( g6 >> 4 ) );
				dst[ i * 4 + 2 ] = (uint8_t)( ( b5 << 3 ) | ( b5 >> 2 ) );
				dst[ i * 4 + 3 ] = 0xff;
			}
		} else if ( opts.format == FMT_RGB565 ) {
			// The CPU-side image path stores RGB565 as big-endian byte pairs;
			// OpenGL uses GL_UNPACK_SWAP_BYTES. Vulkan has no pixel-store
			// equivalent, so feed PACK16 native-endian values explicitly.
			const size_t texels = stagedRowBytes / 2;
			for ( size_t i = 0; i < texels; i++ ) {
				dst[ i * 2 + 0 ] = src[ i * 2 + 1 ];
				dst[ i * 2 + 1 ] = src[ i * 2 + 0 ];
			}
		} else {
			memcpy( dst, src, stagedRowBytes );
		}
	}
	if ( !usedRing ) {
		const VkResult flushResult = vmaFlushAllocation(
				vkCtx.allocator, stagingAlloc, 0, (VkDeviceSize)dataBytes );
		if ( flushResult != VK_SUCCESS ) {
			R_ImagePolicyObserveError( "Vulkan image staging flush failed", flushResult );
			common->Warning( "Vulkan: staging buffer flush failed (%d)",
					(int)flushResult );
			VK_Device_DeferDestroy(
					VK_NULL_HANDLE, VK_NULL_HANDLE, staging, stagingAlloc );
			return;
		}
	}

	vkUploadContext_t ctx;
	ctx.entry = entry;
	ctx.staging = staging;
	ctx.bufferOffset = stagingBaseOffset;
	ctx.mipLevel = mipLevel;
	const bool volumeSlice = entry->viewType == VK_IMAGE_VIEW_TYPE_3D;
	ctx.layer = ( entry->isCube || entry->viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY ) ? z : 0;
	ctx.z = volumeSlice ? z : 0;
	ctx.x = x;
	ctx.y = y;
	ctx.width = copyWidth;
	ctx.height = copyHeight;
	ctx.bufferRowLengthTexels = rowLengthTexels;
	ctx.oldLayout = entry->layout;

	uint64_t consumedBatch = 0;
	const bool recorded = usedRing
		? VK_Device_RecordUpload( VK_Image_RecordUpload, &ctx, &consumedBatch )
		: VK_Device_BatchedUpload( VK_Image_RecordUpload, &ctx, staging, stagingAlloc,
			(VkDeviceSize)dataBytes, &consumedBatch );
	if ( recorded ) {
		entry->everUploaded = true;
		entry->lastUploadSucceeded = true;
		entry->materialSampleFlipY = false;
		if ( ++entry->uploadGeneration == 0 ) { ++entry->uploadGeneration; }
		if ( entry->isCube && mipLevel == 0 && x == 0 && y == 0
				&& copyWidth == entry->width && copyHeight == entry->height ) {
			entry->uploadedCubeFaces |= 1u << z;
		}
		entry->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	} else {
		// Nothing recorded a copy from it, so nothing on the GPU can use it:
		// release it now. The deferred queue only drains when a frame slot
		// retires, and none does while presentation is blocked, so every
		// refused upload's staging buffer used to stay until the restart.
		if ( !usedRing ) {
			vmaDestroyBuffer( vkCtx.allocator, staging, stagingAlloc );
		}
		return;
	}

	imageOperation.Succeeded(consumedBatch);
}

typedef struct vkUploadMultiContext_s {
	vkImageEntry_t *			entry;
	VkBuffer					staging;
	VkImageLayout				oldLayout;
	uint32_t					regionCount;
	const VkBufferImageCopy *	regions;
} vkUploadMultiContext_t;

static void VK_Image_RecordMultiUpload( VkCommandBuffer cmd, void *user ) {
	const vkUploadMultiContext_t *ctx = (const vkUploadMultiContext_t *)user;

	VkImageMemoryBarrier2 toTransfer;
	memset( &toTransfer, 0, sizeof( toTransfer ) );
	toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	switch ( ctx->oldLayout ) {
		case VK_IMAGE_LAYOUT_UNDEFINED:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
			toTransfer.srcAccessMask = 0;
			break;
		case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
				| VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
				| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			toTransfer.srcAccessMask = 0;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			toTransfer.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			toTransfer.srcAccessMask = 0;
			break;
		case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			toTransfer.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			break;
		default:
			toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
			toTransfer.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
			break;
	}
	toTransfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	toTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	toTransfer.oldLayout = ctx->oldLayout;
	toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toTransfer.image = ctx->entry->image;
	toTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	toTransfer.subresourceRange.baseMipLevel = 0;
	toTransfer.subresourceRange.levelCount = (uint32_t)ctx->entry->numMips;
	toTransfer.subresourceRange.baseArrayLayer = 0;
	toTransfer.subresourceRange.layerCount = (uint32_t)ctx->entry->numLayers;

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &toTransfer;
	vkCmdPipelineBarrier2( cmd, &dep );

	vkCmdCopyBufferToImage( cmd, ctx->staging, ctx->entry->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			ctx->regionCount, ctx->regions );

	VkImageMemoryBarrier2 toShader = toTransfer;
	toShader.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	toShader.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	toShader.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
		| VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
		| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	toShader.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
	toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	dep.pImageMemoryBarriers = &toShader;
	vkCmdPipelineBarrier2( cmd, &dep );
}

static void VK_Image_RecordWholeTransferCopy( VkCommandBuffer cmd, void *user ) {
	const vkUploadMultiContext_t *ctx = (const vkUploadMultiContext_t *)user;

	VkImageMemoryBarrier2 toTransfer;
	memset( &toTransfer, 0, sizeof( toTransfer ) );
	toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
	toTransfer.srcAccessMask = 0;
	toTransfer.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	toTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	toTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toTransfer.image = ctx->entry->image;
	toTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	toTransfer.subresourceRange.baseMipLevel = 0;
	toTransfer.subresourceRange.levelCount = (uint32_t)ctx->entry->numMips;
	toTransfer.subresourceRange.baseArrayLayer = 0;
	toTransfer.subresourceRange.layerCount = (uint32_t)ctx->entry->numLayers;

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &toTransfer;
	vkCmdPipelineBarrier2( cmd, &dep );

	vkCmdCopyBufferToImage( cmd, ctx->staging, ctx->entry->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			ctx->regionCount, ctx->regions );

	// Queue-family ownership release (transfer -> graphics) paired with the
	// matching acquire barrier on the graphics command buffer.
	VkImageMemoryBarrier2 release = toTransfer;
	release.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	release.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	release.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
	release.dstAccessMask = 0;
	release.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	release.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	release.srcQueueFamilyIndex = vkCtx.transferQueueFamily;
	release.dstQueueFamilyIndex = vkCtx.graphicsQueueFamily;
	dep.pImageMemoryBarriers = &release;
	vkCmdPipelineBarrier2( cmd, &dep );
}

static void VK_Image_RecordWholeTransferAcquire( VkCommandBuffer cmd, void *user ) {
	const vkUploadMultiContext_t *ctx = (const vkUploadMultiContext_t *)user;

	VkImageMemoryBarrier2 acquire;
	memset( &acquire, 0, sizeof( acquire ) );
	acquire.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	// The stages this batch waits on transferDoneSemaphore at
	// (VK_Device_FlushUploadBatch): the acquire and its layout transition
	// then chain after that wait, and so after the release and the copy.
	acquire.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT
		| VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
		| VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
		| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	acquire.srcAccessMask = 0;
	acquire.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
		| VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
		| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	acquire.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
	acquire.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	acquire.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	acquire.srcQueueFamilyIndex = vkCtx.transferQueueFamily;
	acquire.dstQueueFamilyIndex = vkCtx.graphicsQueueFamily;
	acquire.image = ctx->entry->image;
	acquire.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	acquire.subresourceRange.baseMipLevel = 0;
	acquire.subresourceRange.levelCount = (uint32_t)ctx->entry->numMips;
	acquire.subresourceRange.baseArrayLayer = 0;
	acquire.subresourceRange.layerCount = (uint32_t)ctx->entry->numLayers;

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &acquire;
	vkCmdPipelineBarrier2( cmd, &dep );
}

void idImage::UploadWholeImage( const idBinaryImage &im ) const {
	const int imageCount = im.NumImages();
	if ( imageCount <= 0 ) {
		return;
	}
	auto fallbackPerMip = [&]() {
		for ( int i = 0; i < imageCount; i++ ) {
			const bimageImage_t &img = im.GetImageHeader( i );
			const byte *data = im.GetImageData( i );
			SubImageUpload( img.level, 0, 0, img.destZ, img.width, img.height, data );
		}
	};

	static const int VK_MAX_WHOLE_UPLOAD_REGIONS = 6 * 32;
	if ( imageCount > VK_MAX_WHOLE_UPLOAD_REGIONS || opts.format == FMT_RGB565 ) {
		fallbackPerMip();
		return;
	}

	R_RenderThread_Sync( "image" );
	vkImageEntry_t *entry = VK_Image_GetEntry( texnum );
	if ( entry == NULL || entry->droppedLevels > 0 || vkCtx.presentationBlocked
			|| entry->samples != VK_SAMPLE_COUNT_1_BIT
			|| ( entry->aspectMask & VK_IMAGE_ASPECT_COLOR_BIT ) == 0 ) {
		fallbackPerMip();
		return;
	}

	vkFormatInfo_t info;
	if ( !VK_Image_GetFormatInfo( opts, usage, info ) || info.bytesPerBlock <= 0 ) {
		fallbackPerMip();
		return;
	}

	VkDeviceSize align = Max( (VkDeviceSize)16, (VkDeviceSize)info.bytesPerBlock );
	const VkDeviceSize optimalAlign = vkCtx.deviceProperties.limits.optimalBufferCopyOffsetAlignment;
	if ( optimalAlign > align ) {
		const VkDeviceSize bpb = (VkDeviceSize)info.bytesPerBlock;
		align = ( ( optimalAlign + bpb - 1 ) / bpb ) * bpb;
	}

	VkDeviceSize relOffsets[ VK_MAX_WHOLE_UPLOAD_REGIONS ];
	size_t dataSizes[ VK_MAX_WHOLE_UPLOAD_REGIONS ];
	VkBufferImageCopy regions[ VK_MAX_WHOLE_UPLOAD_REGIONS ];
	VkDeviceSize totalBytes = 0;
	uint32_t cubeFacesMask = 0;
	const bool volumeSlice = entry->viewType == VK_IMAGE_VIEW_TYPE_3D;
	const bool layeredTarget = entry->isCube || entry->viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY;

	for ( int i = 0; i < imageCount; i++ ) {
		const bimageImage_t &img = im.GetImageHeader( i );
		const byte *pic = im.GetImageData( i );
		const int mipLevel = img.level;
		const int z = img.destZ;
		const int width = img.width;
		const int height = img.height;
		if ( pic == NULL || width <= 0 || height <= 0 || mipLevel < 0 || mipLevel >= entry->numMips || mipLevel >= 31 ) {
			fallbackPerMip();
			return;
		}
		const int zLimit = volumeSlice ? Max( 1, entry->depth >> mipLevel ) : entry->numLayers;
		if ( z < 0 || z >= zLimit ) {
			fallbackPerMip();
			return;
		}
		const int mipWidth = Max( 1, entry->width >> mipLevel );
		const int mipHeight = Max( 1, entry->height >> mipLevel );
		int copyWidth = width;
		int copyHeight = height;
		size_t dataBytes = 0;
		if ( info.blockDim > 1 ) {
			const int block = info.blockDim;
			const int paddedWidth = ( mipWidth + block - 1 ) / block * block;
			const int paddedHeight = ( mipHeight + block - 1 ) / block * block;
			if ( width > paddedWidth || height > paddedHeight
					|| ( width % block != 0 && width != mipWidth )
					|| ( height % block != 0 && height != mipHeight ) ) {
				fallbackPerMip();
				return;
			}
			copyWidth = Min( width, mipWidth );
			copyHeight = Min( height, mipHeight );
			const int blocksWide = ( width + block - 1 ) / block;
			const int blocksHigh = ( height + block - 1 ) / block;
			dataBytes = (size_t)blocksWide * blocksHigh * (size_t)info.bytesPerBlock;
		} else {
			if ( width > mipWidth || height > mipHeight ) {
				fallbackPerMip();
				return;
			}
			dataBytes = (size_t)width * height * (size_t)info.bytesPerBlock;
		}
		if ( dataBytes == 0 ) {
			fallbackPerMip();
			return;
		}

		const VkDeviceSize off = ( ( totalBytes + align - 1 ) / align ) * align;
		relOffsets[ i ] = off;
		dataSizes[ i ] = dataBytes;
		totalBytes = off + (VkDeviceSize)dataBytes;

		VkBufferImageCopy &region = regions[ i ];
		memset( &region, 0, sizeof( region ) );
		region.bufferOffset = off;
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.mipLevel = (uint32_t)mipLevel;
		region.imageSubresource.baseArrayLayer = (uint32_t)( layeredTarget ? z : 0 );
		region.imageSubresource.layerCount = 1;
		region.imageOffset.x = 0;
		region.imageOffset.y = 0;
		region.imageOffset.z = volumeSlice ? z : 0;
		region.imageExtent.width = (uint32_t)copyWidth;
		region.imageExtent.height = (uint32_t)copyHeight;
		region.imageExtent.depth = 1;

		if ( entry->isCube && mipLevel == 0 && copyWidth == entry->width && copyHeight == entry->height ) {
			cubeFacesMask |= 1u << z;
		}
	}

	const bimageImage_t &firstImg = im.GetImageHeader( 0 );
	renderImageOperation_t firstOp( this, true, firstImg.level, firstImg.destZ, firstImg.width, firstImg.height );
	if ( !firstOp.Allowed() ) {
		return;
	}
	entry->lastUploadSucceeded = false;

	VkBuffer staging = VK_NULL_HANDLE;
	VmaAllocation transientAlloc = NULL;
	VkDeviceSize stagingBaseOffset = 0;
	void *stagingMapped = NULL;
	const bool usedRing = VK_Device_AllocUploadStaging( totalBytes, align, staging, stagingBaseOffset, stagingMapped );

	if ( !usedRing ) {
		VkBufferCreateInfo bci;
		memset( &bci, 0, sizeof( bci ) );
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = totalBytes;
		bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		VmaAllocationCreateInfo vaci;
		memset( &vaci, 0, sizeof( vaci ) );
		vaci.usage = VMA_MEMORY_USAGE_AUTO;
		vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo stagingInfo;
		const VkResult stagingResult = vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &staging, &transientAlloc, &stagingInfo );
		if ( stagingResult != VK_SUCCESS ) {
			R_ImagePolicyObserveError( "Vulkan image resource creation failed", stagingResult );
			common->Warning( "Vulkan: whole-image staging buffer creation failed (%llu bytes)", (unsigned long long)totalBytes );
			return;
		}
		stagingMapped = stagingInfo.pMappedData;
		stagingBaseOffset = 0;
	}

	byte *dstBase = static_cast<byte *>( stagingMapped );
	for ( int i = 0; i < imageCount; i++ ) {
		memcpy( dstBase + relOffsets[ i ], im.GetImageData( i ), dataSizes[ i ] );
		regions[ i ].bufferOffset = stagingBaseOffset + relOffsets[ i ];
	}

	if ( !usedRing ) {
		const VkResult flushResult = vmaFlushAllocation( vkCtx.allocator, transientAlloc, 0, totalBytes );
		if ( flushResult != VK_SUCCESS ) {
			R_ImagePolicyObserveError( "Vulkan image staging flush failed", flushResult );
			common->Warning( "Vulkan: whole-image staging flush failed (%d)", (int)flushResult );
			VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, staging, transientAlloc );
			return;
		}
	}

	vkUploadMultiContext_t multiCtx;
	multiCtx.entry = entry;
	multiCtx.staging = staging;
	multiCtx.oldLayout = entry->layout;
	multiCtx.regionCount = (uint32_t)imageCount;
	multiCtx.regions = regions;

	uint64_t consumedBatch = 0;
	const bool useDedicatedTransfer = vkCtx.dedicatedTransferQueueActive
			&& entry->layout == VK_IMAGE_LAYOUT_UNDEFINED
			&& !volumeSlice;
	bool recorded = false;
	if ( useDedicatedTransfer ) {
		recorded = usedRing
			? VK_Device_RecordTransferUpload( VK_Image_RecordWholeTransferCopy, VK_Image_RecordWholeTransferAcquire, &multiCtx, &consumedBatch )
			: VK_Device_BatchedTransferUpload( VK_Image_RecordWholeTransferCopy, VK_Image_RecordWholeTransferAcquire, &multiCtx, staging, transientAlloc, totalBytes, &consumedBatch );
	} else {
		recorded = usedRing
			? VK_Device_RecordUpload( VK_Image_RecordMultiUpload, &multiCtx, &consumedBatch )
			: VK_Device_BatchedUpload( VK_Image_RecordMultiUpload, &multiCtx, staging, transientAlloc, totalBytes, &consumedBatch );
	}
	if ( !recorded ) {
		if ( !usedRing ) {
			vmaDestroyBuffer( vkCtx.allocator, staging, transientAlloc );
		}
		return;
	}

	entry->everUploaded = true;
	entry->lastUploadSucceeded = true;
	entry->materialSampleFlipY = false;
	if ( ++entry->uploadGeneration == 0 ) { ++entry->uploadGeneration; }
	entry->uploadedCubeFaces |= cubeFacesMask;
	entry->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	firstOp.Succeeded( consumedBatch );
	for ( int i = 1; i < imageCount; i++ ) {
		const bimageImage_t &img = im.GetImageHeader( i );
		renderImageOperation_t op( this, true, img.level, img.destZ, img.width, img.height );
		if ( op.Allowed() ) {
			op.Succeeded( consumedBatch );
		}
	}
}

/*
====================
idImage::SetTexParameters

Filter/repeat changes re-resolve the sampler; the generation bump lets the
executor's descriptor cache re-bind.
====================
*/
void idImage::SetTexParameters( void ) {
	R_RenderThread_Sync( "image" );
	vkImageEntry_t *entry = VK_Image_GetEntry( texnum );
	if ( entry == NULL ) {
		return;
	}
	const VkSampler sampler = VK_Image_GetSampler( filter, repeat, entry->numMips > 1, entry->explicitMipChain,
		SamplerLodBiasStep() );
	// openQ4: a new generation drops every cached descriptor for the image.
	// A refresh that resolves to the sampler it already has (a LOD-bias or
	// anisotropy change that does not apply to it) leaves them valid.
	if ( sampler != entry->sampler ) {
		entry->sampler = sampler;
		entry->generation = vkImageGenerationCounter++;
	}
}

/*
====================
VK_Image_UseExplicitMipChain

The PBR environment atlas stores roughness-prefiltered radiance in each level
and selects levels with explicit textureLod. Its TF_LINEAR sampler otherwise
clamps to the base level (matching GL_LINEAR), which silently replaced every
rough reflection with the mirror level. Keep the chain addressable, including
across later sampler refreshes; reallocation clears the flag again.
====================
*/
bool VK_Image_UseExplicitMipChain( unsigned int texnum ) {
	vkImageEntry_t *entry = VK_Image_GetEntry( texnum );
	if ( entry == NULL || entry->numMips <= 1 ) {
		return false;
	}
	entry->explicitMipChain = true;
	entry->sampler = VK_Image_GetSampler( TF_LINEAR, TR_CLAMP, true, true );
	entry->generation = vkImageGenerationCounter++;
	return entry->sampler != VK_NULL_HANDLE;
}

void idImage::RefreshSamplerState() {
	if ( IsLoaded() ) {
		SetTexParameters();
	}
}

/*
====================
idImage::Resize
====================
*/
void idImage::Resize( int width, int height ) {
	if ( opts.width == width && opts.height == height ) {
		return;
	}
	if ( !R_ImagePolicyContentMutation() ) return;
	R_RenderThread_Sync( "image" );
	opts.width = width;
	opts.height = height;
	AllocImage();
}

void idImage::RespecifyColorCopyTarget( int width, int height ) {
	if ( width <= 0 || height <= 0 || !R_ImagePolicyContentMutation() ) return;
	R_RenderThread_Sync( "image" );
	opts.format = FMT_RGBA8;
	opts.numLevels = 1;
	opts.width = width;
	opts.height = height;
	AllocImage();
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
