/*
===========================================================================

openQ4 VR vs. flatscreen sparse configuration profile policy.
Copyright (C) 2026 DarkMatter Productions

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

===========================================================================
*/

#ifndef __VR_CONFIG_PROFILE_POLICY_H__
#define __VR_CONFIG_PROFILE_POLICY_H__

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace openq4 {
namespace vr_profile {

inline constexpr const char *kVRConfigFilename = "openQ4_vr.cfg";
inline constexpr const char *kVRAutoexecFilename = "autoexec_vr.cfg";

inline char ASCIILower( const char c ) noexcept {
	return ( c >= 'A' && c <= 'Z' ) ? static_cast<char>( c + ( 'a' - 'A' ) ) : c;
}

inline bool EqualIgnoreCase( std::string_view a, std::string_view b ) noexcept {
	if ( a.size() != b.size() ) {
		return false;
	}
	for ( size_t i = 0; i < a.size(); ++i ) {
		if ( ASCIILower( a[i] ) != ASCIILower( b[i] ) ) {
			return false;
		}
	}
	return true;
}

// Curated VR-scoped archived CVars stored in openQ4_vr.cfg when
// vr_separateConfig is enabled. Every performance preset target is included
// alongside renderer/display, audio output, and VR comfort/HUD settings so
// flatscreen Ultra/RT/monitor settings and VR headset settings never overwrite
// each other. Shared identity, language, storage, network, and vr_* settings
// intentionally stay in openQ4Config.cfg.
inline constexpr std::array<const char *, 84> kVRScopedCVars = {{
	// Performance preset targets (kept in sync with PerformancePreset.cpp)
	"com_performancePreset",
	"com_machineSpec",
	"r_rendererBenchmarkPreset",
	"r_multiSamples",
	"r_postAA",
	"com_maxfps",
	"image_anisotropy",
	"image_usePrecompressedTextures",
	"image_downSize",
	"image_downSizeLimit",
	"image_downSizeSpecular",
	"image_downSizeBump",
	"image_downSizeSpecularLimit",
	"image_downSizeBumpLimit",
	"image_ignoreHighQuality",
	"image_writeGeneratedImages",
	"s_maxSoundsPerShader",
	"r_useShadowMap",
	"r_shadowMapSize",
	"r_shadowMapMaxUpdatesPerView",
	"r_bloom",
	"r_ssao",
	"r_hdrToneMap",
	"r_motionBlur",
	"r_crt",
	"r_useLightGrid",
	"r_rendererUploadMegs",
	"r_rendererUploadFrameBuffers",
	"s_numberOfSpeakers",
	"s_useEAXReverb",
	"s_maxEmitterChannels",
	"r_shadowMapPointSize",
	"r_shadowMapFilterTaps",
	"r_shadowMapPointFilterTaps",
	"r_shadowMapFilterMode",
	"r_shadowMapPointFilterMode",
	"r_shadowMapAtlasSize",
	"r_ssaoSamples",
	"r_bloomMipCount",
	"r_motionBlurSamples",
	"r_shadowMapPointLights",
	"r_hdrSceneTarget",
	"r_shadows",
	"r_skipBump",
	"r_skipSpecular",
	"r_skipSky",
	"image_picmip",
	"r_shadowMapCSM",
	"r_shadowMapCascadeCount",
	"r_shadowMapProjectedCSM",
	"r_shadowMapCascadeStabilize",
	"r_motionBlurObjectVectors",
	"r_shadowMapHashedAlpha",
	"r_shadowMapTranslucentReceivers",
	"r_depthOfField",
	// Renderer & display selection / quality overrides
	"r_renderApi",
	"r_renderDevice",
	"r_renderer",
	"r_rayTracing",
	"r_ssaoMethod",
	"r_temporalAA",
	"r_enhancedMaterials",
	"r_softParticles",
	"r_screenFraction",
	"r_lightDetailLevel",
	"r_swapInterval",
	"r_hdrOutput",
	"r_stereo3D",
	// Audio output device & desktop/headset spatialization
	"s_deviceName",
	"s_openALHRTF",
	// Comfort, gameplay feel & presentation
	"g_screenShake",
	"ui_cinematicShake",
	"g_viewKick",
	"g_weaponMuzzleKick",
	"ui_autoSwitch",
	"ui_autoReload",
	"in_toggleCrouch",
	"in_alwaysRun",
	"g_crosshairCustom",
	"g_crosshairSize",
	"g_crosshairColor",
	"ui_hudLayout",
	"ui_hudScale",
	"ui_hudOpacity"
}};

struct FirstTimeVRDefault {
	const char *name;
	const char *value;
};

// Safe first-time VR comfort and compatibility overrides applied only when no
// openQ4_vr.cfg exists yet (and never overriding explicit CLI +set values).
inline constexpr std::array<FirstTimeVRDefault, 8> kFirstTimeVRDefaults = {{
	{ "g_screenShake", "0" },
	{ "ui_cinematicShake", "0" },
	{ "g_viewKick", "0" },
	{ "r_crt", "0" },
	{ "r_stereo3D", "0" },
	{ "r_motionBlur", "0" },
	{ "r_rayTracing", "0" },
	{ "r_hdrOutput", "0" }
}};

inline bool IsVRScopedCVar( std::string_view name ) noexcept {
	if ( name.empty() ) {
		return false;
	}
	for ( const char *entry : kVRScopedCVars ) {
		if ( EqualIgnoreCase( name, entry ) ) {
			return true;
		}
	}
	return false;
}

// VR motion controller actions map onto JOY1..JOY32 binds; keeping those in
// openQ4_vr.cfg prevents VR controller edits from overwriting flatscreen
// gamepad bindings (and vice versa).
inline bool ParseVRScopedJoyNumber( std::string_view keyName, int &outJoyIndex ) noexcept {
	if ( keyName.size() < 4 || keyName.size() > 5 ) {
		return false;
	}
	if ( ASCIILower( keyName[0] ) != 'j' ||
		 ASCIILower( keyName[1] ) != 'o' ||
		 ASCIILower( keyName[2] ) != 'y' ) {
		return false;
	}
	if ( keyName[3] < '1' || keyName[3] > '9' ) {
		return false;
	}
	int number = keyName[3] - '0';
	if ( keyName.size() == 5 ) {
		if ( keyName[4] < '0' || keyName[4] > '9' ) {
			return false;
		}
		number = number * 10 + ( keyName[4] - '0' );
	}
	if ( number < 1 || number > 32 ) {
		return false;
	}
	outJoyIndex = number;
	return true;
}

inline bool IsVRScopedKeyName( std::string_view keyName ) noexcept {
	int joyIndex = 0;
	return ParseVRScopedJoyNumber( keyName, joyIndex );
}

inline bool ContainsLineBreak( std::string_view value ) noexcept {
	for ( const char c : value ) {
		if ( c == '\r' || c == '\n' ) {
			return true;
		}
	}
	return false;
}

inline std::string SanitizeConfigQuotedValue( std::string_view value ) {
	std::string out;
	out.reserve( value.size() );
	for ( const char c : value ) {
		if ( c == '\r' || c == '\n' || c == '"' ) {
			continue;
		}
		out.push_back( c );
	}
	return out;
}

struct ParsedCVarEntry {
	std::string name;
	std::string value;
};

struct ParsedJoyBindEntry {
	int joyNumber; // 1..32
	std::string binding; // empty means explicitly unbound
};

struct ParsedVRConfig {
	std::vector<ParsedCVarEntry> cvars;
	std::vector<ParsedJoyBindEntry> joyBinds;
	size_t rejectedLines = 0;
};

inline bool ReadLineTokens( std::string_view line, std::vector<std::string> &tokens ) {
	tokens.clear();
	size_t pos = 0;
	const size_t n = line.size();
	while ( pos < n ) {
		while ( pos < n && ( line[pos] == ' ' || line[pos] == '\t' || line[pos] == '\r' ) ) {
			++pos;
		}
		if ( pos >= n ) {
			break;
		}
		if ( line[pos] == '/' && pos + 1 < n && line[pos + 1] == '/' ) {
			break;
		}
		if ( line[pos] == '"' ) {
			++pos;
			std::string tok;
			while ( pos < n && line[pos] != '"' ) {
				tok.push_back( line[pos++] );
			}
			if ( pos >= n || line[pos] != '"' ) {
				return false; // unterminated quote on line
			}
			++pos;
			tokens.push_back( std::move( tok ) );
		} else {
			const size_t start = pos;
			while ( pos < n && line[pos] != ' ' && line[pos] != '\t' && line[pos] != '\r' ) {
				if ( line[pos] == '/' && pos + 1 < n && line[pos + 1] == '/' ) {
					break;
				}
				++pos;
			}
			tokens.emplace_back( line.substr( start, pos - start ) );
		}
	}
	return true;
}

// Parses openQ4_vr.cfg strictly against the VR-scoped CVar and JOY1..JOY32
// allowlists. Arbitrary console commands and non-VR-scoped CVars are rejected.
inline ParsedVRConfig ParseVRConfigText( std::string_view text ) {
	ParsedVRConfig result;
	std::vector<std::string> tokens;
	size_t lineStart = 0;
	while ( lineStart <= text.size() ) {
		const size_t nl = text.find( '\n', lineStart );
		const std::string_view line = ( nl == std::string_view::npos )
			? text.substr( lineStart )
			: text.substr( lineStart, nl - lineStart );
		lineStart = ( nl == std::string_view::npos ) ? text.size() + 1 : nl + 1;

		if ( !ReadLineTokens( line, tokens ) ) {
			result.rejectedLines++;
			continue;
		}
		if ( tokens.empty() ) {
			continue;
		}
		const std::string_view cmd = tokens[0];
		if ( EqualIgnoreCase( cmd, "seta" ) || EqualIgnoreCase( cmd, "set" ) ) {
			if ( tokens.size() >= 3 && IsVRScopedCVar( tokens[1] ) && !ContainsLineBreak( tokens[2] ) ) {
				bool replaced = false;
				for ( ParsedCVarEntry &existing : result.cvars ) {
					if ( EqualIgnoreCase( existing.name, tokens[1] ) ) {
						existing.value = tokens[2];
						replaced = true;
						break;
					}
				}
				if ( !replaced ) {
					result.cvars.push_back( { tokens[1], tokens[2] } );
				}
			} else {
				result.rejectedLines++;
			}
			continue;
		}
		if ( EqualIgnoreCase( cmd, "bind" ) ) {
			int joyNum = 0;
			if ( tokens.size() >= 3 && ParseVRScopedJoyNumber( tokens[1], joyNum ) && !ContainsLineBreak( tokens[2] ) ) {
				bool replaced = false;
				for ( ParsedJoyBindEntry &existing : result.joyBinds ) {
					if ( existing.joyNumber == joyNum ) {
						existing.binding = tokens[2];
						replaced = true;
						break;
					}
				}
				if ( !replaced ) {
					result.joyBinds.push_back( { joyNum, tokens[2] } );
				}
			} else {
				result.rejectedLines++;
			}
			continue;
		}
		if ( EqualIgnoreCase( cmd, "unbind" ) ) {
			int joyNum = 0;
			if ( tokens.size() >= 2 && ParseVRScopedJoyNumber( tokens[1], joyNum ) ) {
				bool replaced = false;
				for ( ParsedJoyBindEntry &existing : result.joyBinds ) {
					if ( existing.joyNumber == joyNum ) {
						existing.binding.clear();
						replaced = true;
						break;
					}
				}
				if ( !replaced ) {
					result.joyBinds.push_back( { joyNum, std::string() } );
				}
			} else {
				result.rejectedLines++;
			}
			continue;
		}
		result.rejectedLines++;
	}
	return result;
}

// Peeks the last set/seta assignment for `key` from config text without
// executing commands. Used during early renderer boot to check openQ4_vr.cfg
// before openQ4Config.cfg when entering VR with vr_separateConfig enabled.
inline bool PeekSettingFromConfigText( std::string_view text, std::string_view key, std::string &outValue ) {
	if ( key.empty() ) {
		return false;
	}
	bool found = false;
	std::vector<std::string> tokens;
	size_t lineStart = 0;
	while ( lineStart <= text.size() ) {
		const size_t nl = text.find( '\n', lineStart );
		const std::string_view line = ( nl == std::string_view::npos )
			? text.substr( lineStart )
			: text.substr( lineStart, nl - lineStart );
		lineStart = ( nl == std::string_view::npos ) ? text.size() + 1 : nl + 1;

		if ( !ReadLineTokens( line, tokens ) || tokens.size() < 3 ) {
			continue;
		}
		if ( ( EqualIgnoreCase( tokens[0], "set" ) || EqualIgnoreCase( tokens[0], "seta" ) ) &&
			 EqualIgnoreCase( tokens[1], key ) ) {
			outValue = tokens[2];
			found = true;
		}
	}
	return found;
}

} // namespace vr_profile
} // namespace openq4

#endif /* !__VR_CONFIG_PROFILE_POLICY_H__ */
