// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

/*
===============================================================================

	Portable Apple mobile (iOS / iPadOS / visionOS) shell policy core.

	Header-only C++17/20 helpers shared by mobile/apple/shell/ and native unit
	tests on desktop/CI so URL parsing, retail 1.4.2 asset classification,
	Jetsam memory budgeting, data-only mod validation, and mvk.env filtering
	are verified without requiring Apple hardware.

===============================================================================
*/

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace openq4::apple {

// ---------------------------------------------------------------------------
// 1. Jetsam process-memory VRAM budget
// ---------------------------------------------------------------------------
inline int ComputeJetsamBudgetMB( std::uint64_t availableBytes ) noexcept {
	if ( availableBytes == 0 ) {
		return 512;
	}
	const std::uint64_t budgetMB = ( availableBytes / ( 1024ULL * 1024ULL ) ) / 3ULL;
	if ( budgetMB == 0 ) {
		return 1;
	}
	if ( budgetMB > static_cast<std::uint64_t>( INT_MAX ) ) {
		return INT_MAX;
	}
	return static_cast<int>( budgetMB );
}

// ---------------------------------------------------------------------------
// 2. mvk.env allowlist (MoltenVK and OpenAL Soft pre-main overrides only)
// ---------------------------------------------------------------------------
inline bool IsAllowedMvkEnvKey( std::string_view key ) noexcept {
	if ( key.empty() || key.size() > 96 ) {
		return false;
	}
	const bool hasPrefix =
		( key.size() > 11 && key.substr( 0, 11 ) == "MVK_CONFIG_" ) ||
		( key.size() > 7 && key.substr( 0, 7 ) == "ALSOFT_" );
	if ( !hasPrefix ) {
		return false;
	}
	for ( char ch : key ) {
		const unsigned char uc = static_cast<unsigned char>( ch );
		if ( !( std::isalnum( uc ) || ch == '_' ) ) {
			return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// 3. Retail Quake 4 1.4.2 q4base asset inventory classifier
// ---------------------------------------------------------------------------
enum class RetailAssetState {
	Empty,
	Unpatched10,
	Incomplete,
	CaseCollision,
	Ready,
};

struct RetailAssetReport {
	RetailAssetState			state = RetailAssetState::Empty;
	int							foundOfficialPaks = 0;
	int							requiredOfficialPaks = 22;
	bool						hasLanguageZpak = false;
	std::vector<std::string>	missingPaks;
	std::vector<std::string>	collidingNames;
};

inline std::string ToLowerAscii( std::string_view input ) {
	std::string out;
	out.reserve( input.size() );
	for ( char ch : input ) {
		out.push_back( static_cast<char>( std::tolower( static_cast<unsigned char>( ch ) ) ) );
	}
	return out;
}

inline RetailAssetReport ClassifyRetailQ4BaseFiles( const std::vector<std::string> &fileNames ) {
	RetailAssetReport report;
	if ( fileNames.empty() ) {
		report.state = RetailAssetState::Empty;
		return report;
	}

	std::set<std::string> lowerNames;
	std::set<std::string> collisionSet;
	for ( const std::string &raw : fileNames ) {
		if ( raw.empty() ) {
			continue;
		}
		const std::string lower = ToLowerAscii( raw );
		if ( !lowerNames.insert( lower ).second ) {
			collisionSet.insert( lower );
		}
		if ( lower.size() > 9 && lower.substr( 0, 5 ) == "zpak_" &&
			 lower.substr( lower.size() - 4 ) == ".pk4" ) {
			report.hasLanguageZpak = true;
		}
	}

	if ( !collisionSet.empty() ) {
		report.collidingNames.assign( collisionSet.begin(), collisionSet.end() );
	}

	int basePaks1To12 = 0;
	int patchPaks13To22 = 0;
	for ( int i = 1; i <= 22; ++i ) {
		char buf[16];
		std::snprintf( buf, sizeof( buf ), "pak%03d.pk4", i );
		const std::string pak( buf );
		if ( lowerNames.count( pak ) != 0 ) {
			++report.foundOfficialPaks;
			if ( i <= 12 ) {
				++basePaks1To12;
			} else {
				++patchPaks13To22;
			}
		} else {
			report.missingPaks.push_back( pak );
		}
	}

	if ( !report.collidingNames.empty() ) {
		report.state = RetailAssetState::CaseCollision;
	} else if ( report.foundOfficialPaks == 0 && !report.hasLanguageZpak ) {
		report.state = RetailAssetState::Empty;
	} else if ( report.foundOfficialPaks == 22 ) {
		report.state = RetailAssetState::Ready;
	} else if ( basePaks1To12 == 12 && patchPaks13To22 == 0 ) {
		report.state = RetailAssetState::Unpatched10;
	} else {
		report.state = RetailAssetState::Incomplete;
	}
	return report;
}

// ---------------------------------------------------------------------------
// 4. Data-only mod directory validator (iOS/visionOS forbids unsigned code)
// ---------------------------------------------------------------------------
enum class ModValidationResult {
	Valid,
	ReservedName,
	InvalidName,
	ContainsNativeCode,
	NoPakFiles,
};

inline bool IsReservedModDirectoryName( std::string_view name ) {
	const std::string lower = ToLowerAscii( name );
	static constexpr std::array<std::string_view, 10> kReserved = {
		"q4base", "baseoq4", "q4xbase", "logs", "savegames",
		"screenshots", "demos", "cache", ".", "..",
	};
	for ( std::string_view r : kReserved ) {
		if ( lower == r ) {
			return true;
		}
	}
	return false;
}

inline bool IsValidSingleSegmentName( std::string_view name, std::size_t maxLen = 48 ) noexcept {
	if ( name.empty() || name.size() > maxLen || name[0] == '.' ) {
		return false;
	}
	for ( char ch : name ) {
		const unsigned char uc = static_cast<unsigned char>( ch );
		if ( !( std::isalnum( uc ) || ch == '_' || ch == '-' ) ) {
			return false;
		}
	}
	return true;
}

inline bool HasNativeCodeExtension( std::string_view fileName ) {
	const std::string lower = ToLowerAscii( fileName );
	static constexpr std::array<std::string_view, 6> kNativeExts = {
		".dll", ".so", ".dylib", ".framework", ".bundle", ".exe",
	};
	for ( std::string_view ext : kNativeExts ) {
		if ( lower.size() > ext.size() &&
			 lower.compare( lower.size() - ext.size(), ext.size(), ext ) == 0 ) {
			return true;
		}
	}
	return false;
}

inline ModValidationResult ValidateDataOnlyModDirectory(
	std::string_view dirName,
	const std::vector<std::string> &entries ) {
	if ( IsReservedModDirectoryName( dirName ) ) {
		return ModValidationResult::ReservedName;
	}
	if ( !IsValidSingleSegmentName( dirName ) ) {
		return ModValidationResult::InvalidName;
	}
	bool hasPk4 = false;
	for ( const std::string &entry : entries ) {
		if ( HasNativeCodeExtension( entry ) ) {
			return ModValidationResult::ContainsNativeCode;
		}
		const std::string lower = ToLowerAscii( entry );
		if ( lower.size() > 4 && lower.compare( lower.size() - 4, 4, ".pk4" ) == 0 ) {
			hasPk4 = true;
		}
	}
	return hasPk4 ? ModValidationResult::Valid : ModValidationResult::NoPakFiles;
}

// ---------------------------------------------------------------------------
// 5. openq4:// deep-link parser & injection-safe allowlist
// ---------------------------------------------------------------------------
enum class DeepLinkKind {
	Invalid,
	OpenApp,
	ContinueGame,
	LoadMap,
	ConnectServer,
	SelectMod,
};

struct DeepLinkAction {
	DeepLinkKind	kind = DeepLinkKind::Invalid;
	std::string		argument;
};

inline bool PercentDecodeBounded( std::string_view raw, std::string &out, std::size_t maxLen ) {
	out.clear();
	out.reserve( raw.size() );
	for ( std::size_t i = 0; i < raw.size(); ++i ) {
		char ch = raw[i];
		if ( ch == '%' ) {
			if ( i + 2 >= raw.size() ) {
				return false;
			}
			auto hex = []( char c ) -> int {
				if ( c >= '0' && c <= '9' ) return c - '0';
				if ( c >= 'a' && c <= 'f' ) return 10 + ( c - 'a' );
				if ( c >= 'A' && c <= 'F' ) return 10 + ( c - 'A' );
				return -1;
			};
			const int hi = hex( raw[i + 1] );
			const int lo = hex( raw[i + 2] );
			if ( hi < 0 || lo < 0 ) {
				return false;
			}
			ch = static_cast<char>( ( hi << 4 ) | lo );
			i += 2;
		}
		const unsigned char uc = static_cast<unsigned char>( ch );
		if ( uc < 0x20 || uc == 0x7F ) {
			return false;
		}
		if ( out.size() >= maxLen ) {
			return false;
		}
		out.push_back( ch );
	}
	return true;
}

inline bool IsSafeMapArgument( std::string_view arg ) noexcept {
	if ( arg.empty() || arg.size() > 64 || arg.front() == '/' || arg.back() == '/' ) {
		return false;
	}
	if ( arg.find( ".." ) != std::string_view::npos || arg.find( "//" ) != std::string_view::npos ) {
		return false;
	}
	for ( char ch : arg ) {
		const unsigned char uc = static_cast<unsigned char>( ch );
		if ( !( std::isalnum( uc ) || ch == '_' || ch == '-' || ch == '/' || ch == '.' ) ) {
			return false;
		}
	}
	return true;
}

inline bool IsSafeConnectTarget( std::string_view target ) noexcept {
	if ( target.empty() || target.size() > 128 ) {
		return false;
	}
	std::string_view host = target;
	std::string_view portStr;
	if ( target.front() == '[' ) {
		const std::size_t closeBracket = target.find( ']' );
		if ( closeBracket == std::string_view::npos || closeBracket <= 1 ) {
			return false;
		}
		host = target.substr( 1, closeBracket - 1 );
		if ( closeBracket + 1 < target.size() ) {
			if ( target[closeBracket + 1] != ':' ) {
				return false;
			}
			portStr = target.substr( closeBracket + 2 );
		}
		for ( char ch : host ) {
			const unsigned char uc = static_cast<unsigned char>( ch );
			if ( !( std::isxdigit( uc ) || ch == ':' || ch == '.' ) ) {
				return false;
			}
		}
	} else {
		const std::size_t colon = target.rfind( ':' );
		if ( colon != std::string_view::npos ) {
			host = target.substr( 0, colon );
			portStr = target.substr( colon + 1 );
		}
		if ( host.empty() || host.front() == '.' || host.back() == '.' ) {
			return false;
		}
		for ( char ch : host ) {
			const unsigned char uc = static_cast<unsigned char>( ch );
			if ( !( std::isalnum( uc ) || ch == '.' || ch == '-' ) ) {
				return false;
			}
		}
	}

	if ( !portStr.empty() ) {
		if ( portStr.size() > 5 ) {
			return false;
		}
		int port = 0;
		for ( char ch : portStr ) {
			if ( ch < '0' || ch > '9' ) {
				return false;
			}
			port = port * 10 + ( ch - '0' );
		}
		if ( port < 1 || port > 65535 ) {
			return false;
		}
	}
	return true;
}

inline DeepLinkAction ParseDeepLinkURL( std::string_view url ) {
	DeepLinkAction action;
	constexpr std::string_view kPrefix = "openq4://";
	if ( url.size() < kPrefix.size() || url.size() > 256 ) {
		return action;
	}
	if ( ToLowerAscii( url.substr( 0, kPrefix.size() ) ) != kPrefix ) {
		return action;
	}

	std::string_view rest = url.substr( kPrefix.size() );
	// Strip query or fragment — deep links carry only structured path segments.
	const std::size_t cutoff = rest.find_first_of( "?#" );
	if ( cutoff != std::string_view::npos ) {
		rest = rest.substr( 0, cutoff );
	}
	while ( !rest.empty() && rest.back() == '/' ) {
		rest.remove_suffix( 1 );
	}
	if ( rest.empty() ) {
		action.kind = DeepLinkKind::OpenApp;
		return action;
	}

	const std::size_t slash = rest.find( '/' );
	const std::string verb = ToLowerAscii( slash == std::string_view::npos ? rest : rest.substr( 0, slash ) );
	const std::string_view rawArg = ( slash == std::string_view::npos ) ? std::string_view{} : rest.substr( slash + 1 );

	if ( verb == "continue" && rawArg.empty() ) {
		action.kind = DeepLinkKind::ContinueGame;
		return action;
	}
	if ( verb == "map" ) {
		std::string decoded;
		if ( PercentDecodeBounded( rawArg, decoded, 64 ) && IsSafeMapArgument( decoded ) ) {
			action.kind = DeepLinkKind::LoadMap;
			action.argument = decoded;
		}
		return action;
	}
	if ( verb == "connect" ) {
		std::string decoded;
		if ( PercentDecodeBounded( rawArg, decoded, 128 ) && IsSafeConnectTarget( decoded ) ) {
			action.kind = DeepLinkKind::ConnectServer;
			action.argument = decoded;
		}
		return action;
	}
	if ( verb == "mod" ) {
		std::string decoded;
		if ( PercentDecodeBounded( rawArg, decoded, 48 ) &&
			 !IsReservedModDirectoryName( decoded ) &&
			 IsValidSingleSegmentName( decoded ) ) {
			action.kind = DeepLinkKind::SelectMod;
			action.argument = decoded;
		}
		return action;
	}
	return action;
}

} // namespace openq4::apple
