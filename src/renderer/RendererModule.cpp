// Copyright (C) 2026 DarkMatter Productions
//

#include "tr_local.h"
#include "RenderModuleAPI.h"
#include "RendererModule.h"
#include "RendererDeviceCatalog.h"
#include "../ui/SettingsService.h"
#include "../framework/RenderDoc.h"
#include "../framework/CVarCompletionSnapshot.h"
#include "../framework/VRSystemLocal.h"
#include "../framework/VRConfigProfile.h"
#include "../framework/VRConfigProfilePolicy.h"
#include "../framework/UserStorage.h"
#include "../bse/BSEInterface.h"

#include <cstring>

/*
===============================================================================

	Renderer-module selection, loading, and fail-closed fallback.

	See docs/dev/archive/2026-10-18/plans/2026-07-16-vulkan-renderer.md.

===============================================================================
*/

// loader-owned cvars: defined here (not in a renderer TU) so they exist in
// every build shape, including module-only clients that shed the static
// renderer sources
static const char *r_renderApiArgs[] = { "best", "gl", "vulkan", "gl-module", "gles", NULL };
#ifdef OPENQ4_RENDERER_MODULE_STATIC
// Static Vulkan builds ship a single renderer; OpenGL is not linked or staged.
// Defaulting to vulkan keeps the only working path active even if an older
// archived config requested another API.
#define OPENQ4_DEFAULT_RENDER_API	"vulkan"
static const rendererModuleApi_t rm_platformDefaultApi = RENDER_MODULE_API_VULKAN;
#elif defined( __ANDROID__ )
// Android has no desktop GL at all; the ES module is the only renderer built.
#define OPENQ4_DEFAULT_RENDER_API	"gles"
static const rendererModuleApi_t rm_platformDefaultApi = RENDER_MODULE_API_GLES;
#else
#define OPENQ4_DEFAULT_RENDER_API	"best"
static const rendererModuleApi_t rm_platformDefaultApi = RENDER_MODULE_API_VULKAN;
#endif
idCVar r_renderApi( "r_renderApi", OPENQ4_DEFAULT_RENDER_API, CVAR_RENDERER | CVAR_ARCHIVE, "rendering API: best = Vulkan with OpenGL fallback on desktop, OpenGL ES on Android; gl = OpenGL; vulkan = Vulkan module; gl-module = OpenGL module alias; gles = OpenGL ES module. Changes take effect on engine restart.", r_renderApiArgs, idCmdSystem::ArgCompletion_String<r_renderApiArgs> );
idCVar r_renderDevice("r_renderDevice","auto",CVAR_RENDERER | CVAR_ARCHIVE,
	"rendering GPU: auto prefers compatible high-performance hardware; otherwise a Vulkan device UUID (32 lowercase hex digits). Explicit GPU selection requires Vulkan and engine restart; r_vkDevice is a temporary diagnostic override.");
idCVar r_actualRenderApi( "r_actualRenderApi", "UNINITIALIZED", CVAR_RENDERER | CVAR_ROM, "rendering API actually active after request/fallback selection" );
idCVar r_bootRenderDevice("r_bootRenderDevice","auto",CVAR_RENDERER | CVAR_ROM,
	"GPU preference consumed at engine startup; pending saved changes do not affect vid_restart");

// engine-side homes for window/gui cvars referenced by both the platform
// backend (engine) and the renderer sources (module mirrors them in its
// glue TU); defined here for the same every-build-shape reason
idCVar r_fullscreenDesktop( "r_fullscreenDesktop", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "1 = native desktop fullscreen, 0 = exclusive mode using r_mode/r_customWidth/r_customHeight" );
idCVar r_borderless( "r_borderless", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "1 = borderless window mode when r_fullscreen is 0" );
idCVar r_windowWidth( "r_windowWidth", "1280", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "windowed mode width" );
idCVar r_windowHeight( "r_windowHeight", "720", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "windowed mode height" );
idCVar r_skipGuiShaders( "r_skipGuiShaders", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = skip all gui elements on surfaces, 2 = skip drawing but still handle events, 3 = draw but skip events", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );

#if defined( OPENQ4_RENDERER_MODULE_ONLY ) && !defined( OPENQ4_RENDERER_MODULE_STATIC )
// module-only clients have no renderer TUs; the engine-side interface
// globals live here, NULL until RM_PublishActiveModuleInterfaces fills them
// at first boot (before declManager->Init, so nothing dereferences earlier).
// Static-module builds (OPENQ4_RENDERER_MODULE_STATIC) link the renderer TUs
// directly into the client binary, so those TUs already define these globals.
idRenderSystem *		renderSystem = NULL;
idRenderModelManager *	renderModelManager = NULL;
#endif

#if defined( _M_X64 ) || defined( __x86_64__ )
	#define RENDERER_MODULE_ARCH_TAG "x64"
#elif defined( _M_IX86 ) || defined( __i386__ )
	#define RENDERER_MODULE_ARCH_TAG "x86"
#elif defined( _M_ARM64 ) || defined( __aarch64__ )
	#define RENDERER_MODULE_ARCH_TAG "arm64"
#else
	#define RENDERER_MODULE_ARCH_TAG "unknown"
#endif

typedef struct rendererModuleState_s {
	rendererModuleStatus_t	status;
	intptr_t				moduleHandle;
	renderExport_t			moduleExport;
	bool					moduleExportValid;
	// engine-side interface pointers saved across a module activation so
	// unload can restore them
	idRenderSystem *		savedRenderSystem;
	idRenderModelManager *	savedRenderModelManager;
	bool					interfacesPublished;
	// module activation (publishing a module renderSystem) is only allowed
	// during the first boot, before renderSystem->Init() binds engine state
	// to the active renderer instance
	bool					activationAllowed;
	bool					everBooted;
	bool					startupDeviceFailed;
	bool					startupRetryPending;
	// cvar completion callbacks as they were before the loaded module's
	// GetRenderAPI registered its static cvars; put back before it unloads
	idCVarCompletionSnapshot	moduleCompletions;
} rendererModuleState_t;

static rendererModuleState_t rm_state;
static idStr rm_bootDevicePreference;
static bool rm_selectionReloadPending = false;

static rendererModuleApi_t RM_AutomaticApi(bool vrRequested) {
#if defined(OPENQ4_OPENXR) && !defined(__ANDROID__) && !defined(OPENQ4_RENDERER_MODULE_STATIC)
	// Automatic keeps VR on OpenGL; Vulkan VR is an explicit r_renderApi choice.
	if (vrRequested) return RENDER_MODULE_API_GL;
#else
	(void)vrRequested;
#endif
	return rm_platformDefaultApi;
}

// Deliberately outside rm_state and outside renderer modules: never reset when
// their interface tables or local presentation counters are discarded.
static uint64_t rm_displayModuleEpoch = 1;
static const renderWindowServices_t *rm_displayVideoPin = NULL;
// Main/video-thread synchronous code-lifetime pin. Reentrant loader work must
// fail before unpublishing interfaces or unloading executing module code.
static bool rm_imageServiceBusy=false,rm_imageServiceFailed=false;
static rendererImageRecoveryLease_t rm_imageRecoveryLease{};
static bool RM_AllowImageModuleChange() {
    if(!rm_imageServiceBusy)return true;
    rm_imageServiceFailed=true;return false;
}
static void RM_ReleaseDisplayVideoPin( void ) {
	if ( rm_displayVideoPin != NULL ) {
		rm_displayVideoPin->ReleaseVideoSystem();
		rm_displayVideoPin = NULL;
	}
}
// The latest settings reports (render API 20), stamped with an engine serial
// and the module epoch they came from; a later epoch's queries refuse them.
static renderRendererSelection_t rm_rendererSelection;
static renderLightGridLoadReceipt_t rm_lightGridReceipt;
static uint64_t rm_rendererSelectionSerial = 0, rm_rendererSelectionEpoch = 0;
static uint64_t rm_lightGridReceiptSerial = 0, rm_lightGridReceiptEpoch = 0;
static void RM_AdvanceDisplayEpoch( void ) {
    rm_imageRecoveryLease={};
	// Exhaustion permanently disables identity-dependent observations.
	if ( rm_displayModuleEpoch != 0 ) {
		rm_displayModuleEpoch = rm_displayModuleEpoch == UINT64_MAX ? 0 : rm_displayModuleEpoch + 1;
	}
}

// module binary short tags; indexed by rendererModuleApi_t
static const char *rm_moduleBinaryTags[ RENDER_MODULE_API_COUNT ] = { "gl", "vk", "gl", "gles" };
static const char *rm_apiNames[ RENDER_MODULE_API_COUNT ] = { "gl", "vulkan", "gl-module", "gles" };

/*
====================
Engine-side bindings for the module services table
====================
*/
static void RM_Services_Printf( const char *fmt, ... ) {
	va_list	args;
	char	text[ 4096 ];

	va_start( args, fmt );
	idStr::vsnPrintf( text, sizeof( text ), fmt, args );
	va_end( args );
	common->Printf( "%s", text );
}

static void RM_Services_Warning( const char *fmt, ... ) {
	va_list	args;
	char	text[ 4096 ];

	va_start( args, fmt );
	idStr::vsnPrintf( text, sizeof( text ), fmt, args );
	va_end( args );
	common->Warning( "%s", text );
}

static void RM_Services_Error( const char *fmt, ... ) {
	va_list	args;
	char	text[ 4096 ];

	va_start( args, fmt );
	idStr::vsnPrintf( text, sizeof( text ), fmt, args );
	va_end( args );
	common->Error( "%s", text );
}

static int RM_Services_Milliseconds( void ) {
	return Sys_Milliseconds();
}

static const char *RM_Services_CVarGetString( const char *name ) {
	return cvarSystem->GetCVarString( name );
}

static int RM_Services_CVarGetInteger( const char *name ) {
	return cvarSystem->GetCVarInteger( name );
}

static bool RM_Services_CVarGetBool( const char *name ) {
	return cvarSystem->GetCVarBool( name );
}

static void RM_Services_CVarSetString( const char *name, const char *value ) {
	cvarSystem->SetCVarString( name, value );
}

static void RM_Services_Sleep( int msec ) {
	Sys_Sleep( msec );
}

static void RM_Services_EnterCriticalSection( int index ) {
	Sys_EnterCriticalSection( index );
}

static void RM_Services_LeaveCriticalSection( int index ) {
	Sys_LeaveCriticalSection( index );
}

static bool RM_Services_IsRenderDocInjected( void ) {
	return RenderDoc_IsInjected();
}

static void RM_Services_PrintRendererApiStatus( void ) {
	RendererModule_PrintGfxInfo();
}

static bool RM_Services_ResetRenderApiAfterDeviceFailure( void ) {
	return R_RendererModule_ResetApiAfterDeviceFailure();
}

static void RM_Services_PublishRendererSelection( const renderRendererSelection_t *selection ) {
	R_RendererModule_PublishRendererSelection( selection );
}

static bool RM_Services_GetLightGridLoadPolicy( bool *preload, uint64_t *token ) {
	return R_RendererModule_GetLightGridLoadPolicy( preload, token );
}

static void RM_Services_PublishLightGridLoadReceipt( const renderLightGridLoadReceipt_t *receipt ) {
	R_RendererModule_PublishLightGridLoadReceipt( receipt );
}

static void RM_Services_RendererDeviceEvent( int event ) {
	R_RendererModule_RendererDeviceEvent( event );
}

void Usercmd_TakeFrameInputClocks( double &lookSampleClock, double &flashPressClock );
void Common_RecordFrameInputToSwap( double lookSampleClock, double flashPressClock, double swapClock );
static bool RM_Services_CreateVulkanInstanceForVR( void *getInstanceProcAddr, const void *createInfo,
		void **outInstance, int *outResult ) {
	return R_RendererModule_CreateVulkanInstanceForVR( getInstanceProcAddr, createInfo, outInstance, outResult );
}

static bool RM_Services_GetVulkanPhysicalDeviceForVR( void *instance, void **outPhysicalDevice ) {
	return R_RendererModule_GetVulkanPhysicalDeviceForVR( instance, outPhysicalDevice );
}

static bool RM_Services_CreateVulkanDeviceForVR( void *getInstanceProcAddr, void *physicalDevice, const void *createInfo,
		void **outDevice, int *outResult ) {
	return R_RendererModule_CreateVulkanDeviceForVR( getInstanceProcAddr, physicalDevice, createInfo, outDevice, outResult );
}

static bool RM_Services_ResolveInteractiveScreenshotTarget( const char *extension,
		char *outTargetPath, int outTargetPathSize,
		char *outOSPath, int outOSPathSize,
		char *outDisplayName, int outDisplayNameSize,
		bool *outIsOSPath ) {
	return R_RendererModule_ResolveInteractiveScreenshotTarget(
		extension, outTargetPath, outTargetPathSize, outOSPath, outOSPathSize,
		outDisplayName, outDisplayNameSize, outIsOSPath );
}

static void RM_Services_NotifyScreenshotSaved( const char *osPath, const char *displayName,
		const unsigned char *rgbBottomUp, int width, int height,
		const unsigned char *pngData, int pngBytes ) {
	R_RendererModule_NotifyScreenshotSaved( osPath, displayName, rgbBottomUp, width, height, pngData, pngBytes );
}

static const renderModuleServices_t rm_services = {
	RM_Services_Printf,
	RM_Services_Warning,
	RM_Services_Error,
	RM_Services_Milliseconds,
	RM_Services_CVarGetString,
	RM_Services_CVarGetInteger,
	RM_Services_CVarGetBool,
	RM_Services_CVarSetString,
	RM_Services_Sleep,
	RM_Services_EnterCriticalSection,
	RM_Services_LeaveCriticalSection,
	RM_Services_IsRenderDocInjected,
	RM_Services_PrintRendererApiStatus,
	RM_Services_ResetRenderApiAfterDeviceFailure,
	RM_Services_PublishRendererSelection,
	RM_Services_GetLightGridLoadPolicy,
	RM_Services_PublishLightGridLoadReceipt,
	RM_Services_RendererDeviceEvent,
	Usercmd_TakeFrameInputClocks,
	Common_RecordFrameInputToSwap,
	RM_Services_CreateVulkanInstanceForVR,
	RM_Services_GetVulkanPhysicalDeviceForVR,
	RM_Services_CreateVulkanDeviceForVR,
	RM_Services_ResolveInteractiveScreenshotTarget,
	RM_Services_NotifyScreenshotSaved,
};

/*
====================
RM_BuildImport

Single import builder shared by the boot loader and the on-demand probe so
the field set cannot drift between them.
====================
*/
static void RM_BuildImport( renderImport_t &moduleImport ) {
	memset( &moduleImport, 0, sizeof( moduleImport ) );
	moduleImport.version = RENDER_API_VERSION;
	moduleImport.services = &rm_services;
	moduleImport.sys = ::sys;
	moduleImport.common = ::common;
	moduleImport.cvarSystem = ::cvarSystem;
	moduleImport.cmdSystem = ::cmdSystem;
	moduleImport.fileSystem = ::fileSystem;
	moduleImport.declManager = ::declManager;
	moduleImport.soundSystem = ::soundSystem;
	moduleImport.session = ::session;
	moduleImport.uiManager = ::uiManager;
	moduleImport.collisionModelManager = ::collisionModelManager;
	moduleImport.eventLoop = ::eventLoop;
	moduleImport.bse = ::bse;
	moduleImport.windowServices = Sys_GetRenderWindowServices();
	moduleImport.console = ::console;
}

/*
====================
RM_PublishActiveModuleInterfaces

Points the engine's renderer-interface globals at a module's exports. Dormant
until the Phase B8 seam lets RM_ExportCanRender activate a full module; kept
wired into the activation branch so the flip stays a one-line policy change.
====================
*/
static void RM_PublishActiveModuleInterfaces( const renderExport_t &moduleExport ) {
	RM_AdvanceDisplayEpoch();
	rm_state.savedRenderSystem = ::renderSystem;
	rm_state.savedRenderModelManager = ::renderModelManager;
	rm_state.interfacesPublished = true;
	if ( moduleExport.renderSystem != NULL ) {
		::renderSystem = moduleExport.renderSystem;
	}
	if ( moduleExport.renderModelManager != NULL ) {
		::renderModelManager = moduleExport.renderModelManager;
	}
}

/*
====================
RM_RestorePublishedInterfaces
====================
*/
static void RM_RestorePublishedInterfaces( void ) {
	if ( !rm_state.interfacesPublished ) {
		return;
	}
	RM_AdvanceDisplayEpoch();
	::renderSystem = rm_state.savedRenderSystem;
	::renderModelManager = rm_state.savedRenderModelManager;
	rm_state.savedRenderSystem = NULL;
	rm_state.savedRenderModelManager = NULL;
	rm_state.interfacesPublished = false;
}

/*
====================
R_RendererModule_ParseApi
====================
*/
bool R_RendererModule_ParseApi( const char *value, rendererModuleApi_t &api ) {
	if ( value == NULL || value[ 0 ] == '\0' ) {
		api = rm_platformDefaultApi;
		return false;
	}
	if ( idStr::Icmp( value, "gl" ) == 0 || idStr::Icmp( value, "opengl" ) == 0 ) {
		api = RENDER_MODULE_API_GL;
		return true;
	}
	if ( idStr::Icmp( value, "vulkan" ) == 0 || idStr::Icmp( value, "vk" ) == 0 ) {
		api = RENDER_MODULE_API_VULKAN;
		return true;
	}
	if ( idStr::Icmp( value, "gl-module" ) == 0 ) {
		api = RENDER_MODULE_API_GL_MODULE;
		return true;
	}
	if ( idStr::Icmp( value, "gles" ) == 0 || idStr::Icmp( value, "es" ) == 0 ) {
		api = RENDER_MODULE_API_GLES;
		return true;
	}
	if ( idStr::Icmp( value, "best" ) == 0 ) {
		api = rm_platformDefaultApi;
		return true;
	}
	api = rm_platformDefaultApi;
	return false;
}

/*
====================
R_RendererModule_ApiName
====================
*/
const char *R_RendererModule_ApiName( rendererModuleApi_t api ) {
	if ( api < 0 || api >= RENDER_MODULE_API_COUNT ) {
		return "invalid";
	}
	return rm_apiNames[ api ];
}

/*
====================
R_RendererModule_BuildBinaryName
====================
*/
void R_RendererModule_BuildBinaryNameForArch( rendererModuleApi_t api, const char *archTag, char *outName, int maxLength ) {
	const char *tag = ( api >= 0 && api < RENDER_MODULE_API_COUNT ) ? rm_moduleBinaryTags[ api ] : "invalid";
	idStr::snPrintf( outName, maxLength, "renderer-%s_%s", tag, archTag );
}

void R_RendererModule_BuildBinaryName( rendererModuleApi_t api, char *outName, int maxLength ) {
	R_RendererModule_BuildBinaryNameForArch( api, RENDERER_MODULE_ARCH_TAG, outName, maxLength );
}

/*
====================
R_RendererModule_BuildFallbackLadder

Every ladder fails closed onto GL, which retains its own safe-mode retry.
====================
*/
int R_RendererModule_BuildFallbackLadder( rendererModuleApi_t requested, rendererModuleApi_t *outLadder, int maxEntries ) {
	int numEntries = 0;

	if ( maxEntries <= 0 ) {
		return 0;
	}
#ifdef OPENQ4_RENDERER_MODULE_STATIC
	// Only the statically linked Vulkan renderer exists in this binary.
	outLadder[ numEntries++ ] = RENDER_MODULE_API_VULKAN;
	return numEntries;
#elif defined( __ANDROID__ )
	// No desktop GL module is built, so falling back onto it would only trade a
	// clear "gles module failed" for a misleading "renderer-gl not found".
	outLadder[ numEntries++ ] = RENDER_MODULE_API_GLES;
	return numEntries;
#else
	if ( requested != RENDER_MODULE_API_GL ) {
		outLadder[ numEntries++ ] = requested;
	}
	if ( numEntries < maxEntries ) {
		outLadder[ numEntries++ ] = RENDER_MODULE_API_GL;
	}
	return numEntries;
#endif
}

/*
====================
RM_ResolveModulePath

Renderer modules load only from the executable directory, the platform package
root, or the platform's trusted module root, mirroring the trusted-root policy
in idFileSystem::FindDLL; they are never loaded from pak files, fs_savepath, or
mod content. The extra roots matter on macOS, where the executable lives in
openQ4.app/Contents/MacOS while signed Mach-O modules are staged in the flat
Contents/Frameworks code directory.
====================
*/
#ifndef OPENQ4_RENDERER_MODULE_STATIC
static bool RM_ModuleFileExists( const char *path ) {
	FILE *file = fopen( path, "rb" );
	if ( file == NULL ) {
		return false;
	}
	fclose( file );
	return true;
}

static bool RM_ResolveModulePath( rendererModuleApi_t api, char *outPath, int maxLength ) {
	char	binaryName[ MAX_OSPATH ];
	char	fileName[ MAX_OSPATH ];

	// Thin packages carry architecture-specific module names. A universal2
	// macOS package instead carries ONE two-slice module, so both executable
	// slices must converge on the same trusted name -- mirrors the game-module
	// fallback in openQ4_BuildGameModuleBinaryNameForArch / Common.cpp.
	const char *archTags[ 2 ];
	int numArchTags = 0;
	archTags[ numArchTags++ ] = RENDERER_MODULE_ARCH_TAG;
#if defined( MACOS_X ) || defined( __APPLE__ )
	archTags[ numArchTags++ ] = "universal2";
#endif

	R_RendererModule_BuildBinaryName( api, binaryName, sizeof( binaryName ) );
	sys->DLL_GetFileName( binaryName, fileName, sizeof( fileName ) );

	idStr exeDir = Sys_EXEPath();
	exeDir.StripFilename();

	idStr searchRoots[ 3 ];
	int numSearchRoots = 0;
	searchRoots[ numSearchRoots++ ] = exeDir;

	char moduleRoot[ MAX_OSPATH ];
	if ( Sys_GetGameModuleRootDirectory( moduleRoot, sizeof( moduleRoot ) )
			&& exeDir.Icmp( moduleRoot ) != 0 ) {
		searchRoots[ numSearchRoots++ ] = moduleRoot;
	}
	char packageRoot[ MAX_OSPATH ];
	if ( Sys_GetPackageRootDirectory( packageRoot, sizeof( packageRoot ) ) ) {
		bool duplicateRoot = false;
		for ( int i = 0; i < numSearchRoots; i++ ) {
			if ( searchRoots[ i ].Icmp( packageRoot ) == 0 ) {
				duplicateRoot = true;
				break;
			}
		}
		if ( !duplicateRoot ) {
			searchRoots[ numSearchRoots++ ] = packageRoot;
		}
	}

	// first existing candidate wins; fall back to the executable directory and
	// this slice's own arch name so a missing module still reports the path the
	// operator most likely expected
	idStr fallback;
	for ( int archIndex = 0; archIndex < numArchTags; archIndex++ ) {
		R_RendererModule_BuildBinaryNameForArch( api, archTags[ archIndex ], binaryName, sizeof( binaryName ) );
		sys->DLL_GetFileName( binaryName, fileName, sizeof( fileName ) );

		for ( int i = 0; i < numSearchRoots; i++ ) {
			idStr candidate = searchRoots[ i ] + PATHSEPERATOR_STR + fileName;
			if ( candidate.Length() >= maxLength ) {
				continue;
			}
			if ( archIndex == 0 && i == 0 ) {
				fallback = candidate;
			}
			if ( RM_ModuleFileExists( candidate.c_str() ) ) {
				idStr::Copynz( outPath, candidate.c_str(), maxLength );
				return true;
			}
		}
	}

	if ( fallback.Length() == 0 ) {
		outPath[ 0 ] = '\0';
		return false;
	}
	idStr::Copynz( outPath, fallback.c_str(), maxLength );
	return true;
}
#endif /* !OPENQ4_RENDERER_MODULE_STATIC */

/*
====================
RM_ValidateExport

Shared by the live loader and the self-test so rejection rules cannot drift.
Returns false when the export must be rejected; a valid bring-up export
(NULL renderSystem) returns true with diagnosticsOnly set.
====================
*/
static bool RM_ValidateExport( const renderExport_t *moduleExport, bool &diagnosticsOnly, const char **reason ) {
	diagnosticsOnly = false;
	*reason = "";

	if ( moduleExport == NULL ) {
		*reason = "module returned no export table";
		return false;
	}
	if ( moduleExport->version != RENDER_API_VERSION ) {
		*reason = "module render API version mismatch";
		return false;
	}
	if ( moduleExport->backendName == NULL || moduleExport->backendName[ 0 ] == '\0' ) {
		*reason = "module reported no backend name";
		return false;
	}
	if ( moduleExport->renderSystem == NULL ) {
		diagnosticsOnly = true;
	}
	return true;
}

/*
====================
RM_ExportCanRender

Activation policy on top of shape validation: with the Phase B8 seam landed
the engine can host a full module-provided idRenderSystem, so any export that
carries one is activatable. Bring-up/diagnostics exports still refuse. Shared
with the self-test so the policy cannot silently drift.
====================
*/
static bool RM_ExportCanRender( const renderExport_t *moduleExport, const char **reason ) {
	bool diagnosticsOnly = false;

	if ( !RM_ValidateExport( moduleExport, diagnosticsOnly, reason ) ) {
		return false;
	}
	if ( diagnosticsOnly ) {
		*reason = "module is bring-up/diagnostics only";
		return false;
	}
	if ( moduleExport->TryDeviceRestart == NULL || moduleExport->GetDisplayPresentation == NULL || moduleExport->TryInitializeDisplay == NULL ) {
		*reason = "module lacks version 15 device services";
		return false;
	}
	return true;
}

/*
====================
RM_ExportDeviceReady

A module that exports a device self-test must pass it before it activates.
The Vulkan
probe creates its own instance and device without touching a window, so it
covers a missing loader or driver, no GPU, a device below the feature floor,
and device creation. Later surface/swapchain/resource failures return through
PrepareStartupDevice; the engine releases all startup owners before retrying
the fallback renderer. Shared with the self-test so the policy cannot drift.
====================
*/
static bool RM_ExportDeviceReady( const renderExport_t *moduleExport, char *outSummary, int summaryLength ) {
	outSummary[ 0 ] = '\0';
	if ( moduleExport->diagnostics == NULL || moduleExport->diagnostics->RunDeviceSelfTest == NULL ) {
		return true;
	}
	if ( moduleExport->diagnostics->RunDeviceSelfTest( outSummary, summaryLength ) ) {
		return true;
	}
	if ( outSummary[ 0 ] == '\0' ) {
		idStr::Copynz( outSummary, "no failure detail recorded", summaryLength );
	}
	return false;
}

/*
====================
RM_UnloadModuleBinary

Every renderer module unload goes through here. The module's GetRenderAPI
pointed the value completion of each cvar it declares into the module, the
ones it shares with the engine and the active renderer included
(CVarCompletionSnapshot.h), so first put back the callbacks captured when it
was loaded.
====================
*/
static void RM_UnloadModuleBinary( intptr_t handle, idCVarCompletionSnapshot &completions ) {
	completions.Restore();
	completions.Clear();
	Mem_UnregisterModuleStats( (memModuleStats_t) Sys_DLL_GetProcAddress( handle, MEM_MODULE_STATS_ENTRY_POINT ) );
	Sys_DLL_Unload( handle );
}

/*
====================
RM_UnloadModule
====================
*/
static bool RM_UnloadModule( void ) {
	if (!RM_AllowImageModuleChange()) return false;
	RM_RestorePublishedInterfaces();
	if ( rm_state.moduleExportValid && rm_state.moduleExport.Shutdown != NULL ) {
		rm_state.moduleExport.Shutdown();
	}
	rm_state.moduleExportValid = false;
	memset( &rm_state.moduleExport, 0, sizeof( rm_state.moduleExport ) );
	if ( rm_state.moduleHandle != 0 ) {
		RM_UnloadModuleBinary( rm_state.moduleHandle, rm_state.moduleCompletions );
		rm_state.moduleHandle = 0;
	}
    return true;
}

/*
====================
RM_AppendFallbackReason
====================
*/
static void RM_AppendFallbackReason( rendererModuleStatus_t &status, const char *reason ) {
	if ( status.fallbackReason[ 0 ] != '\0' ) {
		idStr::Append( status.fallbackReason, sizeof( status.fallbackReason ), "; " );
	}
	idStr::Append( status.fallbackReason, sizeof( status.fallbackReason ), reason );
}

/*
====================
RM_TryLoadModuleApi

Attempts to activate one candidate API from the ladder. Returns true when the
candidate is now the active renderer path.
====================
*/
#ifdef OPENQ4_RENDERER_MODULE_STATIC
// Declared, not dlsym'd: with the renderer linked into the same binary the
// module's entry point is an ordinary external symbol (RendererGLModule.cpp).
extern "C" renderExport_t *GetRenderAPI( renderImport_t *moduleImport );
#endif

static bool RM_TryLoadModuleApi( rendererModuleApi_t api, rendererModuleStatus_t &status ) {
#ifndef OPENQ4_RENDERER_MODULE_ONLY
	if ( api == RENDER_MODULE_API_GL ) {
		// this build shape statically links the OpenGL renderer; activating
		// it is always possible
		status.activeApi = RENDER_MODULE_API_GL;
		status.disposition = ( status.requestedApi == RENDER_MODULE_API_GL ) ?
				RENDER_MODULE_DISPOSITION_BUILTIN : RENDER_MODULE_DISPOSITION_FALLBACK;
		return true;
	}
#endif

	if ( !rm_state.activationAllowed ) {
		// outside the first-boot activation window the engine has already
		// bound decl/material/font state to the active renderer instance, so
		// the candidate could never activate; don't even load it
		common->Warning( "r_renderApi '%s': renderer modules can only activate at engine startup; restart to apply",
				R_RendererModule_ApiName( api ) );
		RM_AppendFallbackReason( status, "renderer module activation requires an engine restart" );
		return false;
	}

#ifdef OPENQ4_RENDERER_MODULE_STATIC
	// Statically linked renderer module: there is no shared library to load.
	// Keep handle == 0 so unload paths skip Sys_DLL_Unload and cvar snapshots.
	idStr::Copynz( status.modulePath, "(static)", sizeof( status.modulePath ) );
	const char *modulePath = status.modulePath;
	common->Printf( "Renderer module: api='%s' (statically linked)\n", R_RendererModule_ApiName( api ) );
	intptr_t handle = 0;
	GetRenderAPI_t GetRenderAPI = &::GetRenderAPI;
#else
	char modulePath[ sizeof( status.modulePath ) ];
	if ( !RM_ResolveModulePath( api, modulePath, sizeof( modulePath ) ) ) {
		RM_AppendFallbackReason( status, "module path resolution failed" );
		return false;
	}
	idStr::Copynz( status.modulePath, modulePath, sizeof( status.modulePath ) );

	common->Printf( "Loading renderer module: api='%s' path='%s'\n", R_RendererModule_ApiName( api ), modulePath );
	intptr_t handle = Sys_DLL_Load( modulePath );
	if ( handle == 0 ) {
		common->Warning( "renderer module '%s' failed to load", modulePath );
		RM_AppendFallbackReason( status, "module load failed" );
		return false;
	}
	// kept with the module if it activates, spent by the unload otherwise
	rm_state.moduleCompletions.Capture();

	GetRenderAPI_t GetRenderAPI = ( GetRenderAPI_t )Sys_DLL_GetProcAddress( handle, RENDER_API_ENTRY_POINT );
	if ( GetRenderAPI == NULL ) {
		common->Warning( "renderer module '%s' has no %s entry point", modulePath, RENDER_API_ENTRY_POINT );
		RM_UnloadModuleBinary( handle, rm_state.moduleCompletions );
		RM_AppendFallbackReason( status, "missing GetRenderAPI entry point" );
		return false;
	}
#endif

	renderImport_t moduleImport;
	RM_BuildImport( moduleImport );

	renderExport_t *moduleExport = GetRenderAPI( &moduleImport );

	const char *reason = "";
	if ( !RM_ExportCanRender( moduleExport, &reason ) ) {
		common->Warning( "renderer module '%s'%s%s cannot become the active renderer: %s; falling back to OpenGL. Use rendererVkProbe to inspect it.",
				modulePath,
				( moduleExport != NULL && moduleExport->moduleDescription != NULL ) ? " " : "",
				( moduleExport != NULL && moduleExport->moduleDescription != NULL ) ? moduleExport->moduleDescription : "",
				reason );
		if ( moduleExport != NULL && moduleExport->version == RENDER_API_VERSION && moduleExport->Shutdown != NULL ) {
			moduleExport->Shutdown();
		}
		if ( handle != 0 ) {
			RM_UnloadModuleBinary( handle, rm_state.moduleCompletions );
		}
		RM_AppendFallbackReason( status, reason );
		return false;
	}

	// The early device gate costs
	// a throwaway instance and device on top of the renderer's own, so the
	// log records how long it took
	char deviceSummary[ 192 ];
	const int probeStartMsec = Sys_Milliseconds();
	const bool deviceReady = RM_ExportDeviceReady( moduleExport, deviceSummary, sizeof( deviceSummary ) );
	const int probeMsec = Sys_Milliseconds() - probeStartMsec;
	if ( !deviceReady ) {
		common->Warning( "renderer module '%s' found no usable device (%s) in %d ms; falling back to OpenGL. Use rendererVkProbe to inspect it.",
				modulePath, deviceSummary, probeMsec );
		if ( moduleExport->Shutdown != NULL ) {
			moduleExport->Shutdown();
		}
		if ( handle != 0 ) {
			RM_UnloadModuleBinary( handle, rm_state.moduleCompletions );
		}
		char deviceReason[ 256 ];
		idStr::snPrintf( deviceReason, sizeof( deviceReason ), "device probe failed: %s", deviceSummary );
		RM_AppendFallbackReason( status, deviceReason );
		return false;
	}
	if ( deviceSummary[ 0 ] != '\0' ) {
		common->Printf( "Renderer module device probe: %s (%d ms)\n", deviceSummary, probeMsec );
	}
	// The module links its own idlib archive, so its allocations live in a
	// separate set of counters. Optional symbol, looked up by name: a module
	// built before this existed just does not contribute to the total.
	if ( handle != 0 ) {
		Mem_RegisterModuleStats( ( memModuleStats_t )Sys_DLL_GetProcAddress( handle, MEM_MODULE_STATS_ENTRY_POINT ) );
	}

	rm_state.moduleHandle = handle;
	rm_state.moduleExport = *moduleExport;
	rm_state.moduleExportValid = true;
	RM_PublishActiveModuleInterfaces( rm_state.moduleExport );
	status.activeApi = api;
	status.disposition = ( status.requestedApi == api ) ?
			RENDER_MODULE_DISPOSITION_MODULE : RENDER_MODULE_DISPOSITION_FALLBACK;
	return true;
}

/*
====================
R_RendererModule_Boot
====================
*/
void R_RendererModule_Boot( void ) {
    if(!RM_AllowImageModuleChange())return;
	rendererModuleStatus_t &status = rm_state.status;

	if ( rm_state.interfacesPublished ) {
		// a module renderSystem is live; re-boots (vid_restart) must not
		// unload the code the engine is executing through
		return;
	}

	const bool retryStartup = rm_state.startupRetryPending;
	const rendererModuleStatus_t failedStatus = status;
#ifdef OPENQ4_RENDERER_MODULE_STATIC
	// Statically linked renderer code never leaves the address space, so there
	// are no dangling cvar completions across mid-session renderer teardown and
	// re-init (for example during SP <-> MP mode switches or vid_restart).
	rm_state.activationAllowed = true;
#else
	rm_state.activationAllowed = !rm_state.everBooted || retryStartup;
#endif
	rm_state.everBooted = true;

	if (!RM_UnloadModule()) return;
	memset( &status, 0, sizeof( status ) );

	const char *requestedValue = retryStartup ? failedStatus.requestedValue : r_renderApi.GetString();
	idStr::Copynz( status.requestedValue, requestedValue, sizeof( status.requestedValue ) );
	rm_bootDevicePreference = r_renderDevice.GetString();
	r_bootRenderDevice.SetString(rm_bootDevicePreference.c_str());

	rendererModuleApi_t requestedApi;
	if ( !R_RendererModule_ParseApi( requestedValue, requestedApi ) ) {
		common->Warning( "r_renderApi '%s' is not a valid rendering API; using the platform default", requestedValue );
	}
	if ( idStr::Icmp(requestedValue,"best")==0 ) {
		requestedApi = RM_AutomaticApi(VR_WantsRenderer());
	}
#ifdef ID_DEDICATED
	// the dedicated server keeps the statically linked front-end until the
	// Phase B7 source unification; never activate a renderer module there
	if ( requestedApi != RENDER_MODULE_API_GL ) {
		common->Printf( "r_renderApi '%s' ignored on the dedicated server; using 'gl'\n", requestedValue );
		requestedApi = RENDER_MODULE_API_GL;
	}
#endif
	status.requestedApi = requestedApi;

	rendererModuleApi_t ladder[ RENDER_MODULE_API_COUNT ];
	const int numCandidates = R_RendererModule_BuildFallbackLadder(
			retryStartup ? RENDER_MODULE_API_GL : requestedApi, ladder, RENDER_MODULE_API_COUNT );
	if ( retryStartup ) {
		RM_AppendFallbackReason( status, failedStatus.fallbackReason );
		// The retry flag is set only after unloading. Report it here, once
		// the restarted filesystem can append to the original startup log.
		common->Printf( "Renderer startup recovery: failed Vulkan module unloaded after owner teardown\n" );
	}
	// Consume the retry before loading: a failing GL tail cannot recurse.
	rm_state.startupRetryPending = false;

	bool activated = false;
	for ( int i = 0; i < numCandidates; i++ ) {
		if ( RM_TryLoadModuleApi( ladder[ i ], status ) ) {
			activated = true;
			break;
		}
	}
	if ( !activated ) {
		// on module-only builds the GL tail is the renderer-gl module, which
		// can genuinely fail (missing/mis-staged binary); on static builds
		// the tail cannot fail and this stays a guard
		common->FatalError( "no renderer path could be activated (requested '%s'): %s", requestedValue,
				status.fallbackReason[ 0 ] != '\0' ? status.fallbackReason : "no failure detail recorded" );
		return;
	}

	r_actualRenderApi.SetString( R_RendererModule_ApiName( status.activeApi ) );

	if ( status.disposition == RENDER_MODULE_DISPOSITION_FALLBACK ) {
		common->Warning( "renderer API fallback: requested '%s', active '%s' (%s)",
				R_RendererModule_ApiName( status.requestedApi ),
				R_RendererModule_ApiName( status.activeApi ),
				status.fallbackReason );
	} else {
		common->Printf( "Renderer API: %s (%s)\n", R_RendererModule_ApiName( status.activeApi ),
				status.disposition == RENDER_MODULE_DISPOSITION_MODULE ? "module" : "builtin" );
	}
	if ( retryStartup ) {
		common->Printf( "Renderer startup recovery: OpenGL selected after complete owner teardown\n" );
	}
}

bool R_RendererModule_PrepareStartupDevice( void ) {
	if ( !rm_state.moduleExportValid || rm_state.moduleExport.PrepareStartupDevice == NULL ) {
		return true;
	}
	char reason[ 256 ] = {};
	if ( rm_state.moduleExport.PrepareStartupDevice( reason, sizeof( reason ) ) ) {
		return true;
	}
	rm_state.startupDeviceFailed = rm_state.status.activeApi == RENDER_MODULE_API_VULKAN;
	RM_AppendFallbackReason( rm_state.status,
			reason[ 0 ] != '\0' ? reason : "renderer startup device preparation failed" );
	common->Printf( "Renderer startup recovery: device preparation failed (%s); releasing startup owners\n",
			rm_state.status.fallbackReason );
	return false;
}

bool R_RendererModule_RetryFailedStartup( void ) {
#ifdef OPENQ4_RENDERER_MODULE_STATIC
	// Static Vulkan builds have no OpenGL fallback; let the caller fail loudly
	// instead of attempting a second boot onto a nonexistent GL renderer.
	common->Printf( "Renderer startup recovery: refused in static Vulkan build (no OpenGL fallback): %s\n",
			rm_state.status.fallbackReason );
	return false;
#else
	if ( !rm_state.startupDeviceFailed || rm_state.status.activeApi != RENDER_MODULE_API_VULKAN
			|| !rm_state.interfacesPublished ) {
		return false;
	}
	// The caller has completed ShutdownGame, including renderer and decl
	// destruction, and has returned from every module call. Retire console
	// callbacks as well as cvar completions before unloading their code.
	cmdSystem->RemoveFlaggedCommands( CMD_FL_RENDERER );
	RM_UnloadModule();
	rm_state.startupDeviceFailed = false;
	rm_state.startupRetryPending = true;
	r_actualRenderApi.SetString( "UNINITIALIZED" );
	return true;
#endif
}

/*
====================
RM_PeekConfigRenderApi

The archived r_renderApi value lives in the config file, but config execution
happens after renderSystem->Init() — too late for the module swap. Peek the
last r_renderApi set/seta out of the config text; command-line +set overrides
are applied on top by the caller.
====================
*/
static bool RM_PeekConfigSettingFromFile( const char *filename, const char *key, char *outValue, int maxLength ) {
	char *buffer = NULL;
	if ( filename == NULL || filename[0] == '\0' || fileSystem->ReadFile( filename, ( void ** )&buffer, NULL ) < 0 || buffer == NULL ) {
		return false;
	}

	bool found = false;
	idLexer src( buffer, idStr::Length( buffer ), filename,
			LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_ALLOWPATHNAMES | LEXFL_NOSTRINGESCAPECHARS );
	idToken token, name, value;
	while ( src.ReadToken( &token ) ) {
		if ( token.Icmp( "set" ) != 0 && token.Icmp( "seta" ) != 0 ) {
			src.SkipRestOfLine();
			continue;
		}
		if ( !src.ReadTokenOnLine( &name ) || name.Icmp( key ) != 0 ) {
			src.SkipRestOfLine();
			continue;
		}
		if ( src.ReadTokenOnLine( &value ) ) {
			idStr::Copynz( outValue, value.c_str(), maxLength );
			found = true;		// last occurrence wins, like config execution
		}
		src.SkipRestOfLine();
	}

	fileSystem->FreeFile( buffer );
	return found;
}

static bool RM_PeekConfigRendererSetting( const char *key, char *outValue, int maxLength ) {
	return RM_PeekConfigSettingFromFile( CONFIG_FILE, key, outValue, maxLength );
}

static bool RM_PeekConfigRenderApi( char *outValue, int maxLength ) {
	return RM_PeekConfigRendererSetting( "r_renderApi", outValue, maxLength );
}

/*
====================
Loader-owned console commands

Registered by the loader (not the renderer's R_InitCommands) so they exist
and reach the real loader diagnostics in every build shape, including
module-only clients where R_InitCommands runs inside the renderer module.
====================
*/
static void R_RendererModuleSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererModule_RunSelfTest() ) {
		common->Warning( "Renderer module self-test failed" );
	}
}

static void R_RendererVkProbe_f( const idCmdArgs &args ) {
	const bool verbose = ( args.Argc() < 2 ) || ( idStr::Icmp( args.Argv( 1 ), "quiet" ) != 0 );
	R_RendererModule_RunVulkanProbe( verbose );
}

static void R_RendererDevices_f( const idCmdArgs &args ) {
	(void)args;
	renderDeviceCatalog_t catalog{};
	if (!R_RendererModule_QueryRenderingDevices(catalog)) {
		common->Printf("Rendering devices: Vulkan inventory unavailable\n"); return;
	}
	common->Printf("Rendering devices: count=%u active=%s preference=%s\n",catalog.count,
		catalog.activeId[0]?catalog.activeId:"OS-managed",r_renderDevice.GetString());
	for (unsigned i=0;i<catalog.count;++i) {
		const auto& item=catalog.devices[i];
		common->Printf("Rendering device %u: id=%s usable=%d preferred=%d name=%s\n",i,
			item.id[0]?item.id:"unavailable",item.usable?1:0,item.preferred?1:0,item.name);
	}
}

// implemented in ui/DeviceContext.cpp; declared here rather than through
// ui/DeviceContext.h so this TU keeps no include edge into src/ui
bool UI_FontParity_RunSelfTest( void );

static void R_UIFontParitySelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !UI_FontParity_RunSelfTest() ) {
		common->Warning( "UI font parity self-test failed" );
	}
}

// Bounded engine-command diagnostic: mutate only an already hidden, windowed
// device. Save actual state rather than the unapplied archived CVar request.
static bool rm_displayProbeSaved = false;
static renderWindowRequest_t rm_displayProbeRestore = {};
static uint64_t rm_displayProbeEpoch = 0;
static bool RM_ParseProbeDimension( const char *text, int minimum, int maximum, int &value ) {
	if ( text == NULL || *text == '\0' ) return false;
	int parsed = 0;
	for ( const char *digit = text; *digit != '\0'; ++digit ) {
		if ( *digit < '0' || *digit > '9' || parsed > ( maximum - ( *digit - '0' ) ) / 10 ) return false;
		parsed = parsed * 10 + ( *digit - '0' );
	}
	if ( parsed < minimum || parsed > maximum ) return false;
	value = parsed;
	return true;
}
static void R_RendererDisplayProbe_f( const idCmdArgs &args ) {
	const char *operation = args.Argc() > 1 ? args.Argv( 1 ) : "report";
	rendererDisplayState_t state = {};
	const bool observed = R_RendererModule_QueryDisplay( &state );
	bool result = observed;
	char error[ 256 ] = {};
	if ( idStr::Icmp( operation, "save" ) == 0 ) {
		const uint32_t required = RDP_PARAMETER_SAMPLES | RDP_PARAMETER_SWAP_INTERVAL;
		result = args.Argc() == 2 && observed && state.rendererReady && state.windowValid
			&& state.window.hidden && !state.window.fullscreen && !state.window.minimized
			&& ( state.presentation.parametersValid & required ) == required;
		if ( result ) {
			rm_displayProbeRestore = {};
			rm_displayProbeRestore.parms.width = state.window.logicalWidth;
			rm_displayProbeRestore.parms.height = state.window.logicalHeight;
			rm_displayProbeRestore.parms.borderless = state.window.borderless;
			rm_displayProbeRestore.parms.hiddenWindow = true;
			rm_displayProbeRestore.parms.multiSamples = state.presentation.samples;
			rm_displayProbeRestore.displayId = state.window.displayId;
			rm_displayProbeRestore.displayIndex = state.window.displayIndex;
			rm_displayProbeRestore.swapInterval = state.presentation.swapInterval;
			rm_displayProbeRestore.restorePlacement = state.window.positionValid;
			rm_displayProbeRestore.windowX = state.window.windowX;
			rm_displayProbeRestore.windowY = state.window.windowY;
			rm_displayProbeRestore.maximized = state.window.maximized;
			rm_displayProbeEpoch = state.moduleEpoch;
			rm_displayProbeSaved = true;
		}
	} else if ( idStr::Icmp( operation, "apply" ) == 0 || idStr::Icmp( operation, "transition" ) == 0
		|| idStr::Icmp( operation, "restore" ) == 0 || idStr::Icmp( operation, "missing-display" ) == 0 ) {
		// transition takes apply's arguments and asks the running device to
		// take the request in place, where apply restarts the device
		const bool transitioning = idStr::Icmp( operation, "transition" ) == 0;
		const bool applying = idStr::Icmp( operation, "apply" ) == 0 || transitioning;
		const bool missingDisplay = idStr::Icmp( operation, "missing-display" ) == 0;
		const bool restoring = !applying && !missingDisplay;
		result = rm_displayProbeSaved && rm_displayProbeEpoch == rm_displayModuleEpoch
			&& ( applying ? ( args.Argc() >= 4 && args.Argc() <= 6 ) : args.Argc() == 2 )
			&& observed && ( state.windowValid ? state.window.hidden && !state.window.fullscreen && !state.window.minimized
				: restoring && !state.rendererReady );
		if ( result ) {
			renderWindowRequest_t request = rm_displayProbeRestore;
			if ( applying ) {
				request.maximized = false;
				result = RM_ParseProbeDimension( args.Argv( 2 ), 320, 16384, request.parms.width )
					&& RM_ParseProbeDimension( args.Argv( 3 ), 240, 16384, request.parms.height );
				if ( result && args.Argc() >= 5 ) {
					result = RM_ParseProbeDimension( args.Argv( 4 ), 0, 1, request.swapInterval );
				}
				if ( result && args.Argc() == 6 ) {
					result = RM_ParseProbeDimension( args.Argv( 5 ), 0, 16, request.parms.multiSamples )
						&& ( request.parms.multiSamples == 0 || request.parms.multiSamples == 2
							|| request.parms.multiSamples == 4 || request.parms.multiSamples == 8 || request.parms.multiSamples == 16 );
				}
			}
			if ( missingDisplay ) request.displayId = UINT32_MAX;
			if ( result ) result = transitioning ? R_RendererModule_TryDisplayTransition( &request, error, sizeof( error ) )
				: R_RendererModule_TryDeviceRestart( &request, error, sizeof( error ) );
		}
	} else if ( idStr::Icmp( operation, "report" ) != 0 || args.Argc() > 2 ) result = false;
	const bool after = R_RendererModule_QueryDisplay( &state );
	common->Printf( "DISPLAY_PROBE operation=%s result=%d observed=%d epoch=%llu generation=%llu ready=%d window=%d "
		"available=%u outcome=%u submitted=%llu presented=%llu failures=%llu native=%d restart=%d "
		"logical=%dx%d pixel=%dx%d display=%u position=%d,%d hidden=%d fullscreen=%d maximized=%d samples=%d interval=%d valid=%u\n",
		operation, result ? 1 : 0, after ? 1 : 0,
		static_cast<unsigned long long>( state.moduleEpoch ), static_cast<unsigned long long>( state.presentation.generation ),
		state.rendererReady ? 1 : 0, state.windowValid ? 1 : 0, state.presentation.available, state.presentation.outcome,
		static_cast<unsigned long long>( state.presentation.submittedSequence ), static_cast<unsigned long long>( state.presentation.presentedSequence ),
		static_cast<unsigned long long>( state.presentation.failureSequence ), state.presentation.nativeError, state.videoRestartCount,
		state.window.logicalWidth, state.window.logicalHeight, state.window.pixelWidth, state.window.pixelHeight,
		state.window.displayId, state.window.windowX, state.window.windowY, state.window.hidden ? 1 : 0,
		state.window.fullscreen ? 1 : 0, state.window.maximized ? 1 : 0,
		state.presentation.samples, state.presentation.swapInterval, state.presentation.parametersValid );
	if ( error[ 0 ] ) common->Printf( "DISPLAY_PROBE_DETAIL %s\n", error );
}

static void RM_RegisterCommands( void ) {
	cmdSystem->AddCommand( "rendererDisplayProbe", R_RendererDisplayProbe_f, CMD_FL_RENDERER, "observe or exercise a hidden windowed display: report/save/apply width height [interval 0 or 1] [samples 0/2/4/8/16]/transition (apply's arguments, on the running device)/restore/missing-display" );
	cmdSystem->AddCommand( "rendererModuleSelfTest", R_RendererModuleSelfTest_f, CMD_FL_RENDERER, "run renderer module selection/loading self tests" );
	cmdSystem->AddCommand( "rendererVkProbe", R_RendererVkProbe_f, CMD_FL_RENDERER, "load the Vulkan renderer module, run its device bring-up probe, and unload it" );
	cmdSystem->AddCommand( "rendererDevices", R_RendererDevices_f, CMD_FL_RENDERER, "list detected rendering devices, stable IDs and the automatic preference" );
	cmdSystem->AddCommand( "uiFontParitySelfTest", R_UIFontParitySelfTest_f, CMD_FL_RENDERER, "run GUI font retail parity self tests" );
}

/*
====================
R_RendererModule_BootEarly
====================
*/
void R_RendererModule_BootEarly( void ) {
    if(!RM_AllowImageModuleChange())return;
	RM_RegisterCommands();

	char configValue[ 64 ];
	if ( RM_PeekConfigRendererSetting( "vr_enable", configValue, sizeof( configValue ) ) ) {
		cvarSystem->SetCVarString( "vr_enable", configValue );
	}
	if ( RM_PeekConfigRendererSetting( "vr_separateConfig", configValue, sizeof( configValue ) ) ) {
		cvarSystem->SetCVarString( "vr_separateConfig", configValue );
	}
	common->StartupVariable( "vr_enable", false );
	common->StartupVariable( "vr_separateConfig", false );
	// VR Mode decides before the renderer does (VR-08): stage one of headset
	// detection is logged, and Automatic asks the runtime for a headset now,
	// so the automatic renderer choice keeps VR on OpenGL when one answers,
	// and VR-scoped renderer overrides in openQ4_vr.cfg can take precedence
	// over desktop openQ4Config.cfg before module selection.
	const bool vrBootActive = VR_BootDecide();
	const bool useVROverlay = vrBootActive && vr_separateConfig.GetBool();

	if ( ( useVROverlay && RM_PeekConfigSettingFromFile( VR_CONFIG_FILE, "r_renderApi", configValue, sizeof( configValue ) ) )
			|| RM_PeekConfigRenderApi( configValue, sizeof( configValue ) ) ) {
		r_renderApi.SetString( configValue );
	}
	if ( ( useVROverlay && RM_PeekConfigSettingFromFile( VR_CONFIG_FILE, "r_renderDevice", configValue, sizeof( configValue ) ) )
			|| RM_PeekConfigRendererSetting( "r_renderDevice", configValue, sizeof( configValue ) ) ) {
		r_renderDevice.SetString( configValue );
	}
	// These preferences must be available to the probe and initial device
	// admission, before ordinary configuration execution. CLI still wins.
	common->StartupVariable( "r_renderApi", false );
	common->StartupVariable( "r_renderDevice", false );
	common->StartupVariable( "r_vkDevice", false );

	R_RendererModule_Boot();
}

/*
====================
R_RendererModule_PublishRendererSelection

The renderer resolved r_renderer. The settings service compares the report
with what it asked for; the engine's serial proves the report is fresh.
====================
*/
void R_RendererModule_PublishRendererSelection( const renderRendererSelection_t *selection ) {
	if ( selection == NULL || rm_displayModuleEpoch == 0 || rm_rendererSelectionSerial == UINT64_MAX ) {
		return;
	}
	rm_rendererSelection = *selection;
	rm_rendererSelection.requested[ sizeof( rm_rendererSelection.requested ) - 1 ] = '\0';
	rm_rendererSelectionSerial++;
	rm_rendererSelectionEpoch = rm_displayModuleEpoch;
	common->DPrintf( "renderer selection %llu: requested \"%s\", selected %d, automatic %d, fallback %d, promotion %d, upload %d/%u/%d\n",
		static_cast<unsigned long long>( rm_rendererSelectionSerial ), rm_rendererSelection.requested, rm_rendererSelection.selected,
		rm_rendererSelection.automatic, rm_rendererSelection.fallback, rm_rendererSelection.promotionActive ? 1 : 0,
		rm_rendererSelection.uploadObserved ? 1 : 0, rm_rendererSelection.uploadPath, rm_rendererSelection.uploadPersistentFallback ? 1 : 0 );
}

bool R_RendererModule_GetLightGridLoadPolicy( bool *preload, uint64_t *token ) {
	if ( preload == NULL || token == NULL ) {
		return false;
	}
	return UI_SettingsLevelLoadPolicy( *preload, *token );
}

/*
====================
R_RendererModule_RendererDeviceEvent

The engine's VR system binds its OpenXR session to the renderer's context.
====================
*/
void R_RendererModule_RendererDeviceEvent( int event ) {
	if ( vrSystem == NULL ) {
		return;
	}
	if ( event == RENDER_DEVICE_READY ) {
		vrSystem->RendererStarted();
		VRConfigProfile_SetRendererRestarting( false );
		VRConfigProfile_SyncActiveState();
	} else if ( event == RENDER_DEVICE_STOPPING ) {
		VRConfigProfile_SetRendererRestarting( true );
		vrSystem->RendererStopping();
	}
}

/*
====================
R_RendererModule_CreateVulkanInstanceForVR

OpenXR on Vulkan: the runtime creates the Vulkan renderer's instance and
device (src/sys/openxr), so the session can bind to them.
====================
*/
bool R_RendererModule_CreateVulkanInstanceForVR( void *getInstanceProcAddr, const void *createInfo,
		void **outInstance, int *outResult ) {
	return VR_CreateVulkanInstance( getInstanceProcAddr, createInfo, outInstance, outResult );
}

bool R_RendererModule_GetVulkanPhysicalDeviceForVR( void *instance, void **outPhysicalDevice ) {
	return VR_GetVulkanPhysicalDevice( instance, outPhysicalDevice );
}

bool R_RendererModule_CreateVulkanDeviceForVR( void *getInstanceProcAddr, void *physicalDevice, const void *createInfo,
		void **outDevice, int *outResult ) {
	return VR_CreateVulkanDevice( getInstanceProcAddr, physicalDevice, createInfo, outDevice, outResult );
}

bool R_RendererModule_ResolveInteractiveScreenshotTarget( const char *extension,
		char *outTargetPath, int outTargetPathSize,
		char *outOSPath, int outOSPathSize,
		char *outDisplayName, int outDisplayNameSize,
		bool *outIsOSPath ) {
	idStr targetPath;
	idStr osPath;
	idStr displayName;
	bool isOSPath = false;
	if ( !UserStorage_ResolveInteractiveScreenshotTarget( extension, targetPath, osPath, displayName, isOSPath ) ) {
		return false;
	}
	if ( outTargetPath != NULL && outTargetPathSize > 0 ) {
		idStr::Copynz( outTargetPath, targetPath.c_str(), outTargetPathSize );
	}
	if ( outOSPath != NULL && outOSPathSize > 0 ) {
		idStr::Copynz( outOSPath, osPath.c_str(), outOSPathSize );
	}
	if ( outDisplayName != NULL && outDisplayNameSize > 0 ) {
		idStr::Copynz( outDisplayName, displayName.c_str(), outDisplayNameSize );
	}
	if ( outIsOSPath != NULL ) {
		*outIsOSPath = isOSPath;
	}
	return true;
}

void R_RendererModule_NotifyScreenshotSaved( const char *osPath, const char *displayName,
		const unsigned char *rgbBottomUp, int width, int height,
		const unsigned char *pngData, int pngBytes ) {
	UserStorage_NotifyCaptureSaved( false, osPath, displayName, rgbBottomUp, width, height, pngData, pngBytes );
}

void R_RendererModule_PublishLightGridLoadReceipt( const renderLightGridLoadReceipt_t *receipt ) {
	if ( receipt == NULL || rm_displayModuleEpoch == 0 || rm_lightGridReceiptSerial == UINT64_MAX ) {
		return;
	}
	rm_lightGridReceipt = *receipt;
	rm_lightGridReceiptSerial++;
	rm_lightGridReceiptEpoch = rm_displayModuleEpoch;
}

bool R_RendererModule_QueryRendererSelection( renderRendererSelection_t &selection, uint64_t &serial, uint64_t &epoch ) {
	if ( rm_rendererSelectionEpoch == 0 || rm_rendererSelectionEpoch != rm_displayModuleEpoch ) {
		return false;
	}
	selection = rm_rendererSelection;
	serial = rm_rendererSelectionSerial;
	epoch = rm_rendererSelectionEpoch;
	return true;
}

bool R_RendererModule_QueryLightGridLoad( renderLightGridLoadReceipt_t &receipt, uint64_t &serial, uint64_t &epoch ) {
	if ( rm_lightGridReceiptEpoch == 0 || rm_lightGridReceiptEpoch != rm_displayModuleEpoch ) {
		return false;
	}
	receipt = rm_lightGridReceipt;
	serial = rm_lightGridReceiptSerial;
	epoch = rm_lightGridReceiptEpoch;
	return true;
}

/*
====================
R_RendererModule_ResetApiAfterDeviceFailure

The active module could not start its device. Decls and the render system
already belong to it, so the ladder cannot fall back in-process any more; what
is left is making sure the next launch does not stop the same way, which it
would every time because r_renderApi is archived.

The config is appended to, never rewritten: this runs before the game module
registers its cvars, and WriteConfigToFile would drop every one of them. The
appended line wins because RM_PeekConfigRenderApi and config execution both
take the last set/seta. Only the fs_savepath config the engine itself writes is
touched, and only when it is what selected vulkan; a selection made on the
command line has nothing archived to undo.
====================
*/
bool R_RendererModule_ResetApiAfterDeviceFailure( void ) {
#ifdef OPENQ4_RENDERER_MODULE_STATIC
	// No OpenGL renderer exists in a static Vulkan build; do not rewrite the
	// archived r_renderApi to "gl".
	return false;
#else
	r_renderApi.SetString( "gl" );

	char configValue[ 64 ];
	rendererModuleApi_t configApi;
	const bool checkVRConfig = VR_WantsRenderer() && vr_separateConfig.GetBool();
	const char *targetConfig = CONFIG_FILE;
	if ( checkVRConfig && RM_PeekConfigSettingFromFile( VR_CONFIG_FILE, "r_renderApi", configValue, sizeof( configValue ) )
			&& R_RendererModule_ParseApi( configValue, configApi )
			&& configApi == RENDER_MODULE_API_VULKAN ) {
		targetConfig = VR_CONFIG_FILE;
	} else if ( !RM_PeekConfigRenderApi( configValue, sizeof( configValue ) )
			|| !R_RendererModule_ParseApi( configValue, configApi )
			|| configApi != RENDER_MODULE_API_VULKAN ) {
		return false;
	}

	// copied at once: the path lives in a buffer the next file call reuses
	const idStr configPath = fileSystem->RelativePathToOSPath( targetConfig, "fs_savepath" );
	idFile *existing = fileSystem->OpenExplicitFileRead( configPath.c_str() );
	if ( existing == NULL ) {
		return false;
	}
	fileSystem->CloseFile( existing );

	idFile *config = fileSystem->OpenFileAppend( targetConfig, false, "fs_savepath" );
	if ( config == NULL ) {
		common->Warning( "could not reset r_renderApi to gl in %s", configPath.c_str() );
		return false;
	}
	// the leading newline keeps a config that lacks a final newline from
	// joining its last line onto this one
	config->Printf( "\n// the Vulkan device could not start; the next launch uses OpenGL\nseta r_renderApi \"gl\"\n" );
	fileSystem->CloseFile( config );
	common->Printf( "r_renderApi reset to gl in %s; the next launch uses OpenGL unless a +set r_renderApi launch option selects vulkan again\n",
			configPath.c_str() );
	return true;
#endif
}

/*
====================
R_RendererModule_Shutdown
====================
*/
void R_RendererModule_Shutdown( void ) {
	if (!RM_UnloadModule()) return;
	RM_ReleaseDisplayVideoPin();
	RM_AdvanceDisplayEpoch();
	rm_state.status.disposition = RENDER_MODULE_DISPOSITION_NONE;
}

bool R_RendererModule_QueryDisplay( rendererDisplayState_t *outState ) {
	if ( outState == NULL || renderSystem == NULL || rm_displayModuleEpoch == 0 ) {
		return false;
	}
	void ( *query )( renderDisplayPresentation_t * ) = NULL;
	if ( rm_state.interfacesPublished && rm_state.moduleExportValid ) {
		query = rm_state.moduleExport.GetDisplayPresentation;
	}
#if !defined( OPENQ4_RENDERER_MODULE_ONLY ) && !defined( ID_DEDICATED )
	else if ( rm_state.status.disposition != RENDER_MODULE_DISPOSITION_NONE ) {
		query = R_GetDisplayPresentation;
	}
#endif
	if ( query == NULL ) {
		return false;
	}
	rendererDisplayState_t state = {};
	state.moduleEpoch = rm_displayModuleEpoch;
	renderDisplayPresentation_t before = {};
	query( &before );
	const renderWindowServices_t *windowServices = Sys_GetRenderWindowServices();
	state.windowValid = windowServices != NULL && windowServices->QueryWindowState != NULL
		&& windowServices->QueryWindowState( &state.window );
	state.rendererReady = renderSystem->IsOpenGLRunning();
	state.videoRestartCount = renderSystem->GetVideoRestartCount();
	query( &state.presentation );
	// A backend frame may finish during the window query. Its latest result is
	// useful, but never pair a window observation with a different device epoch.
	if ( state.moduleEpoch != rm_displayModuleEpoch || before.generation != state.presentation.generation ) {
		return false;
	}
	*outState = state;
	return true;
}

bool R_RendererModule_TryDeviceRestart( const renderWindowRequest_t *request, char *error, int errorSize ) {
	if ( error != NULL && errorSize > 0 ) {
		error[ 0 ] = '\0';
	}
	const renderWindowServices_t *windowServices = Sys_GetRenderWindowServices();
	if ( request == NULL || renderSystem == NULL || rm_displayModuleEpoch == 0 || windowServices == NULL
		|| windowServices->ApplyScreenParmsStrict == NULL || windowServices->QueryWindowState == NULL
		|| windowServices->RetainVideoSystem == NULL || windowServices->ReleaseVideoSystem == NULL ) {
		if ( error != NULL && errorSize > 0 ) {
			idStr::Copynz( error, "strict display services are unavailable", errorSize );
		}
		return false;
	}
	bool ( *restart )( const renderWindowRequest_t *, char *, int ) = NULL;
	if ( rm_state.interfacesPublished && rm_state.moduleExportValid ) restart = rm_state.moduleExport.TryDeviceRestart;
#if !defined( OPENQ4_RENDERER_MODULE_ONLY ) && !defined( ID_DEDICATED )
	else if ( rm_state.status.disposition != RENDER_MODULE_DISPOSITION_NONE ) {
		restart = R_TryFullVidRestart;
	}
#endif
	if ( restart != NULL ) {
		if ( rm_displayVideoPin == NULL ) {
			if ( !windowServices->RetainVideoSystem() ) {
				if ( error != NULL && errorSize > 0 ) idStr::Copynz( error, "cannot retain the active video subsystem", errorSize );
				return false;
			}
			rm_displayVideoPin = windowServices;
		}
		const bool result = restart( request, error, errorSize );
		// A failed attempt with no context needs this identity lease until an
		// explicit restore. Releasing the last SDL reference would invalidate
		// its saved display ID. A live device already holds its own reference.
		if ( result || renderSystem->IsOpenGLRunning() ) RM_ReleaseDisplayVideoPin();
		return result;
	}
	if ( error != NULL && errorSize > 0 ) {
		idStr::Copynz( error, "active renderer has no recoverable device service", errorSize );
	}
	return false;
}

bool R_RendererModule_TryDisplayTransition( const renderWindowRequest_t *request, char *error, int errorSize ) {
	if ( error != NULL && errorSize > 0 ) {
		error[ 0 ] = '\0';
	}
	const renderWindowServices_t *windowServices = Sys_GetRenderWindowServices();
	if ( request == NULL || renderSystem == NULL || rm_displayModuleEpoch == 0 || windowServices == NULL
		|| windowServices->ApplyScreenParmsStrict == NULL || windowServices->QueryWindowState == NULL ) {
		if ( error != NULL && errorSize > 0 ) {
			idStr::Copynz( error, "strict display services are unavailable", errorSize );
		}
		return false;
	}
	// The device stays alive whatever the outcome, and holds its own reference
	// to the video subsystem: no identity lease is needed here.
	bool ( *transition )( const renderWindowRequest_t *, char *, int ) = NULL;
	if ( rm_state.interfacesPublished && rm_state.moduleExportValid ) transition = rm_state.moduleExport.TryDisplayTransition;
#if !defined( OPENQ4_RENDERER_MODULE_ONLY ) && !defined( ID_DEDICATED )
	else if ( rm_state.status.disposition != RENDER_MODULE_DISPOSITION_NONE ) {
		transition = R_TryDisplayTransition;
	}
#endif
	if ( transition != NULL ) {
		return transition( request, error, errorSize );
	}
	if ( error != NULL && errorSize > 0 ) {
		idStr::Copynz( error, "active renderer has no in-place display service", errorSize );
	}
	return false;
}

bool R_RendererModule_TryImagePolicyRestart(const renderImagePolicyRequest_t* request,
        rendererImagePolicyResult_t* output, char* error, int errorSize) {
    if (error && errorSize > 0) error[0] = '\0';
    if (!request || !output) {
        if (error && errorSize > 0) idStr::Copynz(error, "image policy request and output are required", errorSize);
        return false;
    }
    const renderImagePolicyRequest_t immutable = *request;
    const uint64_t epoch = rm_displayModuleEpoch;
    const renderWindowServices_t* services = Sys_GetRenderWindowServices();
    if (!renderSystem || !epoch || !services || !services->ApplyScreenParmsStrict || !services->QueryWindowState ||
        !services->RetainVideoSystem || !services->ReleaseVideoSystem) {
        if (error && errorSize > 0) idStr::Copynz(error, "strict image policy services are unavailable", errorSize);
        return false;
    }
    bool (*restart)(const renderImagePolicyRequest_t*, renderImagePolicyResult_t*, char*, int) = NULL;
    if (rm_state.interfacesPublished && rm_state.moduleExportValid) restart = rm_state.moduleExport.TryImagePolicyRestart;
#if !defined(OPENQ4_RENDERER_MODULE_ONLY) && !defined(ID_DEDICATED)
    else if (rm_state.status.disposition != RENDER_MODULE_DISPOSITION_NONE) restart = R_TryImagePolicyRestart;
#endif
    if (!restart) {
        if (error && errorSize > 0) idStr::Copynz(error, "renderer has no checked image policy service", errorSize);
        return false;
    }
    // This wrapper is main/video-thread only, like module loading. Native calls
    // never run under a lock. Reject recursion before retaining video services.
    if (rm_imageServiceBusy) {
        rm_imageServiceFailed=true;
        if (error && errorSize > 0) idStr::Copynz(error, "image policy service is already active", errorSize);
        return false;
    }
    struct Scope { Scope(){rm_imageServiceBusy=true;rm_imageServiceFailed=false;} ~Scope(){rm_imageServiceBusy=false;} } scope;
    if(immutable.recovery.preparation && (rm_imageRecoveryLease.moduleEpoch!=epoch ||
        immutable.recovery.owner!=rm_imageRecoveryLease.resources.owner || immutable.recovery.request!=rm_imageRecoveryLease.resources.request ||
        immutable.recovery.preparation!=rm_imageRecoveryLease.resources.preparation)) {
        if(error&&errorSize>0)idStr::Copynz(error,"image preparation belongs to another module lifetime",errorSize);
        return false;
    }
    if (!rm_displayVideoPin) {
        if (!services->RetainVideoSystem()) {
            if (error && errorSize > 0) idStr::Copynz(error, "cannot retain the active video subsystem", errorSize);
            return false;
        }
        rm_displayVideoPin = services;
    }
    rendererImagePolicyResult_t result{}; result.moduleEpoch = epoch;
    if (rm_imageServiceFailed || epoch != rm_displayModuleEpoch || services != Sys_GetRenderWindowServices()) {
        if (error && errorSize > 0) idStr::Copynz(error, "renderer ownership changed during video retention", errorSize);
        return false;
    }
    const bool succeeded = restart(&immutable, &result.resources, error, errorSize);
    if (succeeded || (renderSystem && renderSystem->IsOpenGLRunning())) RM_ReleaseDisplayVideoPin();
    if (!succeeded || rm_imageServiceFailed) return false;
    if (epoch != rm_displayModuleEpoch || services != Sys_GetRenderWindowServices()) {
        if (error && errorSize > 0) idStr::Copynz(error, "renderer ownership changed during image policy restart", errorSize);
        return false;
    }
    *output = result;
    return true;
}

namespace {
bool RM_ImageError(char* error,int size,const char* text){if(error&&size>0)idStr::Copynz(error,text,size);return false;}
bool RM_ImageLeaseMatches(const rendererImageRecoveryLease_t& lease) {
    return lease.moduleEpoch && lease.moduleEpoch==rm_displayModuleEpoch && lease.moduleEpoch==rm_imageRecoveryLease.moduleEpoch &&
        lease.resources.owner && lease.resources.request && lease.resources.preparation &&
        lease.resources.owner==rm_imageRecoveryLease.resources.owner && lease.resources.request==rm_imageRecoveryLease.resources.request &&
        lease.resources.preparation==rm_imageRecoveryLease.resources.preparation;
}
renderExport_t RM_ImageServices() {
    if(rm_state.interfacesPublished&&rm_state.moduleExportValid)return rm_state.moduleExport;
    renderExport_t table{};
#if !defined(OPENQ4_RENDERER_MODULE_ONLY) && !defined(ID_DEDICATED)
    if(rm_state.status.disposition!=RENDER_MODULE_DISPOSITION_NONE){
        table.PrepareImagePolicyRecovery=R_PrepareImagePolicyRecovery;table.CaptureImagePolicyRecovery=R_CaptureImagePolicyRecovery;
        table.PrepareColdImagePolicyRecovery=R_PrepareColdImagePolicyRecovery;table.CancelImagePolicyRecovery=R_CancelPreparedImagePolicyRecovery;
        table.ReleaseImagePolicyRecovery=R_ReleaseCompletedImagePolicyRecovery;
    }
#endif
    return table;
}
template<class Call> bool RM_ImageCall(Call call,char* error,int size,bool afterRelease=false) {
    if(rm_imageServiceBusy){rm_imageServiceFailed=true;return RM_ImageError(error,size,"Reentrant image recovery service");}
    const auto* services=Sys_GetRenderWindowServices();const uint64_t epoch=rm_displayModuleEpoch;
    if(!epoch||!renderSystem||!services||!services->RetainVideoSystem||!services->ReleaseVideoSystem||!services->ApplyScreenParmsStrict||!services->QueryWindowState)
        return RM_ImageError(error,size,"Checked image recovery services are unavailable");
    struct Scope {Scope(){rm_imageServiceBusy=true;rm_imageServiceFailed=false;}~Scope(){rm_imageServiceBusy=false;}} scope;
    if(!services->RetainVideoSystem())return RM_ImageError(error,size,"Cannot retain video for image recovery");
    bool ok=false;
    if(!afterRelease&&!rm_imageServiceFailed&&epoch==rm_displayModuleEpoch&&services==Sys_GetRenderWindowServices()){
        try{ok=call(RM_ImageServices(),epoch);}catch(...){ok=false;}
    }
    services->ReleaseVideoSystem();
    if(afterRelease&&!rm_imageServiceFailed&&epoch==rm_displayModuleEpoch&&services==Sys_GetRenderWindowServices()){
        try{ok=call(RM_ImageServices(),epoch);}catch(...){ok=false;}
    }
    if(!ok||rm_imageServiceFailed||epoch!=rm_displayModuleEpoch||services!=Sys_GetRenderWindowServices())
        return RM_ImageError(error,size,"Image recovery service failed or its owner changed");
    return true;
}
}
bool R_RendererModule_PrepareImageRecovery(uint64_t owner,uint64_t request,const char* attempt,const renderImagePolicy_t* target,
    rendererImageRecoveryLease_t* output,char* error,int size) {
    if(!attempt||!target||!output)return RM_ImageError(error,size,"Image preparation input is required");
    const auto policy=*target;char id[33]{};size_t length=0;while(length<33&&attempt[length])++length;
    if(length!=32)return RM_ImageError(error,size,"Invalid image attempt length");
    std::memcpy(id,attempt,32);
    rendererImageRecoveryLease_t candidate{};
    const bool ok=RM_ImageCall([&](const renderExport_t& api,uint64_t epoch){
        candidate.moduleEpoch=epoch;return api.PrepareImagePolicyRecovery&&api.PrepareImagePolicyRecovery(owner,request,id,&policy,&candidate.resources,error,size);
    },error,size);
    if(!ok){
        // The module pin refused unload. Retire a preparation published before a
        // later retention callback invalidated the call; never expose that lease.
        if(candidate.resources.preparation&&candidate.moduleEpoch==rm_displayModuleEpoch)
            RM_ImageCall([&](const renderExport_t& api,uint64_t){return api.CancelImagePolicyRecovery&&api.CancelImagePolicyRecovery(&candidate.resources,error,size);},error,size);
        return false;
    }
    rm_imageRecoveryLease=candidate;*output=candidate;return true;
}
bool R_RendererModule_PrepareColdImageRecovery(uint64_t owner,uint64_t request,const char* attempt,uint32_t direction,
    const char* raw,uint32_t bytes,rendererImageRecoveryLease_t* output,char* error,int size) {
    if(!attempt||!raw||!output||bytes>1152u*1024u)return RM_ImageError(error,size,"Cold image recovery input exceeds its bound");
    try{
        size_t length=0;while(length<33&&attempt[length])++length;if(length!=32)return RM_ImageError(error,size,"Invalid image attempt length");
        const std::string id(attempt,length),copy(raw,bytes);rendererImageRecoveryLease_t candidate{};
        const bool ok=RM_ImageCall([&](const renderExport_t& api,uint64_t epoch){candidate.moduleEpoch=epoch;
            return api.PrepareColdImagePolicyRecovery&&api.PrepareColdImagePolicyRecovery(owner,request,id.c_str(),direction,copy.data(),bytes,&candidate.resources,error,size);
        },error,size);
        if(!ok){
            if(candidate.resources.preparation&&candidate.moduleEpoch==rm_displayModuleEpoch)
                RM_ImageCall([&](const renderExport_t& api,uint64_t){return api.CancelImagePolicyRecovery&&api.CancelImagePolicyRecovery(&candidate.resources,error,size);},error,size);
            return false;
        }
        rm_imageRecoveryLease=candidate;*output=candidate;return true;
    }catch(...){return RM_ImageError(error,size,"Cold image recovery input allocation failed");}
}
bool R_RendererModule_CaptureImageRecovery(const rendererImageRecoveryLease_t* requested,uint32_t direction,char* output,uint32_t capacity,
    uint32_t* bytes,char* error,int size) {
    if(!requested||!output||!bytes||capacity>1152u*1024u)return RM_ImageError(error,size,"Image capture output is invalid");
    const auto lease=*requested;if(!RM_ImageLeaseMatches(lease))return RM_ImageError(error,size,"Image capture module ownership changed");
    try{
        std::string candidate(capacity,'\0');uint32_t length=0;
        if(!RM_ImageCall([&](const renderExport_t& api,uint64_t){return RM_ImageLeaseMatches(lease)&&api.CaptureImagePolicyRecovery&&
            api.CaptureImagePolicyRecovery(&lease.resources,direction,candidate.data(),capacity,&length,error,size);},error,size)||!RM_ImageLeaseMatches(lease)||length>capacity)return false;
        std::memcpy(output,candidate.data(),length);*bytes=length;return true;
    }catch(...){return RM_ImageError(error,size,"Image capture allocation failed");}
}
bool R_RendererModule_CancelImageRecovery(const rendererImageRecoveryLease_t* requested,char* error,int size) {
    if(!requested)return RM_ImageError(error,size,"Image cancellation lease is required");
    const auto lease=*requested;if(!RM_ImageLeaseMatches(lease))return RM_ImageError(error,size,"Image cancellation module ownership changed");
    if(!RM_ImageCall([&](const renderExport_t& api,uint64_t){return RM_ImageLeaseMatches(lease)&&api.CancelImagePolicyRecovery&&
        api.CancelImagePolicyRecovery(&lease.resources,error,size);},error,size,true))return false;
    rm_imageRecoveryLease={};return true;
}
bool R_RendererModule_ReleaseImageRecovery(const rendererImageRecoveryLease_t* requested,uint32_t direction,
    const rendererImagePolicyResult_t* result,char* error,int size) {
    if(!requested||!result)return RM_ImageError(error,size,"Completed image release inputs are required");
    const auto lease=*requested;const auto receipt=*result;
    if(!RM_ImageLeaseMatches(lease)||receipt.moduleEpoch!=lease.moduleEpoch)return RM_ImageError(error,size,"Completed image module ownership changed");
    if(!RM_ImageCall([&](const renderExport_t& api,uint64_t){return RM_ImageLeaseMatches(lease)&&api.ReleaseImagePolicyRecovery&&
        api.ReleaseImagePolicyRecovery(&lease.resources,direction,&receipt.resources,error,size);},error,size,true))return false;
    rm_imageRecoveryLease={};return true;
}

bool R_RendererModule_TryInitializeDisplay( const renderWindowRequest_t *request, char *error, int errorSize ) {
	if ( error != NULL && errorSize > 0 ) error[0] = '\0';
	const renderWindowServices_t *windowServices = Sys_GetRenderWindowServices();
	if ( request == NULL || renderSystem == NULL || rm_displayModuleEpoch == 0 || renderSystem->IsOpenGLRunning() || windowServices == NULL ||
		windowServices->ApplyScreenParmsStrict == NULL || windowServices->QueryWindowState == NULL ||
		windowServices->RetainVideoSystem == NULL || windowServices->ReleaseVideoSystem == NULL ) {
		if ( error != NULL && errorSize > 0 ) idStr::Copynz( error, "strict initial display services are unavailable or the renderer is already running", errorSize );
		return false;
	}
	bool ( *initialize )( const renderWindowRequest_t *, char *, int ) = NULL;
	if ( rm_state.interfacesPublished && rm_state.moduleExportValid ) initialize = rm_state.moduleExport.TryInitializeDisplay;
#if !defined( OPENQ4_RENDERER_MODULE_ONLY ) && !defined( ID_DEDICATED )
	else if ( rm_state.status.disposition != RENDER_MODULE_DISPOSITION_NONE ) initialize = R_TryInitializeDisplay;
#endif
	if ( initialize == NULL ) {
		if ( error != NULL && errorSize > 0 ) idStr::Copynz( error, "active renderer has no strict initial display service", errorSize );
		return false;
	}
	// Startup prepares video before resolving portable monitor identities. Pin
	// that same SDL lifetime across partial initialization cleanup and explicit
	// retries, just as a failed live-device restart pins its original identity.
	if ( rm_displayVideoPin == NULL ) {
		if ( !windowServices->RetainVideoSystem() ) {
			if ( error != NULL && errorSize > 0 ) idStr::Copynz( error, "cannot retain the prepared video subsystem", errorSize );
			return false;
		}
		rm_displayVideoPin = windowServices;
	}
	const bool result = initialize( request, error, errorSize );
	if ( result && renderSystem->IsOpenGLRunning() ) {
		RM_ReleaseDisplayVideoPin();
		return true;
	}
	if ( result && error != NULL && errorSize > 0 ) idStr::Copynz( error, "initial display service returned without a ready renderer", errorSize );
	return false;
}

/*
====================
R_RendererModule_GetStatus
====================
*/
const rendererModuleStatus_t &R_RendererModule_GetStatus( void ) {
	return rm_state.status;
}

/*
====================
RendererModule_PrintGfxInfo
====================
*/
void RendererModule_PrintGfxInfo( void ) {
	const rendererModuleStatus_t &status = rm_state.status;
	const char *dispositionName = "not-booted";

	switch ( status.disposition ) {
		case RENDER_MODULE_DISPOSITION_BUILTIN:	dispositionName = "builtin"; break;
		case RENDER_MODULE_DISPOSITION_MODULE:	dispositionName = "module"; break;
		case RENDER_MODULE_DISPOSITION_FALLBACK:	dispositionName = "fallback"; break;
		default: break;
	}

	common->Printf( "Renderer API: requested=%s active=%s disposition=%s\n",
			R_RendererModule_ApiName( status.requestedApi ),
			R_RendererModule_ApiName( status.activeApi ),
			dispositionName );
	if ( status.modulePath[ 0 ] != '\0' ) {
		common->Printf( "Renderer module path: %s\n", status.modulePath );
	}
	if ( status.fallbackReason[ 0 ] != '\0' ) {
		common->Printf( "Renderer API fallback reason: %s\n", status.fallbackReason );
	}
}

/*
====================
R_RendererModule_RunVulkanProbe

Loads the Vulkan module for a diagnostics pass and unloads it afterwards.
Never touches the live GL context or window; the probe is instance/device
scoped only.

Refused while Vulkan is the active renderer. Loading the module again then
returns the live instance rather than a fresh one: GetRenderAPI would
re-initialize its idlib under the running renderer, Shutdown would free its
SIMD processor and clear its dict string pools while the renderer still uses
both, and the probe's throwaway instance and device would repoint the volk
function pointers the live device calls through.
====================
*/
bool R_RendererModule_RunVulkanProbe( bool verbose ) {
    if(!RM_AllowImageModuleChange())return false;
#ifdef OPENQ4_RENDERER_MODULE_STATIC
	(void)verbose;
	common->Printf( "rendererVkProbe: Vulkan renderer is statically linked; standalone module probe is unavailable\n" );
	return false;
#else
	char modulePath[ 1024 ];

	if ( rm_state.interfacesPublished && rm_state.status.activeApi == RENDER_MODULE_API_VULKAN ) {
		common->Printf( "rendererVkProbe: the Vulkan renderer is active; restart with r_renderApi gl to probe\n" );
		return false;
	}

	if ( !RM_ResolveModulePath( RENDER_MODULE_API_VULKAN, modulePath, sizeof( modulePath ) ) ) {
		common->Printf( "rendererVkProbe: module path resolution failed\n" );
		return false;
	}
	common->Printf( "rendererVkProbe: loading '%s'\n", modulePath );

	intptr_t handle = Sys_DLL_Load( modulePath );
	if ( handle == 0 ) {
		common->Printf( "rendererVkProbe: module not present or failed to load (build with -Dbuild_renderer_vk=true and stage it next to the executable)\n" );
		return false;
	}
	// the unload puts back every cvar completion GetRenderAPI takes over,
	// the active renderer's and the game's included
	idCVarCompletionSnapshot completions;
	completions.Capture();

	bool probePassed = false;
	GetRenderAPI_t GetRenderAPI = ( GetRenderAPI_t )Sys_DLL_GetProcAddress( handle, RENDER_API_ENTRY_POINT );
	if ( GetRenderAPI == NULL ) {
		common->Printf( "rendererVkProbe: module has no %s entry point\n", RENDER_API_ENTRY_POINT );
	} else {
		renderImport_t moduleImport;
		RM_BuildImport( moduleImport );

		renderExport_t *moduleExport = GetRenderAPI( &moduleImport );

		bool diagnosticsOnly = false;
		const char *reason = "";
		if ( !RM_ValidateExport( moduleExport, diagnosticsOnly, &reason ) ) {
			common->Printf( "rendererVkProbe: module rejected: %s\n", reason );
		} else if ( moduleExport->diagnostics == NULL || moduleExport->diagnostics->RunProbe == NULL ) {
			common->Printf( "rendererVkProbe: module exposes no probe diagnostics\n" );
		} else {
			common->Printf( "rendererVkProbe: module '%s' (%s)\n",
					moduleExport->backendName,
					moduleExport->moduleDescription != NULL ? moduleExport->moduleDescription : "no description" );
			probePassed = moduleExport->diagnostics->RunProbe( verbose );
			common->Printf( "rendererVkProbe: %s\n", probePassed ? "PASS" : "FAIL" );
		}
		if ( moduleExport != NULL && moduleExport->version == RENDER_API_VERSION && moduleExport->Shutdown != NULL ) {
			moduleExport->Shutdown();
		}
	}

	RM_UnloadModuleBinary( handle, completions );
	return probePassed;
#endif
}

bool R_RendererModule_RenderSelectionPending(const char* api, const char* device) {
	return idStr::Icmp(api,rm_state.status.requestedValue)!=0 ||
		idStr::Cmp(device,rm_bootDevicePreference.c_str())!=0;
}

void R_RendererModule_UseSavedSelectionOnReload() {
	// A deliberate menu restart supersedes only these original launch choices.
	// StartupVariable consumes the old +set while applying it, so restore the
	// just-persisted values before InitGame peeks the configuration again.
	const idStr api = r_renderApi.GetString();
	const idStr device = r_renderDevice.GetString();
	common->StartupVariable( "r_renderApi", true );
	common->StartupVariable( "r_renderDevice", true );
	r_renderApi.SetString( api.c_str() );
	r_renderDevice.SetString( device.c_str() );
	rm_selectionReloadPending = true;
}

bool R_RendererModule_SelectionReloadPending() {
	return rm_selectionReloadPending;
}

bool R_RendererModule_FinishSelectionReload() {
	if (!rm_selectionReloadPending) return true;
	if (!RM_AllowImageModuleChange()) return false;
	// ShutdownGame has already retired the session, UI, game, declarations
	// and renderer objects. Only now can their module code be unloaded.
	cmdSystem->RemoveFlaggedCommands(CMD_FL_RENDERER);
	if (!RM_UnloadModule()) return false;
	RM_ReleaseDisplayVideoPin();
	RM_AdvanceDisplayEpoch();
	rm_state.everBooted = false;
	rm_state.status.disposition = RENDER_MODULE_DISPOSITION_NONE;
	rm_selectionReloadPending = false;
	r_actualRenderApi.SetString("UNINITIALIZED");
	return true;
}

void R_RendererModule_SyncConfiguration() {
	if ( rm_state.interfacesPublished && rm_state.moduleExportValid && rm_state.moduleExport.SyncConfiguration != NULL ) {
		rm_state.moduleExport.SyncConfiguration();
	}
}

// The inventory the last probe of an unloaded Vulkan module took. A probe
// loads the module, creates a Vulkan instance across every GPU and unloads it
// again: 300 to 550 ms of the main thread on a hybrid laptop, which every open
// of the DISPLAY page paid on OpenGL. The GPUs do not change with the screen
// that asks, so the page reads this (R_RendererModule_RecentRenderingDevices);
// applying a GPU choice still probes afresh, and that probe refreshes it.
static bool rm_recentDevicesValid = false;
static renderDeviceCatalog_t rm_recentDevices{};

bool R_RendererModule_QueryRenderingDevices(renderDeviceCatalog_t& output) {
	output = {};
	if (!RM_AllowImageModuleChange()) return false;
	// Calling GetRenderAPI/Shutdown on an already loaded Vulkan module would
	// destroy its live idlib and dispatch tables. Use its read-only export.
	if (rm_state.interfacesPublished && rm_state.status.activeApi==RENDER_MODULE_API_VULKAN)
		return rm_state.moduleExportValid && rm_state.moduleExport.GetRenderingDevices &&
			rm_state.moduleExport.GetRenderingDevices(&output);
#ifdef OPENQ4_RENDERER_MODULE_STATIC
	return false;
#else
	char path[1024];
	if (!RM_ResolveModulePath(RENDER_MODULE_API_VULKAN,path,sizeof(path))) return false;
	const intptr_t handle = Sys_DLL_Load(path);
	if (!handle) return false;
	idCVarCompletionSnapshot completions; completions.Capture();
	bool ok = false;
	const auto entry = reinterpret_cast<GetRenderAPI_t>(Sys_DLL_GetProcAddress(handle,RENDER_API_ENTRY_POINT));
	if (entry) {
		renderImport_t imports; RM_BuildImport(imports);
		renderExport_t* exports = entry(&imports);
		bool diagnosticsOnly=false; const char* reason="";
		if (RM_ValidateExport(exports,diagnosticsOnly,&reason) && exports->GetRenderingDevices)
			ok = exports->GetRenderingDevices(&output);
		if (exports && exports->version==RENDER_API_VERSION && exports->Shutdown) exports->Shutdown();
	}
	RM_UnloadModuleBinary(handle,completions);
	if (!ok) output = {};
	rm_recentDevicesValid = ok;
	rm_recentDevices = output;
	return ok;
#endif
}

bool R_RendererModule_RecentRenderingDevices(renderDeviceCatalog_t& output) {
	// A live Vulkan module answers from its own instance, as cheaply as this.
	if (rm_recentDevicesValid && !(rm_state.interfacesPublished && rm_state.status.activeApi==RENDER_MODULE_API_VULKAN)) {
		output = rm_recentDevices;
		return true;
	}
	return R_RendererModule_QueryRenderingDevices(output);
}

// stand-ins for a module's device self-test, driving RM_ExportDeviceReady
static bool RM_SelfTestDeviceReady( char *outSummary, int summaryLength ) {
	idStr::Copynz( outSummary, "self-test device ready", summaryLength );
	return true;
}

static bool RM_SelfTestDeviceMissing( char *outSummary, int summaryLength ) {
	idStr::Copynz( outSummary, "self-test device missing", summaryLength );
	return false;
}

static bool RM_SelfTestDeviceMissingSilently( char *outSummary, int summaryLength ) {
	(void)outSummary;
	(void)summaryLength;
	return false;
}

/*
====================
RendererModule_RunSelfTest

Pure-logic checks that need no window, device, or module binary: api-string
parsing, module naming, ladder composition, export validation rules, and the
device gate in front of activation.
====================
*/
bool RendererModule_RunSelfTest( void ) {
	int numFailures = 0;

	// api parsing
	{
		rendererModuleApi_t api;
		if ( !R_RendererModule_ParseApi( "gl", api ) || api != RENDER_MODULE_API_GL ) {
			common->Warning( "rendererModuleSelfTest: parse 'gl' failed" );
			numFailures++;
		}
		if ( !R_RendererModule_ParseApi( "VULKAN", api ) || api != RENDER_MODULE_API_VULKAN ) {
			common->Warning( "rendererModuleSelfTest: parse 'VULKAN' failed" );
			numFailures++;
		}
		if ( !R_RendererModule_ParseApi( "vk", api ) || api != RENDER_MODULE_API_VULKAN ) {
			common->Warning( "rendererModuleSelfTest: parse 'vk' alias failed" );
			numFailures++;
		}
		if ( !R_RendererModule_ParseApi( "best", api ) || api != rm_platformDefaultApi ) {
			common->Warning( "rendererModuleSelfTest: 'best' must resolve to the platform default" );
			numFailures++;
		}
		if ( R_RendererModule_ParseApi( "glide", api ) || api != rm_platformDefaultApi ) {
			common->Warning( "rendererModuleSelfTest: invalid api must be rejected and select the platform default" );
			numFailures++;
		}
	}

	// module naming
	{
		char name[ MAX_OSPATH ];
		R_RendererModule_BuildBinaryName( RENDER_MODULE_API_VULKAN, name, sizeof( name ) );
		idStr expected = va( "renderer-vk_%s", RENDERER_MODULE_ARCH_TAG );
		if ( expected.Cmp( name ) != 0 ) {
			common->Warning( "rendererModuleSelfTest: vulkan module name '%s', expected '%s'", name, expected.c_str() );
			numFailures++;
		}
		R_RendererModule_BuildBinaryName( RENDER_MODULE_API_GL, name, sizeof( name ) );
		expected = va( "renderer-gl_%s", RENDERER_MODULE_ARCH_TAG );
		if ( expected.Cmp( name ) != 0 ) {
			common->Warning( "rendererModuleSelfTest: gl module name '%s', expected '%s'", name, expected.c_str() );
			numFailures++;
		}

		// a universal2 macOS package carries one two-slice module, so both
		// executable slices must be able to name it
		R_RendererModule_BuildBinaryNameForArch( RENDER_MODULE_API_VULKAN, "universal2", name, sizeof( name ) );
		if ( idStr::Cmp( name, "renderer-vk_universal2" ) != 0 ) {
			common->Warning( "rendererModuleSelfTest: universal2 vulkan module name '%s', expected 'renderer-vk_universal2'", name );
			numFailures++;
		}
	}

	// fallback ladder composition
	{
		rendererModuleApi_t ladder[ RENDER_MODULE_API_COUNT ];
#ifdef OPENQ4_RENDERER_MODULE_STATIC
		int numEntries = R_RendererModule_BuildFallbackLadder( RENDER_MODULE_API_VULKAN, ladder, RENDER_MODULE_API_COUNT );
		if ( numEntries != 1 || ladder[ 0 ] != RENDER_MODULE_API_VULKAN ) {
			common->Warning( "rendererModuleSelfTest: static vulkan ladder must be [vulkan]" );
			numFailures++;
		}
		numEntries = R_RendererModule_BuildFallbackLadder( RENDER_MODULE_API_GL, ladder, RENDER_MODULE_API_COUNT );
		if ( numEntries != 1 || ladder[ 0 ] != RENDER_MODULE_API_VULKAN ) {
			common->Warning( "rendererModuleSelfTest: static gl ladder must resolve to [vulkan]" );
			numFailures++;
		}
#elif defined( __ANDROID__ )
		int numEntries = R_RendererModule_BuildFallbackLadder( RENDER_MODULE_API_GLES, ladder, RENDER_MODULE_API_COUNT );
		if ( numEntries != 1 || ladder[ 0 ] != RENDER_MODULE_API_GLES ) {
			common->Warning( "rendererModuleSelfTest: android ladder must be [gles]" );
			numFailures++;
		}
#else
		int numEntries = R_RendererModule_BuildFallbackLadder( RENDER_MODULE_API_VULKAN, ladder, RENDER_MODULE_API_COUNT );
		if ( numEntries != 2 || ladder[ 0 ] != RENDER_MODULE_API_VULKAN || ladder[ 1 ] != RENDER_MODULE_API_GL ) {
			common->Warning( "rendererModuleSelfTest: vulkan ladder must be [vulkan, gl]" );
			numFailures++;
		}
		numEntries = R_RendererModule_BuildFallbackLadder( RENDER_MODULE_API_GL, ladder, RENDER_MODULE_API_COUNT );
		if ( numEntries != 1 || ladder[ 0 ] != RENDER_MODULE_API_GL ) {
			common->Warning( "rendererModuleSelfTest: gl ladder must be [gl]" );
			numFailures++;
		}
#endif
	}

	// export validation rules
	{
		bool diagnosticsOnly = false;
		const char *reason = "";

		if ( RM_ValidateExport( NULL, diagnosticsOnly, &reason ) ) {
			common->Warning( "rendererModuleSelfTest: NULL export must be rejected" );
			numFailures++;
		}

		renderExport_t testExport;
		memset( &testExport, 0, sizeof( testExport ) );
		testExport.version = RENDER_API_VERSION + 1;
		testExport.backendName = "vulkan";
		if ( RM_ValidateExport( &testExport, diagnosticsOnly, &reason ) ) {
			common->Warning( "rendererModuleSelfTest: version mismatch must be rejected" );
			numFailures++;
		}

		testExport.version = RENDER_API_VERSION;
		testExport.backendName = NULL;
		if ( RM_ValidateExport( &testExport, diagnosticsOnly, &reason ) ) {
			common->Warning( "rendererModuleSelfTest: missing backend name must be rejected" );
			numFailures++;
		}

		testExport.backendName = "vulkan";
		testExport.renderSystem = NULL;
		if ( !RM_ValidateExport( &testExport, diagnosticsOnly, &reason ) || !diagnosticsOnly ) {
			common->Warning( "rendererModuleSelfTest: bring-up export must validate as diagnostics-only" );
			numFailures++;
		}

		// activation policy: bring-up exports stay diagnostics-only; a full
		// export is activatable now that the Phase B8 seam hosts module
		// renderers (the first-boot activation window is enforced separately
		// in RM_TryLoadModuleApi)
		if ( RM_ExportCanRender( &testExport, &reason ) ) {
			common->Warning( "rendererModuleSelfTest: diagnostics-only export must not be activatable" );
			numFailures++;
		}
		static int dummyRenderSystemStorage;
		testExport.renderSystem = reinterpret_cast<idRenderSystem *>( &dummyRenderSystemStorage );
		if ( RM_ExportCanRender( &testExport, &reason ) ) {
			common->Warning( "rendererModuleSelfTest: full export without device services must be rejected" );
			numFailures++;
		}
		testExport.TryDeviceRestart = []( const renderWindowRequest_t *, char *, int ) { return false; };
		testExport.GetDisplayPresentation = []( renderDisplayPresentation_t * ) {};
		if ( RM_ExportCanRender( &testExport, &reason ) ) {
			common->Warning( "rendererModuleSelfTest: full export without strict initial device service must be rejected" );
			numFailures++;
		}
		testExport.TryInitializeDisplay = []( const renderWindowRequest_t *, char *, int ) { return false; };
		if ( !RM_ExportCanRender( &testExport, &reason ) ) {
			common->Warning( "rendererModuleSelfTest: full exports must be activatable with the Phase B8 seam landed" );
			numFailures++;
		}
		testExport.renderSystem = NULL;
	}

	// device gate: a module that exports a device self-test activates only
	// when it passes, and a failure always carries a reason for the fallback
	{
		renderModuleDiagnostics_t testDiagnostics;
		memset( &testDiagnostics, 0, sizeof( testDiagnostics ) );
		renderExport_t testExport;
		memset( &testExport, 0, sizeof( testExport ) );
		char summary[ 128 ];

		if ( !RM_ExportDeviceReady( &testExport, summary, sizeof( summary ) ) ) {
			common->Warning( "rendererModuleSelfTest: a module without diagnostics must not be device-gated" );
			numFailures++;
		}
		testExport.diagnostics = &testDiagnostics;
		if ( !RM_ExportDeviceReady( &testExport, summary, sizeof( summary ) ) ) {
			common->Warning( "rendererModuleSelfTest: a module without a device self-test must not be device-gated" );
			numFailures++;
		}
		testDiagnostics.RunDeviceSelfTest = RM_SelfTestDeviceReady;
		if ( !RM_ExportDeviceReady( &testExport, summary, sizeof( summary ) ) ) {
			common->Warning( "rendererModuleSelfTest: a passing device self-test must allow activation" );
			numFailures++;
		}
		testDiagnostics.RunDeviceSelfTest = RM_SelfTestDeviceMissing;
		if ( RM_ExportDeviceReady( &testExport, summary, sizeof( summary ) )
				|| idStr::Cmp( summary, "self-test device missing" ) != 0 ) {
			common->Warning( "rendererModuleSelfTest: a failed device self-test must refuse activation and keep its summary" );
			numFailures++;
		}
		testDiagnostics.RunDeviceSelfTest = RM_SelfTestDeviceMissingSilently;
		if ( RM_ExportDeviceReady( &testExport, summary, sizeof( summary ) ) || summary[ 0 ] == '\0' ) {
			common->Warning( "rendererModuleSelfTest: a device self-test that fails without a summary must still record a reason" );
			numFailures++;
		}
	}

	// import completeness: every v2 interface pointer and service binding
	// must be filled by the shared builder
	{
		renderImport_t testImport;
		RM_BuildImport( testImport );
		if ( testImport.version != RENDER_API_VERSION ) {
			common->Warning( "rendererModuleSelfTest: import version must be RENDER_API_VERSION" );
			numFailures++;
		}
		if ( testImport.services == NULL
				|| testImport.services->Sleep == NULL
				|| testImport.services->EnterCriticalSection == NULL
				|| testImport.services->LeaveCriticalSection == NULL
				|| testImport.services->IsRenderDocInjected == NULL ) {
			common->Warning( "rendererModuleSelfTest: v2 service bindings incomplete" );
			numFailures++;
		}
		if ( testImport.services == NULL || testImport.services->ResetRenderApiAfterDeviceFailure == NULL ) {
			common->Warning( "rendererModuleSelfTest: v12 device-failure reset service not bound" );
			numFailures++;
		}
		if ( testImport.sys == NULL || testImport.common == NULL || testImport.cvarSystem == NULL
				|| testImport.cmdSystem == NULL || testImport.fileSystem == NULL
				|| testImport.declManager == NULL || testImport.soundSystem == NULL
				|| testImport.session == NULL || testImport.uiManager == NULL
				|| testImport.collisionModelManager == NULL || testImport.eventLoop == NULL
				|| testImport.bse == NULL ) {
			common->Warning( "rendererModuleSelfTest: v2 import interface pointers incomplete" );
			numFailures++;
		}
	}

	if ( numFailures > 0 ) {
		common->Warning( "RendererModule self-test failed: %d failure(s)", numFailures );
		return false;
	}
	common->Printf( "RendererModule self-test passed\n" );
	return true;
}
