// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
//
// Stage one of VR headset detection (OpenXRRuntimeProbe.h): the active
// OpenXR runtime, read from the environment, the registry or a manifest
// without loading it.

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "OpenXRRuntimeProbe.h"

#if defined( _WIN32 )
#include <windows.h>
#include <sys/stat.h>
#elif !defined( __ANDROID__ )
#include <sys/stat.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace openq4 {
namespace xr {

namespace {

#if defined( _WIN32 )
std::string WideToUtf8( const wchar_t *wide ) {
	if ( wide == nullptr || wide[0] == L'\0' ) {
		return std::string();
	}
	const int bytes = WideCharToMultiByte( CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr );
	if ( bytes <= 1 ) {
		return std::string();
	}
	std::string utf8( static_cast<size_t>( bytes - 1 ), '\0' );
	WideCharToMultiByte( CP_UTF8, 0, wide, -1, &utf8[0], bytes, nullptr, nullptr );
	return utf8;
}

std::wstring Utf8ToWide( const std::string &utf8 ) {
	if ( utf8.empty() ) {
		return std::wstring();
	}
	const int chars = MultiByteToWideChar( CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0 );
	if ( chars <= 1 ) {
		return std::wstring();
	}
	std::wstring wide( static_cast<size_t>( chars - 1 ), L'\0' );
	MultiByteToWideChar( CP_UTF8, 0, utf8.c_str(), -1, &wide[0], chars );
	return wide;
}
#endif

#if !defined( __ANDROID__ )
// A manifest's text, bounded: runtime manifests are a few hundred bytes.
bool ReadSmallFile( const std::string &path, std::string &text ) {
	text.clear();
	FILE *file = nullptr;
#if defined( _WIN32 )
	const std::wstring widePath = Utf8ToWide( path );
	if ( widePath.empty() ) {
		return false;
	}
	struct _stat64 st;
	if ( _wstat64( widePath.c_str(), &st ) != 0 || ( st.st_mode & _S_IFREG ) == 0 ) {
		return false;
	}
	file = _wfopen( widePath.c_str(), L"rb" );
#else
	struct stat st;
	if ( stat( path.c_str(), &st ) != 0 || !S_ISREG( st.st_mode ) ) {
		return false;
	}
	file = fopen( path.c_str(), "rb" );
#endif
	if ( file == nullptr ) {
		return false;
	}
	char buffer[4096];
	size_t total = 0;
	for ( size_t read; ( read = fread( buffer, 1, sizeof( buffer ), file ) ) > 0 && total < 65536; total += read ) {
		text.append( buffer, read );
	}
	const bool failed = ferror( file ) != 0;
	fclose( file );
	if ( failed ) {
		text.clear();
		return false;
	}
	return true;
}

bool ReadManifest( RuntimeProbe &probe ) {
	std::string text;
	probe.manifestReadable = ReadSmallFile( probe.manifest, text );
	bool valid = false;
	if ( probe.manifestReadable ) {
		valid = ParseRuntimeManifest( text, probe.name, probe.library );
	}
	if ( probe.name.empty() ) {
		probe.name = PathFileName( probe.manifest );
	}
	return valid;
}
#endif

#if defined( _WIN32 )
const wchar_t *const KHRONOS_KEY = L"SOFTWARE\\Khronos\\OpenXR\\1";

// The 64-bit view for a 64-bit client, as the loader in it reads.
bool ReadActiveRuntime( std::string &manifest ) {
	DWORD size = 0;
	LONG result = RegGetValueW( HKEY_LOCAL_MACHINE, KHRONOS_KEY, L"ActiveRuntime", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
		nullptr, nullptr, &size );
	if ( result != ERROR_SUCCESS || size < sizeof( wchar_t ) ) {
		return false;
	}
	std::vector<wchar_t> value( ( size / sizeof( wchar_t ) ) + 2, L'\0' );
	size = static_cast<DWORD>( value.size() * sizeof( wchar_t ) );
	result = RegGetValueW( HKEY_LOCAL_MACHINE, KHRONOS_KEY, L"ActiveRuntime", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
		nullptr, value.data(), &size );
	if ( result != ERROR_SUCCESS || value[0] == L'\0' ) {
		return false;
	}
	value.back() = L'\0';
	manifest = WideToUtf8( value.data() );
	return !manifest.empty();
}

// The runtimes installed beside the active one: AvailableRuntimes names
// each manifest, with a REG_DWORD value of 0 when it is enabled.
int CountAvailableRuntimes( void ) {
	HKEY key = nullptr;
	if ( RegOpenKeyExW( HKEY_LOCAL_MACHINE, ( std::wstring( KHRONOS_KEY ) + L"\\AvailableRuntimes" ).c_str(), 0, KEY_READ, &key ) != ERROR_SUCCESS ) {
		return 0;
	}
	DWORD values = 0, maxNameChars = 0;
	if ( RegQueryInfoKeyW( key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &values, &maxNameChars, nullptr, nullptr, nullptr ) != ERROR_SUCCESS ) {
		RegCloseKey( key );
		return 0;
	}
	int enabled = 0;
	std::vector<wchar_t> nameBuffer( maxNameChars + 2, L'\0' );
	for ( DWORD i = 0; i < values; ++i ) {
		DWORD nameLen = static_cast<DWORD>( nameBuffer.size() );
		DWORD type = 0;
		DWORD data = 1;
		DWORD dataSize = sizeof( data );
		const LONG status = RegEnumValueW( key, i, nameBuffer.data(), &nameLen, nullptr, &type,
			reinterpret_cast<LPBYTE>( &data ), &dataSize );
		if ( status == ERROR_SUCCESS && type == REG_DWORD && dataSize == sizeof( DWORD ) && data == 0 ) {
			++enabled;
		}
	}
	RegCloseKey( key );
	return enabled;
}
#endif

#if !defined( _WIN32 ) && !defined( __ANDROID__ )
const char *LoaderArchitecture( void ) {
#if defined( __x86_64__ ) || defined( _M_X64 )
	return "x86_64";
#elif defined( __aarch64__ ) || defined( _M_ARM64 )
	return "aarch64";
#elif defined( __i386__ ) || defined( _M_IX86 )
	return "i686";
#else
	return "";
#endif
}
#endif

} // namespace

RuntimeProbe ProbeRuntime( void ) {
	RuntimeProbe probe;
#if defined( __ANDROID__ )
	// OpenXR is built into the standalone headset flavor and its emulator only
	probe.source = RuntimeSource::AndroidHeadset;
	probe.name = "Android OpenXR";
	return probe;
#else
	// the loader takes XR_RUNTIME_JSON alone when it is set
#if defined( _WIN32 )
	const wchar_t *wideEnvironment = _wgetenv( L"XR_RUNTIME_JSON" );
	const std::string environmentStr = WideToUtf8( wideEnvironment );
	if ( !environmentStr.empty() ) {
		probe.manifest = environmentStr;
#else
	const char *environment = getenv( "XR_RUNTIME_JSON" );
	if ( environment != nullptr && environment[0] != '\0' ) {
		probe.manifest = environment;
#endif
		const bool valid = ReadManifest( probe );
		if ( probe.manifestReadable && valid ) {
			probe.source = RuntimeSource::Environment;
		} else if ( !probe.manifestReadable ) {
			probe.note = "XR_RUNTIME_JSON names a manifest that cannot be read";
		} else {
			probe.note = "XR_RUNTIME_JSON does not name a valid OpenXR runtime manifest";
		}
		return probe;
	}
#if defined( _WIN32 )
	probe.available = CountAvailableRuntimes();
	if ( !ReadActiveRuntime( probe.manifest ) ) {
		probe.note = probe.available > 0 ? "runtimes are installed but none is active" : "no OpenXR runtime is registered";
		return probe;
	}
	const bool valid = ReadManifest( probe );
	if ( probe.manifestReadable && valid ) {
		probe.source = RuntimeSource::Registry;
	} else if ( !probe.manifestReadable ) {
		probe.note = "the active runtime's manifest cannot be read";
	} else {
		probe.note = "the active runtime's manifest is not a valid OpenXR runtime manifest";
	}
	return probe;
#else
	const std::vector<std::string> candidates = ActiveRuntimeCandidates( getenv( "XDG_CONFIG_HOME" ), getenv( "HOME" ),
		getenv( "XDG_CONFIG_DIRS" ), LoaderArchitecture() );
	for ( const std::string &candidate : candidates ) {
		std::string text;
		if ( !ReadSmallFile( candidate, text ) ) {
			continue;
		}
		probe.manifest = candidate;
		probe.manifestReadable = true;
		const bool valid = ParseRuntimeManifest( text, probe.name, probe.library );
		if ( probe.name.empty() ) {
			probe.name = PathFileName( candidate );
		}
		if ( valid ) {
			probe.source = RuntimeSource::ConfigFile;
		} else {
			probe.note = "active_runtime.json is not a valid OpenXR runtime manifest";
		}
		return probe;
	}
	probe.note = "no active_runtime.json in the XDG configuration directories";
	return probe;
#endif
#endif
}

} // namespace xr
} // namespace openq4
