// openQ4 additions to the SDK game sources; see src/game/LICENSE.
//
// Engine-side per-scene direction table for campaign cinematics (REN-13).
// Keyed by map name, camera entity name, and optional cut/frame bounds so the
// game directs lens choices, held subjects, rack focuses, and title-card
// exclusions without modifying stock Quake 4 map scripts or savegames.

#ifndef __GAME_CINEMATIC_DEPTH_OF_FIELD_TABLE_H__
#define __GAME_CINEMATIC_DEPTH_OF_FIELD_TABLE_H__

#include <cctype>
#include <cstring>

#include "CinematicDepthOfFieldCore.h"

struct cinematicDofRule_t {
	const char *label;				// diagnostic identifier for cinematicDofStatus
	const char *mapName;			// stripped map stem (e.g. "airdefense1"), or "*"
	const char *cameraName;			// camera entity name, or "*"
	int			cutIndex;			// -1 = any cut
	int			frameMin;			// -1 = no lower bound
	int			frameMax;			// -1 = no upper bound
	bool		disableDof;			// true = disable lens (e.g. 2D title cards over space)
	const char *focusEntity;		// optional held subject entity name
	const char *rackToEntity;		// optional end-of-rack subject entity name across [frameMin, frameMax]
	float		focusDistanceStart;	// >0 explicit distance (or rack start)
	float		focusDistanceEnd;	// >0 explicit rack end across [frameMin, frameMax]
	float		fStop;				// >0 overrides aperture
	float		focalLength;		// >0 overrides focal length in mm (0 = from camera FOV)
	float		focusRange;			// >=0 overrides sharp band (-1 = adaptive)
	float		maxBlur;			// >0 overrides max blur at 1080p
	float		pullRate;			// >0 overrides pull rate (/s)
};

inline bool CinematicDofTable_StrEqI( const char *a, const char *b ) {
	if ( a == NULL || b == NULL ) {
		return false;
	}
	while ( *a != '\0' && *b != '\0' ) {
		if ( std::tolower( static_cast<unsigned char>( *a ) ) !=
			 std::tolower( static_cast<unsigned char>( *b ) ) ) {
			return false;
		}
		++a;
		++b;
	}
	return *a == '\0' && *b == '\0';
}

inline bool CinematicDofTable_MatchWildcard( const char *pattern, const char *value ) {
	if ( pattern == NULL || pattern[ 0 ] == '\0' || ( pattern[ 0 ] == '*' && pattern[ 1 ] == '\0' ) ) {
		return true;
	}
	return CinematicDofTable_StrEqI( pattern, value );
}

// Per-scene direction entries across the Quake 4 campaign and The Awakening.
// Rules with tighter specificity (exact cut + frame bounds) win over broader
// camera-level rules automatically in CinematicDofTable_FindRule.
inline const cinematicDofRule_t *CinematicDofTable_Entries( int &outCount ) {
	static const cinematicDofRule_t rules[] = {
		// --- airdefense1: opening space & Rhino Squad dropship intro ---
		// Opening starfield before the mutilated soldier enters: hold focus deep on space.
		{ "airdefense1_intro_space_start", "airdefense1", "cin_camera_intro_cin_1", 0, 0, 54,
		  false, NULL, NULL, 8000.0f, 0.0f, 2.8f, 0.0f, 32.0f, 4.0f, 12.0f },
		// Mutilated soldier drifts in from the left edge: rack focus smoothly from space onto him.
		{ "airdefense1_intro_soldier_rack", "airdefense1", "cin_camera_intro_cin_1", 0, 55, 165,
		  false, NULL, "ad_intro_parts_1", 8000.0f, 0.0f, 2.4f, 0.0f, 20.0f, 4.0f, 12.0f },
		// Mutilated soldier close-up & reveal: hold focus on him with a minor out-of-focus on space.
		{ "airdefense1_intro_soldier", "airdefense1", "cin_camera_intro_cin_1", 0, 166, 560,
		  false, "ad_intro_parts_1", NULL, 120.0f, 0.0f, 2.4f, 0.0f, 20.0f, 4.0f, 10.0f },
		// Drifting debris & credits over space: keep foreground drift sharp and space subtly out of focus.
		// (2D corporate/title logos draw on cinematicHud after 3D DoF, so they remain razor sharp.)
		{ "airdefense1_intro_space_drift", "airdefense1", "cin_camera_intro_cin_1", 0, 561, 1107,
		  false, "ad_intro_parts_1", NULL, 160.0f, 0.0f, 1.6f, 0.0f, 60.0f, 4.0f, 6.0f },
		// Motherships warp-in & flyby toward Stroggos: keep the hero destroyers in focus start to end.
		{ "airdefense1_intro_motherships", "airdefense1", "cin_camera_intro_cin_1", 0, 1108, 1569,
		  false, "env_destroyer_1", NULL, 220.0f, 0.0f, 2.6f, 0.0f, 110.0f, 7.0f, 12.0f },
		// Hangar & dropship interior: keep dramatic 35mm cinema aperture on Rhino Squad dialogue.
		{ "airdefense1_intro_dropship", "airdefense1", "cin_camera_intro_cin_1", -1, 1570, 3117,
		  false, NULL, NULL, 0.0f, 0.0f, 1.9f, 0.0f, -1.0f, 16.0f, 0.0f },
		// Dropship chased by missile into Stroggos atmosphere: hold focus on the chased dropship until scene end.
		{ "airdefense1_intro_chase", "airdefense1", "cin_camera_intro_cin_1", -1, 3118, 3460,
		  false, "env_dropship_mini_b_1", NULL, 200.0f, 0.0f, 1.8f, 0.0f, 28.0f, 12.0f, 18.0f },
		// Crash wakeup: Kane opening his eyes under the medic tending him.
		{ "airdefense1_crash_wakeup", "airdefense1", "cin_opening", -1, -1, -1,
		  false, "char_marine_wounded_medic", NULL, 0.0f, 0.0f, 1.9f, 40.0f, 12.0f, 14.0f, 6.0f },

		// --- mcc_1 & mcc_2: USS Hannibal briefings ---
		{ "mcc1_briefing", "mcc_1", "cin_camera_mcc1_briefing_1", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.0f, 0.0f, -1.0f, 15.0f, 5.5f },
		{ "mcc2_briefing", "mcc_2", "cin_camera_mcc2_briefing", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.0f, 0.0f, -1.0f, 15.0f, 5.5f },

		// --- hangar1: Strogg Gunner reveal ---
		{ "hangar1_gunner_intro", "hangar1", "cin_gunner_intro_cam", -1, -1, -1,
		  false, "first_gunner", NULL, 0.0f, 0.0f, 1.8f, 48.0f, 16.0f, 18.0f, 10.0f },

		// --- convoy2b: Harvester reveal ---
		{ "convoy2b_harvester", "convoy2b", "cin_cam", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.6f, 0.0f, 32.0f, 12.0f, 8.0f },

		// --- hub2: Makron capture & ambush ---
		{ "hub2_makron_capture", "hub2", "cin_hub2cam_1", -1, -1, -1,
		  false, "cinematic_makron", NULL, 0.0f, 0.0f, 1.9f, 45.0f, 20.0f, 16.0f, 10.0f },
		{ "hub2_secondary", "hub2", "cin_hub2cam2", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.2f, 0.0f, -1.0f, 14.0f, 0.0f },

		// --- medlabs: Anderson & Voss transformation cinematics ---
		{ "medlabs_voss", "medlabs", "cin_cam", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 1.8f, 0.0f, -1.0f, 17.0f, 6.0f },
		{ "medlabs_anderson", "medlabs", "cin_med_anderson", -1, -1, -1,
		  false, "adeath_anderson_1", NULL, 0.0f, 0.0f, 1.8f, 42.0f, 12.0f, 16.0f, 7.0f },

		// --- dispersal: Tactical Strogg intro (rack from Kane to Tactical Transfer) ---
		{ "dispersal_tactical_rack", "dispersal", "cin_camera_tactical_intro_1", 0, 120, 260,
		  false, "dispersal_stroggified_kane_1", "dispersal_tactical_transfer_1", 0.0f, 0.0f, 2.0f, 42.0f, 16.0f, 16.0f, 12.0f },
		{ "dispersal_tactical_intro", "dispersal", "cin_camera_tactical_intro_1", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.0f, 0.0f, -1.0f, 16.0f, 6.0f },

		// --- recomp: Light Tank cinematic ---
		{ "recomp_lighttank", "recomp", "cin_recomp_cam_1", -1, -1, -1,
		  false, "lighttank_cin", NULL, 0.0f, 0.0f, 2.2f, 0.0f, 26.0f, 14.0f, 9.0f },

		// --- putra: Strogg breach & explosion ---
		{ "putra_doorsmash", "putra", "cin_putra_doorsmash_cam_1", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.2f, 0.0f, -1.0f, 14.0f, 8.0f },
		{ "putra_explode", "putra", "cin_putra_explode_cam_1", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.8f, 0.0f, 28.0f, 11.0f, 8.0f },

		// --- waste: Stroggified Voss (Boss Buddy) reveal ---
		{ "waste_bossbuddy", "waste", "cin_waste_bb_cam_1", -1, -1, -1,
		  false, "monster_bossbuddy_1", NULL, 0.0f, 0.0f, 1.8f, 46.0f, 22.0f, 18.0f, 10.0f },

		// --- storage2: Iron Maiden casket reveal ---
		{ "storage2_iron_maiden", "storage2", "cin_camera_iron_maiden_1", -1, -1, -1,
		  false, "tsd_maiden", NULL, 0.0f, 0.0f, 1.8f, 46.0f, 16.0f, 18.0f, 9.0f },

		// --- core2: Campaign outro ---
		{ "core2_outro_1", "core2", "cam_gameEnd_1", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.2f, 0.0f, -1.0f, 14.0f, 0.0f },
		{ "core2_outro_2", "core2", "cam_gameEnd_2", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.4f, 0.0f, -1.0f, 12.0f, 0.0f },
		{ "core2_outro_alt", "core2", "cin_camera2_outro_cin_1", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.4f, 0.0f, -1.0f, 12.0f, 0.0f },

		// --- Awakening M01: Dropship cabin sequence ---
		{ "awakening_m01_cam1", "m01_stranarus_trench1", "intro_unit1_seq_6_cam_1", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.2f, 0.0f, -1.0f, 14.0f, 0.0f },
		{ "awakening_m01_markswell", "m01_stranarus_trench1", "intro_unit1_seq_6_cam_2", -1, -1, -1,
		  false, "intro_unit1_seq_6_markswell", NULL, 0.0f, 0.0f, 1.9f, 40.0f, 12.0f, 16.0f, 8.0f },
		{ "awakening_m01_atkins", "m01_stranarus_trench1", "intro_unit1_seq_6_cam_3", -1, -1, -1,
		  false, "intro_unit1_seq_6_atkins", NULL, 0.0f, 0.0f, 1.9f, 42.0f, 12.0f, 16.0f, 8.0f },
		{ "awakening_m01_breach", "m01_stranarus_trench1", "intro_unit1_seq_6_cam_5", -1, -1, -1,
		  false, NULL, NULL, 0.0f, 0.0f, 2.2f, 0.0f, 16.0f, 14.0f, 8.0f },
	};
	outCount = static_cast<int>( sizeof( rules ) / sizeof( rules[ 0 ] ) );
	return rules;
}

inline int CinematicDofTable_RuleSpecificity( const cinematicDofRule_t &r ) {
	int score = 0;
	if ( r.mapName != NULL && r.mapName[ 0 ] != '*' ) score += 100;
	if ( r.cameraName != NULL && r.cameraName[ 0 ] != '*' ) score += 50;
	if ( r.cutIndex >= 0 ) score += 20;
	if ( r.frameMin >= 0 || r.frameMax >= 0 ) score += 10;
	return score;
}

inline const cinematicDofRule_t *CinematicDofTable_FindRule( const char *mapName, const char *cameraName,
		int cutIndex, int animFrame ) {
	int count = 0;
	const cinematicDofRule_t *rules = CinematicDofTable_Entries( count );
	const cinematicDofRule_t *best = NULL;
	int bestSpec = -1;
	for ( int i = 0; i < count; ++i ) {
		const cinematicDofRule_t &r = rules[ i ];
		if ( !CinematicDofTable_MatchWildcard( r.mapName, mapName ) ) {
			continue;
		}
		if ( !CinematicDofTable_MatchWildcard( r.cameraName, cameraName ) ) {
			continue;
		}
		if ( r.cutIndex >= 0 && r.cutIndex != cutIndex ) {
			continue;
		}
		if ( r.frameMin >= 0 && ( animFrame < 0 || animFrame < r.frameMin ) ) {
			continue;
		}
		if ( r.frameMax >= 0 && ( animFrame < 0 || animFrame > r.frameMax ) ) {
			continue;
		}
		const int spec = CinematicDofTable_RuleSpecificity( r );
		if ( spec > bestSpec ) {
			bestSpec = spec;
			best = &r;
		}
	}
	return best;
}

// Compute eased rack-focus interpolation factor across [frameMin, frameMax].
inline float CinematicDofTable_RackProgress( const cinematicDofRule_t &r, int animFrame ) {
	if ( r.frameMin < 0 || r.frameMax <= r.frameMin || animFrame < 0 ) {
		return 0.0f;
	}
	const float u = static_cast<float>( animFrame - r.frameMin ) / static_cast<float>( r.frameMax - r.frameMin );
	return CinematicDofCore_Ease( u );
}

// Builds a cinematicDofOverride_t from a matched direction rule and caller-resolved
// entity distances (<= 0 when an entity is absent or behind the camera).
inline cinematicDofOverride_t CinematicDofTable_BuildOverride( const cinematicDofRule_t &r, int animFrame,
		int primaryEntityId, float primaryDist, float rackEndDist ) {
	cinematicDofOverride_t ov;
	ov.active = true;
	ov.disableDof = r.disableDof;
	if ( r.disableDof ) {
		return ov;
	}

	const float rackT = CinematicDofTable_RackProgress( r, animFrame );

	if ( r.focusEntity != NULL && r.rackToEntity != NULL && primaryDist >= 8.0f && rackEndDist >= 8.0f ) {
		ov.hasFocusDistance = true;
		ov.focusDistance = CinematicDofCore_LogLerp( primaryDist, rackEndDist, rackT );
	} else if ( r.focusDistanceStart > 0.0f && r.rackToEntity != NULL && rackEndDist >= 8.0f ) {
		ov.hasFocusDistance = true;
		ov.focusDistance = CinematicDofCore_LogLerp( r.focusDistanceStart, rackEndDist, rackT );
	} else if ( r.focusEntity != NULL && primaryEntityId != CIN_DOF_NO_ENTITY && primaryDist >= 8.0f ) {
		ov.hasFocusEntity = true;
		ov.focusEntityId = primaryEntityId;
		ov.hasFocusDistance = true;
		ov.focusDistance = primaryDist;
	} else if ( r.focusDistanceStart > 0.0f ) {
		ov.hasFocusDistance = true;
		ov.focusDistance = r.focusDistanceEnd > 0.0f
			? CinematicDofCore_LogLerp( r.focusDistanceStart, r.focusDistanceEnd, rackT )
			: r.focusDistanceStart;
	}

	if ( r.fStop > 0.0f ) {
		ov.hasFStop = true;
		ov.fStop = r.fStop;
	}
	if ( r.focalLength > 0.0f ) {
		ov.hasFocalLength = true;
		ov.focalLength = r.focalLength;
	}
	if ( r.focusRange >= 0.0f ) {
		ov.hasFocusRange = true;
		ov.focusRange = r.focusRange;
	}
	if ( r.maxBlur > 0.0f ) {
		ov.hasMaxBlur = true;
		ov.maxBlur = r.maxBlur;
	}
	if ( r.pullRate > 0.0f ) {
		ov.pullRate = r.pullRate;
	}
	return ov;
}

#endif /* !__GAME_CINEMATIC_DEPTH_OF_FIELD_TABLE_H__ */
