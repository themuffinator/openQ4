#!/usr/bin/env python3
"""Pins the BSE behaviours that were checked against the retail Quake 4 1.4.2 binary.

Each of these once drifted to a plausible-looking alternative that changed how stock
effects look or sound, with no warning anywhere:

  * idDeclTable::TableLookup returns 1.0 for a single-value table.  The default
    definition of a missing table is "{ { 0 } }", so returning values[0] instead
    froze every envelope or material that names a missing table at its start
    value (the grunt blood burst stayed half size).
  * The reference sound emitter belongs to rvClientEffect.  BSE never stops or
    frees it, the client effect frees it once in its destructor, and a restored
    client effect keeps its saved handle.  Clearing the handle on restore
    orphaned the restored emitter, so every load stacked another copy of each
    looping effect sound.
  * Sound segments start with a random diversity, rvRandom::flrand(0, 1), for
    one-shot and looping sounds alike.  A fixed 0.0 made every multi-sample
    shader play its first sample, so bullet impacts, ricochets, blaster hits
    and rocket and grenade explosions sounded the same every time.  Single
    player passes retail's flags; only multiplayer adds openQ4's local flags.
    Both use retail's four-argument start, so effect sounds slow down with
    their effects in slow motion; allowSlow false kept them at real time.
  * Unlocked line and electricity particles rotate their authored length into
    the current effect frame before a generated line lays it along the
    spawn-frame velocity, as retail does.
  * Particle envelopes run at the rate fixed at spawn.  Infinite-duration
    segments push mEndTime forward every frame, so reading the live duration
    slowed their envelopes to a crawl.
  * Vertex colours pack the retail way: additive particles fade through RGB and
    stay opaque without reading the owner's alpha, and channel bytes wrap rather
    than clamp (stock wastesplash.fx authors a fade of 100).
  * Looping ambient effects start with two loops of history, effects are
    submitted farthest first, and spawning looks 0.016 s ahead.
  * Spawn domains use retail's cube-face order and model-to-effect axes.
  * Model particles transform only vertex positions.  Retail rvModelParticle::Render
    (0x101c8d90) and rvPrimBatch::TransformVerts copy the model's normals and
    tangents unrotated; the ETQW-derived source rotated them.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def read(*parts: str) -> str:
    return (ROOT.joinpath(*parts)).read_text(encoding="utf-8", errors="replace")


def require(haystack: str, needle: str, context: str) -> None:
    if needle not in haystack:
        raise AssertionError(f"Missing {needle!r} in {context}")


def forbid(haystack: str, needle: str, context: str, why: str) -> None:
    if needle in haystack:
        raise AssertionError(f"{context} contains {needle!r}: {why}")


def body_of(source: str, signature: str, context: str) -> str:
    start = source.find(signature)
    if start == -1:
        raise AssertionError(f"Missing {signature!r} in {context}")
    end = source.find("\n}", start)
    if end == -1:
        raise AssertionError(f"Unterminated {signature!r} in {context}")
    return source[start:end]


def validate_single_value_tables() -> None:
    # The lookup's arithmetic is an inline member so BSE envelopes can evaluate it
    # without a virtual call; the virtual TableLookup must stay that same code.
    table = read("src", "framework", "declTable.h")
    lookup = body_of(table, "ID_INLINE float idDeclTable::TableLookupInline", "declTable.h")
    virtual = body_of(read("src", "framework", "DeclTable.cpp"), "float idDeclTable::TableLookup", "DeclTable.cpp")
    require(virtual, "return TableLookupInline( index );", "idDeclTable::TableLookup")
    if not re.search(r"if \( domain <= 1 \) \{\s*return 1\.0f;", lookup):
        raise AssertionError(
            "idDeclTable::TableLookup must return 1.0 for a single-value table; missing tables "
            "default to \"{ { 0 } }\" and would otherwise freeze envelopes at their start value"
        )


def validate_sound_emitter_ownership() -> None:
    effect = read("src", "bse", "BSE_Effect.cpp")
    destroy = body_of(effect, "void rvBSE::Destroy()", "BSE_Effect.cpp")
    for needle in ("FreeSoundEmitter", "StopSound"):
        forbid(destroy, needle, "rvBSE::Destroy",
               "the client effect owns the reference emitter and keeps it across effect restarts")

    for tree in ("game",):
        source = read("src", tree, "client", "ClientEffect.cpp")
        context = f"src/{tree}/client/ClientEffect.cpp"
        dtor = body_of(source, "rvClientEffect::~rvClientEffect( void ) {", context)
        require(dtor, "soundSystem->FreeSoundEmitter( SOUNDWORLD_GAME, renderEffect.referenceSoundHandle, true );",
                f"{context} rvClientEffect::~rvClientEffect")
        restore = body_of(source, "void rvClientEffect::Restore( idRestoreGame *savefile ) {", context)
        forbid(restore, "referenceSoundHandle = -1", f"{context} rvClientEffect::Restore",
               "the sound world restores emitters at their saved indices; dropping the handle "
               "orphans the restored emitter and doubles looping effect sounds after every load")


def validate_sound_segment_diversity() -> None:
    segment = read("src", "bse", "BSE_Segment.cpp")
    check = body_of(segment, "bool rvSegment::Check(rvBSE* effect, float time, float offset) {", "BSE_Segment.cpp")
    start = check.find("case SEG_SOUND: {")
    if start == -1:
        raise AssertionError("Missing the SEG_SOUND case in rvSegment::Check")
    end = check.find("\n\tcase ", start + 1)
    sound = check[start:end if end != -1 else len(check)]
    # openQ4 multiplayer (MP-26 d89bcd194, 808736d1a) adds SSF_LOCAL_ONLY, and
    # SSF_MP_AMBIENT for ambient effects, through localFlag. Outside multiplayer
    # localFlag is 0, so single player keeps retail's flags.
    if not re.search(r"const int localFlag = \(game != NULL && game->IsMultiplayer\(\)\) \? [^\n]+ : 0;\n", sound):
        raise AssertionError(
            "rvSegment::Check must pass retail's sound flags outside multiplayer: localFlag must be "
            "'(game != NULL && game->IsMultiplayer()) ? ... : 0'"
        )
    for kind, flags in (("one-shot", "localFlag"), ("looping", "SSF_LOOPING | localFlag")):
        needle = f"emitter->StartSound(st->mSoundShader, channel, rvRandom::flrand(0.0f, 1.0f), {flags});"
        if needle not in sound:
            raise AssertionError(
                f"rvSegment::Check must start {kind} sound segments with {needle!r}; retail 1.4.2 passes "
                "rvRandom::flrand(0, 1) as the diversity, and a fixed value makes every multi-sample shader "
                "(impacts, ricochets, explosions) repeat one sample"
            )
    diversities = re.findall(r"StartSound\(st->mSoundShader, channel, ((?:[^,()]|\([^()]*\))+),", sound)
    if any(diversity != "rvRandom::flrand(0.0f, 1.0f)" for diversity in diversities):
        raise AssertionError(
            f"every sound segment start must use the random diversity rvRandom::flrand(0.0f, 1.0f), found {diversities!r}"
        )
    # Retail's four-argument start keeps the emitter's default allowSlow true.
    if re.search(r"StartSound\([^;]*,\s*false\s*\);", sound):
        raise AssertionError(
            "sound segments must not pass allowSlow false: the effect slows down in slow motion "
            "(weapon wheel, demo playback scale), so its sound must slow down with it"
        )


def validate_generated_line_order() -> None:
    # Retail rvLineParticle::Render and rvElectricityParticle::Render rotate an unlocked
    # particle's authored length into the current effect frame first; a generated line
    # then keeps that magnitude along the unrotated spawn-frame velocity.
    particle = read("src", "bse", "BSE_Particle.cpp")
    for signature in ("bool rvLineParticle::Render(", "bool rvElectricityParticle::Render("):
        render = body_of(particle, signature, "BSE_Particle.cpp")
        # The last rotation must come first: rotating again after the override would
        # swing the spawn-frame velocity with the effect.
        rotate = render.rfind("length = effect->GetCurrentAxisTransposed() * (mInitAxis * length);")
        generated = render.find("if (GetGeneratedLine()) {")
        if rotate == -1 or generated == -1 or rotate > generated:
            raise AssertionError(
                f"{signature} must rotate an unlocked particle's length into the current effect frame "
                "before a generated line replaces its direction with the spawn-frame velocity, as retail does"
            )


def validate_envelope_rate() -> None:
    header = read("src", "bse", "BSE_Particle.h")
    require(header, "mOneOverDuration;", "BSE_Particle.h")
    if not re.search(r"#define BSE_FUTURE\s+\( 0\.016f \)", header):
        raise AssertionError("BSE_FUTURE must stay retail's 0.016 s spawn look-ahead")

    particle = read("src", "bse", "BSE_Particle.cpp")
    require(particle, "mOneOverDuration = 1.0f / duration;", "rvParticle::FinishSpawn")
    for match in re.finditer(r"\n(bool|int|void) (rv\w+Particle)::(Render|Update|InitLight|PresentLight|RenderMotion)\(", particle):
        name = f"{match.group(2)}::{match.group(3)}"
        body = body_of(particle, match.group(0).lstrip("\n"), "BSE_Particle.cpp")
        if "Evaluate" in body and "GetDuration()" in body:
            raise AssertionError(
                f"{name} evaluates envelopes against the live duration; infinite segments extend "
                "mEndTime every frame, so envelopes must use mOneOverDuration fixed at spawn"
            )


def validate_vertex_colour() -> None:
    particle = read("src", "bse", "BSE_Particle.cpp")
    to_byte = body_of(particle, "ID_INLINE byte ToByte(float x) {", "BSE_Particle.cpp")
    require(to_byte, "BSE_RoundToByte(x * 255.0f)", "ToByte")
    forbid(to_byte, "Clamp", "ToByte", "retail packs the low byte of the rounded value without clamping")
    # BSE_RoundToByte is lrintf's low byte (ParticleMath.h; BSEParticleMathTest holds it to lrint)
    math = read("src", "bse", "ParticleMath.h")
    round_to_byte = body_of(math, "inline unsigned char RoundToByte( float x ) {", "ParticleMath.h")
    require(round_to_byte, "std::lrint( x )", "RoundToByte")
    forbid(round_to_byte, "Clamp", "RoundToByte", "retail packs the low byte of the rounded value without clamping")

    tint = body_of(particle, "dword rvParticle::HandleTint(", "BSE_Particle.cpp")
    require(tint, "GetAdditive() ? 1.0f : effect->GetAlpha()", "rvParticle::HandleTint")


def validate_model_particle_vertices() -> None:
    particle = read("src", "bse", "BSE_Particle.cpp")
    render = body_of(particle, "bool rvModelParticle::Render(", "BSE_Particle.cpp")
    require(render, "dst = src->verts[i];", "rvModelParticle::Render")
    for needle in ("dst.normal = ", "dst.tangents[0] = ", "dst.tangents[1] = "):
        forbid(render, needle, "rvModelParticle::Render",
               "retail keeps model-particle normals and tangents as copied from the model")


def validate_effect_timing_and_order() -> None:
    effect = read("src", "bse", "BSE_Effect.cpp")
    segments = body_of(effect, "void rvBSE::UpdateSegments(float time)", "BSE_Effect.cpp")
    require(segments, "if (GetLooping() && GetAmbient() && mDuration != 0.0f) {", "rvBSE::UpdateSegments")
    require(segments, "mSegments[i].Advance(this);", "rvBSE::UpdateSegments")
    require(segments, "mSegments[i].Rewind(this);", "rvBSE::UpdateSegments")

    light = read("src", "renderer", "tr_light.cpp")
    add = body_of(light, "void R_AddEffectSurfaces(void) {", "tr_light.cpp")
    require(add, "qsort( pending, numPending, sizeof( pending[0] ), R_CompareEffectSubmitDistance );",
            "R_AddEffectSurfaces")


def validate_spawn_domains() -> None:
    domains = read("src", "bse", "BSE_SpawnDomains.cpp")
    normals = body_of(domains, "const idVec3 bseCubeNormals[6] = {", "BSE_SpawnDomains.cpp")
    order = re.findall(r"idVec3\(([-0-9., f]+)\)", normals)
    expected = [
        "-1.0f, 0.0f, 0.0f", "0.0f, -1.0f, 0.0f", "0.0f, 0.0f, -1.0f",
        "1.0f, 0.0f, 0.0f", "0.0f, 1.0f, 0.0f", "0.0f, 0.0f, 1.0f",
    ]
    if order != expected:
        raise AssertionError(f"bseCubeNormals must keep retail face order {expected}, found {order}")
    if not re.search(r"const idMat3 bseModelToEffect\(\s*0(\.0f)?, 1(\.0f)?, 0(\.0f)?,\s*0(\.0f)?, 0(\.0f)?, 1(\.0f)?,\s*1(\.0f)?, 0(\.0f)?, 0(\.0f)?\)",
                     domains):
        raise AssertionError("bseModelToEffect must keep retail rows (0,1,0) (0,0,1) (1,0,0)")


def validate_manager_surface() -> None:
    manager = read("src", "bse", "BSE_Manager.cpp")
    require(manager, 'idCVar bse_showBounds("bse_showBounds", "0", CVAR_INTEGER,', "BSE_Manager.cpp")
    require(manager, 'idCVar bse_scale("bse_scale", "1", CVAR_FLOAT | CVAR_ARCHIVE,', "BSE_Manager.cpp")
    require(manager, 'cmdSystem->AddCommand("bseStats",', "rvBSEManagerLocal::Init")
    require(manager, 'cmdSystem->AddCommand("bseLog",', "rvBSEManagerLocal::Init")


def validate_particle_runtime_cost() -> None:
    # The used list keeps retail's order (end time, equal times newest first). A new
    # particle may be placed from the tail only in a list that is in that order:
    # constant segments rewrite their end times as they draw.
    runtime = read("src", "bse", "BSE_SegmentRuntime.cpp")
    insert = body_of(runtime, "ID_INLINE void InsertByEndTime(", "BSE_SegmentRuntime.cpp")
    require(insert, "if (sorted && listFast) {", "InsertByEndTime")
    require(insert, "while (prev && !(particle->GetEndTime() > prev->GetEndTime())) {", "InsertByEndTime")
    require(insert, "while (cur && particle->GetEndTime() > cur->GetEndTime()) {", "InsertByEndTime")
    link = body_of(runtime, "void rvSegment::LinkUsedParticle(", "BSE_SegmentRuntime.cpp")
    require(link, "InsertByEndTime(mUsedHead, mUsedTail, mUsedTailEnd, particle, !st->GetInfiniteDuration());",
            "rvSegment::LinkUsedParticle")
    forbid(runtime, "void rvSegment::Sort(", "BSE_SegmentRuntime.cpp",
           "sorting the used list by distance in place breaks the end-time order expiry and insertion rely on; "
           "depth-sorted segments sort a copy (ParticleOrder.h)")

    # A portal sky is one more view: it culls effects like any other, so the map's
    # effects are neither built for the sky camera nor drawn into the sky.
    light = read("src", "renderer", "tr_light.cpp")
    if not re.search(r'idCVar bse_cullPortalSky\(\s*"bse_cullPortalSky",\s*"1",', light):
        raise AssertionError("bse_cullPortalSky must default to 1")
    for signature in ("static bool R_CullEffectByArea(", "static bool R_CullEffectByFrustum("):
        body = body_of(light, signature, "tr_light.cpp")
        require(body, "R_IsPortalSkyView() && !bse_cullPortalSky.GetBool()", signature)
    areas = body_of(light, "static bool R_EffectBoundsAreaVisible(", "tr_light.cpp")
    require(areas, "numAreas >= rvRenderEffectLocal::MAX_CULL_AREAS", "R_EffectBoundsAreaVisible")


def validate_soft_particle_tier() -> None:
    # Soft particles are automatic by preset tier: off where com_machineSpec is 0
    # (Minimum, Low Power, Low). Both renderers must ask the resolved setting, and a
    # saved 1 from before the automatic default moves to it once.
    init = read("src", "renderer", "RenderSystem_init.cpp")
    require(init, 'idCVar r_softParticles( "r_softParticles", "-1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,', "RenderSystem_init.cpp")
    enabled = body_of(init, "bool R_SoftParticlesEnabled( void ) {", "RenderSystem_init.cpp")
    require(enabled, "return !R_BottomPresetTier();", "R_SoftParticlesEnabled")
    tier = body_of(init, "static bool R_BottomPresetTier( void ) {", "RenderSystem_init.cpp")
    require(tier, 'cvarSystem->Find( "com_machineSpec" )', "R_BottomPresetTier")
    require(tier, "machineSpec != NULL && machineSpec->GetInteger() == 0", "R_BottomPresetTier")
    for parts in (("src", "renderer", "draw_common.cpp"), ("src", "renderer", "Vulkan", "vk_Backend.cpp")):
        source = read(*parts)
        forbid(source, "r_softParticles.GetBool()", parts[-1], "-1 is true as a bool: ask R_SoftParticlesEnabled()")
        require(source, "R_SoftParticlesEnabled()", parts[-1])
    common = read("src", "framework", "Common.cpp")
    migrate = body_of(common, "static void Common_MigrateLegacySoftParticles( void ) {", "Common.cpp")
    require(migrate, 'cvarSystem->GetCVarInteger( "r_softParticles" ) == 1', "Common_MigrateLegacySoftParticles")
    require(common, "\tCommon_MigrateLegacySoftParticles();", "Common.cpp")


def main() -> int:
    try:
        validate_single_value_tables()
        validate_sound_emitter_ownership()
        validate_sound_segment_diversity()
        validate_generated_line_order()
        validate_envelope_rate()
        validate_vertex_colour()
        validate_model_particle_vertices()
        validate_effect_timing_and_order()
        validate_spawn_domains()
        validate_manager_surface()
        validate_particle_runtime_cost()
        validate_soft_particle_tier()
    except AssertionError as error:
        print(f"bse_retail_parity: FAILED - {error}")
        return 1

    print("bse_retail_parity: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
