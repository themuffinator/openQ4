// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __VULKAN_STATE_CACHE_H__
#define __VULKAN_STATE_CACHE_H__

#include <stdint.h>
#include <string.h>

/*
===============================================================================

	Command-buffer state and bind cache (VK-06).

	Mirrors the live graphics dynamic state, pipeline, and non-dynamic
	descriptor bindings of one dynamic-rendering scope, so a command that
	would set what the command buffer already holds is skipped: the pipeline
	and compatible descriptor-set prefix 0..5, viewport, cull mode, front
	face, depth test/write/compare, depth bias, depth bounds, per-face
	stencil state, and an image-handle -> descriptor-set memo.

	Validity is cleared only by Reset (each rendering begin and end, and
	VK_Exec_InvalidateStateCache at an external pass handoff), by SyncScope
	when the scope generation changed, and for descriptors by
	InvalidateDescriptors or a bind with an incompatible layout, which
	disturbs the bound sets in Vulkan too. Command-buffer state persists
	across light, space and material boundaries, so nothing is cleared
	there: BeginLight, BeginSpace and BeginMaterial only advance the version
	counters, which exist for observability (the native state-cache test
	reads them) and drive no invalidation. The image memo lasts until the
	next Reset unless InvalidateImageMemo is called.

	When enabled is false (r_vkStateCache 0), every check returns true so
	command recording matches the uncached baseline for bit-exact A/B tests.

===============================================================================
*/

struct vkStateCacheStats_t {
	uint64_t	pipelineBinds;
	uint64_t	skippedPipelineBinds;
	uint64_t	descBinds;
	uint64_t	skippedDescBinds;
	uint64_t	skippedDescSets;
	uint64_t	dynStateCalls;
	uint64_t	skippedDynStateCalls;
	uint64_t	imgMemoHits;
	uint64_t	scopeResets;

	void Reset( void ) {
		memset( this, 0, sizeof( *this ) );
	}
};

struct vkStencilFaceState_t {
	bool		opValid;
	VkStencilOp	failOp;
	VkStencilOp	passOp;
	VkStencilOp	depthFailOp;
	VkCompareOp	compareOp;
	bool		compareMaskValid;
	uint32_t	compareMask;
	bool		writeMaskValid;
	uint32_t	writeMask;
	bool		referenceValid;
	uint32_t	reference;
};

struct vkHierarchicalStateCache_t {
	static const int kMaxCachedSets = 6;

	// scopeGeneration identifies the scope the cached state belongs to. The
	// versions are monotonic observability counters; no check reads them, so
	// advancing one invalidates nothing.
	uint64_t			scopeGeneration;
	uint64_t			viewVersion;
	uint64_t			lightVersion;
	uint64_t			spaceVersion;
	uint64_t			materialVersion;
	uint64_t			stageVersion;

	// Stage scope: pipeline & non-dynamic descriptor prefix (sets 0..5).
	VkPipeline			pipeline;
	VkPipelineLayout	descLayout;
	VkDescriptorSet		descSets[ kMaxCachedSets ];
	uint32_t			descSetValidMask;

	// Material / Stage depth & raster state.
	bool				cullModeValid;
	VkCullModeFlags		cullMode;
	bool				frontFaceValid;
	VkFrontFace			frontFace;
	bool				depthTestValid;
	VkBool32			depthTestEnable;
	bool				depthWriteValid;
	VkBool32			depthWriteEnable;
	bool				depthCompareValid;
	VkCompareOp			depthCompareOp;
	bool				depthBiasEnableValid;
	VkBool32			depthBiasEnable;
	bool				depthBiasValuesValid;
	float				depthBiasConstant;
	float				depthBiasSlope;

	// View / Space / Light dynamic state.
	bool				viewportValid;
	VkViewport			viewport;
	bool				depthBoundsEnableValid;
	VkBool32			depthBoundsEnable;
	bool				depthBoundsValuesValid;
	float				depthBoundsMin;
	float				depthBoundsMax;
	bool				stencilTestValid;
	VkBool32			stencilTestEnable;
	vkStencilFaceState_t stencilFaces[ 2 ]; // 0 = front, 1 = back

	// Image-handle -> descriptor-set memo, kept until the next Reset or
	// InvalidateImageMemo (material boundaries do not clear it).
	unsigned int		imageMemoHandles[ kMaxCachedSets ];
	VkDescriptorSet		imageMemoSets[ kMaxCachedSets ];

	vkHierarchicalStateCache_t( void ) {
		scopeGeneration = 0;
		viewVersion = 0;
		lightVersion = 0;
		spaceVersion = 0;
		materialVersion = 0;
		stageVersion = 0;
		ClearState();
	}

	void ClearState( void ) {
		pipeline = VK_NULL_HANDLE;
		descLayout = VK_NULL_HANDLE;
		memset( descSets, 0, sizeof( descSets ) );
		descSetValidMask = 0;
		cullModeValid = false;
		cullMode = VK_CULL_MODE_NONE;
		frontFaceValid = false;
		frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		depthTestValid = false;
		depthTestEnable = VK_FALSE;
		depthWriteValid = false;
		depthWriteEnable = VK_FALSE;
		depthCompareValid = false;
		depthCompareOp = VK_COMPARE_OP_ALWAYS;
		depthBiasEnableValid = false;
		depthBiasEnable = VK_FALSE;
		depthBiasValuesValid = false;
		depthBiasConstant = 0.0f;
		depthBiasSlope = 0.0f;
		viewportValid = false;
		memset( &viewport, 0, sizeof( viewport ) );
		depthBoundsEnableValid = false;
		depthBoundsEnable = VK_FALSE;
		depthBoundsValuesValid = false;
		depthBoundsMin = 0.0f;
		depthBoundsMax = 1.0f;
		stencilTestValid = false;
		stencilTestEnable = VK_FALSE;
		memset( stencilFaces, 0, sizeof( stencilFaces ) );
		memset( imageMemoHandles, 0, sizeof( imageMemoHandles ) );
		memset( imageMemoSets, 0, sizeof( imageMemoSets ) );
	}

	void Reset( uint64_t generation, vkStateCacheStats_t *stats = NULL ) {
		scopeGeneration = generation;
		++viewVersion;
		++lightVersion;
		++spaceVersion;
		++materialVersion;
		++stageVersion;
		ClearState();
		if ( stats != NULL ) {
			++stats->scopeResets;
		}
	}

	void SyncScope( uint64_t generation, vkStateCacheStats_t *stats = NULL ) {
		if ( scopeGeneration != generation ) {
			Reset( generation, stats );
		}
	}

	// Seed the exact dynamic state baseline immediately after BeginMainRendering
	// records it on the command buffer.
	void SeedMainScopeBaseline( VkFrontFace canonicalFrontFace, bool depthBoundsSupported ) {
		depthTestValid = true;
		depthTestEnable = VK_FALSE;
		depthWriteValid = true;
		depthWriteEnable = VK_FALSE;
		depthCompareValid = true;
		depthCompareOp = VK_COMPARE_OP_ALWAYS;
		cullModeValid = true;
		cullMode = VK_CULL_MODE_NONE;
		frontFaceValid = true;
		frontFace = canonicalFrontFace;
		depthBiasEnableValid = true;
		depthBiasEnable = VK_FALSE;
		depthBiasValuesValid = true;
		depthBiasConstant = 0.0f;
		depthBiasSlope = 0.0f;
		if ( depthBoundsSupported ) {
			depthBoundsEnableValid = true;
			depthBoundsEnable = VK_FALSE;
			depthBoundsValuesValid = true;
			depthBoundsMin = 0.0f;
			depthBoundsMax = 1.0f;
		}
		stencilTestValid = true;
		stencilTestEnable = VK_FALSE;
		for ( int i = 0; i < 2; ++i ) {
			stencilFaces[ i ].opValid = true;
			stencilFaces[ i ].failOp = VK_STENCIL_OP_KEEP;
			stencilFaces[ i ].passOp = VK_STENCIL_OP_KEEP;
			stencilFaces[ i ].depthFailOp = VK_STENCIL_OP_KEEP;
			stencilFaces[ i ].compareOp = VK_COMPARE_OP_ALWAYS;
			stencilFaces[ i ].compareMaskValid = true;
			stencilFaces[ i ].compareMask = 255u;
			stencilFaces[ i ].writeMaskValid = true;
			stencilFaces[ i ].writeMask = 255u;
			stencilFaces[ i ].referenceValid = true;
			stencilFaces[ i ].reference = 128u;
		}
	}

	void InvalidateDescriptors( void ) {
		descLayout = VK_NULL_HANDLE;
		descSetValidMask = 0;
		++stageVersion;
	}

	void InvalidateImageMemo( void ) {
		memset( imageMemoHandles, 0, sizeof( imageMemoHandles ) );
		memset( imageMemoSets, 0, sizeof( imageMemoSets ) );
		++materialVersion;
	}

	// Boundary markers for the counters only: they clear no cached state.
	void BeginLight( void ) {
		++lightVersion;
		++spaceVersion;
		++materialVersion;
		++stageVersion;
	}

	void BeginSpace( void ) {
		++spaceVersion;
		++materialVersion;
		++stageVersion;
	}

	void BeginMaterial( void ) {
		++materialVersion;
		++stageVersion;
	}

	bool NeedBindPipeline( VkPipeline wanted, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && pipeline == wanted && wanted != VK_NULL_HANDLE ) {
			if ( stats != NULL ) { ++stats->skippedPipelineBinds; }
			return false;
		}
		pipeline = wanted;
		++stageVersion;
		if ( stats != NULL ) { ++stats->pipelineBinds; }
		return true;
	}

	// Single set-0 descriptor bind (GUI, depth fill, ambient stages).
	bool NeedBindDescSet0( VkPipelineLayout layout, VkDescriptorSet set0, bool enabled,
			vkStateCacheStats_t *stats ) {
		if ( enabled && descLayout == layout && ( descSetValidMask & 1u ) != 0u
				&& descSets[ 0 ] == set0 && set0 != VK_NULL_HANDLE ) {
			if ( stats != NULL ) {
				++stats->skippedDescBinds;
				++stats->skippedDescSets;
			}
			return false;
		}
		if ( descLayout != layout ) {
			descLayout = layout;
			descSetValidMask = 0;
		}
		descSets[ 0 ] = set0;
		descSetValidMask |= 1u;
		++stageVersion;
		if ( stats != NULL ) { ++stats->descBinds; }
		return true;
	}

	// Compute the first descriptor set in [0..staticSetCount] that differs from
	// the live command buffer. Layouts in the same compatibility group share
	// identical set layouts 0..staticSetCount-1 and identical push constants.
	// Returns staticSetCount when every static set already matches (so only
	// dynamic sets staticSetCount..totalSetCount-1 need binding, or 0 binds when
	// totalSetCount == staticSetCount).
	int ResolveStaticDescriptorPrefix( VkPipelineLayout layout, bool layoutsCompatible,
			const VkDescriptorSet *sets, int staticSetCount, bool enabled,
			vkStateCacheStats_t *stats ) {
		if ( staticSetCount > kMaxCachedSets ) {
			staticSetCount = kMaxCachedSets;
		}
		int firstChanged = 0;
		if ( enabled && staticSetCount > 0 && ( descLayout == layout || layoutsCompatible ) ) {
			firstChanged = staticSetCount;
			for ( int i = 0; i < staticSetCount; ++i ) {
				if ( ( descSetValidMask & ( 1u << i ) ) == 0u || descSets[ i ] != sets[ i ] ) {
					firstChanged = i;
					break;
				}
			}
		}
		if ( descLayout != layout && !layoutsCompatible ) {
			descSetValidMask = 0;
		}
		descLayout = layout;
		for ( int i = firstChanged; i < staticSetCount; ++i ) {
			descSets[ i ] = sets[ i ];
			descSetValidMask |= ( 1u << i );
		}
		if ( firstChanged < staticSetCount ) {
			++stageVersion;
		}
		if ( stats != NULL ) {
			if ( firstChanged > 0 ) {
				stats->skippedDescSets += static_cast<uint64_t>( firstChanged );
			}
		}
		return firstChanged;
	}

	bool LookupImageMemo( int slot, unsigned int handle, VkDescriptorSet &outSet,
			bool enabled, vkStateCacheStats_t *stats ) const {
		if ( !enabled || slot < 0 || slot >= kMaxCachedSets || handle == 0 ) {
			return false;
		}
		if ( imageMemoHandles[ slot ] == handle && imageMemoSets[ slot ] != VK_NULL_HANDLE ) {
			outSet = imageMemoSets[ slot ];
			if ( stats != NULL ) { ++stats->imgMemoHits; }
			return true;
		}
		return false;
	}

	void StoreImageMemo( int slot, unsigned int handle, VkDescriptorSet set ) {
		if ( slot < 0 || slot >= kMaxCachedSets ) {
			return;
		}
		imageMemoHandles[ slot ] = handle;
		imageMemoSets[ slot ] = set;
	}

	bool NeedSetViewport( const VkViewport &vp, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && viewportValid
				&& viewport.x == vp.x && viewport.y == vp.y
				&& viewport.width == vp.width && viewport.height == vp.height
				&& viewport.minDepth == vp.minDepth && viewport.maxDepth == vp.maxDepth ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		viewport = vp;
		viewportValid = true;
		++spaceVersion;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetCullMode( VkCullModeFlags mode, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && cullModeValid && cullMode == mode ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		cullMode = mode;
		cullModeValid = true;
		++materialVersion;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetFrontFace( VkFrontFace face, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && frontFaceValid && frontFace == face ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		frontFace = face;
		frontFaceValid = true;
		++spaceVersion;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetDepthTestEnable( VkBool32 enable, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && depthTestValid && depthTestEnable == enable ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		depthTestEnable = enable;
		depthTestValid = true;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetDepthWriteEnable( VkBool32 enable, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && depthWriteValid && depthWriteEnable == enable ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		depthWriteEnable = enable;
		depthWriteValid = true;
		++stageVersion;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetDepthCompareOp( VkCompareOp op, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && depthCompareValid && depthCompareOp == op ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		depthCompareOp = op;
		depthCompareValid = true;
		++stageVersion;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetDepthBiasEnable( VkBool32 enable, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && depthBiasEnableValid && depthBiasEnable == enable ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		depthBiasEnable = enable;
		depthBiasEnableValid = true;
		++materialVersion;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetDepthBiasValues( float constantFactor, float slopeFactor, bool enabled,
			vkStateCacheStats_t *stats ) {
		if ( enabled && depthBiasValuesValid
				&& depthBiasConstant == constantFactor && depthBiasSlope == slopeFactor ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		depthBiasConstant = constantFactor;
		depthBiasSlope = slopeFactor;
		depthBiasValuesValid = true;
		++materialVersion;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetDepthBoundsTestEnable( VkBool32 enable, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && depthBoundsEnableValid && depthBoundsEnable == enable ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		depthBoundsEnable = enable;
		depthBoundsEnableValid = true;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetDepthBoundsValues( float minBounds, float maxBounds, bool enabled,
			vkStateCacheStats_t *stats ) {
		if ( enabled && depthBoundsValuesValid
				&& depthBoundsMin == minBounds && depthBoundsMax == maxBounds ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		depthBoundsMin = minBounds;
		depthBoundsMax = maxBounds;
		depthBoundsValuesValid = true;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetStencilTestEnable( VkBool32 enable, bool enabled, vkStateCacheStats_t *stats ) {
		if ( enabled && stencilTestValid && stencilTestEnable == enable ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		stencilTestEnable = enable;
		stencilTestValid = true;
		++lightVersion;
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetStencilOp( VkStencilFaceFlags faceMask, VkStencilOp failOp, VkStencilOp passOp,
			VkStencilOp depthFailOp, VkCompareOp compareOp, bool enabled,
			vkStateCacheStats_t *stats ) {
		const bool wantFront = ( faceMask & VK_STENCIL_FACE_FRONT_BIT ) != 0u;
		const bool wantBack = ( faceMask & VK_STENCIL_FACE_BACK_BIT ) != 0u;
		bool match = enabled && ( wantFront || wantBack );
		if ( wantFront ) {
			const vkStencilFaceState_t &f = stencilFaces[ 0 ];
			match = match && f.opValid && f.failOp == failOp && f.passOp == passOp
					&& f.depthFailOp == depthFailOp && f.compareOp == compareOp;
		}
		if ( wantBack ) {
			const vkStencilFaceState_t &b = stencilFaces[ 1 ];
			match = match && b.opValid && b.failOp == failOp && b.passOp == passOp
					&& b.depthFailOp == depthFailOp && b.compareOp == compareOp;
		}
		if ( match ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		if ( wantFront ) {
			stencilFaces[ 0 ].opValid = true;
			stencilFaces[ 0 ].failOp = failOp;
			stencilFaces[ 0 ].passOp = passOp;
			stencilFaces[ 0 ].depthFailOp = depthFailOp;
			stencilFaces[ 0 ].compareOp = compareOp;
		}
		if ( wantBack ) {
			stencilFaces[ 1 ].opValid = true;
			stencilFaces[ 1 ].failOp = failOp;
			stencilFaces[ 1 ].passOp = passOp;
			stencilFaces[ 1 ].depthFailOp = depthFailOp;
			stencilFaces[ 1 ].compareOp = compareOp;
		}
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetStencilCompareMask( VkStencilFaceFlags faceMask, uint32_t mask, bool enabled,
			vkStateCacheStats_t *stats ) {
		const bool wantFront = ( faceMask & VK_STENCIL_FACE_FRONT_BIT ) != 0u;
		const bool wantBack = ( faceMask & VK_STENCIL_FACE_BACK_BIT ) != 0u;
		bool match = enabled && ( wantFront || wantBack );
		if ( wantFront ) {
			match = match && stencilFaces[ 0 ].compareMaskValid && stencilFaces[ 0 ].compareMask == mask;
		}
		if ( wantBack ) {
			match = match && stencilFaces[ 1 ].compareMaskValid && stencilFaces[ 1 ].compareMask == mask;
		}
		if ( match ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		if ( wantFront ) {
			stencilFaces[ 0 ].compareMaskValid = true;
			stencilFaces[ 0 ].compareMask = mask;
		}
		if ( wantBack ) {
			stencilFaces[ 1 ].compareMaskValid = true;
			stencilFaces[ 1 ].compareMask = mask;
		}
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetStencilWriteMask( VkStencilFaceFlags faceMask, uint32_t mask, bool enabled,
			vkStateCacheStats_t *stats ) {
		const bool wantFront = ( faceMask & VK_STENCIL_FACE_FRONT_BIT ) != 0u;
		const bool wantBack = ( faceMask & VK_STENCIL_FACE_BACK_BIT ) != 0u;
		bool match = enabled && ( wantFront || wantBack );
		if ( wantFront ) {
			match = match && stencilFaces[ 0 ].writeMaskValid && stencilFaces[ 0 ].writeMask == mask;
		}
		if ( wantBack ) {
			match = match && stencilFaces[ 1 ].writeMaskValid && stencilFaces[ 1 ].writeMask == mask;
		}
		if ( match ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		if ( wantFront ) {
			stencilFaces[ 0 ].writeMaskValid = true;
			stencilFaces[ 0 ].writeMask = mask;
		}
		if ( wantBack ) {
			stencilFaces[ 1 ].writeMaskValid = true;
			stencilFaces[ 1 ].writeMask = mask;
		}
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}

	bool NeedSetStencilReference( VkStencilFaceFlags faceMask, uint32_t ref, bool enabled,
			vkStateCacheStats_t *stats ) {
		const bool wantFront = ( faceMask & VK_STENCIL_FACE_FRONT_BIT ) != 0u;
		const bool wantBack = ( faceMask & VK_STENCIL_FACE_BACK_BIT ) != 0u;
		bool match = enabled && ( wantFront || wantBack );
		if ( wantFront ) {
			match = match && stencilFaces[ 0 ].referenceValid && stencilFaces[ 0 ].reference == ref;
		}
		if ( wantBack ) {
			match = match && stencilFaces[ 1 ].referenceValid && stencilFaces[ 1 ].reference == ref;
		}
		if ( match ) {
			if ( stats != NULL ) { ++stats->skippedDynStateCalls; }
			return false;
		}
		if ( wantFront ) {
			stencilFaces[ 0 ].referenceValid = true;
			stencilFaces[ 0 ].reference = ref;
		}
		if ( wantBack ) {
			stencilFaces[ 1 ].referenceValid = true;
			stencilFaces[ 1 ].reference = ref;
		}
		if ( stats != NULL ) { ++stats->dynStateCalls; }
		return true;
	}
};

#endif /* !__VULKAN_STATE_CACHE_H__ */
