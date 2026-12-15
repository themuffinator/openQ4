#!/usr/bin/env python3
"""The Awakening's monsters, weapons and vehicles keep the behaviour their
content was built for (the gameplay audit, docs/dev/archive/2026-10-18/plans/q4x-awakening.md
Phase 5).

- The m09 Valkaryne runs her "requestDocking" script, found in any namespace.
- "ignoreplayer" is a target filter, so every way an enemy reaches an AI
  (sight, sound, a teammate, pain, a script) honours it.
- The Pain Lord gets back a damage zone that a later zone swallowed whole.
- A Retch without its def's AAS walks on aas48.
- The Tank's damaged launcher scatters its rockets (accuracy 10), and either
  break ends its rocket attack.
- Elite grunts pull with a gravity well, elite gunners spread their fire,
  tactical elites throw grenades (only their model has the animation).
- Space flyers honour canturn, noFaceEnemy and their master's pitch and roll.
- The goob gun's burst (its globs cling to what the shot struck), burn
  stacking, alternate muzzle flash and the player's flamethrower pose; the
  spike's impact force and fixed rotation.
- A vehicle's script GUI events and parameters reach its HUD, as the
  expansion's rvVehicle passed them on: m07's race timer and m06's MCC health.
- m09's flares are not single quads; R_FlareDeform warns once per material.
- The cockpit cannons' god mode, reset on exit, jam lock (on by default only
  under q4xbase) and the jam text the overheat must not clear early.
- The pulse cannon's barrels kick and fold as the expansion moved them, and
  unselected vehicle weapons get a per-frame call (empty for retail's), so the
  cannon cools and the launcher reloads while the other is selected.
- Retail's cinematic harvester, which has no turn animations, never tries to
  turn in place (m07's races).
- Map scripts' g_fov becomes a view offset, and m07's hurt volumes honour
  velscale.
- The headless test tools the audit relies on stay registered.
- A script call whose entity argument is gone (a delayed relay's activator
  gibbed during the delay) passes the world instead of crashing (#266).

None of these keys appears in retail content, so stock behaviour is unchanged,
except that retail's cinematic harvester no longer fails a turn it has no
animation for.
"""

from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(relative: str) -> str:
    path = ROOT / relative
    if not path.is_file():
        raise AssertionError(f"Required file not found: {path}")
    return path.read_text(encoding="utf-8", errors="replace")


def function_body(source: str, signature: str, context: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"Missing {signature!r} in {context}")
    brace = source.find("{", start + len(signature))
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace + 1:index]
    raise AssertionError(f"Unbalanced body for {signature!r} in {context}")


def require(text: str, needle: str, context: str) -> None:
    if needle not in text:
        raise AssertionError(f"Missing {needle!r} in {context}")


def require_order(text: str, needles: tuple[str, ...], context: str) -> None:
    cursor = -1
    for needle in needles:
        index = text.find(needle, cursor + 1)
        if index < 0:
            raise AssertionError(f"Missing {needle!r} after earlier tokens in {context}")
        cursor = index


def check_valkaryne() -> None:
    source = read("src/game/awakening/ai/Monster_Valkaryne.cpp")
    actions = function_body(source, "bool riMonsterValkaryne::CheckActions(", "Monster_Valkaryne.cpp")
    require(actions, "RequestDocking()", "riMonsterValkaryne::CheckActions")
    request = function_body(source, "bool riMonsterValkaryne::RequestDocking(", "Monster_Valkaryne.cpp")
    require_order(request, ('"requestDocking"', '"openq4_dockingRequested"',
                            "FindScriptFunctionAnyNamespace(", "CallFunction(", "DelayedStart("),
                  "riMonsterValkaryne::RequestDocking")
    lookup = function_body(source, "static const function_t *FindScriptFunctionAnyNamespace(",
                           "Monster_Valkaryne.cpp")
    require_order(lookup, ("gameLocal.program.FindFunction( name )", "ev_namespace", '"::"'),
                  "FindScriptFunctionAnyNamespace")
    # Docked, she fires all three authored volleys: the action's own draw of
    # the numbered two, or the death ray one time in three; the windup lock holds.
    volley = function_body(source, "stateResult_t riMonsterValkaryne::State_Torso_PluginAttackBig(",
                           "Monster_Valkaryne.cpp")
    require_order(volley, ("animator.GetAnim( actionAnimNum )", '"plugin_range_attack", 19',
                           "gameLocal.random.RandomInt( 3 ) != 0", '"plugin_range_attack_big"',
                           "PlayAnim( ANIMCHANNEL_TORSO, volley", "enemy.fl.lockOrigin = true;"),
                  "riMonsterValkaryne::State_Torso_PluginAttackBig")

    # Docked and inside her volleys' minimum range she uses the shockwave her
    # definition still carries the pieces of, on the volleys' timer.
    require_order(actions, ("if ( docked ) {", "enemy.range < actionPluginAttackBig.minRange",
                            "actionTimerSpecialAttack.IsDone( actionTime )", '"Torso_PluginShockwave"',
                            "PerformAction( &actionPluginAttackBig,", "return CheckMobileActions();"),
                  "riMonsterValkaryne::CheckActions")
    shock = function_body(source, "stateResult_t riMonsterValkaryne::State_Torso_PluginShockwave(",
                          "Monster_Valkaryne.cpp")
    require_order(shock, ('"snd_shockwave"', "VALKARYNE_SHOCKWAVE_WINDUP", '"fx_stomp_wave"',
                          "PostEventMS( &EV_Valkaryne_Shockwave, 0, origin, VALKARYNE_SHOCKWAVE_START );"),
                  "riMonsterValkaryne::State_Torso_PluginShockwave")
    ring = function_body(source, "void riMonsterValkaryne::Event_Shockwave(", "Monster_Valkaryne.cpp")
    require_order(ring, ("radius > combat.attackRange[1]", '"def_valkarye_shockwave_damage"', "->team == team",
                         "VALKARYNE_SHOCKWAVE_BELOW", "VALKARYNE_SHOCKWAVE_WIDTH", "FastWorldTrace(",
                         "ent->Damage( this, this, dir, damageDef, 1.0f, 0 );",
                         "VALKARYNE_SHOCKWAVE_STEP", "radius + Max( 1.0f, stepRadius )"),
                  "riMonsterValkaryne::Event_Shockwave")

    # Undocked: she faces the enemy she last saw, turns in the clips' 45 degree
    # steps, shoots what her arms cannot reach, reaches as far as her plugged-in
    # volleys when she cannot close, and never stands with nothing to do. Her
    # authored action settings are put back after each check.
    mobile = function_body(source, "bool riMonsterValkaryne::CheckMobileActions(", "Monster_Valkaryne.cpp")
    require_order(mobile, ("GetBindMaster() != NULL", "combat.tacticalMaskAvailable |= AITACTICAL_MELEE_BIT;",
                           "TurnToward( enemy.lastKnownPosition );", "delta >= VALKARYNE_TURN_STEP",
                           '"Torso_TurnRight90"', "delta <= -VALKARYNE_TURN_STEP", '"Torso_TurnLeft90"',
                           "actionTime - quietActionTime > VALKARYNE_QUIET_TIME",
                           "enemy.range < authoredMinRange && !TestMelee()", "actionRangedAttack.minRange = 0.0f;",
                           "actionRangedAttack.maxRange = Max( authoredMaxRange, longReach );",
                           "const bool acted = idAI::CheckActions();",
                           "actionRangedAttack.minRange = authoredMinRange;",
                           "actionRangedAttack.maxRange = authoredMaxRange;",
                           "actionMeleeAttack.fl.disabled = authoredMeleeOff;",
                           "combat.attackRange[1] = longReach;", "MoveToEnemy();"),
                  "riMonsterValkaryne::CheckMobileActions")
    require(source, "static const float	VALKARYNE_TURN_STEP		= 45.0f;", "the turn clips rotate 45 degrees")
    # one that was never undocked (Cryofac's) keeps the expansion's turn steps and nothing else
    require_order(mobile, ("if ( actionRangedAttack.fl.disabled ) {", "lookMax.yaw * VALKARYNE_TURN_FRACTION",
                           "!enemy.fl.inFov", "return idAI::CheckActions();",
                           "combat.tacticalMaskAvailable |= AITACTICAL_MELEE_BIT;"),
                  "riMonsterValkaryne::CheckMobileActions")
    # her unused actions are switched with her dock state, and the leap gets a range
    docking = function_body(source, "void riMonsterValkaryne::SetDocked(", "Monster_Valkaryne.cpp")
    require_order(docking, ("fl.neverDormant = true;", "actionEvadeLeft.fl.disabled = dock;",
                            "actionEvadeRight.fl.disabled = dock;", "actionJumpBack.fl.disabled = dock;",
                            "actionLeapAttack.fl.disabled = dock;",
                            "actionLeapAttack.minRange = actionMeleeAttack.maxRange;",
                            "actionLeapAttack.maxRange = actionMeleeAttack.maxRange + VALKARYNE_LEAP_MARGIN;"),
                  "riMonsterValkaryne::SetDocked")
    protected = function_body(source, "bool riMonsterValkaryne::DamageProtected(", "Monster_Valkaryne.cpp")
    require(protected, "|| GetBindMaster() != NULL;", "a Valkaryne carried by a script mover is not killed")
    # none of this is saved: her save layout is the four fields it was
    save = function_body(source, "void riMonsterValkaryne::Save(", "Monster_Valkaryne.cpp")
    if [line.strip() for line in save.splitlines() if line.strip()] != [
            "actionPluginAttackBig.Save( savefile );", "savefile->WriteBool( docked );",
            "savefile->WriteBool( undockRequested );", "savefile->WriteInt( nextTurnTime );"]:
        raise AssertionError("riMonsterValkaryne::Save: her save layout changed")
    # The blast wave: her two undeclared wave clips are added to her model,
    # and their recoil frame fires ai_valkaryneShots stock blaster bolts,
    # wearing her two unused effects, in a fan ahead of her.
    repairs = read("src/game/awakening/ContentRepairs.inl")
    require_order(repairs, ("const awakeningAuthoredAnim_t *Awakening_AuthoredAnims(",
                            '"plugin_wave_attack", "models/monsters/valkaryne/plugin_wave_attack.md5anim"',
                            "frame 1 sound_weapon snd_projectilespread", "frame 96 object_call Frame_BlastWave",
                            '"ranged_wave_attack", "models/monsters/valkaryne/ranged_wave_attack.md5anim"',
                            "frame 97 object_call Frame_BlastWave", '"model_monster_q4x_valkaryne"'),
                  "Awakening_AuthoredAnims")
    blend = read("src/game/anim/Anim_Blend.cpp")     # its braces in string literals defeat function_body
    parse = blend[blend.index("bool idDeclModelDef::Parse("):blend.index("idDeclModelDef::Validate")]
    require_order(parse, ("Awakening_AuthoredAnims( GetName(), numAuthored )", "HasAnim( authored[ i ].name )",
                          "fileSystem->ReadFile( authored[ i ].file, NULL, NULL ) <= 0",
                          "clip->NumJoints() != modelHandle->NumJoints()", "ParseAnim( more, numDefaultAnims )",
                          "// shrink the anim list down to save space"),
                  "idDeclModelDef::Parse adds authored clips last")
    require(source, 'static idCVar ai_valkaryneShots( "ai_valkaryneShots", "60", CVAR_GAME | CVAR_INTEGER, '
                    '"Number of projectiles the Valkaryne shoots", 1, 180 );', "the expansion's unread cvar")
    require(source, 'STATE( "Frame_BlastWave",		riMonsterValkaryne::Frame_BlastWave )', "the clips' frame command")
    ready = function_body(source, "bool riMonsterValkaryne::BlastWaveReady(", "Monster_Valkaryne.cpp")
    require_order(ready, ("gameLocal.time < nextWaveTime", "!IsEnemyVisible()", "enemy.range < actionPluginAttackBig.minRange",
                          "enemy.range > combat.aggressiveRange", "* viewAxis[ 0 ] <= 0.0f", "return BlastWaveContent();"),
                  "riMonsterValkaryne::BlastWaveReady")
    wave = function_body(source, "stateResult_t riMonsterValkaryne::State_Torso_BlastWave(", "Monster_Valkaryne.cpp")
    require(wave, 'docked ? "plugin_wave_attack" : "ranged_wave_attack"', "the clip for her stance")
    fire = function_body(source, "void riMonsterValkaryne::FireBlastWave(", "Monster_Valkaryne.cpp")
    require_order(fire, ('mpMode ? "projectile_blaster" : VALKARYNE_BLASTWAVE_BOLT',
                         "gameLocal.FindEntityDefDict( boltDefName, false )", "idDict bolt = *base;",
                         'bolt.Set( "fx_fly", VALKARYNE_BLASTWAVE_FLY );', 'bolt.Set( "fx_impact", VALKARYNE_BLASTWAVE_IMPACT );',
                         '"l_ranged_barrell_top"', '"r_ranged_barrell_top"', "VALKARYNE_BLASTWAVE_KNEE",
                         "gameLocal.TracePoint( this, tr, muzzle, target, MASK_SHOT_RENDERMODEL, this );",
                         "idMath::ClampInt( 1, 180, ai_valkaryneShots.GetInteger() )", "VALKARYNE_BLASTWAVE_FAN",
                         "CreateProjectile( &bolt, start.endpos, dir );",
                         "shot->Launch( start.endpos, dir, vec3_origin, 0.0f, power );"),
                  "riMonsterValkaryne::FireBlastWave")
    # each bolt does her shockwave's damage as a scale on the stock bolt's own;
    # the bolts do not take that definition, whose knockback stacks into a fatal fall
    require_order(fire, ('gameLocal.FindEntityDefDict( bolt.GetString( "def_damage" ), false )',
                         'spawnArgs.GetString( "def_valkarye_shockwave_damage" )',
                         'power = wave->GetFloat( "damage" ) / stock->GetFloat( "damage" );'),
                  "the blast wave's damage")
    if 'bolt.Set( "def_damage"' in fire:
        raise AssertionError("riMonsterValkaryne::FireBlastWave: the bolts take a damage definition again")
    require(source, 'static const char * const	VALKARYNE_BLASTWAVE_BOLT	= "projectile_blaster_base";', "the stock bolt")
    require_order(actions, ('"Torso_PluginShockwave"', "BlastWaveReady()", "StartBlastWave();",
                            "PerformAction( &actionPluginAttackBig,"), "the wave takes a plugged-in volley's turn")
    require_order(mobile, ("actionTime - quietActionTime > VALKARYNE_QUIET_TIME",
                           "!move.fl.moving && !HordeRangedFireBlocked() && BlastWaveReady()",
                           "StartBlastWave();", "const bool acted = idAI::CheckActions();"), "the wave on foot")
    # ai_debugActions also traces movement, the tool these were found with
    require(read("src/game/ai/AI_Actions.cpp"), "void idAI::DebugMoveTrace ( const char* note ) {", "AI_Actions.cpp")


def check_target_filter() -> None:
    source = read("src/game/ai/AI.cpp")
    init = function_body(source, "void idAI::InitNonPersistentSpawnArgs (", "AI.cpp")
    require(init, 'ignorePlayer = spawnArgs.GetBool( "ignoreplayer" );', "idAI::InitNonPersistentSpawnArgs")
    allowed = function_body(source, "bool idAI::IsAllowedTarget(", "AI.cpp")
    require(allowed, "ignorePlayer && ent->IsType( idPlayer::GetClassType() )", "idAI::IsAllowedTarget")
    require(function_body(source, "bool idAI::SetEnemy(", "AI.cpp"), "IsAllowedTarget( newEnemy )",
            "idAI::SetEnemy")
    require(function_body(source, "idEntity *idAI::FindEnemy (", "AI.cpp"), "IsAllowedTarget( actor )",
            "idAI::FindEnemy")
    require(read("src/game/ai/AI.h"), "bool					ignorePlayer;", "AI.h")


def check_pain_lord() -> None:
    source = read("src/game/awakening/ai/Monster_PainLord.cpp")
    require(function_body(source, "void riMonsterPainLord::Spawn(", "Monster_PainLord.cpp"),
            "RestoreShadowedDamageZones();", "riMonsterPainLord::Spawn")
    zones = function_body(source, "void riMonsterPainLord::RestoreShadowedDamageZones(", "Monster_PainLord.cpp")
    require_order(zones, ('MatchPrefix( "damage_zone " )', "damageGroups.FindIndex( zone ) >= 0",
                          '"damage_scale %s"', "const jointHandle_t joint = jointList[ i ];",
                          "damageGroups[ joint ] = zone;", "damageScale[ joint ] = scale;"),
                  "riMonsterPainLord::RestoreShadowedDamageZones")


def check_retch() -> None:
    source = read("src/game/awakening/ai/Monster_Retch.cpp")
    require(source, 'RETCH_FALLBACK_AAS = "aas48"', "Monster_Retch.cpp")
    require(function_body(source, "void riMonsterRetch::Spawn(", "Monster_Retch.cpp"), "UseFallbackAAS();",
            "riMonsterRetch::Spawn")
    require(function_body(source, "void riMonsterRetch::Restore(", "Monster_Retch.cpp"), "UseFallbackAAS();",
            "riMonsterRetch::Restore")
    fallback = function_body(source, "void riMonsterRetch::UseFallbackAAS(", "Monster_Retch.cpp")
    require_order(fallback, ("aas != NULL", "gameLocal.GetAAS( RETCH_FALLBACK_AAS )",
                             "ValidForBounds( settings, physicsObj.GetBounds() )", "aas = fallback;"),
                  "riMonsterRetch::UseFallbackAAS")
    require(function_body(source, "void riMonsterRetch::OnTacticalChange(", "Monster_Retch.cpp"),
            "AITACTICAL_MELEE", "riMonsterRetch::OnTacticalChange")
    # A save restores the beam and boost loops bound to both bodies; the restore event stops
    # them before ApplyBuff plays fresh ones. The beam stays bound to the retch and is steered
    # in its local space.
    restore = function_body(source, "void riMonsterRetch::Event_RestoreBuff(", "Monster_Retch.cpp")
    require_order(restore, ("StopBuffBeam();", 'StopEffect( "fx_buffBeam" );', "StopEffect( boostFx );",
                            "ally->StopEffect( boostFx );", "!ApplyBuff( ally )"),
                  "riMonsterRetch::Event_RestoreBuff")
    beam = function_body(source, "void riMonsterRetch::UpdateBuffBeam(", "Monster_Retch.cpp")
    require_order(beam, ("beam->GetBindMaster().GetEntity() == this",
                         "beam->SetOrigin( ( start - renderEntity.origin ) * renderEntity.axis.Transpose() );",
                         "PlayEffect( beamFx, start, dir.ToMat3(), true, tr.endpos )"),
                  "riMonsterRetch::UpdateBuffBeam")
    if "gameLocal.PlayEffect( beamFx" in beam:
        raise AssertionError("riMonsterRetch::UpdateBuffBeam: the beam is spawned unbound in world space again")


def check_tank() -> None:
    source = read("src/game/awakening/ai/Monster_Tank.cpp")
    require(source, "TANK_DAMAGED_ROCKET_ACCURACY = 10.0f;", "Monster_Tank.cpp")
    breaks = function_body(source, "void riMonsterTank::BreakPart(", "Monster_Tank.cpp")
    require_order(breaks, ("HideSurface( surface );", '"fx_railgun_explode"', "actionRocketAttack.fl.disabled = true;"),
                  "riMonsterTank::BreakPart")
    require(function_body(source, "void riMonsterTank::DestroyChest(", "Monster_Tank.cpp"), '"fx_chest_explode"',
            "riMonsterTank::DestroyChest")
    require(function_body(source, "void riMonsterTank::DestroyLauncher(", "Monster_Tank.cpp"),
            '"fx_launcher_explode"', "riMonsterTank::DestroyLauncher")


def check_elites() -> None:
    grunt = read("src/game/ai/Monster_Grunt.cpp")
    require(grunt, 'q4xElite = spawnArgs.GetBool ( "q4xElite" );', "Monster_Grunt.cpp")
    require(grunt, 'STATE ( "Torso_GravityWell",', "Monster_Grunt.cpp")
    require(grunt, '"gravity_well"', "Monster_Grunt.cpp")
    gunner = read("src/game/ai/Monster_Gunner.cpp")
    require(gunner, 'q4xElite = spawnArgs.GetBool( "q4xElite" );', "Monster_Gunner.cpp")
    require(gunner, 'PostAnimState ( ANIMCHANNEL_TORSO, "Torso_SpreadFire"', "Monster_Gunner.cpp")
    tactical = read("src/game/ai/AI_Tactical.cpp")
    init = function_body(tactical, "void rvAITactical::InitGrenadeThrow (", "AI_Tactical.cpp")
    require_order(init, ('"action_throwgrenade"', '"grenadedelay"', 'animator.HasAnim ( "throw_grenade" )'),
                  "rvAITactical::InitGrenadeThrow")
    require(function_body(tactical, "void rvAITactical::Spawn (", "AI_Tactical.cpp"), "InitGrenadeThrow ( );",
            "rvAITactical::Spawn")
    require(function_body(tactical, "void rvAITactical::Restore(", "AI_Tactical.cpp"), "InitGrenadeThrow ( );",
            "rvAITactical::Restore")
    require(function_body(tactical, "bool rvAITactical::CheckActions (", "AI_Tactical.cpp"),
            "canThrowGrenades && PerformAction ( &actionThrowGrenade", "rvAITactical::CheckActions")


def check_flyers() -> None:
    flyer = read("src/game/ai/Monster_StroggFlyer.cpp")
    require(flyer, 'canTurn					= spawnArgs.GetBool ( "canturn", "1" );', "Monster_StroggFlyer.cpp")
    require(function_body(flyer, "bool rvMonsterStroggFlyer::CanTurn (", "Monster_StroggFlyer.cpp"),
            "canTurn && idAI::CanTurn ( )", "rvMonsterStroggFlyer::CanTurn")
    require(read("src/game/ai/AI_Move.cpp"), 'faceTargets = !cachedNoFaceEnemy;', "AI_Move.cpp")
    ai_cpp = read("src/game/ai/AI.cpp")
    require(ai_cpp, 'cachedNoFaceEnemy = spawnArgs.GetBool( "noFaceEnemy" );', "AI.cpp")
    require(ai_cpp, 'cachedUseMasterPitch = spawnArgs.GetBool( "useMasterPitch" );', "AI.cpp")
    require(ai_cpp, 'cachedUseMasterRoll = spawnArgs.GetBool( "useMasterRoll" );', "AI.cpp")
    think = function_body(ai_cpp, "void idAI::Think(", "AI.cpp")
    require_order(think, ("cachedUseMasterPitch || cachedUseMasterRoll", "GetMasterPosition(",
                          "cachedUseMasterPitch", "cachedUseMasterRoll"), "idAI::Think")
    # the movers they ride bank into turns, in the Awakening only
    parametric = read("src/game/physics/Physics_Parametric.cpp")
    require(function_body(parametric, "static bool Parametric_SplineBanking(", "Physics_Parametric.cpp"),
            "FS_AwakeningActive()", "Parametric_SplineBanking")
    require_order(function_body(parametric, "static float Parametric_SplineRoll(", "Physics_Parametric.cpp"),
                  ("g_splineRollLookahead.GetFloat()", "t + 2.0f * lookahead", "idMath::TWO_PI",
                   "-g_splineRollMultiplier.GetFloat() * RAD2DEG( turn )"), "Parametric_SplineRoll")
    require_order(function_body(parametric, "bool idPhysics_Parametric::Evaluate(", "Physics_Parametric.cpp"),
                  ("current.useSplineAngles", "if ( splineBanking )", "Parametric_SplineRoll("),
                  "idPhysics_Parametric::Evaluate")
    for signature in ("void idPhysics_Parametric::SetSpline(", "void idPhysics_Parametric::Restore("):
        require(function_body(parametric, signature, "Physics_Parametric.cpp"),
                "splineBanking = Parametric_SplineBanking( );", signature)
    cvars = read("src/game/gamesys/SysCvar.cpp")
    require(cvars, '"g_splineRollLookahead",	"500"', "SysCvar.cpp")
    require(cvars, '"g_splineRollMultiplier",	"2.0"', "SysCvar.cpp")


def check_weapons() -> None:
    projectile = read("src/game/Projectile.cpp")
    require(projectile, 'spawnArgs.GetString("def_impactEntity", spawnArgs.GetString("impactEntity",""))',
            "Projectile.cpp")
    require(projectile, 'applyRotation		= gameLocal.isMultiplayer || spawnArgs.GetBool( "applyRotation", "1" );',
            "Projectile.cpp")
    force = function_body(projectile, "void idProjectile::ApplyImpactForce(", "Projectile.cpp")
    require_order(force, ('spawnArgs.GetFloat( "impactForce", "0" )', "force == 0.0f"),
                  "idProjectile::ApplyImpactForce")
    require(function_body(projectile, "bool idProjectile::Collide( const trace_t &collision, const idVec3 &velocity, "
                                      "bool &hitTeleporter )", "Projectile.cpp"),
            "ApplyImpactForce(ent, collision, dir);", "idProjectile::Collide")
    require(read("src/game/Game_local.cpp"), '!kv->GetKey().Icmp( "impactEntity" )', "Game_local.cpp")
    # A burst glob is created like any other launch (its clip model has an owner, so the
    # burst neither collides with itself nor stops on the shooter), and in single player a
    # glob that would burst on what its parent struck clings to it, its lump with it.
    burst = function_body(projectile, "void idProjectile::SpawnImpactEntities(", "Projectile.cpp")
    require_order(burst, ("!gameLocal.isMultiplayer", "spawnProjectile->Create(owner.GetEntity(), origin, direction);",
                          "spawnProjectile->Launch(", "spawnProjectile->ClingTo( collision, struck );"),
                  "idProjectile::SpawnImpactEntities")
    # Clinging, the glob shows its own model: globburn spawns its glob once, in the world,
    # where it would hang behind a moving enemy. Static surfaces and landings play it.
    require_order(function_body(projectile, "void idProjectile::ClingTo(", "Projectile.cpp"),
                  ("Explode( &collision, false, NULL );", "BindToStruck( collision, anchor );", "Show();",
                   '"fx_impact"'),
                  "idProjectile::ClingTo")
    require_order(function_body(projectile, "void idProjectile::LandDroppedGlob(", "Projectile.cpp"),
                  ("physicsObj.PutToRest();", "Hide();", '"fx_impact"'), "idProjectile::LandDroppedGlob")
    require(function_body(projectile, "void idProjectile::Think(", "Projectile.cpp"), "DropFromAnchor();",
            "idProjectile::Think")
    require_order(function_body(read("src/game/AFEntity.cpp"), "void idAFEntity_Gibbable::Gib(", "AFEntity.cpp"),
                  ("idProjectile::DropClingingFrom( this );", "PostEventSec( &EV_Gibbed"), "idAFEntity_Gibbable::Gib")
    require(read("src/game/Weapon.cpp"), '"fx_altmuzzleflash"', "Weapon.cpp")
    torso_fire = function_body(read("src/game/Player_States.cpp"), "stateResult_t idPlayer::State_Torso_Fire (",
                               "Player_States.cpp")
    require_order(torso_fire, ("weapon->wsfl.zoom", 'GetBool( "useAltFireAnim" )', '"fire_alt"'),
                  "idPlayer::State_Torso_Fire")
    dot = read("src/game/awakening/DOTEntity.cpp")
    require(dot, "static const int DOT_MAX_STACKS = 3;", "DOTEntity.cpp")
    require(function_body(dot, "bool DOTEntity::FeedExistingBurn(", "DOTEntity.cpp"), "DOT_MAX_STACKS",
            "DOTEntity::FeedExistingBurn")


def check_vehicles() -> None:
    position = function_body(read("src/game/vehicle/VehiclePosition.cpp"), "bool rvVehiclePosition::SetDriver (",
                             "VehiclePosition.cpp")
    require_order(position, ('"useGodMode"', '"openq4_gaveGodMode", true', '"openq4_gaveGodMode"',
                             "godmode = false;"), "rvVehiclePosition::SetDriver")
    parts = read("src/game/vehicle/VehicleParts.cpp")
    lock = function_body(parts, "void rvVehicleTurret::ReadMovementLock (", "VehicleParts.cpp")
    require_order(lock, ("FS_AwakeningActive()", '"allowDisableMovement", awakening ? "1" : "0"'),
                  "rvVehicleTurret::ReadMovementLock")
    require(function_body(parts, "void rvVehicleTurret::Restore (", "VehicleParts.cpp"), "ReadMovementLock ( );",
            "rvVehicleTurret::Restore")
    require(function_body(parts, "void rvVehicleTurret::RunPostPhysics (", "VehicleParts.cpp"),
            "parent->IsMovementEnabled ( )", "rvVehicleTurret::RunPostPhysics")
    require(function_body(parts, "void rvVehicleTurret::Activate (", "VehicleParts.cpp"), '"resetOnExit"',
            "rvVehicleTurret::Activate")
    cockpit = read("src/game/awakening/vehicle/CockpitWeapons.cpp")
    cool = function_body(cockpit, "void riVCWPulseCannon::Cool(", "CockpitWeapons.cpp")
    require_order(cool, ("vehicle->IsShootingEnabled()", 'SendGuiEvent( "JammedTextOff" )'),
                  "riVCWPulseCannon::Cool")
    # a vehicle's script GUI events and parameters reach its HUD (m07's race timer, m06's MCC health)
    vehicle = read("src/game/vehicle/Vehicle.cpp")
    table = vehicle[vehicle.find("CLASS_DECLARATION( idActor, rvVehicle )"):]
    table = table[:table.find("END_CLASS")]
    require(table, "EVENT( EV_GuiEvent,", "rvVehicle event table")
    require(table, "EVENT( EV_SetGuiParm,", "rvVehicle event table")
    require_order(function_body(vehicle, "void rvVehicle::Event_GuiEvent (", "Vehicle.cpp"),
                  ("hud->HandleNamedEvent ( eventName );", "idEntity::Event_GuiEvent ( eventName );"),
                  "rvVehicle::Event_GuiEvent")
    require_order(function_body(vehicle, "void rvVehicle::Event_SetGuiParm (", "Vehicle.cpp"),
                  ("hud->SetStateString ( key, value );", "hud->StateChanged ( gameLocal.time );",
                   "idEntity::Event_SetGuiParm ( key, value );"), "rvVehicle::Event_SetGuiParm")
    # the HUD's view cone and the bike's speedometer
    require_order(function_body(vehicle, "void rvVehicle::UpdateHUD (", "Vehicle.cpp"),
                  ('gui->SetStateFloat ( "playerYaw",', "GetLinearVelocity().Length() * 0.25f",
                   'renderEntity.gui[ i ]->SetStateInt ( "vehicle_speed", speed );'), "rvVehicle::UpdateHUD")
    player_source = read("src/game/Player.cpp")
    require(function_body(player_source, "void idPlayer::DrawHUD(", "Player.cpp"),
            '_hud->SetStateFloat( "playerYaw",', "idPlayer::DrawHUD")
    # the cursor's "wait" talk crosshair
    require_order(function_body(player_source, "void idPlayer::UpdateFocusCharacter(", "Player.cpp"),
                  ('cursor->SetStateInt( "npc_talkstate",', "GetTalkState()"), "idPlayer::UpdateFocusCharacter")


def check_cockpit_barrels() -> None:
    # every weapon but the selected one gets a per-frame call, as in the expansion's
    # rvVehiclePosition; it is empty by default, so retail vehicles are unchanged
    require(read("src/game/vehicle/VehicleParts.h"), "virtual void				RunInactivePostPhysics	( void ) { }",
            "rvVehiclePart")
    post = function_body(read("src/game/vehicle/VehiclePosition.cpp"), "void rvVehiclePosition::RunPostPhysics (",
                         "VehiclePosition.cpp")
    require_order(post, ("if ( i != mCurrentWeapon ) {", "mWeapons[i]->RunInactivePostPhysics ( );",
                         "mWeapons[mCurrentWeapon]->RunPostPhysics ( );"), "rvVehiclePosition::RunPostPhysics")
    cockpit = read("src/game/awakening/vehicle/CockpitWeapons.cpp")
    require(cockpit, '{ "pulse_cannon_l", "pulse_cannon_r" }', "CockpitWeapons.cpp")
    for constant in ("BARREL_RECOIL			= 32.0f", "BARREL_KICK_SEC			= 0.01f", "BARREL_RETURN_SEC		= 0.1f",
                     "BARREL_FOLD_SEC			= 0.4f", "BARREL_UNFOLD_SEC		= 0.2f", "BARREL_FOLD_OFFSET		= 12.0f",
                     "BARREL_FOLD_ANGLE_X		= -7.5f", "BARREL_FOLD_ANGLE_Z		= -15.0f"):
        require(cockpit, constant, "CockpitWeapons.cpp barrel constants")
    barrels = function_body(cockpit, "void riVCWPulseCannon::UpdateBarrels(", "CockpitWeapons.cpp")
    require_order(barrels, ("position->GetActiveWeapon() != this ) ? 1.0f : 0.0f",
                            "axis.RotateAbsolute( 0, barrel.fold * BARREL_FOLD_ANGLE_X );",
                            "axis.RotateRelative( 2, barrel.fold * BARREL_FOLD_ANGLE_Z );",
                            "SetJointPos( barrel.joint, JOINTMOD_LOCAL,", "SetJointAxis( barrel.joint, JOINTMOD_LOCAL, axis );"),
                  "riVCWPulseCannon::UpdateBarrels")
    fire = function_body(cockpit, "bool riVCWPulseCannon::Fire(", "CockpitWeapons.cpp")
    require_order(fire, ("const int firingBarrel = jointIndex;", "rvVehicleWeapon::Fire()",
                         "barrels[ firingBarrel ].kickState = BARREL_KICKING;"), "riVCWPulseCannon::Fire")
    require_order(function_body(cockpit, "void riVCWPulseCannon::RunInactivePostPhysics(", "CockpitWeapons.cpp"),
                  ("Cool();", "UpdateBarrels();"), "riVCWPulseCannon::RunInactivePostPhysics")
    require(function_body(cockpit, "void riVCWMissileTurret::RunInactivePostPhysics(", "CockpitWeapons.cpp"),
            "UpdateMagazine();", "riVCWMissileTurret::RunInactivePostPhysics")


def check_harvester_turn() -> None:
    # retail's cinematic harvester (m07's background one) has no turn animations
    actions = function_body(read("src/game/ai/Monster_Harvester.cpp"), "bool rvMonsterHarvester::CheckActions (",
                            "Monster_Harvester.cpp")
    require_order(actions, ('HasAnim ( ANIMCHANNEL_TORSO, "turn_90_lt" )', 'PerformAction ( "Torso_TurnLeft90"',
                            'HasAnim ( ANIMCHANNEL_TORSO, "turn_90_rt" )', 'PerformAction ( "Torso_TurnRight90"'),
                  "rvMonsterHarvester::CheckActions")


def check_scripts_and_triggers() -> None:
    thread = read("src/game/script/Script_Thread.cpp")
    require_order(thread, ('!gameLocal.isMultiplayer && !idStr::Icmp( name, "g_fov" )',
                           '"openq4_scriptFovOffset", atof( value ) - 90.0f'), "Script_Thread.cpp")
    require(function_body(read("src/game/Player.cpp"), "float idPlayer::DefaultFov(", "Player.cpp"),
            '"openq4_scriptFovOffset"', "idPlayer::DefaultFov")
    hurt = function_body(read("src/game/Trigger.cpp"), "void idTrigger_Hurt::Event_Touch(", "Trigger.cpp")
    require_order(hurt, ('spawnArgs.GetFloat( "velscale", "1" )', "SetLinearVelocity("), "idTrigger_Hurt::Event_Touch")


def check_flare_warning() -> None:
    # m09's flares are not single quads: warn once per material, not every frame
    deform = read("src/renderer/tr_deform.cpp")
    # the last definition is the live one; an older copy sits in a comment above it
    active = deform[deform.rfind("static void R_FlareDeform( drawSurf_t *surf )"):]
    body = function_body(active, "static void R_FlareDeform( drawSurf_t *surf )", "tr_deform.cpp")
    # The seen-list is a fixed POD table, so exit teardown never frees it after
    # Mem_Shutdown; recording must stay inside its bounds. A material it has no
    # room for has never warned, so a full table prints one line for the rest
    # instead of warning every frame.
    require_order(body, ("tri->numVerts != 4 || tri->numIndexes != 6",
                         "static const idMaterial *warnedMaterials[64];",
                         "if ( warnedMaterials[w] == surf->material ) {",
                         "if ( !alreadyWarned ) {",
                         "if ( numWarnedMaterials < 64 ) {",
                         "warnedMaterials[numWarnedMaterials++] = surf->material;",
                         '"R_FlareDeform: not a single quad (%s)"',
                         "} else if ( !warnedTableFull ) {",
                         "warnedTableFull = true;",
                         '"R_FlareDeform: further non-quad flare warnings suppressed"'), "R_FlareDeform")


def check_test_tools() -> None:
    commands = read("src/game/gamesys/SysCmds.cpp")
    for name in ('"openq4_testInput"', '"openq4_viewReport"'):
        require(commands, name, "SysCmds.cpp")
    damage = function_body(commands, "void Cmd_Damage_f(", "SysCmds.cpp")
    require(damage, "GetAnimator()->GetJointHandle( args.Argv( 4 ) )", "Cmd_Damage_f")
    player = read("src/game/Player.cpp")
    test_input = function_body(player, "void Cmd_OpenQ4TestInput_f(", "Player.cpp")
    for option in ('"yaw"', '"pitch"', '"impulse"', '"aim"'):
        require(test_input, option, "Cmd_OpenQ4TestInput_f")
    apply = function_body(player, "void idPlayer::ApplyTestInput(", "Player.cpp")
    require_order(apply, ("usercmd.flags ^= openq4TestInput.impulseFlip;", "UCF_IMPULSE_SEQUENCE"),
                  "idPlayer::ApplyTestInput")
    require(read("src/game/gamesys/SysCvar.cpp"), 'idCVar ai_debugActions(', "SysCvar.cpp")
    if re.search(r'"vampiric"', player):
        raise AssertionError("The vampiric gauntlet is multiplayer content; the SP module does not read it")


def check_death_callback_killer() -> None:
    """m03's waves count the player's kills through stroggKilledFeedback( self, killer ) (#230)."""
    source = read("src/game/ai/AI.cpp")
    killed = function_body(source, "void idAI::Killed(", "AI.cpp")
    require_order(killed, ("aiDeathKiller = attacker;", "OnDeath();", "aiDeathKiller = outerDeathKiller;"),
                  "idAI::Killed")
    on_death = function_body(source, "void idAI::OnDeath(", "AI.cpp")
    require_order(on_death, ("FS_AwakeningActive()", "funcs.death.NumSuppliedParms() == 0",
                             "funcs.death.NumParms() == 2", "->Type() == ev_entity",
                             "funcs.death.InsertEntity( killer, 0 );", "ExecScriptFunction( funcs.death, this );",
                             "funcs.death.RemoveIndex( 0 );", "ExecScriptFunction( funcs.death );"),
                  "idAI::OnDeath")
    require(on_death, ": gameLocal.world;", "idAI::OnDeath")
    require(read("src/game/script/ScriptFuncUtility.h"), "int						NumSuppliedParms() const { return parms.Num(); }",
            "ScriptFuncUtility.h")


def check_missing_script_entity() -> None:
    """m05_bio's relay_alamo_wave_3 ran its call with a gibbed activator (#266)."""
    source = read("src/game/script/ScriptFuncUtility.cpp")
    insert = function_body(source, "void rvScriptFuncUtility::InsertEntity(", "ScriptFuncUtility.cpp")
    require_order(insert, ("if ( parm == NULL ) {", "parm = gameLocal.world;",
                           "InsertString( parm != NULL ? parm->GetName() : \"\", index );"),
                  "rvScriptFuncUtility::InsertEntity")
    if "assert( parm );" in insert:
        raise SystemExit("rvScriptFuncUtility::InsertEntity: a missing entity is expected, not asserted")


def main() -> int:
    check_death_callback_killer()
    check_missing_script_entity()
    check_valkaryne()
    check_target_filter()
    check_pain_lord()
    check_retch()
    check_tank()
    check_elites()
    check_flyers()
    check_weapons()
    check_vehicles()
    check_cockpit_barrels()
    check_harvester_turn()
    check_scripts_and_triggers()
    check_flare_warning()
    check_test_tools()
    print("awakening_gameplay_contract: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
