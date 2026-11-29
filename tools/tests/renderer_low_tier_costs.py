#!/usr/bin/env python3
"""Static contracts for the render costs the low presets must not pay (FPS-10).

On an integrated GPU a copy of the scene depth costs about 2 ms of a 1080p
frame, so a pass that takes one has to earn it. Two passes did not on the
bottom presets:

- Heat haze tests its refracted read against the scene depth. With soft
  particles off, the haze was the last reader of the main view's copy there.
  The automatic setting tests wherever a view already has the copy and makes
  one for the haze alone only from the Performance preset up.
- The Vulkan portal-sky mask draws the main view's world depth early and
  captures it. That pays only where the capture replaces the SSAO snapshot,
  so the automatic setting masks only a backdrop whose main view asks for SSAO.

The soft-particle tier rule lives with the effects contracts in
bse_retail_parity.py; all three resolve the tier through R_BottomPresetTier.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path


def read(root: Path, *parts: str) -> str:
    return root.joinpath(*parts).read_text(encoding="utf-8", errors="replace")


def require(source: str, token: str, label: str) -> None:
    if token not in source:
        raise AssertionError(f"Missing {token!r} in {label}")


def forbid(source: str, token: str, label: str, why: str) -> None:
    if token in source:
        raise AssertionError(f"Unexpected {token!r} in {label}: {why}")


def body_of(source: str, signature: str, label: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"Missing {signature!r} in {label}")
    brace = source.find("{", start)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace + 1 : index]
    raise AssertionError(f"Unterminated body for {signature!r} in {label}")


def validate_bottom_tier(root: Path) -> None:
    init = read(root, "src", "renderer", "RenderSystem_init.cpp")
    tier = body_of(init, "static bool R_BottomPresetTier( void ) {", "RenderSystem_init.cpp")
    require(tier, 'cvarSystem->Find( "com_machineSpec" )', "R_BottomPresetTier")
    # an unset tier (-1, before the first detection) is not a bottom one
    require(tier, "machineSpec != NULL && machineSpec->GetInteger() == 0", "R_BottomPresetTier")


def validate_heat_haze_depth(root: Path) -> None:
    init = read(root, "src", "renderer", "RenderSystem_init.cpp")
    require(
        init,
        'idCVar r_heatHazeDepthReject( "r_heatHazeDepthReject", "-1", CVAR_RENDERER | CVAR_INTEGER,',
        "RenderSystem_init.cpp",
    )
    captures = body_of(init, "bool R_HeatHazeDepthRejectCaptures( void ) {", "RenderSystem_init.cpp")
    require(captures, "return !R_BottomPresetTier();", "R_HeatHazeDepthRejectCaptures")
    enabled = body_of(init, "bool R_HeatHazeDepthRejectEnabled( void ) {", "RenderSystem_init.cpp")
    require(enabled, "r_heatHazeDepthReject.GetInteger() != 0", "R_HeatHazeDepthRejectEnabled")

    gl = read(root, "src", "renderer", "draw_common.cpp")
    vk = read(root, "src", "renderer", "Vulkan", "vk_GuiExecutor.cpp")
    for source, label in ((gl, "draw_common.cpp"), (vk, "vk_GuiExecutor.cpp")):
        forbid(source, "r_heatHazeDepthReject.GetBool()", label, "-1 is true as a bool: ask the two helpers")
        require(source, "R_HeatHazeDepthRejectCaptures()", label)
        require(source, "R_HeatHazeDepthRejectEnabled()", label)
    prepare = body_of(gl, "static void RB_PrepareHeatHazeSceneDepth( void ) {", "draw_common.cpp")
    require(prepare, "!R_HeatHazeDepthRejectCaptures() || backEnd.currentDepthCopied", "RB_PrepareHeatHazeSceneDepth")
    bind = body_of(gl, "static void RB_BindHeatHazeSceneDepth( void ) {", "draw_common.cpp")
    require(bind, "R_HeatHazeDepthRejectEnabled() && backEnd.currentDepthCopied", "RB_BindHeatHazeSceneDepth")
    wants = body_of(vk, "static bool VK_Exec_StageWantsHeatHazeSceneDepth(", "vk_GuiExecutor.cpp")
    require(wants, "!R_HeatHazeDepthRejectEnabled()", "VK_Exec_StageWantsHeatHazeSceneDepth")
    # the capture for the haze alone is the one the tier withholds
    require(
        vk,
        "if ( !backEnd.currentDepthCopied && R_HeatHazeDepthRejectCaptures()\n"
        "\t\t\t\t&& VK_Exec_StageWantsHeatHazeSceneDepth( pStage )\n"
        "\t\t\t\t&& VK_Exec_CaptureCurrentDepth( viewDef ) ) {",
        "vk_GuiExecutor.cpp",
    )


def validate_portal_sky_mask(root: Path) -> None:
    post = read(root, "src", "renderer", "Vulkan", "vk_PostProcess.cpp").replace("\r\n", "\n")
    require(
        post,
        'static idCVar r_vkPortalSkyMask( "r_vkPortalSkyMask", "-1", CVAR_RENDERER | CVAR_INTEGER,',
        "vk_PostProcess.cpp",
    )
    forbid(post, "r_vkPortalSkyMask.GetBool()", "vk_PostProcess.cpp", "-1 is true as a bool")
    plan = body_of(post, "void VK_PostProcess_PlanPortalSkyMask(", "vk_PostProcess.cpp")
    require(plan, "r_vkPortalSkyMask.GetInteger() != 0 && !r_skipPostProcess.GetBool()", "VK_PostProcess_PlanPortalSkyMask")
    mask = body_of(post, "bool VK_PostProcess_PortalSkyMask(", "vk_PostProcess.cpp")
    gate = "if ( r_vkPortalSkyMask.GetInteger() < 0 && !VK_Post_SSAORequested( mainView ) ) {"
    require(mask, gate, "VK_PostProcess_PortalSkyMask")
    # refused before the early world target exists or anything is drawn
    if mask.index(gate) > mask.index("VK_Post_EnsureEarlyWorldTarget("):
        raise AssertionError("the automatic portal-sky mask must be refused before its target is made")
    # the pairs still name each backdrop's main view with the mask off (temporal scene owner)
    require(plan, "vkPortalSkyPairs[ vkPortalSkyPairCount ].mainView = mainView;", "VK_PostProcess_PlanPortalSkyMask")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repository", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root = args.repository.resolve()
    try:
        validate_bottom_tier(root)
        validate_heat_haze_depth(root)
        validate_portal_sky_mask(root)
    except AssertionError as error:
        print(f"renderer_low_tier_costs: FAILED - {error}")
        return 1
    print("renderer_low_tier_costs: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
