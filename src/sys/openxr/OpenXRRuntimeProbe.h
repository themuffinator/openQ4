// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#ifndef __OPENXRRUNTIMEPROBE_H__
#define __OPENXRRUNTIMEPROBE_H__

/*
===============================================================================

	Stage one of VR headset detection: which OpenXR runtime the Khronos loader
	would load, found the way the loader finds it and read without loading it.

	Creating an OpenXR instance can start a runtime's server (SteamVR launches
	with its first client), so a desktop start the player did not opt into
	never creates one. This probe only reads an environment variable, the
	Windows registry or a manifest file:

	- XR_RUNTIME_JSON, which the loader uses exclusively when it is set;
	- on Windows, HKLM\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime, and the
	  AvailableRuntimes beside it for the log;
	- on Linux, active_runtime.<arch>.json and then active_runtime.json under
	  openxr/1/ in $XDG_CONFIG_HOME (~/.config), each of $XDG_CONFIG_DIRS
	  (/etc/xdg) and /etc;
	- on Android, the client is the standalone headset flavor (or its
	  emulator): the headset is the device.

	The parsing and search order are engine-free, so the native test
	(tools/tests/native/OpenXRRuntimeProbeTest.cpp) runs them directly.

===============================================================================
*/

#include <string>
#include <vector>

namespace openq4 {
namespace xr {

enum class RuntimeSource {
	None,				// no active runtime
	Environment,		// XR_RUNTIME_JSON
	Registry,			// Windows: ActiveRuntime
	ConfigFile,			// Linux: an active_runtime.json
	AndroidHeadset		// the standalone headset flavor
};

struct RuntimeProbe {
	RuntimeSource		source = RuntimeSource::None;
	std::string			manifest;			// the active runtime's manifest
	std::string			name;				// its runtime.name, or the library's file name
	std::string			library;			// its runtime.library_path
	bool				manifestReadable = false;
	int					available = 0;		// runtimes registered beside the active one (Windows)
	std::string			note;				// why there is none, for the log
};

inline const char *RuntimeSourceName( RuntimeSource source ) {
	switch ( source ) {
		case RuntimeSource::Environment:	return "XR_RUNTIME_JSON";
		case RuntimeSource::Registry:		return "registry";
		case RuntimeSource::ConfigFile:		return "active_runtime.json";
		case RuntimeSource::AndroidHeadset:	return "standalone headset";
		default:							return "none";
	}
}

// Internal JSON scanning helpers for runtime manifests.
namespace detail {

inline void JsonSkipWhitespace( const std::string &text, size_t &cursor, size_t end ) {
	while ( cursor < end && ( text[cursor] == ' ' || text[cursor] == '\t' || text[cursor] == '\r' || text[cursor] == '\n' ) ) {
		++cursor;
	}
}

inline bool JsonReadString( const std::string &text, size_t &cursor, size_t end, std::string *value ) {
	if ( cursor >= end || text[cursor] != '"' ) {
		return false;
	}
	if ( value != nullptr ) {
		value->clear();
	}
	for ( ++cursor; cursor < end; ++cursor ) {
		const char c = text[cursor];
		if ( c == '"' ) {
			++cursor;
			return true;
		}
		if ( c == '\\' ) {
			if ( cursor + 1 >= end ) {
				return false;
			}
			const char escaped = text[++cursor];
			if ( value != nullptr ) {
				switch ( escaped ) {
					case 'b':	*value += '\b'; break;
					case 'f':	*value += '\f'; break;
					case 'n':	*value += '\n'; break;
					case 'r':	*value += '\r'; break;
					case 't':	*value += '\t'; break;
					case 'u': {
						if ( cursor + 4 >= end ) {
							return false;
						}
						unsigned int cp = 0;
						for ( int d = 0; d < 4; ++d ) {
							const char hc = text[++cursor];
							unsigned int nib = 0;
							if ( hc >= '0' && hc <= '9' ) {
								nib = static_cast<unsigned int>( hc - '0' );
							} else if ( hc >= 'a' && hc <= 'f' ) {
								nib = static_cast<unsigned int>( hc - 'a' + 10 );
							} else if ( hc >= 'A' && hc <= 'F' ) {
								nib = static_cast<unsigned int>( hc - 'A' + 10 );
							} else {
								return false;
							}
							cp = ( cp << 4 ) | nib;
						}
						if ( cp < 0x80u ) {
							*value += static_cast<char>( cp );
						} else if ( cp < 0x800u ) {
							*value += static_cast<char>( 0xC0u | ( cp >> 6 ) );
							*value += static_cast<char>( 0x80u | ( cp & 0x3Fu ) );
						} else {
							*value += static_cast<char>( 0xE0u | ( cp >> 12 ) );
							*value += static_cast<char>( 0x80u | ( ( cp >> 6 ) & 0x3Fu ) );
							*value += static_cast<char>( 0x80u | ( cp & 0x3Fu ) );
						}
						break;
					}
					default:	*value += escaped; break;
				}
			}
		} else if ( value != nullptr ) {
			*value += c;
		}
	}
	return false;
}

inline bool JsonSkipValue( const std::string &text, size_t &cursor, size_t end ) {
	JsonSkipWhitespace( text, cursor, end );
	if ( cursor >= end ) {
		return false;
	}
	const char c = text[cursor];
	if ( c == '"' ) {
		return JsonReadString( text, cursor, end, nullptr );
	}
	if ( c == '{' || c == '[' ) {
		const char openChar = c;
		const char closeChar = c == '{' ? '}' : ']';
		int depth = 0;
		while ( cursor < end ) {
			const char ch = text[cursor];
			if ( ch == '"' ) {
				if ( !JsonReadString( text, cursor, end, nullptr ) ) {
					return false;
				}
				continue;
			}
			if ( ch == openChar ) {
				++depth;
			} else if ( ch == closeChar && --depth == 0 ) {
				++cursor;
				return true;
			}
			++cursor;
		}
		return false;
	}
	const size_t start = cursor;
	while ( cursor < end ) {
		const char ch = text[cursor];
		if ( ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ) {
			break;
		}
		++cursor;
	}
	return cursor > start;
}

} // namespace detail

// The value of the direct string member `key` in the JSON object spanning
// [from, to), with its escapes undone; false when there is none.
inline bool JsonStringMember( const std::string &text, const char *key, size_t from, size_t to, std::string &value ) {
	if ( key == nullptr ) {
		return false;
	}
	const size_t end = to < text.size() ? to : text.size();
	size_t cursor = from;
	detail::JsonSkipWhitespace( text, cursor, end );
	if ( cursor < end && text[cursor] == '{' ) {
		++cursor;
	}
	std::string memberKey;
	while ( cursor < end ) {
		detail::JsonSkipWhitespace( text, cursor, end );
		if ( cursor >= end || text[cursor] == '}' ) {
			break;
		}
		if ( !detail::JsonReadString( text, cursor, end, &memberKey ) ) {
			return false;
		}
		detail::JsonSkipWhitespace( text, cursor, end );
		if ( cursor >= end || text[cursor] != ':' ) {
			return false;
		}
		++cursor;
		detail::JsonSkipWhitespace( text, cursor, end );
		if ( cursor >= end ) {
			return false;
		}
		if ( memberKey == key && text[cursor] == '"' ) {
			return detail::JsonReadString( text, cursor, end, &value );
		}
		if ( !detail::JsonSkipValue( text, cursor, end ) ) {
			return false;
		}
		detail::JsonSkipWhitespace( text, cursor, end );
		if ( cursor < end && text[cursor] == ',' ) {
			++cursor;
		}
	}
	return false;
}

// The file name at the end of a path, either separator.
inline std::string PathFileName( const std::string &path ) {
	const size_t slash = path.find_last_of( "/\\" );
	return slash == std::string::npos ? path : path.substr( slash + 1 );
}

// A runtime manifest's name and library: the direct members of its top-level
// "runtime" object. A manifest without a name is named after its library's file.
inline bool ParseRuntimeManifest( const std::string &text, std::string &name, std::string &library ) {
	name.clear();
	library.clear();
	const size_t end = text.size();
	size_t cursor = 0;
	// skip optional UTF-8 BOM
	if ( end >= 3 && static_cast<unsigned char>( text[0] ) == 0xEF
		&& static_cast<unsigned char>( text[1] ) == 0xBB && static_cast<unsigned char>( text[2] ) == 0xBF ) {
		cursor = 3;
	}
	detail::JsonSkipWhitespace( text, cursor, end );
	if ( cursor >= end || text[cursor] != '{' ) {
		return false;
	}
	++cursor;
	size_t open = std::string::npos;
	size_t close = std::string::npos;
	std::string memberKey;
	while ( cursor < end ) {
		detail::JsonSkipWhitespace( text, cursor, end );
		if ( cursor >= end || text[cursor] == '}' ) {
			break;
		}
		if ( !detail::JsonReadString( text, cursor, end, &memberKey ) ) {
			return false;
		}
		detail::JsonSkipWhitespace( text, cursor, end );
		if ( cursor >= end || text[cursor] != ':' ) {
			return false;
		}
		++cursor;
		detail::JsonSkipWhitespace( text, cursor, end );
		if ( cursor >= end ) {
			return false;
		}
		const size_t valueStart = cursor;
		if ( !detail::JsonSkipValue( text, cursor, end ) ) {
			return false;
		}
		if ( memberKey == "runtime" && text[valueStart] == '{' ) {
			open = valueStart;
			close = cursor;
			break;
		}
		detail::JsonSkipWhitespace( text, cursor, end );
		if ( cursor < end && text[cursor] == ',' ) {
			++cursor;
		}
	}
	if ( open == std::string::npos || close == std::string::npos ) {
		return false;
	}
	JsonStringMember( text, "library_path", open, close, library );
	if ( !JsonStringMember( text, "name", open, close, name ) || name.empty() ) {
		name = PathFileName( library );
	}
	return !library.empty();
}

// The files the Linux loader reads for the active runtime, in its order:
// each directory in $XDG_CONFIG_HOME (or ~/.config), $XDG_CONFIG_DIRS (or
// /etc/xdg) and /etc, checking the architecture's own name before the generic
// one in each directory. Unset or empty variables take their defaults.
inline std::vector<std::string> ActiveRuntimeCandidates( const char *xdgConfigHome, const char *home, const char *xdgConfigDirs,
	const char *arch ) {
	std::vector<std::string> directories;
	if ( xdgConfigHome != nullptr && xdgConfigHome[0] != '\0' ) {
		directories.push_back( xdgConfigHome );
	} else if ( home != nullptr && home[0] != '\0' ) {
		directories.push_back( std::string( home ) + "/.config" );
	}
	const std::string dirs = xdgConfigDirs != nullptr && xdgConfigDirs[0] != '\0' ? xdgConfigDirs : "/etc/xdg";
	for ( size_t start = 0; start <= dirs.size(); ) {
		const size_t colon = dirs.find( ':', start );
		const std::string entry = dirs.substr( start, colon == std::string::npos ? std::string::npos : colon - start );
		if ( !entry.empty() ) {
			directories.push_back( entry );
		}
		if ( colon == std::string::npos ) {
			break;
		}
		start = colon + 1;
	}
	directories.push_back( "/etc" );
	std::vector<std::string> names;
	if ( arch != nullptr && arch[0] != '\0' ) {
		names.push_back( std::string( "active_runtime." ) + arch + ".json" );
	}
	names.push_back( "active_runtime.json" );
	std::vector<std::string> candidates;
	for ( std::string directory : directories ) {
		while ( directory.size() > 1 && directory.back() == '/' ) {
			directory.pop_back();
		}
		for ( const std::string &fileName : names ) {
			candidates.push_back( directory + "/openxr/1/" + fileName );
		}
	}
	return candidates;
}

// The probe itself: environment, registry and manifest reads only.
RuntimeProbe ProbeRuntime( void );

} // namespace xr
} // namespace openq4

#endif /* !__OPENXRRUNTIMEPROBE_H__ */
