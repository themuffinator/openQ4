
/*
===============================================================================

	Definitions for information that is related to a licensee's game name and location.

===============================================================================
*/

// Only the release version, which is stable across commits: this header is in
// every precompiled header. PROJECT_VERSION_FULL, PROJECT_VERSION_DATE and
// GAME_WINDOW_TITLE below expand to build-id macros, so a file that uses them
// must also include "openq4_build_id_generated.h" itself.
#include "openq4_version_generated.h"

// RAVEN BEGIN
// rjohnson: this is the name of the game we are making
#define PROJECT_NAME					"openQ4"
#define PROJECT_AUTHOR					"themuffinator"
#define PROJECT_COMPANY				"DarkMatter Productions"
#define PROJECT_VERSION				OPENQ4_VERSION_SHORT
#define PROJECT_VERSION_FULL			OPENQ4_VERSION
#define PROJECT_VERSION_DATE			OPENQ4_VERSION_DATE
#define PROJECT_WEBSITE				"www.darkmatter-quake.com"
#define PROJECT_REPO					"https://github.com/themuffinator/openQ4"
#define PROJECT_RELEASES_URL			PROJECT_REPO "/releases"

#define GAME_NAME						PROJECT_NAME			// appears on errors and secondary windows
#define GAME_ICON						"q4icon.bmp"

// caption of the main game window: "openQ4 - Version: 0.11.0-dev (2026-08-16)"
#define GAME_WINDOW_TITLE				PROJECT_NAME " - Version: " PROJECT_VERSION " (" PROJECT_VERSION_DATE ")"

#define ENGINE_VERSION					PROJECT_NAME " " PROJECT_VERSION

// jnewquist: build type
#if defined(_DEBUG)
#define GAME_BUILD_TYPE					"Debug"
#elif defined(_MPBETA)
#define GAME_BUILD_TYPE					"MPBeta"
#elif defined(_FINAL)
#define GAME_BUILD_TYPE					""
#elif defined(_RELEASE)
#define	GAME_BUILD_TYPE					""
#endif

// Ensure GAME_BUILD_TYPE is always defined (some build systems only define NDEBUG).
#ifndef GAME_BUILD_TYPE
#define GAME_BUILD_TYPE					""
#endif

// paths
#define	CD_BASEDIR						"openQ4"
#define	BASE_GAMEDIR					"q4base"
#define	BASE_MPGAMEDIR					"q4mp"
#define OPENQ4_GAMEDIR					"baseoq4"
#define	DEMO_GAMEDIR					"demo"

// filenames
#if defined( _M_X64 ) || defined( __x86_64__ )
	#define OPENQ4_BINARY_ARCH			"x64"
#elif defined( _M_IX86 ) || defined( __i386__ )
	#define OPENQ4_BINARY_ARCH			"x86"
#elif defined( _M_ARM64 ) || defined( __aarch64__ )
	#define OPENQ4_BINARY_ARCH			"arm64"
#else
	#define OPENQ4_BINARY_ARCH			"unknown"
#endif
#define	CD_EXE							PROJECT_NAME "-client_" OPENQ4_BINARY_ARCH ".exe"

#ifdef _XENON
#define CONFIG_FILE						"save:/openQ4Config.cfg"
#else
#define CONFIG_FILE						"openQ4Config.cfg"
#endif

// base folder where the source code lives
#define SOURCE_CODE_BASE_FOLDER			"code"

#define DEVELOPER_DOMAIN				"darkmatter-quake.com"
// RAVEN END


// RAVEN BEGIN
// rjohnson: changed the host to our temp address
// default idnet host address
#ifndef IDNET_HOST
	#define IDNET_HOST					"q4master.idsoftware.com"
#endif
// RAVEN END

// default idnet master port
// openQ4: community master server (net_masterCustom). The idnet master in
// net_master0 no longer answers getServers but still handles authorization.
#ifndef OPENQ4_MASTER_HOST
	#define OPENQ4_MASTER_HOST			"master.akacross.com"
#endif

#ifndef IDNET_MASTER_PORT
	#define IDNET_MASTER_PORT			"27650"
#endif

#ifndef MOTD_HOST
	#define MOTD_HOST					"q4m-test.ravensoft.com"
#endif

#ifndef MOTD_PORT
	#define MOTD_PORT					"27700"
#endif

// default network server port
#ifndef PORT_SERVER
//RAVEN BEGIN
#define	PORT_SERVER					28004
//RAVEN END
#endif

// Q4TV default network repeater port
#ifndef PORT_REPEATER
#define PORT_REPEATER					28104
#endif

#ifndef PORT_HTTP
#define PORT_HTTP					28004
#endif

// broadcast scan this many ports after PORT_SERVER so a single machine can run multiple servers
#define	NUM_SERVER_PORTS				4

// see ASYNC_PROTOCOL_VERSION
// use a different major for each game
// RAVEN BEGIN
// ddynerman: rev ASYNC_PROTOCOL_MAJOR to 2 for Quake 4
#define ASYNC_PROTOCOL_MAJOR			2
// RAVEN END

// Savegame header compatibility:
// - New openQ4 saves use Quake 4's retail engine header name/version.
// - Older openQ4 builds wrote openQ4-branded headers with versions 0 and 1.
#define SAVEGAME_GAME_NAME_RETAIL				"Quake4"
#define SAVEGAME_GAME_NAME_LEGACY_OPENQ4		"openQ4"
#define SAVEGAME_VERSION						1834
#define LEGACY_OPENQ4_SAVEGAME_VERSION			0
#define LEGACY_OPENQ4_SAVEGAME_VERSION_ALT		1

// editor info
#define EDITOR_WINDOWTEXT				"QuakeEdit"

// win32 info
#define WIN32_CONSOLE_CLASS				"openQ4 WinConsole"
#define WIN32_SPLASH_CLASS				"openQ4 Splash"
#define	WIN32_WINDOW_CLASS_NAME			"openQ4"
#define	WIN32_FAKE_WINDOW_CLASS_NAME	"OPENQ4_WGL_FAKE"

#ifdef __linux__
	#define DEFAULT_BASE_PATH				"/usr/local/games/openq4"
#elif defined( MACOS_X )
	#define DEFAULT_BASE_PATH				"/Applications/openQ4"
#endif

// CD Key file info
#define CDKEY_FILE						"quake4key"
#define CDKEY_TEXT						"\n// Do not give this file to ANYONE.\n" \
										"// id Software, Raven Software or Activision will NOT ask you to send this file to them.\n"

// FIXME: Update to Doom
// Product ID. Stored in "productid.txt".
//										This file is copyright 1999 Id Software, and may not be duplicated except during a licensed installation of the full commercial version of Quake 3:Arena
#undef PRODUCT_ID
#define PRODUCT_ID						220, 129, 255, 108, 244, 163, 171, 55, 133, 65, 199, 36, 140, 222, 53, 99, 65, 171, 175, 232, 236, 193, 210, 250, 169, 104, 231, 231, 21, 201, 170, 208, 135, 175, 130, 136, 85, 215, 71, 23, 96, 32, 96, 83, 44, 240, 219, 138, 184, 215, 73, 27, 196, 247, 55, 139, 148, 68, 78, 203, 213, 238, 139, 23, 45, 205, 118, 186, 236, 230, 231, 107, 212, 1, 10, 98, 30, 20, 116, 180, 216, 248, 166, 35, 45, 22, 215, 229, 35, 116, 250, 167, 117, 3, 57, 55, 201, 229, 218, 222, 128, 12, 141, 149, 32, 110, 168, 215, 184, 53, 31, 147, 62, 12, 138, 67, 132, 54, 125, 6, 221, 148, 140, 4, 21, 44, 198, 3, 126, 12, 100, 236, 61, 42, 44, 251, 15, 135, 14, 134, 89, 92, 177, 246, 152, 106, 124, 78, 118, 80, 28, 42
#undef PRODUCT_ID_LENGTH
#define PRODUCT_ID_LENGTH				152

#define CONFIG_SPEC						"config.spec"
