// Copyright (C) 2026 DarkMatter Productions
//
// Native unit tests for engine-driven cinematic depth of field (REN-13).

#include <cmath>
#include <cstdio>

#include "src/game/gamesys/CinematicDepthOfFieldCore.h"
#include "src/game/gamesys/CinematicDepthOfFieldTable.h"

namespace {

int gFailures = 0;

void Check( bool cond, const char *desc ) {
	if ( !cond ) {
		std::fprintf( stderr, "FAIL: %s\n", desc );
		gFailures++;
	}
}

bool Near( float a, float b, float eps = 0.02f ) {
	return std::fabs( a - b ) <= eps;
}

cinematicDofCamera_t MakeCamera( float x, float y, float z, float fovX, int timeMsec, int entityId = 10, int cut = 0 ) {
	cinematicDofCamera_t c;
	c.origin = { x, y, z };
	c.forward = { 1.0f, 0.0f, 0.0f };
	c.left = { 0.0f, 1.0f, 0.0f };
	c.up = { 0.0f, 0.0f, 1.0f };
	c.fovX = fovX;
	c.fovY = fovX * 0.625f;
	c.cameraEntityId = entityId;
	c.cutIndex = cut;
	c.forcedCut = false;
	c.timeMsec = timeMsec;
	return c;
}

cinematicDofCandidate_t MakeActor( int id, float x, float y, float z, bool speaking = false, bool visible = true ) {
	cinematicDofCandidate_t cand;
	cand.entityId = id;
	cand.focusPoint = { x, y, z };
	cand.subjectRadius = 12.0f;
	cand.isSpeaking = speaking;
	cand.isActor = true;
	cand.isAnimatedCinematic = false;
	cand.visible = visible;
	return cand;
}

}	// namespace

int main() {
	cinematicDofConfig_t cfg;
	cinematicDofState_t st;

	// 1. Center framing beats off-center and distant extras, and snaps on frame 1.
	{
		const cinematicDofCamera_t cam = MakeCamera( 0, 0, 0, 70.0f, 1000 );
		cinematicDofCandidate_t cands[ 3 ] = {
			MakeActor( 1, 80.0f, 52.0f, 0.0f, false, true ),	// near frame edge
			MakeActor( 2, 72.0f, 0.0f, 2.0f, false, true ),		// dead center
			MakeActor( 3, 420.0f, 0.0f, 0.0f, false, true ),	// distant background
		};
		const cinematicDofResult_t r = CinematicDofCore_Step( st, true, cam, cands, 3, 0.0f, NULL, cfg );
		Check( r.mode == CIN_DOF_MODE_ACTOR, "frame 1 selects actor mode" );
		Check( r.selectedEntityId == 2, "centered actor beats edge and distant extras" );
		Check( Near( r.focusDistance, 72.0f, 0.1f ), "first frame locks directly onto subject distance" );
		Check( Near( r.amount, 1.0f, 0.01f ), "first frame starts at full blend" );
		Check( Near( r.focalLength, 0.0f, 0.001f ), "auto lens derives focal length from camera FOV (0)" );
		Check( r.cutDetected, "first frame registers as cut" );
	}

	// 2. Occluded actors are rejected even if centered and speaking.
	{
		cinematicDofState_t occState;
		const cinematicDofCamera_t cam = MakeCamera( 0, 0, 0, 70.0f, 1000 );
		cinematicDofCandidate_t cands[ 2 ] = {
			MakeActor( 10, 60.0f, 0.0f, 0.0f, true, false ),	// behind wall
			MakeActor( 11, 120.0f, 12.0f, 0.0f, false, true ),	// visible
		};
		const cinematicDofResult_t r = CinematicDofCore_Step( occState, true, cam, cands, 2, 0.0f, NULL, cfg );
		Check( r.selectedEntityId == 11, "occluded speaker behind wall is rejected" );
		Check( Near( r.focusDistance, 120.0f, 0.1f ), "focus falls on visible actor" );
	}

	// 3. Speaking / lip-sync priority overrides silent center actor, but off-screen
	//    speaker never steals focus off-screen; focus pulls smoothly in log space.
	{
		const cinematicDofCamera_t cam1 = MakeCamera( 0, 0, 0, 70.0f, 1050 );
		cinematicDofCandidate_t cands[ 2 ] = {
			MakeActor( 2, 72.0f, 0.0f, 2.0f, false, true ),		// silent center
			MakeActor( 4, 150.0f, -26.0f, 2.0f, true, true ),	// speaking rule-of-thirds
		};
		const cinematicDofResult_t r1 = CinematicDofCore_Step( st, true, cam1, cands, 2, 0.0f, NULL, cfg );
		Check( r1.mode == CIN_DOF_MODE_SPEAKER && r1.selectedEntityId == 4, "in-frame speaker steals focus" );
		Check( !r1.cutDetected, "same camera is not a cut" );
		Check( r1.focusDistance > 72.0f && r1.focusDistance < 150.0f, "subject switch eases smoothly in log space" );

		// Advance 600 ms: focus should converge close to 150.
		cinematicDofResult_t rConv = r1;
		for ( int t = 1100; t <= 1650; t += 50 ) {
			const cinematicDofCamera_t camT = MakeCamera( 0, 0, 0, 70.0f, t );
			rConv = CinematicDofCore_Step( st, true, camT, cands, 2, 0.0f, NULL, cfg );
		}
		Check( Near( rConv.focusDistance, 150.0f, 6.0f ), "log-space focus pull converges to speaker" );

		// Pause between syllables (speaker stops for 200 ms): speaker hold keeps focus steady.
		cands[ 1 ].isSpeaking = false;
		const cinematicDofCamera_t camHold = MakeCamera( 0, 0, 0, 70.0f, 1800 );
		const cinematicDofResult_t rHold = CinematicDofCore_Step( st, true, camHold, cands, 2, 0.0f, NULL, cfg );
		Check( rHold.selectedEntityId == 4, "speaker hold prevents mid-sentence jitter" );

		// Off-screen speaker is ignored.
		cinematicDofState_t offState;
		const cinematicDofCamera_t camOff = MakeCamera( 0, 0, 0, 60.0f, 2000 );
		cinematicDofCandidate_t offCands[ 2 ] = {
			MakeActor( 20, 80.0f, 0.0f, 0.0f, false, true ),
			MakeActor( 21, 80.0f, 120.0f, 0.0f, true, true ),	// far outside 60 deg frustum
		};
		const cinematicDofResult_t rOff = CinematicDofCore_Step( offState, true, camOff, offCands, 2, 0.0f, NULL, cfg );
		Check( rOff.selectedEntityId == 20, "off-screen speaker does not steal focus from visible actor" );
	}

	// 4. Cut detection (authored forcedCut, cut index, origin jump, angle snap, FOV jump).
	{
		cinematicDofState_t cutSt;
		const cinematicDofCamera_t c0 = MakeCamera( 0, 0, 0, 70.0f, 1000, 10, 0 );
		cinematicDofCandidate_t a0 = MakeActor( 1, 60.0f, 0.0f, 0.0f );
		CinematicDofCore_Step( cutSt, true, c0, &a0, 1, 0.0f, NULL, cfg );

		cinematicDofCamera_t cSame = MakeCamera( 2, 0, 0, 70.0f, 1016, 10, 0 );
		Check( !CinematicDofCore_DetectCut( cutSt, cSame, cfg ), "small motion is not a cut" );

		cinematicDofCamera_t cForced = cSame;
		cForced.forcedCut = true;
		Check( CinematicDofCore_DetectCut( cutSt, cForced, cfg ), "authored forcedCut triggers cut" );

		cinematicDofCamera_t cCutIdx = cSame;
		cCutIdx.cutIndex = 1;
		Check( CinematicDofCore_DetectCut( cutSt, cCutIdx, cfg ), "camera anim cutIndex change triggers cut" );

		cinematicDofCamera_t cEnt = cSame;
		cEnt.cameraEntityId = 11;
		Check( CinematicDofCore_DetectCut( cutSt, cEnt, cfg ), "camera entity switch triggers cut" );

		cinematicDofCamera_t cOrigin = MakeCamera( 80, 0, 0, 70.0f, 1016, 10, 0 );
		Check( CinematicDofCore_DetectCut( cutSt, cOrigin, cfg ), "large origin jump triggers cut" );

		cinematicDofCamera_t cAngle = cSame;
		cAngle.forward = { 0.0f, 1.0f, 0.0f };
		Check( CinematicDofCore_DetectCut( cutSt, cAngle, cfg ), "90-degree angle snap triggers cut" );

		cinematicDofCamera_t cFov = cSame;
		cFov.fovX = 45.0f;
		Check( CinematicDofCore_DetectCut( cutSt, cFov, cfg ), "FOV jump triggers cut" );

		// On cut, pull rate is much faster than normal subject switch.
		cinematicDofCandidate_t aFar = MakeActor( 2, 240.0f, 0.0f, 0.0f );
		cinematicDofCamera_t cCutStep = MakeCamera( 0, 0, 0, 70.0f, 1100, 10, 1 );
		const cinematicDofResult_t rCut = CinematicDofCore_Step( cutSt, true, cCutStep, &aFar, 1, 0.0f, NULL, cfg );
		Check( rCut.cutDetected && rCut.focusDistance > 140.0f, "cut pulls rapidly toward new subject" );
	}

	// 5. Establishing shot (no actors): stops down lens, uses fallback depth or GPU autofocus.
	{
		cinematicDofState_t estSt;
		const cinematicDofCamera_t cam = MakeCamera( 0, 0, 0, 85.0f, 1000 );
		const cinematicDofResult_t rDepth = CinematicDofCore_Step( estSt, true, cam, NULL, 0, 320.0f, NULL, cfg );
		Check( rDepth.mode == CIN_DOF_MODE_ESTABLISHING, "no actors selects establishing mode" );
		Check( Near( rDepth.focusDistance, 320.0f, 0.1f ), "establishing mode uses median fallback depth" );
		Check( rDepth.fStop >= cfg.establishFStop - 0.01f, "establishing shot stops down aperture" );
		Check( rDepth.maxBlur <= cfg.establishMaxBlur + 0.01f, "establishing shot caps max blur" );

		cinematicDofState_t autoSt;
		const cinematicDofResult_t rAuto = CinematicDofCore_Step( autoSt, true, cam, NULL, 0, 0.0f, NULL, cfg );
		Check( Near( rAuto.focusDistance, 0.0f, 0.001f ), "zero fallback depth delegates to GPU autofocus" );
	}

	// 6. Adaptive lens stops down for distant framed actors and scales focus range.
	{
		float fNear = 0, rNear = 0, bNear = 0;
		float fFar = 0, rFar = 0, bFar = 0;
		CinematicDofCore_AdaptiveLens( 60.0f, true, cfg, fNear, rNear, bNear );
		CinematicDofCore_AdaptiveLens( 500.0f, true, cfg, fFar, rFar, bFar );
		Check( fFar > fNear, "distant actors get deeper aperture than close-ups" );
		Check( rFar > rNear, "distant actors get wider sharp focus range" );
	}

	// 7. Smooth fade-out when cinematic hands back to gameplay.
	{
		cinematicDofState_t fadeSt;
		cinematicDofCandidate_t a = MakeActor( 1, 80.0f, 0.0f, 0.0f );
		CinematicDofCore_Step( fadeSt, true, MakeCamera( 0, 0, 0, 70.0f, 1000 ), &a, 1, 0.0f, NULL, cfg );
		const cinematicDofResult_t mid = CinematicDofCore_Step( fadeSt, false, MakeCamera( 0, 0, 0, 70.0f, 1175 ), NULL, 0, 0.0f, NULL, cfg );
		Check( mid.mode == CIN_DOF_MODE_FADE_OUT && mid.amount > 0.2f && mid.amount < 0.8f, "exiting cinematic fades out smoothly" );
		const cinematicDofResult_t done = CinematicDofCore_Step( fadeSt, false, MakeCamera( 0, 0, 0, 70.0f, 1400 ), NULL, 0, 0.0f, NULL, cfg );
		Check( done.mode == CIN_DOF_MODE_OFF && Near( done.amount, 0.0f, 0.001f ), "fade-out reaches exact zero and resets" );
	}

	// 8. Directed override hook overrides subject, aperture, focal length, or disables DoF.
	{
		cinematicDofState_t dirSt;
		cinematicDofCandidate_t cands[ 2 ] = {
			MakeActor( 1, 60.0f, 0.0f, 0.0f, true, true ),
			MakeActor( 2, 180.0f, 20.0f, 0.0f, false, true ),
		};
		cinematicDofOverride_t ov;
		ov.active = true;
		ov.hasFocusEntity = true;
		ov.focusEntityId = 2;
		ov.hasFStop = true;
		ov.fStop = 1.4f;
		ov.hasFocalLength = true;
		ov.focalLength = 85.0f;
		const cinematicDofResult_t r = CinematicDofCore_Step( dirSt, true, MakeCamera( 0, 0, 0, 70.0f, 1000 ), cands, 2, 0.0f, &ov, cfg );
		Check( r.mode == CIN_DOF_MODE_DIRECTED, "override enters directed mode" );
		Check( r.selectedEntityId == 2 && Near( r.focusDistance, 180.0f, 0.1f ), "override holds requested entity" );
		Check( Near( r.fStop, 1.4f ) && Near( r.focalLength, 85.0f ), "override applies directed f-stop and focal length" );

		cinematicDofOverride_t offOv;
		offOv.active = true;
		offOv.disableDof = true;
		const cinematicDofResult_t rOff = CinematicDofCore_Step( dirSt, true, MakeCamera( 0, 0, 0, 70.0f, 1050, 10, 1 ), cands, 2, 0.0f, &offOv, cfg );
		Check( rOff.mode == CIN_DOF_MODE_OFF && Near( rOff.amount, 0.0f, 0.001f ), "disableDof override turns lens off cleanly on cut" );
	}

	// 9. Paused game (dt == 0) holds focus completely still.
	{
		cinematicDofState_t pauseSt;
		cinematicDofCandidate_t a1 = MakeActor( 1, 60.0f, 0.0f, 0.0f );
		cinematicDofCandidate_t a2 = MakeActor( 2, 200.0f, 0.0f, 0.0f, true );
		const cinematicDofResult_t r0 = CinematicDofCore_Step( pauseSt, true, MakeCamera( 0, 0, 0, 70.0f, 1000 ), &a1, 1, 0.0f, NULL, cfg );
		const cinematicDofResult_t r1 = CinematicDofCore_Step( pauseSt, true, MakeCamera( 0, 0, 0, 70.0f, 1000 ), &a2, 1, 0.0f, NULL, cfg );
		Check( Near( r0.focusDistance, r1.focusDistance, 0.001f ), "paused frame (dt=0) holds focus steady" );
	}

	// 10. Per-scene direction table: lookup, specificity, intro sequence, rack focus, Awakening.
	{
		const cinematicDofRule_t *spaceStartRule = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 0, 20 );
		Check( spaceStartRule != NULL && !spaceStartRule->disableDof && spaceStartRule->focusDistanceStart >= 4000.0f,
			"airdefense1 intro start focuses deep on space" );

		const cinematicDofRule_t *soldierRackRule = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 0, 110 );
		Check( soldierRackRule != NULL && soldierRackRule->focusDistanceStart >= 4000.0f &&
			CinematicDofTable_StrEqI( soldierRackRule->rackToEntity, "ad_intro_parts_1" ),
			"airdefense1 soldier entry matches space-to-soldier rack-focus rule" );
		const cinematicDofOverride_t soldierRackMid = CinematicDofTable_BuildOverride( *soldierRackRule, 110, CIN_DOF_NO_ENTITY, 0.0f, 25.0f );
		Check( soldierRackMid.active && soldierRackMid.hasFocusDistance &&
			soldierRackMid.focusDistance > 25.0f && soldierRackMid.focusDistance < 8000.0f,
			"space-to-soldier rack pulls smoothly in log space toward mutilated soldier" );

		const cinematicDofRule_t *soldierRule = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 0, 300 );
		Check( soldierRule != NULL && !soldierRule->disableDof &&
			CinematicDofTable_StrEqI( soldierRule->focusEntity, "ad_intro_parts_1" ) &&
			soldierRule->maxBlur <= 5.0f,
			"airdefense1 mutilated soldier shot holds soldier with minor out-of-focus on space" );

		const cinematicDofRule_t *driftRule = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 0, 820 );
		Check( driftRule != NULL && !driftRule->disableDof &&
			CinematicDofTable_StrEqI( driftRule->focusEntity, "ad_intro_parts_1" ) &&
			driftRule->focusDistanceStart > 0.0f && driftRule->maxBlur <= 5.0f,
			"airdefense1 space drift keeps minor out-of-focus on space after soldier" );
		const cinematicDofOverride_t driftFallback = CinematicDofTable_BuildOverride( *driftRule, 1095, CIN_DOF_NO_ENTITY, 0.0f, 0.0f );
		Check( driftFallback.active && driftFallback.hasFocusDistance && Near( driftFallback.focusDistance, driftRule->focusDistanceStart, 0.5f ),
			"removed drift entity falls back to configured foreground focus distance" );

		const cinematicDofRule_t *mothershipRuleStart = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 0, 1110 );
		const cinematicDofRule_t *mothershipRuleEnd = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 0, 1565 );
		Check( mothershipRuleStart != NULL && mothershipRuleStart == mothershipRuleEnd &&
			CinematicDofTable_StrEqI( mothershipRuleStart->focusEntity, "env_destroyer_1" ),
			"airdefense1 motherships segment holds focus on env_destroyer_1 from start to end" );

		const cinematicDofRule_t *dropRule = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 16, 2650 );
		Check( dropRule != NULL && !dropRule->disableDof && Near( dropRule->fStop, 1.9f ),
			"airdefense1 dropship cut matches dropship cinema aperture rule" );

		const cinematicDofRule_t *chaseStart = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 24, 3130 );
		const cinematicDofRule_t *chaseEnd = CinematicDofTable_FindRule( "airdefense1", "cin_camera_intro_cin_1", 29, 3440 );
		Check( chaseStart != NULL && chaseStart == chaseEnd &&
			CinematicDofTable_StrEqI( chaseStart->focusEntity, "env_dropship_mini_b_1" ),
			"airdefense1 missile chase holds focus on env_dropship_mini_b_1 until scene end" );

		const cinematicDofRule_t *wakeRule = CinematicDofTable_FindRule( "airdefense1", "cin_opening", 0, 40 );
		Check( wakeRule != NULL && wakeRule->focusEntity != NULL && CinematicDofTable_StrEqI( wakeRule->focusEntity, "char_marine_wounded_medic" ),
			"airdefense1 crash wakeup holds focus on medic" );

		// Specificity: dispersal rack rule (cut 0, frames 120..260) beats camera-wide fallback rule.
		const cinematicDofRule_t *rackRule = CinematicDofTable_FindRule( "dispersal", "cin_camera_tactical_intro_1", 0, 190 );
		Check( rackRule != NULL && rackRule->focusEntity != NULL && rackRule->rackToEntity != NULL,
			"dispersal rack window matches specific rack-focus rule" );
		const cinematicDofOverride_t midOv = CinematicDofTable_BuildOverride( *rackRule, 190, 5, 60.0f, 240.0f );
		Check( midOv.active && midOv.hasFocusDistance && Near( midOv.focusDistance, 120.0f, 1.0f ),
			"midpoint of log-space rack from 60 to 240 lands at geometric mean 120" );

		const cinematicDofRule_t *dispWide = CinematicDofTable_FindRule( "dispersal", "cin_camera_tactical_intro_1", 1, 320 );
		Check( dispWide != NULL && dispWide->rackToEntity == NULL,
			"outside dispersal rack window falls back to camera-level rule" );

		// Awakening M01 dropship camera rules.
		const cinematicDofRule_t *awkRule = CinematicDofTable_FindRule( "m01_stranarus_trench1", "intro_unit1_seq_6_cam_2", 0, 50 );
		Check( awkRule != NULL && awkRule->focusEntity != NULL && CinematicDofTable_StrEqI( awkRule->focusEntity, "intro_unit1_seq_6_markswell" ),
			"Awakening M01 cam 2 holds focus on Markswell" );

		// Missing named subject gracefully keeps lens overrides without forcing distance 0.
		const cinematicDofOverride_t missingEntOv = CinematicDofTable_BuildOverride( *wakeRule, 40, CIN_DOF_NO_ENTITY, 0.0f, 0.0f );
		Check( missingEntOv.active && !missingEntOv.hasFocusEntity && !missingEntOv.hasFocusDistance && missingEntOv.hasFStop,
			"missing directed entity falls back to automatic selection while preserving lens aperture" );

		// Unmapped camera returns NULL.
		Check( CinematicDofTable_FindRule( "unknown_map", "unknown_cam", 0, 10 ) == NULL,
			"unlisted map/camera returns NULL (pure automatic mode)" );
	}

	if ( gFailures > 0 ) {
		std::fprintf( stderr, "CinematicDepthOfFieldCoreTest: %d failure(s)\n", gFailures );
		return 1;
	}
	std::printf( "CinematicDepthOfFieldCoreTest: all checks passed\n" );
	return 0;
}
