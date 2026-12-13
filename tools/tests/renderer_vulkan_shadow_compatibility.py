#!/usr/bin/env python3
"""Regression contracts for Vulkan shadow ownership and graceful fallback."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import math
import re
import sys
import tempfile
from pathlib import Path
from types import ModuleType


ROOT = Path(__file__).resolve().parents[2]
TEST_PATH = "tools/tests/renderer_vulkan_shadow_compatibility.py"


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def compact(value: str) -> str:
    """Ignore indentation and line wrapping while retaining source semantics."""
    return " ".join(value.split())


def require(haystack: str, needle: str, context: str) -> None:
    if needle not in haystack:
        raise AssertionError(f"Missing {needle!r} in {context}")


def require_compact(haystack: str, needle: str, context: str) -> None:
    if compact(needle) not in compact(haystack):
        raise AssertionError(f"Missing compact source contract {compact(needle)!r} in {context}")


def require_order(haystack: str, needles: tuple[str, ...], context: str) -> None:
    compact_haystack = compact(haystack)
    previous = -1
    for needle in needles:
        compact_needle = compact(needle)
        position = compact_haystack.find(compact_needle, previous + 1)
        if position == -1:
            raise AssertionError(f"Missing {compact_needle!r} in {context}")
        if position <= previous:
            raise AssertionError(f"Expected ordered source contracts in {context}: {needles!r}")
        previous = position


def braced_body(source: str, marker: str, context: str) -> str:
    search_from = 0
    while True:
        start = source.find(marker, search_from)
        if start == -1:
            raise AssertionError(f"Missing function definition {marker!r} in {context}")

        suffix_start = start + len(marker)
        marker_brace = marker.rfind("{")
        if marker_brace != -1:
            opening_brace = start + marker_brace
            break
        opening_brace = source.find("{", suffix_start)
        semicolon = source.find(";", suffix_start)
        if opening_brace != -1 and (semicolon == -1 or opening_brace < semicolon):
            break

        # Skip forward declarations and continue at the next occurrence of the
        # marker. Shadow-cache storage validators intentionally need prototypes
        # because cache expiry calls them before their definitions.
        search_from = suffix_start

    depth = 0
    for index in range(opening_brace, len(source)):
        char = source[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[start : index + 1]

    raise AssertionError(f"Could not find closing brace for {marker!r} in {context}")


SHARED_CASTER_CLASSIFICATION = "const bool dynamicCasterSurf = R_ShadowMapCasterIsDynamic( entityDef, shadowShader );"


def require_shared_caster_classification(interaction: str, context: str) -> str:
    """One live/static verdict per caster surface routes it and signs it.

    R_RecordShadowMapCaster used to classify the caster again for the
    signature; it now takes the verdict the surface was routed by
    (R_ShadowMapCasterIsDynamic for that surface's material), so the chain a
    caster joins and whether it reaches the static signature cannot disagree.
    Returns the R_RecordShadowMapCaster definition.
    """
    record = braced_body(interaction, "static void R_RecordShadowMapCaster(", context)
    require_compact(
        record,
        "const bool expandedCaster, const bool localOwnership, const bool dynamicCaster ) {",
        f"{context}: the signature takes the routing verdict",
    )
    add = braced_body(interaction, "void idInteraction::AddActiveInteraction(", context)
    if compact(add).count(compact(SHARED_CASTER_CLASSIFICATION)) != 1:
        raise AssertionError(f"{context}: one per-surface live verdict must route and sign each caster")
    calls = re.findall(r"R_RecordShadowMapCaster\(([^;]*)\);", add)
    if len(calls) != 2:
        raise AssertionError(f"{context}: opaque and translucent casters are both recorded, found {len(calls)}")
    for call in calls:
        arguments = [argument.strip() for argument in compact(call).split(",")]
        if len(arguments) != 8 or arguments[2] != "shadowShader" or arguments[-1] != "dynamicCasterSurf":
            raise AssertionError(
                f"{context}: a caster is signed with the verdict for the material it was routed by: {compact(call)!r}"
            )
    require_order(
        add,
        (
            SHARED_CASTER_CLASSIFICATION,
            "R_RecordShadowMapCaster( vLight, entityDef, shadowShader,",
            "dynamicCasterSurf ? &vLight->localShadowMapDynamicCasters : &vLight->localShadowMapCasters,",
            "dynamicCasterSurf ? &vLight->globalShadowMapDynamicCasters : &vLight->globalShadowMapCasters,",
            "R_RecordShadowMapCaster( vLight, entityDef, shadowShader,",
        ),
        f"{context}: the verdict precedes recording and chain routing",
    )
    return record


def load_test_module(relative_path: str, module_name: str) -> ModuleType:
    path = ROOT / relative_path
    spec = importlib.util.spec_from_file_location(module_name, path)
    if spec is None or spec.loader is None:
        raise AssertionError(f"Could not load Python test module {relative_path}")
    module = importlib.util.module_from_spec(spec)
    # dataclasses and other runtime type helpers resolve the defining module
    # through sys.modules while its top-level declarations execute.
    sys.modules[module_name] = module
    spec.loader.exec_module(module)
    return module


def write_rgb_tga(path: Path, width: int, height: int, value: int) -> None:
    header = bytearray(18)
    header[2] = 2
    header[12:14] = width.to_bytes(2, "little")
    header[14:16] = height.to_bytes(2, "little")
    header[16] = 24
    pixel = bytes((value, value, value))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(header) + pixel * (width * height))


def validate_shadow_effectiveness_image_gate() -> None:
    gameplay = load_test_module(
        "tools/tests/renderer_gameplay_benchmark.py",
        "openq4_renderer_gameplay_shadow_image_contract",
    )
    tmp_root = ROOT / ".tmp"
    tmp_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix="shadow-image-contract-", dir=tmp_root
    ) as temp_name:
        temp = Path(temp_name)
        savepath = temp / "save"
        actual = savepath / "baseoq4" / "screenshots" / "renderer-bench" / "sp_0.tga"
        references = temp / "references"
        reference = references / actual.name
        write_rgb_tga(actual, 4, 4, 0)
        write_rgb_tga(reference, 4, 4, 0)

        identical = gameplay.compare_screenshot_difference_if_requested(
            actual, savepath, references, 0.1, 1, "shadow-contract"
        )
        if identical.get("status") != "difference-compared" or identical.get("pass"):
            raise AssertionError(
                "Identical shadows-on/off TGAs must not satisfy the shadow effectiveness gate"
            )

        write_rgb_tga(reference, 4, 4, 255)
        parity = gameplay.compare_screenshot_if_requested(
            actual, savepath, references, 0.0, 0, True, "shadow-contract"
        )
        if parity.get("status") != "compared" or parity.get("pass"):
            raise AssertionError(
                "A non-identical shared/classic TGA must not satisfy exact parity thresholds"
            )

        different = gameplay.compare_screenshot_difference_if_requested(
            actual, savepath, references, 1.0, 48, "shadow-contract"
        )
        if (
            different.get("status") != "difference-compared"
            or not different.get("pass")
            or different.get("differingChannels") != 48
        ):
            raise AssertionError(
                "A material engine-TGA shadow delta must satisfy the effectiveness gate"
            )

        generated_references = temp / "generated" / "savepaths"
        generated_reference = (
            generated_references
            / "shadow-contract"
            / "baseoq4"
            / "screenshots"
            / "renderer-bench"
            / "sp_0.tga"
        )
        write_rgb_tga(generated_reference, 4, 4, 0)
        generated_tree = gameplay.compare_screenshot_if_requested(
            actual,
            savepath,
            generated_references,
            0.0,
            0,
            True,
            "shadow-contract",
        )
        if generated_tree.get("status") != "compared" or not generated_tree.get("pass"):
            raise AssertionError(
                "A reference tree generated by the gameplay runner must be consumable directly"
            )

        missing = gameplay.compare_screenshot_difference_if_requested(
            actual, savepath, temp / "missing", 0.1, 1, "shadow-contract"
        )
        if missing.get("status") != "missing-difference-reference" or missing.get("pass"):
            raise AssertionError("A missing shadows-off TGA reference must fail closed")


def validate_shared_interaction_shadow_runtime_contract() -> None:
    gameplay = load_test_module(
        "tools/tests/renderer_gameplay_benchmark.py",
        "openq4_renderer_gameplay_shadow_runtime_contract",
    )
    aggregate = (
        "Renderer shared interaction: requested=1 prepared=1 valid=1 views=1 "
        "ready=1 fallback=0 lights=1 surfaces=1 primitives=2 draw=2 noop=0 "
        "shadow=1/2/2+0 volumes=1+0 maps=2+1 modes=2+0 csm=2 "
        "stages=1/0+1/0 receivers=1/1/0 hash=0123456789abcdef status=ready "
        "GL=1/0/0 VK=0/0/0"
    )
    view = (
        "Renderer shared interaction view[0]: scene=0 pass=1 shadowPass=2/3 "
        "mode=hybrid ready=1 failure=none detail=0 drawPacket=-1 light=-1 "
        "receiver=-1 stage=-1 lights=1 surfaces=1 primitives=2/2 noop=0 "
        "shadow=1/2/2+0 volumes=1+0 maps=2+1 modes=2+0 csm=2 "
        "hash=0123456789abcdef "
        "GL=1/none/0/2+0/2+0+1+0/2+1 "
        "VK=0/none/0/0+0/0+0+0+0/0+0"
    )
    maps = (
        "Renderer shared interaction map view[0] light=0 receiver=local "
        "mode=hybrid class=projected cascades=3 alias=0 "
        "plan=0000000100000001 generation=1 casters=1+1 "
        "features=1+0+0+0 hash=1111111111111111\n"
        "Renderer shared interaction map view[0] light=0 receiver=global "
        "mode=projected class=projected cascades=3 alias=1 "
        "plan=0000000100000002 generation=1 casters=1+0 "
        "features=1+0+0+0 hash=2222222222222222"
    )
    summary = gameplay.extract_summary("\n".join((aggregate, view, maps)))
    spec = gameplay.RunSpec(
        case_id="synthetic-hybrid",
        mode="SP",
        map_name="maps/tools/mv2",
        budget_map_name="maps/tools/mv2",
        purpose="synthetic mapped receiver accounting",
        path_name="spawn-static",
        tier="auto",
        maxfps="240",
        swap_interval="0",
        display_mode="windowed",
        shadow_preset="mapped",
        renderer="best",
        render_api="gl",
        interaction_expectation="owned",
        interaction_shadow_expectation="hybrid",
    )
    failures = gameplay.evaluate_shared_interaction_evidence(spec, summary)
    if failures:
        raise AssertionError(
            "Complete hybrid map/stencil runtime evidence must pass: "
            f"{failures!r}"
        )

    bad_backend = dict(summary)
    bad_backend["sharedInteractionView"] = view.replace(
        "/2+1 VK=", "/0+0 VK="
    )
    failures = gameplay.evaluate_shared_interaction_evidence(spec, bad_backend)
    if not any("execution=" in failure for failure in failures):
        raise AssertionError(
            "Mapped backend pass-count mismatch must fail exact execution reconciliation"
        )

    malformed_shadow = dict(summary)
    malformed_shadow["sharedInteraction"] = aggregate.replace(
        "shadow=1/2/2+0 volumes=1+0", "shadow=malformed volumes=malformed"
    )
    failures = gameplay.evaluate_shared_interaction_evidence(spec, malformed_shadow)
    if not any("shadow/volume counters=missing" in failure for failure in failures):
        raise AssertionError(
            "Malformed shadow counters must fail closed without raising during backend reconciliation"
        )

    duplicate_map = dict(summary)
    duplicate_map["sharedInteractionMaps"] = maps + "\n" + maps.splitlines()[0]
    failures = gameplay.evaluate_shared_interaction_evidence(spec, duplicate_map)
    if not any("per-map reconciliation=" in failure for failure in failures):
        raise AssertionError(
            "Duplicate per-map evidence must fail exact pass identity reconciliation"
        )

    dynamic_spec = gameplay.RunSpec(
        case_id="synthetic-dynamic",
        mode="SP",
        map_name="game/airdefense2",
        budget_map_name="game/airdefense2",
        purpose="synthetic dynamic mapped-caster evidence",
        path_name="spawn-static",
        tier="auto",
        maxfps="240",
        swap_interval="0",
        display_mode="windowed",
        shadow_preset="csm",
        renderer="best",
        render_api="gl",
        interaction_expectation="owned",
        interaction_shadow_expectation="dynamic",
    )
    failures = gameplay.evaluate_shared_interaction_evidence(dynamic_spec, summary)
    if not any("dynamic caster feature missing=" in failure for failure in failures):
        raise AssertionError(
            "A dynamic target must fail unless a sealed map pass reports dynamic=1"
        )

    perforated_spec = gameplay.RunSpec(
        case_id="synthetic-perforated",
        mode="SP",
        map_name="game/storage2",
        budget_map_name="game/storage2",
        purpose="synthetic perforated mapped-caster evidence",
        path_name="spawn-static",
        tier="auto",
        maxfps="240",
        swap_interval="0",
        display_mode="windowed",
        shadow_preset="csm",
        renderer="best",
        render_api="gl",
        interaction_expectation="owned",
        interaction_shadow_expectation="perforated",
    )
    failures = gameplay.evaluate_shared_interaction_evidence(perforated_spec, summary)
    if not any("perforated caster feature missing=" in failure for failure in failures):
        raise AssertionError(
            "A perforated target must fail unless a sealed map pass reports alpha=1"
        )

    feature_summary = dict(summary)
    feature_summary["sharedInteractionMaps"] = maps.replace(
        "features=1+0+0+0", "features=1+1+1+0"
    )
    for feature_spec in (dynamic_spec, perforated_spec):
        failures = gameplay.evaluate_shared_interaction_evidence(
            feature_spec, feature_summary
        )
        if failures:
            raise AssertionError(
                "Explicit dynamic/alpha per-map evidence must satisfy its stock "
                f"target: {feature_spec.interaction_shadow_expectation} {failures!r}"
            )

    zero_shadow_summary = dict(summary)
    zero_shadow_summary["sharedInteraction"] = aggregate.replace(
        "shadow=1/2/2+0", "shadow=0/0/0+0"
    )
    zero_shadow_summary["sharedInteractionView"] = (
        view.replace("shadow=1/2/2+0", "shadow=0/0/0+0")
        .replace("/2+0+1+0/2+1 VK=", "/0+0+1+0/2+1 VK=")
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        spec, zero_shadow_summary
    )
    if not any("mapped caster accounting=" in failure for failure in failures):
        raise AssertionError(
            "Per-map caster records must not reconcile against zero aggregate shadow casters"
        )

    dual_backend_summary = dict(summary)
    dual_backend_summary["sharedInteraction"] = aggregate.replace(
        "VK=0/0/0", "VK=1/0/0"
    )
    dual_backend_summary["sharedInteractionView"] = view.replace(
        "VK=0/none/0/0+0/0+0+0+0/0+0",
        "VK=1/none/0/2+0/2+0+1+0/2+1",
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        spec, dual_backend_summary
    )
    if not any("inactive backend" in failure for failure in failures):
        raise AssertionError(
            "A selected GL run must reject simultaneous Vulkan ownership and execution"
        )

    mixed_aggregate = (
        "Renderer shared interaction: requested=1 prepared=1 valid=1 views=1 "
        "ready=1 fallback=0 lights=1 surfaces=1 primitives=1 draw=1 noop=0 "
        "shadow=1/1/1+0 volumes=1+0 maps=1+0 modes=1+0 csm=0 "
        "stages=1/0+1/0 receivers=1/0/0 hash=0123456789abcdef status=ready "
        "GL=1/0/0 VK=0/0/0"
    )
    mixed_view = (
        "Renderer shared interaction view[0]: scene=0 pass=1 shadowPass=2/3 "
        "mode=hybrid ready=1 failure=none detail=0 drawPacket=-1 light=-1 "
        "receiver=-1 stage=-1 lights=1 surfaces=1 primitives=1/1 noop=0 "
        "shadow=1/1/1+0 volumes=1+0 maps=1+0 modes=1+0 csm=0 "
        "hash=0123456789abcdef "
        "GL=1/none/0/1+0/1+0+1+0/1+0 "
        "VK=0/none/0/0+0/0+0+0+0/0+0"
    )
    mixed_map = (
        "Renderer shared interaction map view[0] light=0 receiver=local "
        "mode=projected class=projected cascades=1 alias=0 "
        "plan=0000000100000001 generation=1 casters=1+0 "
        "features=1+0+0+0 hash=1111111111111111"
    )
    mixed_spec = gameplay.RunSpec(
        case_id="synthetic-mixed",
        mode="SP",
        map_name="maps/tools/mv2",
        budget_map_name="maps/tools/mv2",
        purpose="synthetic mixed-light identity",
        path_name="spawn-static",
        tier="auto",
        maxfps="240",
        swap_interval="0",
        display_mode="windowed",
        shadow_preset="mixed",
        renderer="best",
        render_api="gl",
        interaction_expectation="owned",
        interaction_shadow_expectation="mixed",
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        mixed_spec,
        gameplay.extract_summary("\n".join((mixed_aggregate, mixed_view, mixed_map))),
    )
    if not any("map/stencil mix=" in failure for failure in failures):
        raise AssertionError(
            "Mixed ownership must include a stencil shadow light outside the mapped-light identities"
        )

    fallback_aggregate = (
        "Renderer shared interaction: requested=1 prepared=1 valid=0 views=1 "
        "ready=0 fallback=1 lights=0 surfaces=0 primitives=0 draw=0 noop=0 "
        "shadow=0/0/0+0 volumes=0+0 maps=0+0 modes=0+0 csm=0 "
        "stages=0/0+0/0 receivers=0/0/0 hash=0000000000000000 status=fallback "
        "GL=0/1/0 VK=0/0/0"
    )
    translucent_view = (
        "Renderer shared interaction view[0]: scene=0 pass=1 shadowPass=2/3 "
        "mode=none ready=0 failure=shadowMap detail=6 drawPacket=-1 light=0 "
        "receiver=-1 stage=-1 lights=0 surfaces=0 primitives=0/0 noop=0 "
        "shadow=0/0/0+0 volumes=0+0 maps=0+0 modes=0+0 csm=0 "
        "hash=0000000000000000 "
        "GL=2/shadowMap/6/0+0/0+0+0+0/0+0 "
        "VK=0/none/0/0+0/0+0+0+0/0+0"
    )
    translucent_spec = gameplay.RunSpec(
        case_id="synthetic-translucent",
        mode="SP",
        map_name="game/medlabs",
        budget_map_name="game/medlabs",
        purpose="synthetic translucent-moment fallback",
        path_name="spawn-static",
        tier="auto",
        maxfps="240",
        swap_interval="0",
        display_mode="windowed",
        shadow_preset="translucent",
        renderer="best",
        render_api="gl",
        interaction_expectation="fallback",
        interaction_shadow_expectation="translucent-fallback",
    )
    translucent_summary = gameplay.extract_summary(
        "\n".join((fallback_aggregate, translucent_view))
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        translucent_spec, translucent_summary
    )
    if failures:
        raise AssertionError(
            f"Exact translucent shadow-chain fallback must pass: {failures!r}"
        )
    wrong_fallback_summary = dict(translucent_summary)
    wrong_fallback_summary["sharedInteractionView"] = (
        translucent_view.replace("failure=shadowMap detail=6", "failure=deform detail=13")
        .replace("GL=2/shadowMap/6/", "GL=2/deform/13/")
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        translucent_spec, wrong_fallback_summary
    )
    if not any(
        "translucent-moment fallback=" in failure for failure in failures
    ):
        raise AssertionError(
            "An unrelated named fallback must not satisfy translucent-moment acceptance"
        )

    budget_aggregate = (
        aggregate.replace(
            "lights=1 surfaces=1 primitives=2 draw=2",
            "lights=4 surfaces=4 primitives=4 draw=4",
        )
        .replace(
            "shadow=1/2/2+0 volumes=1+0 maps=2+1 modes=2+0 csm=2",
            "shadow=4/4/4+0 volumes=0+0 maps=4+0 modes=1+3 csm=0",
        )
        .replace("GL=1/0/0 VK=0/0/0", "GL=0/1/0 VK=0/0/0")
    )
    budget_view = (
        view.replace(
            "lights=1 surfaces=1 primitives=2/2",
            "lights=4 surfaces=4 primitives=4/4",
        )
        .replace(
            "shadow=1/2/2+0 volumes=1+0 maps=2+1 modes=2+0 csm=2",
            "shadow=4/4/4+0 volumes=0+0 maps=4+0 modes=1+3 csm=0",
        )
        .replace(
            "GL=1/none/0/2+0/2+0+1+0/2+1",
            "GL=2/backendRejected/-1892967296/0+0/0+0+0+0/0+0",
        )
    )
    budget_maps = (
        "Renderer shared interaction map view[0] light=0 receiver=local "
        "mode=projected class=projected cascades=1 alias=0 "
        "plan=0000000100000001 generation=1 casters=1+0 "
        "features=1+0+0+0 hash=1111111111111111\n"
        "Renderer shared interaction map view[0] light=1 receiver=local "
        "mode=point class=point cascades=6 alias=0 "
        "plan=0000000100000002 generation=1 casters=1+0 "
        "features=1+0+0+0 hash=2222222222222222\n"
        "Renderer shared interaction map view[0] light=2 receiver=local "
        "mode=point class=point cascades=6 alias=0 "
        "plan=0000000100000003 generation=1 casters=1+0 "
        "features=1+0+0+0 hash=3333333333333333\n"
        "Renderer shared interaction map view[0] light=3 receiver=local "
        "mode=point class=point cascades=6 alias=0 "
        "plan=0000000100000004 generation=1 casters=1+0 "
        "features=1+0+0+0 hash=4444444444444444"
    )
    budget_spec = gameplay.RunSpec(
        case_id="synthetic-map-budget",
        mode="SP",
        map_name="maps/tools/mv2",
        budget_map_name="maps/tools/mv2",
        purpose="synthetic map-admission fallback",
        path_name="spawn-static",
        tier="auto",
        maxfps="240",
        swap_interval="0",
        display_mode="windowed",
        shadow_preset="map-budget-fallback",
        renderer="best",
        render_api="gl",
        interaction_expectation="fallback",
        interaction_shadow_expectation="map-budget-fallback",
    )
    budget_summary = gameplay.extract_summary(
        "\n".join((budget_aggregate, budget_view, budget_maps))
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        budget_spec, budget_summary
    )
    if failures:
        raise AssertionError(
            f"Exact map-transaction admission fallback must pass: {failures!r}"
        )
    wrong_budget_summary = dict(budget_summary)
    wrong_budget_summary["sharedInteractionView"] = budget_view.replace(
        "-1892967296", "1801000001"
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        budget_spec, wrong_budget_summary
    )
    if not any(
        "map-budget admission fallback=" in failure for failure in failures
    ):
        raise AssertionError(
            "An unrelated shadow-cache rejection must not satisfy map-admission fallback acceptance"
        )

    wrong_budget_light_summary = dict(budget_summary)
    wrong_budget_light_summary["sharedInteractionView"] = budget_view.replace(
        "-1892967296", "-1893967296"
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        budget_spec, wrong_budget_light_summary
    )
    if not any(
        "map-budget admission fallback=" in failure for failure in failures
    ):
        raise AssertionError(
            "A map-transaction rejection on the wrong controlled light must not satisfy the exact budget target"
        )

    duplicate_budget_maps = dict(budget_summary)
    budget_map_lines = budget_maps.splitlines()
    duplicate_budget_maps["sharedInteractionMaps"] = "\n".join(
        (*budget_map_lines[:-1], budget_map_lines[0])
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        budget_spec, duplicate_budget_maps
    )
    if not any("fallback mapped plan=" in failure for failure in failures):
        raise AssertionError(
            "Duplicate map identities must not satisfy a prepared map-budget fallback plan"
        )

    zero_budget_shadow = dict(budget_summary)
    zero_budget_shadow["sharedInteraction"] = budget_aggregate.replace(
        "shadow=4/4/4+0", "shadow=0/0/0+0"
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        budget_spec, zero_budget_shadow
    )
    if not any(
        "fallback mapped caster accounting=" in failure for failure in failures
    ):
        raise AssertionError(
            "Prepared budget maps must not reconcile against zero shadow-light/caster accounting"
        )

    undercounted_budget_shadow = dict(budget_summary)
    undercounted_budget_shadow["sharedInteraction"] = budget_aggregate.replace(
        "shadow=4/4/4+0", "shadow=4/1/1+0"
    )
    failures = gameplay.evaluate_shared_interaction_evidence(
        budget_spec, undercounted_budget_shadow
    )
    if not any(
        "fallback mapped caster accounting=" in failure for failure in failures
    ):
        raise AssertionError(
            "Per-light mapped caster minima must not exceed aggregate caster accounting"
        )


def validate_shared_interaction_shadow_profile_contract() -> None:
    gameplay = load_test_module(
        "tools/tests/renderer_gameplay_benchmark.py",
        "openq4_renderer_gameplay_shadow_profile_contract",
    )

    interaction_args = gameplay.parse_args(
        ["--profile", "interaction", "--pacing-only", "--dry-run"]
    )
    interaction_specs = gameplay.build_specs(interaction_args)
    interaction_contract = [
        (
            spec.case_id,
            spec.shadow_preset,
            spec.interaction_expectation,
            spec.interaction_shadow_expectation,
        )
        for spec in interaction_specs
    ]
    expected_interaction_contract = [
        ("sp-mv2-interaction", "unshadowed", "owned", "none"),
        ("sp-mv2-interaction", "stencil", "owned", "stencil"),
        ("sp-mv2-interaction", "mapped", "owned", "mapped"),
        ("sp-mv2-interaction", "mixed", "owned", "mixed"),
        (
            "sp-mv2-interaction",
            "map-budget-fallback",
            "fallback",
            "map-budget-fallback",
        ),
    ]
    if interaction_contract != expected_interaction_contract:
        raise AssertionError(
            "Controlled interaction profile must cover unshadowed, stencil, "
            "mapped, mixed, and atomic map-admission fallback exactly: "
            f"{interaction_contract!r}"
        )

    stock_args = gameplay.parse_args(
        ["--profile", "interaction-shadow-stock", "--pacing-only", "--dry-run"]
    )
    if ("g_stopTime", "1") not in stock_args.launch_cvars:
        raise AssertionError(
            "Stock interaction-shadow startup must begin from deterministic tic zero"
        )
    if ("ui_showGun", "0") not in stock_args.launch_cvars:
        raise AssertionError(
            "Stock interaction-shadow captures must exclude unsupported viewmodel interactions"
        )
    if ("r_multiSamples", "0") not in stock_args.launch_cvars:
        raise AssertionError(
            "Stock interaction-shadow captures must disable multisampled game targets"
        )
    direct_target_cvars = {
        "g_renderFastNoPost": "1",
        "g_renderFastNoPostDirect": "1",
        "g_renderCasUpscale": "0",
        "r_postAA": "0",
        "r_screenFraction": "100",
        "r_bloom": "0",
        "r_motionBlur": "0",
        "r_ssao": "0",
        "r_hdrToneMap": "0",
        "r_hdrDebugView": "0",
    }
    stock_extra_cvars = dict(stock_args.extra_cvars)
    if any(
        stock_extra_cvars.get(name) != value
        for name, value in direct_target_cvars.items()
    ):
        raise AssertionError(
            "Stock interaction-shadow captures must make the direct root target deterministic"
        )
    if ("g_stopTime", "0") not in stock_args.extra_cvars:
        raise AssertionError(
            "Stock interaction-shadow scenes must advance during their settle interval"
        )
    if "g_stopTime 1" not in stock_args.exec_commands:
        raise AssertionError(
            "Stock interaction-shadow scenes must freeze again before sampling"
        )
    stock_specs = gameplay.build_specs(stock_args)
    stock_contract = [
        (
            spec.case_id,
            spec.shadow_preset,
            spec.interaction_expectation,
            spec.interaction_shadow_expectation,
        )
        for spec in stock_specs
    ]
    expected_stock_contract = [
        ("shadow-projected-airdefense2", "unshadowed", "owned", "none"),
        ("shadow-projected-airdefense2", "mapped", "owned", "projected"),
        ("shadow-point-airdefense2", "unshadowed", "owned", "none"),
        ("shadow-point-airdefense2", "mapped", "owned", "point"),
        ("shadow-csm-airdefense1", "unshadowed", "owned", "none"),
        ("shadow-csm-airdefense1", "csm", "owned", "csm"),
        ("shadow-character-airdefense2", "unshadowed", "owned", "none"),
        ("shadow-character-airdefense2", "csm", "owned", "dynamic"),
        ("shadow-cutout-storage2", "unshadowed", "owned", "none"),
        ("shadow-cutout-storage2", "csm", "owned", "perforated"),
        ("shadow-hybrid-storage2", "unshadowed", "owned", "none"),
        ("shadow-hybrid-storage2", "mapped", "owned", "hybrid"),
        (
            "shadow-translucent-medlabs",
            "translucent",
            "fallback",
            "translucent-fallback",
        ),
    ]
    if stock_contract != expected_stock_contract:
        raise AssertionError(
            "Stock interaction-shadow profile must cover projected, point, CSM, "
            "dynamic, perforated, same-light hybrid, and translucent-moment "
            f"fallback exactly: {stock_contract!r}"
        )

    for spec in (*interaction_specs, *stock_specs):
        unshadowed_id = spec.id_for_shadow_preset("unshadowed")
        if spec.shadow_preset == "unshadowed" and unshadowed_id != spec.id:
            raise AssertionError(
                "Unshadowed runs must use their own capture id as the image-difference reference key"
            )
        if spec.shadow_preset != "unshadowed" and unshadowed_id == spec.id:
            raise AssertionError(
                "Shadowed runs must resolve image-difference evidence through the matching unshadowed capture id"
            )

    with contextlib.redirect_stderr(io.StringIO()):
        try:
            gameplay.parse_args(
                [
                    "--profile",
                    "interaction",
                    "--pacing-only",
                    "--require-references",
                ]
            )
        except SystemExit as exc:
            if exc.code != 2:
                raise
        else:
            raise AssertionError(
                "--require-references without --reference-dir must fail during argument validation"
            )

    shadows_off_args = gameplay.parse_args(
        [
            "--profile",
            "interaction",
            "--pacing-only",
            "--shadow-presets",
            "map-budget-fallback",
            "--set-cvar",
            "r_shadows=0",
            "--set-cvar",
            "r_useShadowMap=0",
        ]
    )
    shadows_off_specs = gameplay.build_specs(shadows_off_args)
    if any(
        spec.interaction_expectation != "owned"
        or spec.interaction_shadow_expectation != "none"
        for spec in shadows_off_specs
    ):
        raise AssertionError(
            "Shadows-off reference generation must not retain a shadow fallback expectation"
        )

    matrix = load_test_module(
        "tools/tests/renderer_validation_matrix.py",
        "openq4_renderer_validation_shadow_profile_contract",
    )
    expected_matrix_keys = {
        (profile, backend)
        for profile in ("interaction", "interaction-shadow-stock")
        for backend in ("gl", "vk")
    }

    def interaction_matrix_failures(entries: list[dict[str, object]]) -> list[str]:
        indexed: dict[tuple[object, object], dict[str, object]] = {}
        failures: list[str] = []
        for entry in entries:
            profile = entry.get("profile")
            if profile not in ("interaction", "interaction-shadow-stock"):
                continue
            key = (profile, entry.get("renderApi"))
            if key in indexed:
                failures.append(f"duplicate {key[0]}/{key[1]}")
                continue
            indexed[key] = entry

        for profile, backend in sorted(expected_matrix_keys - set(indexed)):
            failures.append(f"missing {profile}/{backend}")
        for profile, backend in sorted(
            set(indexed) - expected_matrix_keys,
            key=lambda item: (str(item[0]), str(item[1])),
        ):
            failures.append(f"unexpected {profile}/{backend}")

        for profile, backend in sorted(expected_matrix_keys & set(indexed)):
            command = str(indexed[(profile, backend)].get("command", ""))
            for required_option in (
                f"--render-api {backend}",
                "--reference-dir",
                "--require-references",
                "--image-rms-threshold 0",
                "--image-max-threshold 0",
                "--difference-reference-dir",
            ):
                if required_option not in command:
                    failures.append(
                        f"{profile}/{backend} missing option {required_option}"
                    )
            if (
                f"{profile}\\{backend}\\classic\\savepaths" not in command
                or f"{profile}\\{backend}\\shadows-off\\savepaths"
                not in command
            ):
                failures.append(
                    f"{profile}/{backend} references are not backend-scoped savepaths"
                )
        return failures

    matrix_entries = list(matrix.GAMEPLAY_BENCHMARK_HARNESS)
    matrix_failures = interaction_matrix_failures(matrix_entries)
    if matrix_failures:
        raise AssertionError(
            "Renderer validation matrix must register exactly one GL and Vulkan "
            "gate for each interaction profile: " + "; ".join(matrix_failures)
        )

    missing_fixture = [
        entry
        for entry in matrix_entries
        if (entry.get("profile"), entry.get("renderApi"))
        != ("interaction", "gl")
    ]
    if "missing interaction/gl" not in interaction_matrix_failures(missing_fixture):
        raise AssertionError(
            "Interaction matrix guard must reject a missing profile/backend pair"
        )

    duplicate_fixture = list(matrix_entries)
    duplicate_fixture.append(
        dict(
            next(
                entry
                for entry in matrix_entries
                if (entry.get("profile"), entry.get("renderApi"))
                == ("interaction", "gl")
            )
        )
    )
    if "duplicate interaction/gl" not in interaction_matrix_failures(
        duplicate_fixture
    ):
        raise AssertionError(
            "Interaction matrix guard must reject a duplicate profile/backend pair"
        )

    foundation = next(
        case
        for case in matrix.build_safe_cases(("auto", "gl33", "gl43", "gl45"))
        if case["id"] == "renderer-foundation-selftests"
    )
    foundation_args = foundation["args"]
    if not any(
        foundation_args[index : index + 3] == ["+set", "r_renderApi", "gl"]
        for index in range(len(foundation_args) - 2)
    ) or not foundation.get("preservesConfig"):
        raise AssertionError(
            "Foundation self-tests must force OpenGL without persisting the archived API choice"
        )


def validate_runtime_failure_gates() -> None:
    gameplay = load_test_module(
        "tools/tests/renderer_gameplay_benchmark.py",
        "openq4_renderer_gameplay_benchmark_contract",
    )
    matrix = load_test_module(
        "tools/tests/renderer_validation_matrix.py",
        "openq4_renderer_validation_matrix_contract",
    )

    signature_lines = {
        "binaryImageCacheWrite": "^3WARNING: ^1idBinaryImage: Could not open generated cache 'generated/images/fixture.bimage' or compact fallback 'generated/images/_compact/v1/fixture.bimage'",
        "expandedLoadscreenUpload": "^3WARNING: ^1Could not upload expanded loading background '_expandedLoadingBackground_1820x1024'; using the source levelshot",
        "vulkanValidation": "Vulkan validation: descriptor binding mismatch",
        "vulkanVuid": "Validation ID VUID-vkCmdDrawIndexed-commandBuffer-recording",
        "vulkanCallFailed": "Vulkan: vkCreateGraphicsPipelines failed (-3)",
        "vulkanDrawFailure": "^3WARNING: ^1Vulkan: descriptor retirement budget exhausted; image draw skipped",
        "fatal": "Fatal Error: renderer bootstrap stopped",
        "errorLine": "ERROR: render target creation stopped",
    }
    failure_text = "\n".join(signature_lines.values())
    native_fatal = "FATAL: renderer bootstrap stopped"
    benign_vk_result = "Vulkan: swapchain returned VK_ERROR_OUT_OF_DATE_KHR; retry scheduled"
    legacy_binary_image_warning = (
        "^3WARNING: ^1idBinaryImage: Could not open file "
        "'generated/images/legacy-fixture.bimage'"
    )
    binary_image_near_miss = (
        "idBinaryImage: Could not open generated cache 'generated/images/fixture.bimage' "
        "or compact fallback 'generated/images/_compact/v1/fixture.bimage'"
    )
    expanded_loadscreen_near_miss = (
        "Could not upload expanded loading background "
        "'_expandedLoadingBackground_1820x1024'; using the source levelshot"
    )
    expanded_loadscreen_restore = (
        "^3WARNING: ^1Could not restore expanded loading background "
        "'_expandedLoadingBackground_1820x1024' after a video restart"
    )

    for module, counter_name, context in (
        (gameplay, "warning_counts", "gameplay benchmark"),
        (matrix, "count_warning_signatures", "renderer validation matrix"),
    ):
        counter = getattr(module, counter_name)
        counts = counter(failure_text)
        for signature in signature_lines:
            if counts.get(signature) != 1:
                raise AssertionError(
                    f"{context} must count synthetic {signature} exactly once; got {counts.get(signature)!r}"
                )

        diagnostics, omitted = module.collect_failure_diagnostics(
            (("synthetic.log", failure_text),)
        )
        if omitted != 0:
            raise AssertionError(f"{context} unexpectedly omitted synthetic failure diagnostics")
        for signature, source_line in signature_lines.items():
            matches = [
                item
                for item in diagnostics
                if signature in item["signatures"] and item["text"] == source_line
            ]
            if len(matches) != 1:
                raise AssertionError(
                    f"{context} must preserve the exact source line for {signature}; got {matches!r}"
                )

        post_refusal = "^3WARNING: ^1Vulkan: r_bloom/r_hdrToneMap pass could not run (draw refused)"
        if counter(post_refusal).get("vulkanDrawFailure") != 1:
            raise AssertionError(f"{context} must reject a refused Vulkan post draw")
        if counter("Vulkan: expected draw skipped by material condition").get("vulkanDrawFailure") != 0:
            raise AssertionError(f"{context} must require a warning for skipped-draw failures")

        benign_counts = counter(benign_vk_result)
        if benign_counts.get("errorLine") != 0:
            raise AssertionError(
                f"{context} must not treat an embedded VK_ERROR_* result name as an engine ERROR line"
            )
        native_fatal_counts = counter(native_fatal)
        if native_fatal_counts.get("fatal") != 1:
            raise AssertionError(
                f"{context} must recognize the engine-native FATAL: prefix"
            )
        native_diagnostics, native_omitted = module.collect_failure_diagnostics(
            (("native-fatal.log", native_fatal),)
        )
        if native_omitted != 0 or not any(
            "fatal" in item["signatures"] and item["text"] == native_fatal
            for item in native_diagnostics
        ):
            raise AssertionError(
                f"{context} must preserve the engine-native FATAL: diagnostic line"
            )
        if counter(legacy_binary_image_warning).get("binaryImageCacheWrite") != 1:
            raise AssertionError(
                f"{context} must retain the legacy binary-image cache warning signature"
            )
        if counter(binary_image_near_miss).get("binaryImageCacheWrite") != 0:
            raise AssertionError(
                f"{context} must require WARNING: for binary-image cache write failures"
            )
        if counter(expanded_loadscreen_near_miss).get("expandedLoadscreenUpload") != 0:
            raise AssertionError(
                f"{context} must require WARNING: for expanded-loadscreen upload failures"
            )
        if counter(expanded_loadscreen_restore).get("expandedLoadscreenUpload") != 1:
            raise AssertionError(
                f"{context} must count an expanded-loadscreen restore failure after a video restart"
            )

    checks_ok, missing = matrix.evaluate_checks(
        failure_text,
        [],
        matrix.count_warning_signatures(failure_text),
    )
    if checks_ok:
        raise AssertionError("Renderer validation matrix must fail when a fatal runtime signature is present")
    for signature in signature_lines:
        expected = f"warning signature: {signature}=1"
        if expected not in missing:
            raise AssertionError(f"Renderer validation matrix did not gate {expected!r}")
    benign_ok, benign_missing = matrix.evaluate_checks(
        benign_vk_result,
        [],
        matrix.count_warning_signatures(benign_vk_result),
    )
    if not benign_ok:
        raise AssertionError(
            f"Benign Vulkan result enum should not fail the validation matrix: {benign_missing!r}"
        )

    # Exercise the full gameplay-role evaluator, not only its regex table:
    # with all ordinary role evidence present, the signatures alone fail the
    # role, while a benign Vulkan result enum remains a pass.
    tmp_root = ROOT / ".tmp"
    tmp_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="vulkan-shadow-contract-", dir=tmp_root) as temp_name:
        temp = Path(temp_name)
        savepath = temp / "save"
        log_path = savepath / "baseoq4" / "logs" / "contract.log"
        screenshot_rel = "screenshots/contract.tga"
        screenshot_path = savepath / "baseoq4" / screenshot_rel
        stdout_path = temp / "stdout.log"
        stderr_path = temp / "stderr.log"
        log_path.parent.mkdir(parents=True)
        screenshot_path.parent.mkdir(parents=True)
        stdout_path.write_text("", encoding="utf-8")
        stderr_path.write_text("", encoding="utf-8")
        write_rgb_tga(
            screenshot_path, gameplay.BUDGET_WIDTH, gameplay.BUDGET_HEIGHT, 0
        )

        spec = gameplay.RunSpec(
            case_id="vulkan-shadow-contract",
            mode="SP",
            map_name="game/contract",
            budget_map_name="game/contract",
            purpose="synthetic failure-gate coverage",
            path_name="spawn-static",
            tier="auto",
            maxfps="0",
            swap_interval="0",
            display_mode="windowed",
            shadow_preset="mapped",
            renderer="vk",
            render_api="vk",
        )

        def evaluate(log_body: str) -> dict[str, object]:
            log_path.write_text(
                "Selected renderer tier: Vulkan\n"
                f"MODE: -1, {gameplay.BUDGET_WIDTH} x {gameplay.BUDGET_HEIGHT} "
                f"windowed hz:N/A\n{log_body}\n",
                encoding="utf-8",
            )
            return gameplay.evaluate_role_result(
                spec=spec,
                role="client",
                exit_code=0,
                timed_out=False,
                elapsed_seconds=1.0,
                savepath=savepath,
                log_name="contract.log",
                stdout_path=stdout_path,
                stderr_path=stderr_path,
                screenshot_rel=screenshot_rel,
                reference_dir=None,
                rms_threshold=0.0,
                max_threshold=0,
                require_reference=False,
                require_benchmark=False,
            )

        failure_result = evaluate(failure_text)
        if failure_result["status"] != "fail":
            raise AssertionError("Gameplay role must fail when fatal Vulkan diagnostics are present")
        for signature in signature_lines:
            expected = f"{signature}=1"
            if expected not in failure_result["missing"]:
                raise AssertionError(f"Gameplay role did not gate {expected!r}")
        if len(failure_result["failureDiagnostics"]) < len(signature_lines):
            raise AssertionError("Gameplay role did not retain all synthetic failure diagnostic lines")

        benign_result = evaluate(benign_vk_result)
        if benign_result["warnings"]["errorLine"] != 0:
            raise AssertionError("Gameplay role classified VK_ERROR_* as an engine ERROR line")
        if benign_result["status"] != "pass":
            raise AssertionError(
                f"Benign Vulkan result enum should not fail the gameplay role: {benign_result['missing']!r}"
            )


def validate_receiver_ownership_split() -> None:
    header = read("src/renderer/Vulkan/vk_ShadowMap.h")
    require_order(
        header,
        (
            "typedef enum vkShadowReceiverPass_e {",
            "VK_SHADOW_RECEIVER_LOCAL = 0,",
            "VK_SHADOW_RECEIVER_GLOBAL,",
            "VK_SHADOW_RECEIVER_PASS_COUNT",
            "} vkShadowReceiverPass_t;",
        ),
        "Vulkan shadow receiver-pass enum",
    )
    require_compact(
        header,
        "vkShadowPassState_t passes[ VK_SHADOW_RECEIVER_PASS_COUNT ];",
        "per-light ownership resources",
    )
    require_compact(
        header,
        """int VK_ShadowMap_PrepareViewLights( const viewDef_t *viewDef,
                bool stencilFallbackAvailable );""",
        "active-target stencil availability contract",
    )

    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    caster_gate = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_PassHasCasters(",
        "ownership-specific caster gate",
    )
    require_order(
        caster_gate,
        (
            "vLight->globalShadowMapCasters != NULL",
            "vLight->globalShadowMapDynamicCasters != NULL",
            "return true;",
            "receiverPass == VK_SHADOW_RECEIVER_GLOBAL",
            "vLight->localShadowMapCasters != NULL",
            "vLight->localShadowMapDynamicCasters != NULL",
        ),
        "ownership-specific caster gate",
    )

    prepare = braced_body(
        shadow_map,
        "int VK_ShadowMap_PrepareViewLights(",
        "shadow-map light preparation",
    )
    require_compact(
        prepare,
        """const bool passNeeded[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
            vLight->localInteractions != NULL,
            vLight->globalInteractions != NULL || hasTranslucentReceivers
        };""",
        "ownership-specific receiver admission",
    )
    require_compact(
        prepare,
        """const bool passHasCasters[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
            VK_ShadowMap_PassHasCasters( vLight, VK_SHADOW_RECEIVER_LOCAL ),
            VK_ShadowMap_PassHasCasters( vLight, VK_SHADOW_RECEIVER_GLOBAL )
        };""",
        "ownership-specific caster admission",
    )
    safe_alias = compact(
        """receiverPass == VK_SHADOW_RECEIVER_GLOBAL
           && !VK_ShadowMap_HasLocalCasters( vLight )
           && entry.passes[ VK_SHADOW_RECEIVER_LOCAL ].valid"""
    )
    if compact(prepare).count(safe_alias) < 2:
        raise AssertionError(
            "Projected and point shadow resources must alias LOCAL to GLOBAL only when no local casters exist"
        )

    render = braced_body(
        shadow_map,
        "bool VK_ShadowMap_RenderAtlas(",
        "shadow-map caster rendering",
    )
    # Projected ownership passes route their chains through the shared
    # static/dynamic selector so the compose split lives in one place; the
    # point cube pass still walks the four chains itself, because a cube has
    # no composition path.
    pass_casters = braced_body(
        shadow_map,
        "static int VK_ShadowMap_DrawPassCasters(",
        "projected ownership caster chain selection",
    )
    for token in (
        "vLight->globalShadowMapCasters",
        "vLight->globalShadowMapDynamicCasters",
        "vLight->localShadowMapCasters",
        "vLight->localShadowMapDynamicCasters",
    ):
        if pass_casters.count(token) < 1 or render.count(token) < 1:
            raise AssertionError(
                f"Projected and point ownership passes must both retain caster chain {token!r}"
            )
    for global_only_chain in (
        "vLight->localShadowMapCasters",
        "vLight->localShadowMapDynamicCasters",
    ):
        if f"globalOwnership && drawStatic" not in pass_casters or (
            f"globalOwnership && drawDynamic" not in pass_casters
        ):
            raise AssertionError(
                "Projected GLOBAL resources must gate the local caster chains on ownership"
            )
        if global_only_chain not in pass_casters:
            raise AssertionError(
                f"Projected GLOBAL resources must add local caster chain {global_only_chain!r}"
            )
    if compact(render).count(
        compact("receiverPass == VK_SHADOW_RECEIVER_GLOBAL")
    ) < 1:
        raise AssertionError(
            "Point GLOBAL resources must add local caster chains"
        )

    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    # RT-03 hybrid ray-traced shadows replace both shadow maps and stencil
    # volumes for the view; otherwise the mapped admission learns whether the
    # active target can take the stencil fallback.
    require_compact(
        interactions,
        """const bool stencilFallbackAvailable =
                activeTargetHasStencil &&
                interPass.pipelineStencilShadow != VK_NULL_HANDLE;
            if ( !interPass.rtShadowsActive && VK_ShadowMap_PrepareViewLights(
                    viewDef, stencilFallbackAvailable ) > 0 )""",
        "active-target stencil availability handoff",
    )
    stencil_pass = braced_body(
        interactions,
        "static bool VK_StencilShadowPass(",
        "runtime stencil-volume submission",
    )
    require_order(
        stencil_pass,
        (
            "bool complete = true;",
            "interPass.volumeSkipCount++;",
            "complete = false;",
            "return complete;",
        ),
        "runtime stencil-volume completion result",
    )
    if stencil_pass.count("complete = false;") < 3:
        raise AssertionError(
            "Every classic and packed stencil geometry failure must invalidate the runtime fallback"
        )

    draw_lights = braced_body(
        interactions,
        "void VK_Interactions_DrawLights(",
        "Vulkan light interactions",
    )
    require_order(
        draw_lights,
        (
            """localShadowState = VK_ShadowMap_PassState(
                shadowState, VK_SHADOW_RECEIVER_LOCAL );""",
            """globalShadowState = VK_ShadowMap_PassState(
                shadowState, VK_SHADOW_RECEIVER_GLOBAL );""",
            "localEmptyFallback ? NULL : localShadowState",
            "VK_DrawInteractionChain( vLight->localInteractions );",
            "globalEmptyFallback ? NULL : globalShadowState",
            "VK_DrawInteractionChain( vLight->globalInteractions );",
        ),
        "ownership-specific receiver selection",
    )


def validate_shadow_depth_format_selection() -> None:
    device_header = read("src/renderer/Vulkan/VulkanDevice.h")
    for field in (
        "VkFormat shadowDepthFormat;",
        "bool shadowDepthHasStencil;",
        "bool shadowDepthFilterLinear;",
    ):
        require_compact(device_header, field, "Vulkan shadow depth capabilities")

    device = read("src/renderer/Vulkan/VulkanDevice.cpp")
    stencil_classifier = braced_body(
        device,
        "static bool VK_Device_DepthFormatHasStencil(",
        "depth/stencil format classification",
    )
    require_order(
        stencil_classifier,
        (
            "case VK_FORMAT_D16_UNORM_S8_UINT:",
            "case VK_FORMAT_D24_UNORM_S8_UINT:",
            "case VK_FORMAT_D32_SFLOAT_S8_UINT:",
            "return true;",
            "default:",
            "return false;",
        ),
        "depth/stencil format classification",
    )

    selector = braced_body(
        device,
        "static void VK_Device_SelectShadowDepthFormat(",
        "shadow depth-format selection",
    )
    require_order(
        selector,
        (
            "vkCtx.shadowDepthFormat = VK_FORMAT_UNDEFINED;",
            "VK_FORMAT_D24_UNORM_S8_UINT,",
            # No shadow consumer reads stencil, so a device without packed
            # 24-bit depth (AMD, Apple) takes four-byte float depth before the
            # eight-byte stencil-carrying form: same depth, half the memory.
            "VK_FORMAT_D32_SFLOAT,",
            "VK_FORMAT_D32_SFLOAT_S8_UINT,",
            "VK_FORMAT_X8_D24_UNORM_PACK32,",
            "VK_FORMAT_D16_UNORM,",
            "VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT",
            "VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT",
            "VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT",
            "VK_FORMAT_FEATURE_2_TRANSFER_SRC_BIT",
            "VK_FORMAT_FEATURE_2_TRANSFER_DST_BIT",
            "vkGetPhysicalDeviceFormatProperties2(",
            # VkFormatProperties3 is core 1.3 and every implementation at the
            # renderer's API floor populates it, but an implementation that
            # left it zeroed would silently reject every candidate and disable
            # shadow maps, so the selector falls back to the 1.0 flags.
            "VkFormatFeatureFlags2 optimalFeatures = props3.optimalTilingFeatures;",
            "if ( optimalFeatures == 0 ) {",
            "props2.formatProperties.optimalTilingFeatures",
            "VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT",
            "optimalFeatures |= VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT;",
            "( optimalFeatures & requiredFeatures ) != requiredFeatures",
            "VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_FILTER_LINEAR_BIT",
            "nearestFallback = candidates[ i ];",
            "vkCtx.shadowDepthFormat = candidates[ i ];",
            "vkCtx.shadowDepthHasStencil = VK_Device_DepthFormatHasStencil( candidates[ i ] );",
            "vkCtx.shadowDepthFilterLinear = true;",
        ),
        "shadow depth-format selection",
    )
    require_compact(
        selector,
        """if ( vkCtx.shadowDepthFormat == VK_FORMAT_UNDEFINED
            && nearestFallback != VK_FORMAT_UNDEFINED )""",
        "nearest-filter shadow depth fallback",
    )
    require_compact(
        selector,
        "vkCtx.shadowDepthHasStencil = nearestFallbackHasStencil;",
        "nearest-filter shadow stencil metadata",
    )

    device_init = braced_body(device, "bool VK_Device_Init(", "Vulkan device initialization")
    require_order(
        device_init,
        (
            "vkCtx.physicalDevice = selected.device;",
            "VK_Device_SelectShadowDepthFormat();",
        ),
        "shadow depth probing after physical-device selection",
    )

    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    for marker, context in (
        ("VkPipeline VK_Exec_CasterPipeline(", "projected shadow caster pipeline"),
        ("VkPipeline VK_Exec_PointCasterPipeline(", "point shadow caster pipeline"),
    ):
        caster_pipeline = braced_body(executor, marker, context)
        require(caster_pipeline, "const bool withStencil = VK_ShadowMap_UseStencilAttachment();", context)
        require(caster_pipeline, "[withStencil ? 1 : 0]", "separate cached pipeline variants")
        require_compact(
            caster_pipeline,
            "target.depthFormat = vkCtx.shadowDepthFormat;",
            context,
        )
        require_compact(
            caster_pipeline,
            """target.stencilFormat = withStencil
                ? vkCtx.shadowDepthFormat : VK_FORMAT_UNDEFINED;""",
            context,
        )

    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    stencil_attachment = braced_body(shadow_map, "bool VK_ShadowMap_UseStencilAttachment(", "unused shadow stencil")
    require_compact(stencil_attachment,
        "return vkCtx.shadowDepthHasStencil && r_vkShadowStencilAttachmentReference.GetBool();",
        "reference attachment gated by actual format")
    for pipeline in ("casterPipeline", "pointCasterPipeline", "pointCasterLayeredPipeline"):
        if executor.count(f"for ( VkPipeline &pipeline : vkExec.{pipeline} )") != 2:
            raise AssertionError("Both caster variants must retire on shutdown and format reconfiguration")
    aspect_mask = braced_body(
        shadow_map,
        "static VkImageAspectFlags VK_ShadowMap_DepthAspectMask(",
        "shadow attachment aspect selection",
    )
    require_compact(
        aspect_mask,
        """VK_IMAGE_ASPECT_DEPTH_BIT |
            ( vkCtx.shadowDepthHasStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0 )""",
        "shadow attachment aspect selection",
    )

    resources = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_EnsureResources(",
        "shadow-map resource creation",
    )
    require_order(
        resources,
        (
            "vkCtx.shadowDepthFormat == VK_FORMAT_UNDEFINED",
            "ici.format = vkCtx.shadowDepthFormat;",
            """ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                | VK_IMAGE_USAGE_SAMPLED_BIT
                | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                | VK_IMAGE_USAGE_TRANSFER_DST_BIT;""",
            "ivci.subresourceRange.aspectMask = VK_ShadowMap_DepthAspectMask();",
            "ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;",
            "vkCtx.shadowDepthFilterLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST",
            "sci.compareEnable = VK_TRUE;",
        ),
        "shadow-map resource creation",
    )

    render = braced_body(
        shadow_map,
        "bool VK_ShadowMap_RenderAtlas(",
        "shadow-map caster rendering",
    )
    if compact(render).count(
        compact("ri.pStencilAttachment = VK_ShadowMap_UseStencilAttachment() ? &depth : NULL;")
    ) < 2:
        raise AssertionError(
            "Projected and point shadow rendering must both omit stencil attachment metadata for depth-only formats"
        )


def validate_csm_atlas_and_receiver_contract() -> None:
    header = read("src/renderer/Vulkan/vk_ShadowMap.h")
    require(header, '#include "../ShadowMapProjected.h"', "Vulkan CSM shared state")
    require_compact(
        header,
        "float atlasRects[ SHADOWMAP_PROJECTED_MAX_CASCADES ][ 4 ];",
        "per-cascade atlas rectangles",
    )
    require_compact(
        header,
        "shadowMapProjectedLightState_t projectedState;",
        "full projected-light CSM state",
    )

    classification_source = read("src/renderer/ShadowMapClassification.cpp")
    classification = braced_body(
        classification_source,
        "shadowMapLightClassification_t R_ClassifyShadowMapLight(",
        "shared shadow-map light classification",
    )
    require_order(
        classification,
        (
            "if ( classification.csmEnabled )",
            "classification.cascadeCount = requestedCascadeCount;",
            "classification.atlasDiv = 2;",
            "classification.tileCount = requestedCascadeCount;",
        ),
        "CSM 2x2 atlas classification",
    )

    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    allocator = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_AllocTileBlock(",
        "contiguous shadow-atlas block allocator",
    )
    # The lights of a view no longer share one tile size, so blocks are cut
    # by buddy allocation: power-of-two squares inside a power-of-two root,
    # with the same edges the front end counts with. A row scan wastes the
    # space under a small block that follows a large one.
    require_order(
        allocator,
        (
            "const int rootEdge = R_ShadowMapAtlasRootEdge( vkShadow.atlasSize );",
            "const int blockEdge = R_ShadowMapAtlasBlockEdge( blockSize, 1 );",
            "blockSize <= 0 || blockEdge <= 0 || blockEdge > rootEdge",
            "return false;",
            "while ( ( rootEdge >> level ) > blockEdge ) {",
            "return VK_ShadowMap_TakeAtlasBlock( level, rootEdge, tileX, tileY );",
        ),
        "contiguous shadow-atlas block allocator",
    )
    take = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_TakeAtlasBlock(",
        "shadow-atlas buddy allocation",
    )
    require_order(
        take,
        (
            "if ( vkShadow.atlasFreeCount[ level ] > 0 ) {",
            "return true;",
            "if ( level == 0 ) {",
            "if ( !vkShadow.atlasRootFree ) {",
            "return false;",
            "vkShadow.atlasRootFree = false;",
            "if ( !VK_ShadowMap_TakeAtlasBlock( level - 1, rootEdge, x, y ) ) {",
            "const int edge = rootEdge >> level;",
            "for ( int quarter = 3 ; quarter >= 1 ; quarter-- ) {",
            "vkShadow.atlasFreeX[ level ][ slot ] = x + ( quarter & 1 ) * edge;",
            "vkShadow.atlasFreeY[ level ][ slot ] = y + ( quarter >> 1 ) * edge;",
        ),
        "a free block of the size is taken, else the next larger one is split in four",
    )
    if shadow_map.count("VK_ShadowMap_ResetAtlasBlocks();") != 2:
        raise AssertionError("every prepared view and every release must cut the atlas afresh")

    projected_alloc = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_AllocateProjectedPass(",
        "projected cascade-block allocation",
    )
    require_order(
        projected_alloc,
        (
            "const int atlasDiv = idMath::ClampInt( 1, 2, light.projectedState.atlasDiv );",
            "const int blockSize = light.tileSize * atlasDiv;",
            "VK_ShadowMap_AllocTileBlock( blockSize, tileX, tileY )",
            "VK_ShadowMap_SetProjectedPassRects( light, pass, tileX, tileY,",
            "? 1.0f / (float)blockSize : light.invAtlasSize[ 0 ] );",
        ),
        "projected cascade block allocation",
    )
    # one placement for a pass's own block and for the block of a pass that
    # shares the LOCAL pass's resident tile
    require_order(
        braced_body(shadow_map, "static void VK_ShadowMap_SetProjectedPassRects(", "projected cascade rects"),
        (
            "pass.tileX = tileX;",
            "pass.tileY = tileY;",
            "pass.invMapSize = invMapSize;",
            "const int atlasDiv = idMath::ClampInt( 1, 2, light.projectedState.atlasDiv );",
            "const int cascadeCount = idMath::ClampInt( 1, SHADOWMAP_PROJECTED_MAX_CASCADES, light.projectedState.cascadeCount );",
            "for ( int cascadeIndex = 0 ; cascadeIndex < cascadeCount ; cascadeIndex++ )",
            "const int cascadeX = cascadeIndex % atlasDiv;",
            "const int cascadeY = cascadeIndex / atlasDiv;",
            "const int cascadeTileX = tileX + cascadeX * light.tileSize;",
            "const int cascadeTileY = tileY + cascadeY * light.tileSize;",
            "pass.atlasRects[ cascadeIndex ][ 0 ] = (float)cascadeTileX * invMapSize;",
            "pass.atlasRects[ cascadeIndex ][ 1 ] = (float)( cascadeTileY + light.tileSize ) * invMapSize;",
            "pass.atlasRects[ cascadeIndex ][ 2 ] = (float)( cascadeTileX + light.tileSize ) * invMapSize;",
            "pass.atlasRects[ cascadeIndex ][ 3 ] = (float)cascadeTileY * invMapSize;",
        ),
        "projected 1x1/2x2 cascade tile placement",
    )

    prepare = braced_body(
        shadow_map,
        "int VK_ShadowMap_PrepareViewLights(",
        "projected CSM light preparation",
    )
    require_order(
        prepare,
        (
            "const int requestedAtlasDiv = idMath::ClampInt( 1, 2, classification.atlasDiv );",
            "const int tileSize = R_ShadowMapProjectedTileSize( vLight, requestedAtlasDiv, vkShadow.atlasSize );",
            "if ( tileSize <= 0 ) {",
            "R_BuildShadowMapProjectedLightState( vLight, viewDef, tileSize, projectedState );",
            "projectedState.cascadeCount > SHADOWMAP_PROJECTED_MAX_CASCADES",
            "projectedState.atlasDiv < 1 || projectedState.atlasDiv > 2",
            "projectedState.tileSize * projectedState.atlasDiv > vkShadow.atlasSize",
            "entry.tileSize = projectedState.tileSize;",
            "entry.projectedState = projectedState;",
        ),
        "projected CSM admission and state retention",
    )

    render = braced_body(
        shadow_map,
        "bool VK_ShadowMap_RenderAtlas(",
        "projected cascade caster rendering",
    )
    require_order(
        render,
        (
            "const int cascadeCount = idMath::ClampInt( 1, SHADOWMAP_PROJECTED_MAX_CASCADES, light.projectedState.cascadeCount );",
            "const int atlasDiv = idMath::ClampInt( 1, 2, light.projectedState.atlasDiv );",
            "for ( int cascadeIndex = 0 ; cascadeIndex < cascadeCount ; cascadeIndex++ )",
            "const int cascadeTileX = pass.tileX + ( cascadeIndex % atlasDiv ) * light.tileSize;",
            "const int cascadeTileY = pass.tileY + ( cascadeIndex / atlasDiv ) * light.tileSize;",
            "viewport.x = (float)cascadeTileX;",
            "viewport.y = (float)( cascadeTileY + light.tileSize );",
            "scissor.offset.x = cascadeTileX;",
            "scissor.offset.y = cascadeTileY;",
            """VK_ShadowMap_DrawPassCasters( ctx, light, receiverPass,
                cascadeIndex, pass.composeDynamic
                    ? VK_SHADOW_CHAINS_STATIC_ONLY
                    : VK_SHADOW_CHAINS_ALL, copiedLocalDepth || pass.unionLocalDepth )""",
            "VK_ShadowMap_InvalidatePassResource( light, receiverPass );",
        ),
        "complete per-cascade ownership rendering",
    )

    # The selector is the single place the four chains are split into the
    # GL SHADOWMAP_RENDER_STATIC_ONLY / _COMPOSE_DYNAMIC / full sets.
    pass_casters = braced_body(
        shadow_map,
        "static int VK_ShadowMap_DrawPassCasters(",
        "projected ownership caster chain selection",
    )
    require_order(
        pass_casters,
        (
            "const bool drawStatic = select != VK_SHADOW_CHAINS_DYNAMIC_ONLY;",
            "const bool drawDynamic = select != VK_SHADOW_CHAINS_STATIC_ONLY;",
            "const bool globalOwnership = receiverPass == VK_SHADOW_RECEIVER_GLOBAL;",
            "if ( drawStatic && !localChainsOnly )",
            "VK_ShadowMap_DrawCasterChain( ctx, light, cascadeIndex, vLight->globalShadowMapCasters )",
            "if ( drawDynamic && !localChainsOnly )",
            "VK_ShadowMap_DrawCasterChain( ctx, light, cascadeIndex, vLight->globalShadowMapDynamicCasters )",
            "if ( globalOwnership && drawStatic )",
            "VK_ShadowMap_DrawCasterChain( ctx, light, cascadeIndex, vLight->localShadowMapCasters )",
            "if ( globalOwnership && drawDynamic )",
            "VK_ShadowMap_DrawCasterChain( ctx, light, cascadeIndex, vLight->localShadowMapDynamicCasters )",
        ),
        "static/dynamic caster chain selection",
    )

    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    # The light-constant half of the block (atlas rects, split depths, bias
    # and cascade count) is built once per receiver pass; each space copies
    # that template and writes its own localized clip rows and depth row.
    shadow_template = braced_body(
        interactions,
        "static void VK_Inter_PrepareShadowBlockTemplate(",
        "projected CSM receiver block template",
    )
    require_order(
        shadow_template,
        (
            "interPass.cachedShadowBlockValid = false;",
            "vkShadowBlock_t &block = interPass.cachedProjectedShadowBlock;",
            "memset( &block, 0, sizeof( block ) );",
            "const shadowMapProjectedLightState_t &projected = state->projectedState;",
            "const int cascadeCount = idMath::ClampInt( 1, SHADOWMAP_PROJECTED_MAX_CASCADES, projected.cascadeCount );",
            "interPass.cachedProjectedCascadeCount = cascadeCount;",
            "memcpy( block.atlasRects, passState->atlasRects, sizeof( block.atlasRects ) );",
            "memcpy( block.splitDepths, projected.splitDepths, sizeof( block.splitDepths ) );",
            "block.biasParams[ 2 ] = idMath::ClampFloat( 0.0f, 0.5f, r_shadowMapCascadeBlend.GetFloat() );",
            "block.biasParams[ 3 ] = (float)cascadeCount;",
            "interPass.cachedShadowBlockValid = true;",
        ),
        "four-cascade receiver coordinate ABI (light template)",
    )
    shadow_slice = braced_body(
        interactions,
        "static int VK_Inter_WriteShadowSlice(",
        "projected CSM receiver block writer",
    )
    require_order(
        shadow_slice,
        (
            "if ( !interPass.cachedShadowBlockValid ) {",
            "VK_Inter_PrepareShadowBlockTemplate();",
            "vkShadowBlock_t block = interPass.cachedProjectedShadowBlock;",
            "const shadowMapProjectedLightState_t &projected = state->projectedState;",
            "const int cascadeCount = interPass.cachedProjectedCascadeCount;",
            "for ( int cascadeIndex = 0 ; cascadeIndex < cascadeCount ; cascadeIndex++ )",
            "projected.clipPlanes[ cascadeIndex ][ 0 ]",
            "block.shadowRow0[ cascadeIndex ]",
            "projected.clipPlanes[ cascadeIndex ][ 1 ]",
            "block.shadowRow1[ cascadeIndex ]",
            "projected.clipPlanes[ cascadeIndex ][ 2 ]",
            "block.shadowRow2[ cascadeIndex ]",
            "projected.clipPlanes[ cascadeIndex ][ 3 ]",
            "block.shadowRow3[ cascadeIndex ]",
            "block.viewDepthRow[ 0 ] = -modelView[ 2 ];",
            "block.viewDepthRow[ 1 ] = -modelView[ 6 ];",
            "block.viewDepthRow[ 2 ] = -modelView[ 10 ];",
            "block.viewDepthRow[ 3 ] = -modelView[ 14 ];",
            "return VK_Exec_ShadowUniformAlloc( &block, sizeof( block ) );",
        ),
        "four-cascade receiver coordinate ABI (per-space rows)",
    )
    # Every receiver-pass selection drops the template and rebuilds it for
    # the pass it selects, so no light reads another light's constants.
    select_shadow_mode = braced_body(
        interactions,
        "static void VK_Inter_SelectShadowMode(",
        "receiver pass selection",
    )
    require_order(
        select_shadow_mode,
        (
            "interPass.shadowState = state;",
            "interPass.shadowPassState = passState;",
            "interPass.cachedShadowBlockValid = false;",
            "if ( interPass.shadowActive ) {",
            "VK_Inter_PrepareShadowBlockTemplate();",
        ),
        "receiver pass selection rebuilds the shadow block template",
    )

    vertex_shader = read("src/renderer/Vulkan/shaders/interaction_shadow.vert")
    vertex_main = braced_body(
        vertex_shader,
        "void main()",
        "projected shadow receiver vertex shader",
    )
    for cascade_index in range(4):
        require(
            vertex_shader,
            f"layout(location = {8 + cascade_index}) out vec4 vShadowCoord{cascade_index};",
            "four projected receiver coordinates",
        )
        require_compact(
            vertex_main,
            f"vShadowCoord{cascade_index} = BuildShadowCoord(position, shadowNormal, shadowSinTheta, {cascade_index});",
            "four projected receiver coordinates",
        )
    require(
        vertex_shader,
        "layout(location = 14) out float vViewDepth;",
        "projected receiver view depth",
    )
    # Unclamped on both renderers: a vertex behind the eye clamped to zero bends
    # the depth interpolated across its triangle, and pixels at the player's
    # feet selected the next cascade.
    require_compact(
        vertex_main,
        "vViewDepth = dot(position, shadow.viewDepthRow);",
        "projected receiver view depth",
    )
    if "vViewDepth = max(" in vertex_main:
        raise AssertionError("projected receiver view depth is clamped per vertex")
    gl_vertex_shader = read("content/baseoq4/pak0/glprogs/shadow_interaction.vs")
    require_compact(
        gl_vertex_shader,
        "vViewDepth = -viewPosition.z;",
        "OpenGL projected receiver view depth",
    )
    if "vViewDepth = max(" in gl_vertex_shader:
        raise AssertionError("OpenGL projected receiver view depth is clamped per vertex")

    fragment_shader = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    coord_select = braced_body(
        fragment_shader,
        "vec4 ShadowCoordByIndex(",
        "projected receiver coordinate selection",
    )
    atlas_select = braced_body(
        fragment_shader,
        "vec4 AtlasRectByIndex(",
        "projected receiver atlas selection",
    )
    for cascade_index in range(4):
        require(
            coord_select,
            f"vShadowCoord{cascade_index}",
            "projected receiver coordinate selection",
        )
        require(
            atlas_select,
            f"shadow.atlasRects[{cascade_index}]",
            "projected receiver atlas selection",
        )

    cascade_select = braced_body(
        fragment_shader,
        "int SelectShadowCascade(",
        "view-depth cascade selection",
    )
    require_order(
        cascade_select,
        (
            "int interiorSplitCount = ShadowCascadeCount() - 1;",
            "viewDepth < shadow.splitDepths.x",
            "return 0;",
            "viewDepth < shadow.splitDepths.y",
            "return 1;",
            "viewDepth < shadow.splitDepths.z",
            "return 2;",
            "return 3;",
        ),
        "view-depth cascade selection",
    )

    shadow_factor = braced_body(
        fragment_shader,
        "float SampleShadowFactor()",
        "cascade split-band blending",
    )
    require_order(
        shadow_factor,
        (
            "int cascadeIndex = SelectShadowCascade(vViewDepth);",
            "float shadowFactor = SampleCascadeByIndex(cascadeIndex);",
            "int lastInteriorIndex = ShadowCascadeCount() - 2;",
            "float cascadeBlend = shadow.biasParams.z;",
            "float previousSplit = cascadeIndex == 0 ? 0.0",
            "float currentSplit = CascadeComponent(shadow.splitDepths, cascadeIndex);",
            "(currentSplit - previousSplit) * cascadeBlend",
            "float blendStart = currentSplit - blendWidth;",
            "float blend = clamp((vViewDepth - blendStart) / blendWidth, 0.0, 1.0);",
            "return mix(shadowFactor, SampleCascadeByIndex(cascadeIndex + 1), blend);",
        ),
        "cascade split-band blending",
    )


def validate_shadow_descriptor_abi() -> None:
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    require(
        executor,
        "static const int VK_SHADOW_UNIFORM_SLICE_BYTES = 512;",
        "set-7 512-byte shadow UBO ABI",
    )

    init = braced_body(executor, "static bool VK_GuiExecutor_Init(", "Vulkan executor initialization")
    require_order(
        init,
        (
            "vkCtx.deviceProperties.limits.maxUniformBufferRange < VK_SHADOW_UNIFORM_SLICE_BYTES",
            "VK_Exec_UniformSliceAlignment( VK_SHADOW_UNIFORM_SLICE_BYTES ) == 0",
            "shadowBindings[ 0 ].binding = 0;",
            "shadowBindings[ 0 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;",
            "shadowBindings[ 1 ].binding = 1;",
            "shadowBindings[ 1 ].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;",
            "shadowBindings[ 2 ].binding = 2;",
            "shadowBindings[ 2 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;",
            "for ( int momentBinding = 3; momentBinding < 6; momentBinding++ ) {",
            "shadowBindings[ momentBinding ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;",
            "shadowBindings[ 6 ].binding = 6;",
            "shadowBindings[ 6 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;",
            "dslci.bindingCount = 7;",
            # six samplers a shadow set (compare, raw, three moment maps, blue noise),
            # plus the HDR output pass's one-sampler composition set of each frame slot (5579220b5)
            "VK_MAX_DESCRIPTOR_SETS + 6 * shadowSetBudget + retiredSetBudget + VK_FRAMES_IN_FLIGHT;",
            "poolSizes[ 1 ].descriptorCount = VK_FRAMES_IN_FLIGHT + shadowSetBudget;",
            "dpci.maxSets = VK_MAX_DESCRIPTOR_SETS + 3 * VK_FRAMES_IN_FLIGHT + shadowSetBudget + retiredSetBudget;",
            "interactionSetLayouts[ 7 ] = vkExec.shadowSetLayout;",
            "bufferInfo.range = VK_SHADOW_UNIFORM_SLICE_BYTES;",
            "write.dstBinding = 1;",
        ),
        "set-7 compare/UBO/raw/moment descriptor layout",
    )

    shadow_alloc = braced_body(
        executor,
        "int VK_Exec_ShadowUniformAlloc(",
        "set-7 shadow UBO allocation",
    )
    require_order(
        shadow_alloc,
        (
            "bytes > VK_SHADOW_UNIFORM_SLICE_BYTES",
            "VK_Exec_UniformSliceAlignment( VK_SHADOW_UNIFORM_SLICE_BYTES )",
            "VK_Ring_Alloc(",
        ),
        "set-7 512-byte shadow UBO allocation",
    )

    descriptor_getter = braced_body(
        executor,
        "VkDescriptorSet VK_Exec_ShadowDescriptorSet(",
        "atlas shadow descriptor publication",
    )
    require_compact(
        descriptor_getter,
        "return vkExec.shadowSetsHaveAtlas ? vkExec.shadowSets[ vkExec.frameSlot ] : VK_NULL_HANDLE;",
        "atlas shadow descriptor publication",
    )

    atlas_descriptors = braced_body(
        executor,
        "bool VK_Exec_UpdateShadowAtlasDescriptors(",
        "atlas compare/raw descriptors",
    )
    require_order(
        atlas_descriptors,
        (
            "vkExec.shadowSetsHaveAtlas = false;",
            "view == VK_NULL_HANDLE",
            "compareSampler == VK_NULL_HANDLE",
            "rawSampler == VK_NULL_HANDLE",
            "imageInfos[ 0 ].sampler = compareSampler;",
            "imageInfos[ 1 ].sampler = rawSampler;",
            "writes[ writeIndex ].dstBinding = writeIndex == 0 ? 0 : 2;",
            "vkUpdateDescriptorSets( vkCtx.device, 2, writes, 0, NULL );",
            "vkExec.shadowSetsHaveAtlas = true;",
        ),
        "fail-closed atlas compare/raw descriptor publication",
    )

    # One writer names a depth image in one frame slot's set: a point cube in
    # every slot at creation, a resident projected tile in the slot that is
    # about to read it where it lives.
    image_set = braced_body(
        executor,
        "bool VK_Exec_WriteShadowImageSet(",
        "shadow image compare/raw descriptors",
    )
    require_order(
        image_set,
        (
            "compareSampler == VK_NULL_HANDLE",
            "rawSampler == VK_NULL_HANDLE",
            "slot < 0 || slot >= VK_FRAMES_IN_FLIGHT",
            "bufferInfo.range = VK_SHADOW_UNIFORM_SLICE_BYTES;",
            "ringWrite.dstBinding = 1;",
            "imageInfos[ 0 ].sampler = compareSampler;",
            "imageInfos[ 1 ].sampler = rawSampler;",
            "imageInfos[ imageIndex ].imageLayout = imageLayout;",
            "writes[ writeIndex ].dstBinding = writeIndex == 0 ? 0 : 2;",
            "vkUpdateDescriptorSets( vkCtx.device, 2, writes, 0, NULL );",
            "VK_Exec_WriteShadowMomentBindings( sets[ slot ] );",
        ),
        "fail-closed shadow image compare/raw descriptors",
    )
    cube_descriptors = braced_body(
        executor,
        "bool VK_Exec_CreateShadowCubeSets(",
        "point cube compare/raw descriptors",
    )
    require_order(
        cube_descriptors,
        (
            "for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {",
            "!VK_Exec_WriteShadowImageSet( cubeView, compareSampler, rawSampler,",
            "VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, sets, i )",
            "return false;",
        ),
        "fail-closed point cube compare/raw descriptors",
    )

    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    resources = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_EnsureResources(",
        "atlas compare/raw sampler resources",
    )
    require_compact(
        resources,
        """vkShadow.atlasImage != VK_NULL_HANDLE
            && vkShadow.atlasSize == wantedSize
            && vkShadow.compareSampler != VK_NULL_HANDLE
            && vkShadow.rawSampler != VK_NULL_HANDLE""",
        "live atlas requires both sampler families",
    )
    compare_sampler = braced_body(
        resources,
        "if ( vkShadow.compareSampler == VK_NULL_HANDLE )",
        "shadow comparison sampler",
    )
    require_order(
        compare_sampler,
        (
            "sci.compareEnable = VK_TRUE;",
            "sci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;",
            "vkCreateSampler( vkCtx.device, &sci, NULL, &vkShadow.compareSampler )",
        ),
        "shadow comparison sampler",
    )
    raw_sampler = braced_body(
        resources,
        "if ( vkShadow.rawSampler == VK_NULL_HANDLE )",
        "shadow raw-depth sampler",
    )
    require_order(
        raw_sampler,
        (
            "sci.magFilter = VK_FILTER_NEAREST;",
            "sci.minFilter = VK_FILTER_NEAREST;",
            "sci.compareEnable = VK_FALSE;",
            "vkCreateSampler( vkCtx.device, &sci, NULL, &vkShadow.rawSampler )",
        ),
        "shadow raw-depth sampler",
    )
    require_compact(
        resources,
        """VK_Exec_UpdateShadowAtlasDescriptors( vkShadow.atlasSampleView,
            vkShadow.compareSampler, vkShadow.rawSampler )""",
        "atlas descriptor update requires compare and raw samplers",
    )

    point_cube = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_CreatePointCube(",
        "point shadow cube resources",
    )
    require_order(
        point_cube,
        (
            "vkShadow.compareSampler == VK_NULL_HANDLE",
            "vkShadow.rawSampler == VK_NULL_HANDLE",
            "VK_Exec_CreateShadowCubeSets( cube.cubeSampleView, vkShadow.compareSampler, vkShadow.rawSampler, cube.sets )",
        ),
        "point cube resources require compare and raw samplers",
    )

    projected_shader = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    point_shader = read("src/renderer/Vulkan/shaders/interaction_shadow_point.frag")
    for shader, sampler_type, raw_type, context in (
        (projected_shader, "sampler2DShadow", "sampler2D", "projected shadow receiver"),
        (point_shader, "samplerCubeShadow", "samplerCube", "point shadow receiver"),
    ):
        require(
            shader,
            f"layout(set = 7, binding = 0) uniform {sampler_type} shadowCompareMap;",
            f"{context} comparison binding",
        )
        require(
            shader,
            f"layout(set = 7, binding = 2) uniform {raw_type} shadowRawMap;",
            f"{context} raw-depth binding",
        )


POISSON_TAPS = (
    (-0.326212, -0.405805),
    (-0.840144, -0.073580),
    (-0.695914, 0.457137),
    (-0.203345, 0.620716),
    (0.962340, -0.194983),
    (0.473434, -0.480026),
    (0.519456, 0.767022),
    (0.185461, -0.893124),
    (0.507431, 0.064425),
    (0.896420, 0.412458),
    (-0.321940, -0.932615),
    (-0.791559, -0.597705),
)


def poisson_tap_offsets(body: str) -> list[tuple[float, float]]:
    """The rotated Poisson offsets a kernel body uses, in source order."""
    number = r"(-?\d+\.\d+)"
    return [
        (float(x), float(y))
        for x, y in re.findall(
            rf"rotation \* vec2\(\s*{number}\s*,\s*{number}\s*\)", body
        )
    ]


def validate_hoisted_tap_lengths(source: str, context: str) -> None:
    """FPS-08 replaces length(rotation * o) by constants: |R o| == |o| for
    the orthonormal kernel rotation, so each constant must be that length."""
    lengths = dict(
        re.findall(r"const float (kShadowLen\w+) = (-?\d+\.\d+);", source)
    )
    expected = {
        f"kShadowLenP{index}": math.hypot(*tap)
        for index, tap in enumerate(POISSON_TAPS, start=1)
    }
    ring = re.search(
        r"const vec2 kShadowFiveTapRingA = vec2\(\s*(-?\d+\.\d+)\s*,\s*(-?\d+\.\d+)\s*\)",
        source,
    )
    if ring is None:
        raise AssertionError(f"{context} must keep the five-tap ring offsets")
    expected["kShadowLenFiveTapRing"] = math.hypot(float(ring.group(1)), float(ring.group(2)))
    for name, value in expected.items():
        if name not in lengths:
            raise AssertionError(f"{context} is missing hoisted tap length {name}")
        if abs(float(lengths[name]) - value) > 1.0e-6:
            raise AssertionError(
                f"{context} hoisted tap length {name}={lengths[name]} is not |offset|={value:.7f}"
            )


def validate_ring_then_poisson_tiers(
    body: str,
    sample_call: str,
    context: str,
    *,
    tiers_start: str,
    ring_open: str,
    ring_taps: tuple[str, ...],
    ring_return: str,
    nine_return: str,
) -> None:
    """The five-tap tier is its own branch: a balanced ring, then a return.

    The first four Poisson taps all lie to one side of the centre, so the
    five-tap tier samples the ring (+o1, +o2, -o1, -o2) instead. The Poisson
    taps follow the ring branch: eight up to the nine-tap return, twelve in
    all, so each tier issues exactly 1 + 4, 1 + 8 or 1 + 12 samples.
    """
    start = body.find(tiers_start)
    if start == -1:
        raise AssertionError(f"{context} is missing the center sample that starts its tiered kernel")
    tiers = body[start:]
    ring_at = tiers.find(ring_open)
    if ring_at == -1:
        raise AssertionError(f"{context} is missing its five-tap ring branch")
    ring = braced_body(tiers[ring_at:], ring_open, f"{context} five-tap ring")
    if ring.count(sample_call) != 4:
        raise AssertionError(f"{context} five-tap tier must issue exactly four ring samples")
    if "rotation * vec2(" in ring:
        raise AssertionError(f"{context} five-tap tier must not take the one-sided Poisson taps")
    require_order(ring, ring_taps + (ring_return,), f"{context} balanced five-tap ring")
    poisson = tiers[ring_at + len(ring):]
    if poisson.count(sample_call) != 12:
        raise AssertionError(f"{context} must issue exactly 13 samples at its maximum tier")
    nine_at = poisson.find(nine_return)
    if nine_at == -1 or poisson[:nine_at].count(sample_call) != 8:
        raise AssertionError(f"{context} nine-tap tier must issue exactly eight Poisson samples")
    if poisson_tap_offsets(body) != list(POISSON_TAPS):
        raise AssertionError(f"{context} must take the twelve Poisson taps in order")


def validate_exact_filter_tiers(
    sample_body: str,
    sample_call: str,
    context: str,
    center: str | None = None,
    ring_taps: tuple[str, ...] = (),
) -> None:
    # `center` names a centre verdict taken before the tiers start (the
    # projected receiver's, which the PCSS search may already have read); the
    # tiers then issue the twelve off-centre samples only.
    center_start = "float result = " + (center if center is not None else sample_call)
    if sample_body.count("rotation * vec2(") != 12:
        raise AssertionError(
            f"{context} must transform exactly the twelve off-center Poisson taps"
        )
    validate_ring_then_poisson_tiers(
        sample_body,
        sample_call,
        context,
        tiers_start=center_start,
        ring_open="if (shadow.filterParams.y <= 5.0) {",
        ring_taps=(
            "o1 = rotation * kShadowFiveTapRingA;",
            "o2 = rotation * kShadowFiveTapRingB;",
        )
        + ring_taps,
        ring_return="return result * (1.0 / 5.0);",
        nine_return="return result * (1.0 / 9.0);",
    )
    require_order(
        sample_body,
        (
            center_start,
            "if (shadow.filterParams.y <= 1.0)",
            "return result;",
            "if (shadow.filterParams.y <= 5.0)",
            "return result * (1.0 / 5.0);",
            "if (shadow.filterParams.y <= 9.0)",
            "return result * (1.0 / 9.0);",
            "return result * (1.0 / 13.0);",
        ),
        f"{context} exact 1/5/9/13 tiers",
    )


def validate_shadow_filtering_contract() -> None:
    classification = read("src/renderer/ShadowMapClassification.cpp")
    shared_settings = braced_body(
        classification,
        "shadowMapProjectedFilterSettings_t R_ShadowMapProjectedFilterSettings(",
        "shared projected shadow filter policy",
    )
    require_order(
        shared_settings,
        (
            "const shadowMapLightClassification_t classification = R_ClassifyShadowMapLight( vLight );",
            "settings.filterScale = settings.distantSource",
            "r_shadowMapDistantFilterScale.GetFloat()",
            "settings.filterRadius = Max( 0.0f, r_shadowMapFilterRadius.GetFloat() ) * settings.filterScale;",
            "settings.filterTaps = idMath::ClampInt( 1, 13, r_shadowMapFilterTaps.GetInteger() );",
            "settings.filterMode = idMath::ClampInt( 0, 3, r_shadowMapFilterMode.GetInteger() );",
            "settings.pcssLightRadius = Max( 0.0f, r_shadowMapPCSSLightRadius.GetFloat() ) * settings.filterScale;",
            "settings.pcssMaxRadius = Max( 0.0f, r_shadowMapPCSSMaxRadius.GetFloat() ) * settings.filterScale;",
            "if ( settings.filterMode == 2 )",
            "Max( settings.pcssLightRadius, settings.pcssMaxRadius )",
        ),
        "shared projected shadow filter policy",
    )
    # pcfKernel stays the contact radius. PCSS-lite's effective radius bounds
    # the blocker search, not the blur: as an 8-texel fixed kernel it shadowed
    # unoccluded grazing walls. Modern GL receivers filter from their own
    # filter record, as the classic shader and Vulkan do.
    planner = read("src/renderer/ModernShadowPlanner.cpp")
    require_compact(
        planner,
        """descriptor.pcfKernel = static_cast<int>( idMath::Ceil( descriptor.pointLight
            ? r_shadowMapPointFilterRadius.GetFloat()
            : projectedFilterSettings.filterRadius ) );""",
        "modern GL projected kernel uses the contact radius",
    )
    if "projectedFilterSettings.effectiveFilterRadius" in planner:
        raise AssertionError("Modern GL receivers must not filter with the PCSS search bound")
    require_order(
        read("src/renderer/ModernClusteredLighting.cpp"),
        (
            "R_ShadowMapProjectedFilterSettings( src.viewLight )",
            "dst.projectedFilter[1] = static_cast<float>( filter.filterTaps + 32 * filter.filterMode );",
            "dst.projectedFilter[2] = pcss ? filter.pcssLightRadius : 0.0f;",
            "dst.projectedFilter[3] = pcss ? filter.pcssMaxRadius : 0.0f;",
            "memcpy( dst.filterParams, src.projectedFilter, sizeof( dst.filterParams ) );",
        ),
        "modern GL projected filter record",
    )
    require_order(
        read("src/renderer/ModernGLShaderLibrary.cpp"),
        (
            "float ModernClusterProjectedEffectiveRadius(",
            "float ModernClusterProjectedPCSSRadius(",
            "if (blockerCount <= 0.0) { return 0.0; }",
            "mat2 rotation = ModernClusterProjectedRotation(descriptor, tileTexel, depth);",
            "float filterRadius = ModernClusterProjectedPCSSRadius(",
        ),
        "modern GL PCSS-lite projected receivers",
    )

    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    # The filter parameters are light constants: the receiver pass's block
    # template carries them, and every per-space slice is a copy of it.
    shadow_slice = braced_body(
        interactions,
        "static void VK_Inter_PrepareShadowBlockTemplate(",
        "Vulkan shadow filter parameter upload",
    )
    require_order(
        braced_body(
            interactions,
            "static int VK_Inter_WriteShadowSlice(",
            "Vulkan shadow filter parameter upload",
        ),
        (
            "VK_Inter_PrepareShadowBlockTemplate();",
            "vkPointShadowBlock_t pointBlock = interPass.cachedPointShadowBlock;",
            "vkShadowBlock_t block = interPass.cachedProjectedShadowBlock;",
        ),
        "per-space slices copy the pass's filter parameters",
    )
    require_order(
        shadow_slice,
        (
            "r_shadowMapPointFilterRadius.GetFloat()",
            "idMath::ClampInt( 1, 13, r_shadowMapPointFilterTaps.GetInteger() )",
            "idMath::ClampInt( 0, 2, r_shadowMapPointFilterMode.GetInteger() )",
            "r_shadowMapPointDepthCompare.GetBool() ? 1.0f : 0.0f",
            "R_ShadowMapProjectedFilterSettings( state->vLight )",
            "block.filterParams[ 0 ] = filterSettings.filterRadius;",
            "block.filterParams[ 1 ] = (float)filterSettings.filterTaps;",
            "block.filterParams[ 2 ] = (float)filterSettings.filterMode;",
            # PCSS-lite never takes the comparison sampler; it compares raw
            # depths, bilinearly unless r_vkShadowBilinearPCSS is off
            "block.filterParams[ 3 ] = VK_Inter_ProjectedTapCompare(",
            "r_shadowMapDepthCompare.GetBool(), filterSettings.filterMode );",
            "block.pcssParams[ 0 ] = filterSettings.pcssLightRadius;",
            "block.pcssParams[ 1 ] = filterSettings.pcssMaxRadius;",
            "block.pcssParams[ 2 ] = filterSettings.effectiveFilterRadius;",
            # the flag shares its slot with a sun-like light's penumbra tangent
            "block.pcssParams[ 3 ] = VK_Inter_PcssFlagAndSun(",
            "r_shadowMapReceiverPlaneBias.GetBool(),",
            "filterSettings.sunPenumbraTan );",
        ),
        "shared projected and point runtime filter upload",
    )

    projected = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    # FPS-08 hoists the receiver bias, the atlas size and the ownership-union
    # test out of the PCF loops: a tap takes its biased depth and both
    # hoisted values, and makes the same compare/raw selection.
    projected_compare = braced_body(
        projected,
        "float SampleShadowCompare(",
        "projected runtime depth comparison",
    )
    require_order(
        projected_compare,
        (
            "float compareDepth = depth - ShadowReceiverBias(cascadeIndex) - tapBias;",
            "vec2 atlasSize = shadow.filterParams.w > 1.5",
            "? vec2(textureSize(shadowRawMap, 0)) : vec2(0.0);",
            "return SampleShadowCompareBiased(uv, compareDepth, atlasSize,",
            "any(notEqual(shadow.debugParams.zw, vec2(0.0))));",
        ),
        "projected runtime depth comparison bias, atlas size and union",
    )
    projected_compare_biased = braced_body(
        projected,
        "float SampleShadowCompareBiased(",
        "projected runtime biased depth comparison",
    )
    require_order(
        projected_compare_biased,
        (
            "if (shadow.filterParams.w > 1.5)",
            "return BilinearShadowCompare(uv, compareDepth, atlasSize, hasUnion);",
            "if (shadow.filterParams.w > 0.5)",
            "texture(shadowCompareMap, vec3(uv, compareDepth))",
            "float storedDepth = RawShadowDepthWithUnion(uv, hasUnion);",
            "compareDepth <= storedDepth ? 1.0 : 0.0",
        ),
        "projected runtime compare/raw selection",
    )
    raw_union = braced_body(
        projected,
        "float RawShadowDepthWithUnion(",
        "projected raw depth ownership union",
    )
    require_order(
        raw_union,
        (
            "float depth = textureLod(shadowRawMap, uv, 0.0).r;",
            "if (hasUnion) {",
            "depth = min(depth, textureLod(shadowRawMap, uv + shadow.debugParams.zw, 0.0).r);",
            "return depth;",
        ),
        "projected raw depth ownership union",
    )
    require_compact(
        braced_body(projected, "float RawShadowDepth(", "projected raw depth"),
        "return RawShadowDepthWithUnion(uv, any(notEqual(shadow.debugParams.zw, vec2(0.0))));",
        "the unhoisted raw read derives the union itself",
    )

    # Each PCSS-lite tap weighs the four texels around it, as the comparison
    # sampler would: one texel a tap gave nine taps ten grey levels. Under the
    # ownership union a texel's depth is the nearer of two tiles, taken before
    # the compare, which is why the shader does it and no sampler can.
    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    tap_mode = braced_body(
        interactions,
        "static float VK_Inter_ProjectedTapCompare(",
        "projected tap compare mode",
    )
    require_order(
        tap_mode,
        (
            "if ( filterMode == 2 ) {",
            "return r_vkShadowBilinearPCSS.GetBool() ? 2.0f : 0.0f;",
            "return hardwareCompare ? 1.0f : 0.0f;",
        ),
        "PCSS-lite compares raw depths, bilinearly by default",
    )
    require(
        interactions,
        "mapPass.projected.depthCompare, mapPass.projected.filter.filterMode );",
        "the shared stream's block takes the same tap mode",
    )
    bilinear = braced_body(
        projected,
        "float BilinearShadowCompare(",
        "bilinear raw-depth compare",
    )
    # atlasSize is vec2(textureSize(shadowRawMap, 0)) whenever the bilinear
    # mode reaches this (filterParams.w > 1.5), hoisted by every caller.
    require_order(
        bilinear,
        (
            "float BilinearShadowCompare(vec2 uv, float compareDepth, vec2 atlasSize, bool hasUnion)",
            "vec2 f = fract(uv * atlasSize - vec2(0.5));",
            "vec4 depths = textureGather(shadowRawMap, uv, 0);",
            "if (hasUnion) {",
            "depths = min(depths, textureGather(shadowRawMap, uv + shadow.debugParams.zw, 0));",
            "vec4 lit = step(vec4(compareDepth), depths);",
            "vec2 omf = vec2(1.0) - f;",
            "vec4 weights = vec4(omf.x * f.y, f.x * f.y, f.x * omf.y, omf.x * omf.y);",
            "return dot(lit, weights);",
        ),
        "four texels, the union's minimum first, in textureGather's order",
    )
    pcf_entry_count = compact(projected).count(
        compact(
            """vec2 atlasSize = shadow.filterParams.w > 1.5
                ? vec2(textureSize(shadowRawMap, 0)) : vec2(0.0);"""
        )
    )
    if pcf_entry_count < 2:
        raise AssertionError(
            "Both the single-tap compare and the PCF entry must hoist the raw "
            "atlas size the bilinear compare weighs its texels by"
        )
    require_compact(
        projected,
        "bool hasUnion = any(notEqual(shadow.debugParams.zw, vec2(0.0)));",
        "the PCF entry hoists the ownership-union test",
    )

    projected_rotation = braced_body(
        projected,
        "mat2 ShadowOffsetRotation(",
        "projected stable Poisson rotation",
    )
    require_order(
        projected_rotation,
        (
            "if (shadow.filterParams.z < 0.5)",
            "StableShadowHash(vec3(",
            # the texel within the tile, not within the sampled image
            "floor(tileTexel)",
            "floor(depth * 1024.0)",
            "* 6.2831853",
            "return mat2(c, s, -s, c);",
        ),
        "projected stable Poisson rotation",
    )
    # A soft shadow's grain must not follow where its tile lives: an atlas
    # block, another block the next view, or the cached map read in place.
    # Keyed on the image texel, cached and fresh pictures of one light
    # differed in 19,000 pixels in hub2 and the grain moved with the tile.
    if "texelSize" in projected_rotation or "uv" in projected_rotation.replace("tileTexel", ""):
        raise AssertionError("The projected kernel rotation must hash the tile-local texel only")
    require_order(
        braced_body(projected, "float SampleShadowCascade(", "projected cascade sampling"),
        (
            "vec2 uv = mix(atlasRect.xy, atlasRect.zw, localUv);",
            "vec2 tileTexels = floor(abs(atlasRect.zw - atlasRect.xy)",
            "/ max(abs(shadow.texelSize.xy), vec2(1.0e-6)) + vec2(0.5));",
            "vec2 tileTexel = clamp(localUv * tileTexels, vec2(guardRadius),",
            "mat2 rotation = ShadowOffsetRotation(tileTexel, depth);",
        ),
        "the rotation is taken from the tile-local texel",
    )
    gl_projected_source = read("content/baseoq4/pak0/glprogs/shadow_interaction.fs")
    gl_rotation = braced_body(gl_projected_source, "mat2 ShadowOffsetRotation(", "OpenGL projected rotation")
    require(gl_rotation, "floor( tileTexel )", "OpenGL hashes the tile-local texel")
    if "uShadowTexelSize" in gl_rotation:
        raise AssertionError("The OpenGL projected kernel rotation must hash the tile-local texel only")
    require_order(
        braced_body(gl_projected_source, "vec4 SampleShadowCascade(", "OpenGL projected cascade sampling"),
        (
            "vec2 uv = atlasMin + localUv * ( atlasMax - atlasMin );",
            "vec2 tileTexels = floor( abs( atlasMax - atlasMin ) / shadowTexel + vec2( 0.5 ) );",
            "vec2 tileTexel = clamp( localUv * tileTexels, guardTexels, max( tileTexels - guardTexels, guardTexels ) );",
            "mat2 rotation = ShadowOffsetRotation( tileTexel, depth );",
        ),
        "OpenGL takes the rotation from the tile-local texel",
    )

    # FPS-08 computes the receiver and footprint biases once per cascade
    # (ShadowBiases); ShadowReceiverBias is the receiver half of it.
    receiver_bias = braced_body(
        projected,
        "void ShadowBiases(",
        "projected derivative receiver bias",
    )
    require_order(
        receiver_bias,
        (
            "float receiverPlaneBias = 0.0;",
            """if (shadow.pcssParams.w > 0.5
                && !ShadowDebugModeIs(kShadowDebugReceiverPlaneBiasOff))""",
            "ShadowDepthGradient(cascadeIndex)",
            "max(shadow.pcssParams.z, 1.0)",
            "receiverBias = max(max(scalarBias, 0.0),",
            "max(max(texelBias, receiverPlaneBias), 0.0));",
        ),
        "projected derivative receiver bias",
    )
    require_compact(
        braced_body(projected, "float ShadowReceiverBias(", "projected receiver bias"),
        "ShadowBiases(cascadeIndex, receiverBias, footprintBias); return receiverBias;",
        "the per-tap receiver bias is the hoisted receiver bias",
    )
    validate_hoisted_tap_lengths(projected, "Vulkan projected receiver")

    blocker_search = braced_body(
        projected,
        "float ProjectedPCSSRadius(",
        "projected PCSS blocker search",
    )
    require_order(
        blocker_search,
        (
            """ShadowDebugModeIs(kShadowDebugPCFOff)
                || abs(shadow.filterParams.z - 2.0) > 0.5
                || (shadow.filterParams.w > 0.5 && shadow.filterParams.w < 1.5)""",
            "float searchBias = footprintBias * searchRadius;",
            "float blockerDepth = 0.0;",
            "float blockerCount = 0.0;",
            "float d0 = RawShadowDepthWithUnion(uv, hasUnion);",
            "float d1 = RawShadowDepthWithUnion(",
            "float d2 = RawShadowDepthWithUnion(",
            "float d3 = RawShadowDepthWithUnion(",
            "float d4 = RawShadowDepthWithUnion(",
            "float d5 = RawShadowDepthWithUnion(",
            "float d6 = RawShadowDepthWithUnion(",
            "float d7 = RawShadowDepthWithUnion(",
            "float d8 = RawShadowDepthWithUnion(",
            "if (blockerCount <= 0.0)",
            "return 0.0;",
            "float averageBlocker = blockerDepth / blockerCount;",
            "float separation = max(baseCompareDepth - averageBlocker, 0.0);",
            # a sun-like light: the gap times its apparent size; every other
            # light: the point-source rule
            "float penumbraRadius = sunPenumbra > 0.0",
            "? separation * sunPenumbra / max(receiverW, 1.0e-4)",
            ": separation / max(averageBlocker, 1.0e-4) * shadow.pcssParams.x;",
            "return clamp(max(baseRadius, penumbraRadius), baseRadius, maxRadius);",
        ),
        "projected PCSS blocker search",
    )
    if blocker_search.count("RawShadowDepthWithUnion(") != 9:
        raise AssertionError("Projected PCSS blocker search must use its fixed nine raw-depth probes")
    if poisson_tap_offsets(blocker_search) != list(POISSON_TAPS[:8]):
        raise AssertionError("Projected PCSS blocker search must probe the first eight Poisson taps")
    for tap_index in range(1, 9):
        # each probe's bias grows with its distance, searchRadius * |o|
        require_compact(
            blocker_search,
            f"if (d{tap_index} < baseCompareDepth - kShadowLenP{tap_index} * searchBias) "
            f"{{ blockerDepth += d{tap_index}; blockerCount += 1.0; }}",
            f"projected PCSS probe d{tap_index} contribution",
        )
    require(blocker_search, "mat2 rotation", "projected PCSS shared kernel rotation")
    if blocker_search.count("ShadowOffsetRotation(") != 0:
        raise AssertionError("Projected PCSS must reuse the caller's stable rotation")

    projected_samples = braced_body(
        projected,
        "float SampleShadowCascade(",
        "projected Poisson shadow filter",
    )
    validate_exact_filter_tiers(
        projected_samples,
        "SampleShadowCompareBiased(",
        "projected Poisson shadow filter",
        center="centreLit;",
        ring_taps=(
            "float ringCompareDepth = baseCompareDepth - kShadowLenFiveTapRing * tapBias;",
            "clamp(uv + o1 * tap, clampMin, clampMax), ringCompareDepth",
            "clamp(uv + o2 * tap, clampMin, clampMax), ringCompareDepth",
            "clamp(uv - o1 * tap, clampMin, clampMax), ringCompareDepth",
            "clamp(uv - o2 * tap, clampMin, clampMax), ringCompareDepth",
        ),
    )
    for tap_index in range(1, 13):
        require_compact(
            projected_samples,
            f"baseCompareDepth - kShadowLenP{tap_index} * tapBias, atlasSize, hasUnion);",
            f"projected PCF tap {tap_index} bias grows with its distance",
        )
    # The search's first probe is the texel the centre tap compares, against
    # the same biased depth: the filter takes that verdict and reads the map
    # for the centre only when no search ran.
    require_order(
        blocker_search,
        (
            "centreLit = -1.0;",
            "float d0 = RawShadowDepthWithUnion(uv, hasUnion);",
            "centreLit = baseCompareDepth <= d0 ? 1.0 : 0.0;",
        ),
        "projected PCSS search hands its centre verdict to the filter",
    )
    # The blocker search, the centre and every PCF tap compare against the
    # one receiver bias ShadowBiases computed for the cascade.
    require_order(
        projected_samples,
        (
            "float receiverBias, footprintBias;",
            "ShadowBiases(cascadeIndex, receiverBias, footprintBias);",
            "float baseCompareDepth = depth - receiverBias;",
            "bool hasUnion = any(notEqual(shadow.debugParams.zw, vec2(0.0)));",
            "float centreLit;",
            "float filterRadius = ProjectedPCSSRadius(uv, baseCompareDepth, footprintBias, shadowCoord.w, cascadeIndex, tileTexels, clampMin, clampMax, texelStep, rotation, hasUnion, centreLit);",
            "if (centreLit < 0.0) {",
            "centreLit = SampleShadowCompareBiased(uv, baseCompareDepth, atlasSize, hasUnion);",
            "if (filterRadius <= 0.0) {",
            "return centreLit;",
            "float tapBias = footprintBias * filterRadius;",
            "float result = centreLit;",
        ),
        "projected filter reuses the search's centre texel",
    )
    if projected_samples.count("ShadowOffsetRotation(") != 1:
        raise AssertionError("Projected blocker search and PCF taps must share one stable rotation")

    projected_main = braced_body(projected, "void main()", "projected shadow fragment main")
    if projected_main.count("dFdx(") != 4 or projected_main.count("dFdy(") != 4:
        raise AssertionError(
            "Projected receiver-plane bias must derive all four cascade depths before selection"
        )
    # FPS-08 derives only the cascades the light has. The gates read the
    # uniform cascade count alone (biasParams.w, the count the selection
    # clamps to), so the derivatives stay in uniform control flow and every
    # cascade a receiver can select has its gradient before sampling diverges.
    require_order(
        projected_main,
        (
            "if (shadow.pcssParams.w > 0.5)",
            "gShadowDepthGradients.x = abs(dFdx(vShadowCoord0.z)) + abs(dFdy(vShadowCoord0.z));",
            "if (shadow.biasParams.w > 1.5)",
            "gShadowDepthGradients.y = abs(dFdx(vShadowCoord1.z)) + abs(dFdy(vShadowCoord1.z));",
            "if (shadow.biasParams.w > 2.5)",
            "gShadowDepthGradients.z = abs(dFdx(vShadowCoord2.z)) + abs(dFdy(vShadowCoord2.z));",
            "if (shadow.biasParams.w > 3.5)",
            "gShadowDepthGradients.w = abs(dFdx(vShadowCoord3.z)) + abs(dFdy(vShadowCoord3.z));",
            "light *= SampleShadowFactor();",
        ),
        "projected derivative calculation before divergent cascade sampling",
    )
    require_compact(
        braced_body(projected, "int ShadowCascadeCount()", "projected cascade count"),
        "return clamp(int(shadow.biasParams.w + 0.5), 1, 4);",
        "the derivative gates follow the count the cascade selection clamps to",
    )

    point = read("src/renderer/Vulkan/shaders/interaction_shadow_point.frag")
    point_compare = braced_body(
        point,
        "float PointShadowCompareDepth(",
        "point runtime depth comparison",
    )
    require_order(
        point_compare,
        (
            "if (shadow.samplingParams.x > 0.5)",
            "texture(shadowCompareMap, vec4(direction, compareDepth))",
            "texture(shadowRawMap, direction).r",
            "compareDepth <= storedDepth ? 1.0 : 0.0",
        ),
        "point runtime compare/raw selection",
    )

    point_rotation = braced_body(
        point,
        "mat2 ShadowOffsetRotation(",
        "point stable tangent-disc rotation",
    )
    require_order(
        point_rotation,
        (
            "if (shadow.filterParams.z < 0.5)",
            "StableShadowHash(floor(direction * 37.0))",
            "* 6.2831853",
            "return mat2(c, s, -s, c);",
        ),
        "point stable tangent-disc rotation",
    )

    point_samples = braced_body(
        point,
        "float SampleShadowFactor()",
        "point tangent-disc shadow filter",
    )
    # FPS-08 hoists the scaled tangent axes and the per-tap compare inputs:
    # each tap passes exactly what SamplePointShadowCompare would.
    require_order(
        point_samples,
        (
            "vec3 direction = SafeNormalize(vPointShadowVector);",
            "vec3 tangent = SafeNormalize(cross(up, direction));",
            "vec3 bitangent = cross(direction, tangent);",
            "float tap = shadow.filterParams.w * filterRadius;",
            "vec3 tapTangent = tangent * tap;",
            "vec3 tapBitangent = bitangent * tap;",
            "float bias = ShadowReceiverBias();",
            "float texelScale = shadow.filterParams.w;",
            "bool hardwareCompare = shadow.samplingParams.x > 0.5;",
            "tapTangent * o1.x + tapBitangent * o1.y",
        ),
        "point tangent-disc sampling basis",
    )
    require_compact(
        braced_body(point, "float SamplePointShadowCompare(", "point single compare"),
        "return PointShadowFilteredCompare(direction, depth, ShadowReceiverBias(), shadow.filterParams.w, shadow.samplingParams.x > 0.5);",
        "the hoisted point taps compare with SamplePointShadowCompare's inputs",
    )
    validate_exact_filter_tiers(
        point_samples,
        "PointShadowFilteredCompare(",
        "point tangent-disc shadow filter",
        ring_taps=(
            "direction + tapTangent * o1.x + tapBitangent * o1.y",
            "direction + tapTangent * o2.x + tapBitangent * o2.y",
            "direction - tapTangent * o1.x - tapBitangent * o1.y",
            "direction - tapTangent * o2.x - tapBitangent * o2.y",
        ),
    )
    if point_samples.count("depth, bias, texelScale, hardwareCompare)") != 19:
        raise AssertionError(
            "Every point PCF sample (centre, ring, twelve Poisson taps, and the REN-17 Vogel-disk branch) must take the hoisted compare inputs"
        )
    require_order(
        point_samples,
        (
            "if (shadow.filterParams.z > 1.5)",
            "textureLod(shadowBlueNoiseMap, gl_FragCoord.xy * (1.0 / 64.0), 0.0).r",
            "PointShadowFilteredCompare(",
        ),
        "Vulkan point blue-noise Vogel-disk filter mode (REN-17)",
    )
    if point_samples.count("ShadowOffsetRotation(") != 1:
        raise AssertionError("Point PCF taps must share one stable rotation")

    # The shipped OpenGL 1.10 programs are manually maintained counterparts,
    # not products of the Vulkan SPIR-V header generator. Keep their blocker,
    # filter-tier, and rotation contracts pinned independently so one backend
    # cannot silently drift or compile with a different kernel.
    gl_projected = read("content/baseoq4/pak0/glprogs/shadow_interaction.fs")
    validate_hoisted_tap_lengths(gl_projected, "OpenGL projected receiver")
    require_compact(
        braced_body(gl_projected, "float ShadowReceiverBias(", "OpenGL projected receiver bias"),
        "ShadowBiases( cascadeIndex, receiverBias, footprintBias ); return receiverBias;",
        "OpenGL per-tap receiver bias is the hoisted receiver bias",
    )
    gl_blocker_search = braced_body(
        gl_projected,
        "float ProjectedPCSSRadius(",
        "OpenGL projected PCSS blocker search",
    )
    require_order(
        gl_blocker_search,
        (
            "float ProjectedPCSSRadius( vec2 uv, float baseCompareDepth, float footprintBias,",
            "float searchBias = footprintBias * searchRadius;",
            "float d0 = RawShadowDepth( uv );",
            "float d1 = RawShadowDepth(",
            "float d8 = RawShadowDepth(",
            "if ( blockerCount <= 0.0 )",
            "return 0.0;",
            "float separation = max( baseCompareDepth - averageBlocker, 0.0 );",
        ),
        "OpenGL bias-consistent nine-probe PCSS search",
    )
    if gl_blocker_search.count("RawShadowDepth(") != 9:
        raise AssertionError("OpenGL PCSS blocker search must use exactly nine raw-depth probes")
    if gl_blocker_search.count("rotation * vec2(") != 8:
        raise AssertionError("OpenGL PCSS blocker search must use eight unique off-center probes")
    if poisson_tap_offsets(gl_blocker_search) != list(POISSON_TAPS[:8]):
        raise AssertionError("OpenGL PCSS blocker search must probe the first eight Poisson taps")
    if gl_blocker_search.count("ShadowOffsetRotation(") != 0:
        raise AssertionError("OpenGL PCSS blocker search must reuse the caller's rotation")
    for tap_index in range(1, 9):
        if not re.search(
            rf"float d{tap_index} = RawShadowDepth\( clamp\( uv \+ \( rotation \* vec2\([^)]*\) \) \* searchTap, clampMin, clampMax \) \);",
            gl_blocker_search,
        ):
            raise AssertionError(f"OpenGL clamped PCSS probe d{tap_index}")
        require_compact(
            gl_blocker_search,
            f"if ( d{tap_index} < baseCompareDepth - kShadowLenP{tap_index} * searchBias ) "
            f"{{ blockerDepth += d{tap_index}; blockerCount += 1.0; }}",
            f"OpenGL PCSS probe d{tap_index} contribution",
        )

    gl_projected_samples = braced_body(
        gl_projected,
        "vec4 SampleShadowCascade(",
        "OpenGL projected Poisson shadow filter",
    )
    # The centre verdict is taken before the tiers start: from the PCSS
    # search when it ran (its first probe is that texel, compared against the
    # same biased depth), from one compare otherwise. The tiers then issue the
    # twelve off-centre samples.
    validate_ring_then_poisson_tiers(
        gl_projected_samples,
        "SampleShadowCompareBiased(",
        "OpenGL projected Poisson shadow filter",
        tiers_start="float shadow = centreLit;",
        ring_open="if ( uShadowFilterTaps <= 5.0 ) {",
        ring_taps=(
            "vec2 o1 = rotation * kShadowFiveTapRingA;",
            "vec2 o2 = rotation * kShadowFiveTapRingB;",
            "float ringCompareDepth = baseCompareDepth - kShadowLenFiveTapRing * tapBias;",
            "clamp( uv + o1 * tap, clampMin, clampMax ), ringCompareDepth",
            "clamp( uv + o2 * tap, clampMin, clampMax ), ringCompareDepth",
            "clamp( uv - o1 * tap, clampMin, clampMax ), ringCompareDepth",
            "clamp( uv - o2 * tap, clampMin, clampMax ), ringCompareDepth",
        ),
        ring_return="return vec4( shadow * ( 1.0 / 5.0 ), localUv.x, localUv.y, depth );",
        nine_return="return vec4( shadow * ( 1.0 / 9.0 ), localUv.x, localUv.y, depth );",
    )
    for tap_index in range(1, 13):
        require_compact(
            gl_projected_samples,
            f"baseCompareDepth - kShadowLenP{tap_index} * tapBias );",
            f"OpenGL projected PCF tap {tap_index} bias grows with its distance",
        )
    if gl_projected_samples.count("centreLit = SampleShadowCompareBiased( uv, baseCompareDepth );") != 1:
        raise AssertionError("OpenGL projected PCF must compare its centre texel once")
    require_order(
        gl_blocker_search,
        (
            "centreLit = -1.0;",
            "float d0 = RawShadowDepth( uv );",
            "centreLit = ( baseCompareDepth <= d0 ) ? 1.0 : 0.0;",
        ),
        "OpenGL PCSS search hands its centre verdict to the filter",
    )
    if gl_projected_samples.count("rotation * vec2(") != 12:
        raise AssertionError("OpenGL projected PCF must transform twelve off-center taps")
    if gl_projected_samples.count("ShadowOffsetRotation(") != 1:
        raise AssertionError("OpenGL blocker search and PCF must share one stable rotation")
    require_order(
        gl_projected_samples,
        (
            "mat2 rotation = ShadowOffsetRotation( tileTexel, depth );",
            "ShadowBiases( cascadeIndex, receiverBias, footprintBias );",
            "float baseCompareDepth = depth - receiverBias;",
            "ProjectedPCSSRadius( uv, baseCompareDepth, footprintBias, shadowCoord.w, cascadeIndex, clampMin, clampMax, rotation, centreLit )",
            "if ( centreLit < 0.0 ) {",
            "centreLit = SampleShadowCompareBiased( uv, baseCompareDepth );",
            "float tapBias = footprintBias * filterRadius;",
            "float shadow = centreLit;",
            "if ( uShadowFilterTaps <= 1.0 )",
            "if ( uShadowFilterTaps <= 5.0 )",
            "if ( uShadowFilterTaps <= 9.0 )",
            "shadow * ( 1.0 / 13.0 )",
        ),
        "OpenGL exact projected filter tiers",
    )

    gl_point = read("content/baseoq4/pak0/glprogs/shadow_point_interaction.fs")
    gl_point_samples = braced_body(
        gl_point,
        "float SamplePointShadow()",
        "OpenGL point tangent-disc shadow filter",
    )
    if gl_point_samples.count("SamplePointShadowCompare(") != 1:
        # One early unfiltered return; the tiered kernel compares with the
        # same inputs, hoisted.
        raise AssertionError("OpenGL point receiver must preserve its one direct sample")
    if gl_point_samples.count("depth, bias, uPointShadowTexelScale, hardwareCompare )") != 19:
        raise AssertionError(
            "OpenGL point receiver must preserve the complete 13-sample tiered kernel, five-tap ring, and REN-17 Vogel-disk branch"
        )
    require_order(
        gl_point_samples,
        (
            "if ( uShadowFilterMode > 1.5 )",
            "ShadowBlueNoiseAngle(",
            "PointShadowFilteredCompare(",
        ),
        "OpenGL point blue-noise Vogel-disk filter mode (REN-17)",
    )
    require_order(
        gl_projected_samples,
        (
            "if ( uShadowFilterMode > 2.5 )",
            "ShadowBlueNoiseAngle(",
            "SampleShadowCompareBiased(",
        ),
        "OpenGL projected blue-noise Vogel-disk filter mode (REN-17)",
    )
    require_order(
        projected_samples,
        (
            "if (shadow.filterParams.z > 2.5)",
            "ShadowBlueNoiseAngle(",
            "SampleShadowCompareBiased(",
        ),
        "Vulkan projected blue-noise Vogel-disk filter mode (REN-17)",
    )
    validate_ring_then_poisson_tiers(
        gl_point_samples,
        "PointShadowFilteredCompare(",
        "OpenGL point tangent-disc shadow filter",
        tiers_start="float shadow = PointShadowFilteredCompare( direction, depth, bias, uPointShadowTexelScale, hardwareCompare );",
        ring_open="if ( uShadowFilterTaps <= 5.0 ) {",
        ring_taps=(
            "vec2 o1 = rotation * kShadowFiveTapRingA;",
            "vec2 o2 = rotation * kShadowFiveTapRingB;",
            "direction + tapTangent * o1.x + tapBitangent * o1.y",
            "direction + tapTangent * o2.x + tapBitangent * o2.y",
            "direction - tapTangent * o1.x - tapBitangent * o1.y",
            "direction - tapTangent * o2.x - tapBitangent * o2.y",
        ),
        ring_return="return shadow * ( 1.0 / 5.0 );",
        nine_return="return shadow * ( 1.0 / 9.0 );",
    )
    require_compact(
        braced_body(gl_point, "float SamplePointShadowCompare(", "OpenGL point single compare"),
        """#ifdef OPENQ4_POINT_SHADOW_COMPARE
            bool hardwareCompare = true;
        #else
            bool hardwareCompare = false;
        #endif
            return PointShadowFilteredCompare(direction, depth, ShadowReceiverBias(), uPointShadowTexelScale, hardwareCompare);""",
        "OpenGL hoisted point taps compare with SamplePointShadowCompare's inputs",
    )
    if gl_point_samples.count("rotation * vec2(") != 12:
        raise AssertionError("OpenGL point PCF must transform twelve off-center taps")
    if gl_point_samples.count("ShadowOffsetRotation(") != 1:
        raise AssertionError("OpenGL point PCF taps must share one stable rotation")
    require_order(
        gl_point_samples,
        (
            "vec3 direction = SafeNormalize( vPointShadowVector );",
            "vec3 tangent = SafeNormalize( cross( up, direction ) );",
            "vec3 bitangent = cross( direction, tangent );",
            "float tap = uPointShadowTexelScale * filterRadius;",
            "vec3 tapTangent = tangent * tap;",
            "vec3 tapBitangent = bitangent * tap;",
            "float bias = ShadowReceiverBias();",
            "#ifdef OPENQ4_POINT_SHADOW_COMPARE",
            "bool hardwareCompare = true;",
            "#else",
            "bool hardwareCompare = false;",
            "if ( uShadowFilterTaps <= 1.0 )",
            "if ( uShadowFilterTaps <= 5.0 )",
            "if ( uShadowFilterTaps <= 9.0 )",
            "shadow * ( 1.0 / 13.0 )",
        ),
        "OpenGL exact point filter tiers",
    )


def validate_projected_footprint_bias_contract() -> None:
    """Off-centre projected taps add bias per texel of their distance.

    A receiver at an angle to the light changes stored depth by
    texelDepthStep * slope per shadow texel. Comparing a PCF tap or PCSS
    probe several texels away with the centre's bias alone shadows the
    receiver with its own nearer surface: the grazing-wall speckle that grew
    with r_shadowMapFilterRadius 2.0. All three projected receivers scale the
    same step by each tap's distance, and the centre sample keeps the plain
    receiver bias so contact shadows keep their reach.
    """
    projected_state = read("src/renderer/ShadowMapProjected.cpp")
    step = braced_body(
        projected_state,
        "float R_ShadowMapTexelDepthStep(",
        "projected texel depth step",
    )
    require(step, "return worldTexelSize / Max( depthRange, 1.0f );", "projected texel depth step")
    texel_bias = braced_body(
        projected_state,
        "float R_ShadowMapTexelDepthBias(",
        "projected texel depth bias",
    )
    require(
        texel_bias,
        "Max( 0.0f, r_shadowMapTexelBiasScale.GetFloat() ) * worldTexelSize / Max( depthRange, 1.0f )",
        "texel depth bias is the scaled texel depth step",
    )
    steps = braced_body(
        projected_state,
        "void R_ShadowMapProjectedTexelDepthSteps(",
        "per-cascade texel depth steps",
    )
    require_compact(
        steps,
        "R_ShadowMapTexelDepthStep( state.worldTexelSize[cascadeIndex], state.depthRange[cascadeIndex] )",
        "per-cascade texel depth steps",
    )

    arb2 = read("src/renderer/draw_arb2.cpp")
    require(
        arb2,
        'glGetUniformLocationARB( programObject, "uShadowTexelDepthStep[0]" )',
        "OpenGL projected receiver texel depth step uniform",
    )
    if arb2.count("R_ShadowMapProjectedTexelDepthSteps(") != 2:
        raise AssertionError(
            "Both OpenGL projected receiver uploads must provide the texel depth step"
        )

    # FPS-08 computes the receiver and footprint biases once per cascade
    # (ShadowBiases) and hoists each tap's |o| into kShadowLenP*: a probe or
    # tap still adds the footprint bias times its distance, the centre keeps
    # the plain receiver bias.
    gl = read("content/baseoq4/pak0/glprogs/shadow_interaction.fs")
    require(gl, "uniform float uShadowTexelDepthStep[4];", "OpenGL projected receiver")
    validate_hoisted_tap_lengths(gl, "OpenGL projected receiver")
    gl_footprint = braced_body(gl, "void ShadowBiases(", "OpenGL footprint bias")
    require_order(
        gl_footprint,
        (
            "if ( ShadowDebugModeIs( kShadowDebugBiasOff ) )",
            "footprintBias = 0.0;",
            "float slopeBias = min( sinTheta / lightCos, kShadowBiasMaxSlope );",
            "footprintBias = max( CascadeTexelDepthStep( cascadeIndex ), 0.0 ) * slopeBias;",
        ),
        "OpenGL footprint bias",
    )
    gl_compare = braced_body(gl, "float SampleShadowCompare(", "OpenGL projected compare")
    require(
        gl_compare,
        "float bias = ShadowReceiverBias( cascadeIndex, depth ) + tapBias;",
        "OpenGL projected compare",
    )
    gl_search = braced_body(gl, "float ProjectedPCSSRadius(", "OpenGL PCSS blocker search")
    require(
        gl_search,
        "float searchBias = footprintBias * searchRadius;",
        "OpenGL PCSS blocker search",
    )
    for tap_index in range(1, 9):
        require(
            gl_search,
            f"if ( d{tap_index} < baseCompareDepth - kShadowLenP{tap_index} * searchBias )",
            f"OpenGL PCSS probe d{tap_index} footprint bias",
        )
    gl_samples = braced_body(gl, "vec4 SampleShadowCascade(", "OpenGL projected Poisson shadow filter")
    require_order(
        gl_samples,
        (
            "ShadowBiases( cascadeIndex, receiverBias, footprintBias );",
            "float baseCompareDepth = depth - receiverBias;",
            "ProjectedPCSSRadius( uv, baseCompareDepth, footprintBias,",
            "float tapBias = footprintBias * filterRadius;",
        ),
        "OpenGL projected Poisson shadow filter",
    )
    # one centre compare, shared by the unfiltered return and the tiers
    if gl_samples.count("SampleShadowCompareBiased( uv, baseCompareDepth );") != 1:
        raise AssertionError("OpenGL projected centre samples must keep the plain receiver bias")
    require(
        gl_samples,
        "float ringCompareDepth = baseCompareDepth - kShadowLenFiveTapRing * tapBias;",
        "OpenGL projected ring taps footprint bias",
    )
    for tap_index in range(1, 13):
        require(
            gl_samples,
            f"baseCompareDepth - kShadowLenP{tap_index} * tapBias );",
            f"OpenGL projected tap o{tap_index} footprint bias",
        )

    vulkan = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    validate_hoisted_tap_lengths(vulkan, "Vulkan projected receiver")
    vulkan_bias = braced_body(vulkan, "void ShadowBiases(", "Vulkan projected receiver bias")
    require_order(
        vulkan_bias,
        (
            "float texelStep = CascadeComponent(shadow.texelDepthStep, cascadeIndex);",
            "float texelBias = shadow.texelSize.z * texelStep * (1.0 + slopeBias);",
        ),
        "Vulkan texel bias rebuilt from the texel depth step",
    )
    require_order(
        vulkan_bias,
        (
            "if (ShadowDebugModeIs(kShadowDebugBiasOff))",
            "footprintBias = 0.0;",
            "float slopeBias = min(sinTheta / lightCos, 4.0);",
            "footprintBias = max(texelStep, 0.0) * slopeBias;",
        ),
        "Vulkan footprint bias",
    )
    vulkan_search = braced_body(vulkan, "float ProjectedPCSSRadius(", "Vulkan PCSS blocker search")
    require(
        vulkan_search,
        "float searchBias = footprintBias * searchRadius;",
        "Vulkan PCSS blocker search",
    )
    for tap_index in range(1, 9):
        require(
            vulkan_search,
            f"if (d{tap_index} < baseCompareDepth - kShadowLenP{tap_index} * searchBias)",
            f"Vulkan PCSS probe d{tap_index} footprint bias",
        )
    vulkan_samples = braced_body(vulkan, "float SampleShadowCascade(", "Vulkan projected Poisson shadow filter")
    require_order(
        vulkan_samples,
        (
            "ShadowBiases(cascadeIndex, receiverBias, footprintBias);",
            "float baseCompareDepth = depth - receiverBias;",
            "ProjectedPCSSRadius(uv, baseCompareDepth, footprintBias,",
            "float tapBias = footprintBias * filterRadius;",
        ),
        "Vulkan projected Poisson shadow filter",
    )
    if vulkan_samples.count("SampleShadowCompareBiased(uv, baseCompareDepth, atlasSize, hasUnion);") != 2:
        raise AssertionError("Vulkan projected centre samples (Poisson/PCSS and REN-17 1-tap Vogel fallback) must keep the plain receiver bias")
    require(
        vulkan_samples,
        "float ringCompareDepth = baseCompareDepth - kShadowLenFiveTapRing * tapBias;",
        "Vulkan projected ring taps footprint bias",
    )
    for tap_index in range(1, 13):
        require(
            vulkan_samples,
            f"baseCompareDepth - kShadowLenP{tap_index} * tapBias, atlasSize, hasUnion);",
            f"Vulkan projected tap o{tap_index} footprint bias",
        )
    for stage in ("interaction_shadow.vert", "interaction_shadow.frag"):
        stage_source = read(f"src/renderer/Vulkan/shaders/{stage}")
        if "texelDepthBias" in stage_source or "vec4 texelDepthStep;" not in stage_source:
            raise AssertionError(f"Vulkan {stage} must declare the shadow block's texel depth step")

    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    if interactions.count("R_ShadowMapProjectedTexelDepthSteps( projected, block.texelDepthStep );") != 2:
        raise AssertionError("Both Vulkan projected shadow blocks must carry the texel depth step")
    if interactions.count("block.texelSize[ 2 ] = Max( 0.0f, r_shadowMapTexelBiasScale.GetFloat() );") != 2:
        raise AssertionError("Both Vulkan projected shadow blocks must carry the texel bias scale")

    modern = read("src/renderer/ModernGLShaderLibrary.cpp")
    require_order(
        modern,
        (
            r'"float ModernClusterShadowFootprintBias(ModernClusterShadowDescriptor descriptor, int cascadeIndex, vec3 normal, vec3 lightDir) {\n"',
            r'"    float depthPerUnit = min(length(vec3(shadowMatrix[0].z, shadowMatrix[1].z, shadowMatrix[2].z)), 1.0);\n"',
            r'"    float bias = ModernClusterShadowReceiverBias(descriptor, cascadeIndex, normal, lightDir, depth) + tapBias;\n"',
            r'"    float footprintBias = ModernClusterShadowFootprintBias(descriptor, cascadeIndex, normal, lightDir);\n"',
            r'"    float shadow = ModernClusterCompareProjected(descriptor, uv, depth, cascadeIndex, normal, lightDir, 0.0);\n"',
            r'"        float tapBias = footprintBias * filterRadius;\n"',
        ),
        "modern GL projected footprint bias",
    )
    # The PCSS-lite blocker search applies it per probe too.
    require(
        modern,
        "if (d < compareDepth - length(o) * searchBias) { blockerDepth += d; blockerCount += 1.0; }",
        "modern GL PCSS blocker-search footprint bias",
    )
    for tap_index in range(1, 13):
        require(
            modern,
            f"depth, cascadeIndex, normal, lightDir, length(o{tap_index}) * tapBias);",
            f"modern GL projected tap o{tap_index} footprint bias",
        )


def point_receiver_settings(
    far_distance: float,
    face_size: int,
    constant_bias: float,
    normal_bias: float,
    texel_bias_scale: float,
    normal_offset_scale: float,
    max_world_bias: float,
) -> tuple[float, float, float, float, float]:
    def nonnegative_finite(value: float) -> float:
        return value if math.isfinite(value) and value > 0.0 else 0.0

    far = far_distance if math.isfinite(far_distance) and far_distance > 0.0 else 1.0
    face = max(face_size, 1)
    values = [
        nonnegative_finite(constant_bias),
        nonnegative_finite(normal_bias),
        nonnegative_finite(texel_bias_scale),
        nonnegative_finite(normal_offset_scale),
    ]
    cap = nonnegative_finite(max_world_bias)
    depth_world = far * max(values[0] + values[1], values[2] / face * 5.0)
    offset_world = far * 2.0 * values[3] / face
    requested = depth_world + offset_world
    scale = cap / requested if cap > 0.0 and requested > cap else 1.0
    return (*(value * scale for value in values), scale)


def storage_adjusted_point_receiver_settings(
    base: tuple[float, float, float, float, float],
    far_distance: float,
    face_size: int,
    depth_compare: bool,
    high_precision: bool,
    max_world_bias: float,
) -> tuple[float, float, float, float, float]:
    if depth_compare:
        return base
    storage_step = 1.0 / 2048.0 if high_precision else 1.0 / 65025.0
    return point_receiver_settings(
        far_distance,
        face_size,
        max(base[0], storage_step * 1.5),
        base[1],
        base[2],
        base[3],
        max_world_bias,
    )


def validate_point_receiver_world_bias_contract() -> None:
    # Ordinary local lights retain the authored defaults.
    ordinary = point_receiver_settings(256.0, 512, 0.00010, 0.0010, 0.45, 1.0, 4.0)
    if ordinary[4] != 1.0:
        raise AssertionError("Ordinary point lights must remain below the world-bias cap")

    # Retail airdefense1 light_146: radius + abs(center), then the default 1.25 far scale.
    far_distance = math.sqrt(15488.0**2 + 16040.0**2 + 10568.0**2) * 1.25
    bounded = point_receiver_settings(
        far_distance, 512, 0.00010, 0.0010, 0.45, 1.0, 4.0
    )
    expected_scale = 0.0156235087883939
    if not math.isclose(bounded[4], expected_scale, rel_tol=1.0e-6):
        raise AssertionError(f"Unexpected airdefense1 point-bias scale: {bounded[4]}")
    bounded_world = far_distance * (
        max(bounded[0] + bounded[1], bounded[2] / 512.0 * 5.0)
        + 2.0 * bounded[3] / 512.0
    )
    if bounded_world > 4.00001:
        raise AssertionError(f"Point receiver world-bias cap exceeded: {bounded_world}")

    if storage_adjusted_point_receiver_settings(
        bounded, far_distance, 512, True, False, 4.0
    ) != bounded:
        raise AssertionError("Hardware point comparison must not apply a manual storage floor")
    for high_precision in (False, True):
        adjusted = storage_adjusted_point_receiver_settings(
            bounded, far_distance, 512, False, high_precision, 4.0
        )
        adjusted_world = far_distance * (
            max(adjusted[0] + adjusted[1], adjusted[2] / 512.0 * 5.0)
            + 2.0 * adjusted[3] / 512.0
        )
        if adjusted_world > 4.00001 or not all(math.isfinite(value) for value in adjusted):
            raise AssertionError(
                f"Manual point storage floor escaped its world cap (fp16={high_precision})"
            )

    modern_depth_only = point_receiver_settings(
        far_distance, 512, 0.00010, 0.0010, 0.45, 0.0, 4.0
    )
    if modern_depth_only[3] != 0.0:
        raise AssertionError("A receiver without geometric normal offset must reserve no offset budget")
    modern_adjusted = storage_adjusted_point_receiver_settings(
        modern_depth_only, far_distance, 512, False, False, 4.0
    )
    modern_world = far_distance * max(
        modern_adjusted[0] + modern_adjusted[1],
        modern_adjusted[2] / 512.0 * 5.0,
    )
    if modern_world > 4.00001:
        raise AssertionError("Modern manual point depth escaped the depth-only world cap")
    if point_receiver_settings(
        far_distance, 512, 0.00010, 0.0010, 0.45, 1.0, 0.0
    )[4] != 1.0:
        raise AssertionError("A zero point receiver world-bias cap must disable clamping")
    if not all(
        math.isfinite(value)
        for value in point_receiver_settings(
            math.nan, 0, math.nan, -1.0, math.inf, -math.inf, math.nan
        )
    ):
        raise AssertionError("Invalid point receiver inputs must sanitize to finite values")

    init = read("src/renderer/RenderSystem_init.cpp")
    require_compact(
        init,
        '''idCVar r_shadowMapPointMaxWorldBias( "r_shadowMapPointMaxWorldBias", "4.0",
            CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT''',
        "point receiver world-bias cap default",
    )
    require(init, '0.0f, 64.0f );', "point receiver world-bias cap range")

    classification_h = read("src/renderer/ShadowMapClassification.h")
    classification = read("src/renderer/ShadowMapClassification.cpp")
    require(
        classification_h,
        "SHADOWMAP_POINT_RECEIVER_MAX_SLOPE = 4.0f",
        "CPU point receiver slope bound",
    )
    clamp = braced_body(
        classification,
        "shadowMapPointReceiverSettings_t R_ClampShadowMapPointReceiverSettings(",
        "pure point receiver world-bias clamp",
    )
    require_order(
        clamp,
        (
            "const double scalarDepthBias",
            "const double texelDepthBias",
            "SHADOWMAP_POINT_RECEIVER_MAX_SLOPE",
            "const double depthWorldBias",
            "const double normalOffsetWorldBias",
            "const double requestedWorldBias",
            "cap / requestedWorldBias",
            "settings.constantBias *= settings.worldBiasScale;",
            "settings.normalBias *= settings.worldBiasScale;",
            "settings.texelBiasScale *= settings.worldBiasScale;",
            "settings.normalOffsetScale *= settings.worldBiasScale;",
        ),
        "pure point receiver world-bias clamp",
    )

    storage_floor = braced_body(
        classification,
        "R_ShadowMapPointStorageAdjustedReceiverSettings(",
        "shared cap-bounded manual point-depth floor",
    )
    require_order(
        storage_floor,
        (
            "if ( depthCompare )",
            "const float storageStep",
            "R_ClampShadowMapPointReceiverSettings(",
            "Max( baseSettings.constantBias, storageStep * 1.5f )",
            "r_shadowMapPointMaxWorldBias.GetFloat()",
        ),
        "shared cap-bounded manual point-depth floor",
    )
    gl = read("src/renderer/draw_arb2.cpp")
    direct_gl = braced_body(
        gl,
        "static bool RB_GLSLPointShadowMap_CreateDrawInteractions(",
        "direct GL bounded point receiver upload",
    )
    require_order(
        direct_gl,
        (
            "R_ShadowMapPointFarDistance( backEnd.vLight )",
            "R_ShadowMapPointReceiverSettings(",
            "R_ShadowMapPointStorageAdjustedReceiverSettings(",
            "receiverSettings.constantBias",
            "receiverSettings.normalBias",
            "receiverSettings.texelBiasScale / pointFaceSize",
            "receiverSettings.normalOffsetScale / pointFaceSize",
        ),
        "direct GL bounded point receiver upload",
    )

    modern = read("src/renderer/ModernShadowPlanner.cpp")
    modern_contract = braced_body(
        modern,
        "static void R_ModernShadowPlanner_InitDescriptorContract(",
        "modern bounded point receiver descriptor",
    )
    require(
        modern_contract,
        "MODERN_SHADOW_COMPARE_MANUAL_PACKED_DEPTH",
        "modern OpenGL point descriptor uses manual color-depth decoding",
    )
    require_order(
        modern_contract,
        (
            "if ( descriptor.pointLight )",
            "R_ShadowMapPointFarDistance( vLight )",
            "R_ClampShadowMapPointReceiverSettings(",
            "r_shadowMapPointBias.GetFloat()",
            "r_shadowMapPointNormalBias.GetFloat()",
            "r_shadowMapTexelBiasScale.GetFloat()",
            "r_shadowMapNormalOffsetScale.GetFloat()",
            "r_shadowMapPointMaxWorldBias.GetFloat()",
            "#ifndef OPENQ4_RENDERER_VK_MODULE",
            "R_ShadowMapPointStorageAdjustedReceiverSettings(",
            "false",
            "r_shadowMapPointHighPrecision.GetBool()",
            "#endif",
            "descriptor.bias[0] = pointReceiverSettings.constantBias;",
            "descriptor.bias[1] = pointReceiverSettings.normalBias;",
            "descriptor.texelDepthBias[0] =",
            "pointReceiverSettings.texelBiasScale",
            "descriptor.normalOffsetScale = pointReceiverSettings.normalOffsetScale;",
        ),
        "modern bounded point receiver descriptor",
    )

    texture_bindings = braced_body(
        gl,
        "bool RB_ShadowMapTextureBindings(",
        "modern OpenGL manual point-depth binding",
    )
    require_order(
        texture_bindings,
        (
            "bindings.pointDepthCompare = RB_PointShadowMapDepthCompareEnabled();",
            "idImage *pointAtlasImage = g_pointShadowMapColorImage;",
            "bindings.pointAtlas",
            "pointAtlasImage",
            "RB_ShadowMapActivePointCacheContentReady()",
        ),
        "modern OpenGL manual point-depth binding independent of classic compare",
    )

    point_content_ready = braced_body(
        gl,
        "static bool RB_ShadowMapActivePointCacheContentReady(",
        "exact active point-cache content gate",
    )
    require_order(
        point_content_ready,
        (
            "g_activePointShadowMapCache",
            "entry == &g_pointShadowMapCache[i]",
            "RB_ShadowMapPointCacheSlotLimit()",
            "const int maxPointSize = RB_ShadowMapPointSizeValue();",
            "entry->passKind != static_cast<int>( SHADOWMAP_PASS_GLOBAL )",
            "entry->lastUpdatedFrame > tr.frameCount",
            "!sizeMatches",
            "entry->colorImage != g_pointShadowMapColorImage",
            "entry->depthImage != g_pointShadowMapDepthImage",
            "entry->renderTexture != g_pointShadowMapRenderTexture",
            "entry->colorImage->IsLoaded()",
            "entry->depthImage->IsLoaded()",
        ),
        "point binding requires exact valid GLOBAL cache content",
    )
    if "? g_pointShadowMapDepthImage : g_pointShadowMapColorImage" in texture_bindings:
        raise AssertionError(
            "Modern GL point binding must not reinterpret the hardware depth cube as packed color depth"
        )
    modern_executor = read("src/renderer/ModernGLExecutor.cpp")
    modern_bind = braced_body(
        modern_executor,
        "static void R_ModernGLExecutor_BindShadowTextureSlot(",
        "modern OpenGL manual shadow sampler binding",
    )
    require(
        modern_bind,
        "glTexParameteri( target, GL_TEXTURE_COMPARE_MODE, GL_NONE );",
        "modern OpenGL point sampler disables hardware comparison",
    )
    modern_shader = read("src/renderer/ModernGLShaderLibrary.cpp")
    require_order(
        modern_shader,
        (
            "float ModernClusterDecodePointDepth",
            "uModernShadowSamplerState.z > 0.5",
            "return encodedDepth.r;",
            "encodedDepth.r + encodedDepth.g * (1.0 / 255.0)",
        ),
        "modern OpenGL fp16/packed color-depth decoding",
    )

    shadow_h = read("src/renderer/Vulkan/vk_ShadowMap.h")
    light_state = braced_body(
        shadow_h, "typedef struct vkShadowLightState_s", "Vulkan point shadow state"
    )
    require_order(
        light_state,
        ("float\t\t\t\tconstantBias;", "float\t\t\t\tnormalBias;", "float\t\t\t\ttexelDepthBias;", "float\t\t\t\tnormalOffsetWorld;"),
        "Vulkan sealed point receiver settings",
    )
    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    # The point bias scalars are light constants in the pass's block
    # template; each space's slice copies it and adds its model rows.
    shadow_slice = braced_body(
        interactions,
        "static void VK_Inter_PrepareShadowBlockTemplate(",
        "direct Vulkan bounded point receiver upload",
    )
    require_order(
        braced_body(
            interactions,
            "static int VK_Inter_WriteShadowSlice(",
            "direct Vulkan bounded point receiver upload",
        ),
        (
            "vkPointShadowBlock_t pointBlock = interPass.cachedPointShadowBlock;",
            "pointBlock.modelRow0[ i ] = m[ i * 4 + 0 ];",
            "pointBlock.modelRow1[ i ] = m[ i * 4 + 1 ];",
            "pointBlock.modelRow2[ i ] = m[ i * 4 + 2 ];",
            "return VK_Exec_ShadowUniformAlloc( &pointBlock, sizeof( pointBlock ) );",
        ),
        "direct Vulkan bounded point receiver upload (per-space rows)",
    )
    require_order(
        shadow_slice,
        (
            "pointBlock.biasParams[ 0 ] = state->constantBias;",
            "pointBlock.biasParams[ 1 ] = state->normalBias;",
            "pointBlock.biasParams[ 2 ] = state->texelDepthBias;",
            "pointBlock.biasParams[ 3 ] = state->normalOffsetWorld;",
        ),
        "direct Vulkan bounded point receiver upload",
    )

    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    vk_prepare = braced_body(
        vk,
        "int VK_ShadowMap_PrepareViewLights(",
        "Vulkan sealed point receiver policy",
    )
    require_order(
        vk_prepare,
        (
            "R_ShadowMapPointReceiverSettings(",
            "entry.constantBias = receiverSettings.constantBias;",
            "entry.normalBias = receiverSettings.normalBias;",
            "entry.texelDepthBias = receiverSettings.texelBiasScale",
            "entry.normalOffsetWorld =",
            "receiverSettings.normalOffsetScale",
        ),
        "Vulkan sealed point receiver policy",
    )

    gl_point_vertex = read(
        "content/baseoq4/pak0/glprogs/shadow_point_interaction.vs"
    )
    require_order(
        gl_point_vertex,
        (
            "vec3 pointShadowVector = worldPos - uGlobalLightOrigin.xyz;",
            "float pointShadowSinTheta",
            "uPointShadowNormalOffsetWorld * length( pointShadowVector )",
            "vPointShadowVector = pointShadowVector + worldNormal * pointShadowNormalOffset;",
        ),
        "OpenGL bounded point normal-offset consumption",
    )
    vk_point_vertex = read(
        "src/renderer/Vulkan/shaders/interaction_shadow_point.vert"
    )
    require_order(
        vk_point_vertex,
        (
            "vec3 pointShadowVector = worldPos - shadow.lightOriginFar.xyz;",
            "float shadowSinTheta",
            "shadow.biasParams.w * PointShadowRadialLength(pointShadowVector)",
            "vPointShadowVector = pointShadowVector + worldNormal * normalOffset;",
        ),
        "Vulkan bounded point normal-offset consumption",
    )
    # The radial helper intentionally fixes square-summation order. It must
    # retain the world-axis length used by both the offset and depth compare.
    require(vk_point_vertex, '#include "point_shadow_math.glsl"', "shared radial helper")
    radial = read("src/renderer/Vulkan/shaders/point_shadow_math.glsl")
    require_order(
        radial,
        (
            "precise float squareLength = value.x * value.x;",
            "squareLength = fma(value.y, value.y, squareLength);",
            "squareLength = fma(value.z, value.z, squareLength);",
            "return sqrt(squareLength);",
            "precise float depth = PointShadowRadialLength(value) * inverseFar;",
        ),
        "world-axis radial shadow length and depth",
    )


def validate_shadow_contact_and_gl_robustness_contract() -> None:
    init = read("src/renderer/RenderSystem_init.cpp")
    common = read("src/framework/Common.cpp")
    interaction = read("src/renderer/Interaction.cpp")
    domain_h = read("src/renderer/ClassicInteractionDomain.h")
    domain = read("src/renderer/ClassicInteractionDomain.cpp")
    arb2_parity_h = read("src/renderer/ShadowMapArb2Parity.h")
    gl = read("src/renderer/draw_arb2.cpp")
    modern = read("src/renderer/ModernShadowPlanner.cpp")
    modern_h = read("src/renderer/ModernShadowPlanner.h")
    modern_executor = read("src/renderer/ModernGLExecutor.cpp")
    modern_shader = read("src/renderer/ModernGLShaderLibrary.cpp")
    tr_local = read("src/renderer/tr_local.h")
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    init_cvars = braced_body(init, "void R_InitCvars( void )", "renderer cvar registration")
    for migration_flag in ("r_shadowMapContactQualityMigrated", "r_shadowMapFilterDefaultsMigrated"):
        if migration_flag in init_cvars:
            raise AssertionError(
                "Shadow quality migration must not run before archived configs are executed"
            )
    migration = braced_body(
        init,
        "static void R_MigrateLegacyShadowMapContactQuality( void )",
        "post-config shadow quality migration",
    )
    require_order(
        migration,
        (
            "!r_shadowMapContactQualityMigrated.GetBool()",
            "r_shadowMapFilterRadius.GetFloat() - 2.0f",
            "r_shadowMapPointFilterRadius.GetFloat() - 2.5f",
            "r_shadowMapFilterTaps.GetInteger() == 13",
            "r_shadowMapPointFilterTaps.GetInteger() == 13",
            "r_shadowMapPolygonFactor.GetFloat() - 0.75f",
            "r_shadowMapFilterRadius.SetFloat( 0.75f )",
            "r_shadowMapPointFilterRadius.SetFloat( 1.0f )",
            "r_shadowMapFilterTaps.SetInteger( 9 )",
            "r_shadowMapPointFilterTaps.SetInteger( 9 )",
            "r_shadowMapPolygonFactor.SetFloat( 0.25f )",
            "r_shadowMapContactQualityMigrated.SetBool( true )",
        ),
        "complete legacy shadow tuple migration",
    )

    legacy_profile = (2.0, 2.5, 13, 13, 0.75)
    balanced_profile = (0.75, 1.0, 9, 9, 0.25)

    def migrate_profile(
        profile: tuple[float, float, int, int, float], migrated: bool
    ) -> tuple[tuple[float, float, int, int, float], bool]:
        if migrated:
            return profile, True
        return (balanced_profile if profile == legacy_profile else profile), True

    if migrate_profile(legacy_profile, False) != (balanced_profile, True):
        raise AssertionError("The exact legacy shadow tuple must migrate once")
    custom_profile = (1.5, 2.5, 13, 13, 0.75)
    if migrate_profile(custom_profile, False) != (custom_profile, True):
        raise AssertionError("Customized shadow profiles must be preserved")
    if migrate_profile(legacy_profile, True) != (legacy_profile, True):
        raise AssertionError("The shadow contact migration flag must make migration one-shot")
    for compiled_default in (
        'r_shadowMapFilterRadius( "r_shadowMapFilterRadius", "2.0"',
        'r_shadowMapFilterMode( "r_shadowMapFilterMode", "2"',
        'r_shadowMapPointFilterRadius( "r_shadowMapPointFilterRadius", "1.0"',
        'r_shadowMapFilterTaps( "r_shadowMapFilterTaps", "9"',
        'r_shadowMapPointFilterTaps( "r_shadowMapPointFilterTaps", "9"',
        'r_shadowMapPolygonFactor( "r_shadowMapPolygonFactor", "0.25"',
    ):
        require(init, compiled_default, "compiled contact-shadow and PCSS-lite filter defaults")

    filter_migration = braced_body(
        init,
        "static void R_MigrateLegacyShadowMapFilterDefaults( void )",
        "post-config projected filter default migration",
    )
    require_order(
        filter_migration,
        (
            "r_shadowMapFilterDefaultsMigrated.GetBool()",
            "return;",
            "r_shadowMapFilterRadius.GetFloat() - 0.75f",
            "r_shadowMapFilterMode.GetInteger() == 0",
            "r_shadowMapFilterRadius.SetFloat( 2.0f )",
            "r_shadowMapFilterMode.SetInteger( 2 )",
            "r_shadowMapFilterDefaultsMigrated.SetBool( true )",
        ),
        "exact legacy fixed-PCF pair migrates once to PCSS-lite",
    )

    def migrate_filter(profile: tuple[float, int], migrated: bool) -> tuple[tuple[float, int], bool]:
        if migrated:
            return profile, True
        return ((2.0, 2) if profile == (0.75, 0) else profile), True

    # The contact migration leaves the legacy tuple on 0.75, which the filter
    # migration then carries to the new default.
    legacy_after_contact = migrate_profile(legacy_profile, False)[0]
    if migrate_filter((legacy_after_contact[0], 0), False) != ((2.0, 2), True):
        raise AssertionError("A contact-migrated legacy profile must reach the PCSS-lite default")
    for chosen in ((0.75, 1), (3.0, 2), (1.0, 0)):
        if migrate_filter(chosen, False) != (chosen, True):
            raise AssertionError("Customized projected filter profiles must be preserved")
    if migrate_filter((0.75, 0), True) != ((0.75, 0), True):
        raise AssertionError("The projected filter migration flag must make migration one-shot")
    renderer_device_init = braced_body(
        init,
        "void idRenderSystemLocal::InitOpenGL( void )",
        "post-config renderer device startup",
    )
    require_order(
        renderer_device_init,
        (
            "R_MigrateLegacyShadowMapContactQuality();",
            "R_MigrateLegacyShadowMapFilterDefaults();",
            "R_InitRendererDevice( true, false, error, sizeof( error ) )",
        ),
        "migration before either renderer device starts",
    )
    common_init = braced_body(common, "void idCommonLocal::InitGame( void )", "engine startup")
    require_order(
        common_init,
        (
            "renderSystem->Init();",
            '"exec " CONFIG_FILE "\\n"',
            "cmdSystem->ExecuteCommandBuffer();",
            "StartupVariable( NULL, false );",
            "InitRenderSystem();",
        ),
        "archived config and command-line ordering before renderer device startup",
    )
    common_outer_init = braced_body(
        common,
        "void idCommonLocal::Init( int argc, const char **argv, const char *cmdline )",
        "outer engine startup",
    )
    require_order(
        common_outer_init,
        (
            "InitGame();",
            "AddStartupCommands()",
        ),
        "late explicit +set commands remain authoritative after archived migration",
    )

    require(domain_h, "bool\t\t\tperfectHull;", "sealed caster topology")
    require(domain, "HashBool( hash, caster.perfectHull );", "caster topology identity")
    for token in (
        "caster.perfectHull = drawSurf->geo->perfectHull;",
        "caster.perfectHull = casterGeometry->perfectHull;",
    ):
        require(domain, token, "actual caster topology capture")

    caster_signature = braced_body(
        interaction,
        "static void R_RecordShadowMapCaster(",
        "physical shadow caster cache signature",
    )
    require_order(
        caster_signature,
        (
            "shader->GetCullType()",
            "casterTris->perfectHull",
            "casterTris->numVerts",
            "casterTris->numIndexes",
            "casterTris->bounds[ corner ][ component ]",
            "entityDef->lastModifiedFrameNum",
            "entityDef->dynamicModelFrameCount",
            "entityDef->modelMatrix[i]",
        ),
        "topology/material/transform-aware physical caster signature",
    )
    if interaction.count("casterTris, false, shadowMapCasterOnly") != 1 or interaction.count(
        "casterTris, true, shadowMapCasterOnly"
    ) != 1:
        raise AssertionError("Both opaque and translucent caster records must hash actual geometry")

    classification_h = read("src/renderer/ShadowMapClassification.h")
    classification = read("src/renderer/ShadowMapClassification.cpp")
    require(
        classification_h,
        "R_ShadowMapLightOriginInsideCasterBounds(",
        "shared enclosing-light caster guard declaration",
    )
    require(
        classification_h,
        "R_ShadowMapCasterTransformNeedsTwoSided(",
        "shared unsafe-transform caster guard declaration",
    )
    transform_guard = braced_body(
        classification,
        "bool R_ShadowMapCasterTransformNeedsTwoSided(",
        "shared unsafe-transform caster guard",
    )
    require(
        transform_guard,
        "return R_ShadowMapCasterTransformWinding( modelMatrix ) <= 0;",
        "unsafe-transform guard built on the winding sign",
    )
    transform_winding = braced_body(
        classification,
        "int R_ShadowMapCasterTransformWinding(",
        "shared caster transform winding",
    )
    require_order(
        transform_winding,
        (
            "if ( modelMatrix == NULL )",
            "return 0;",
            "const double determinant =",
            "static_cast<double>( modelMatrix[ 0 ] )",
            "!std::isfinite( determinant ) || determinant == 0.0",
            "return 0;",
            "return determinant > 0.0 ? 1 : -1;",
        ),
        "mirrored transforms are told from ones with no usable winding",
    )
    enclosing_guard = braced_body(
        classification,
        "bool R_ShadowMapLightOriginInsideCasterBounds(",
        "shared enclosing-light caster guard",
    )
    require_order(
        enclosing_guard,
        (
            "R_GlobalPointToLocal(",
            "minimum > maximum",
            "return true;",
            "local < minimum || local > maximum",
            "return false;",
        ),
        "fail-conservative enclosing-light bounds guard",
    )

    def swap(faces: str) -> str:
        return {"near": "far", "far": "near"}.get(faces, faces)

    def expected_faces(
        mode: int,
        material: str,
        perfect_hull: bool,
        light_inside_bounds: bool,
        winding: int = 1,
        mirrored: bool = False,
        geometry: bool = True,
    ) -> str:
        """R_ShadowMapCasterFaces, in the rasterizer faces a caster keeps."""
        if mode == 0:
            return "both"
        near = {"two": "both", "back": "far", "front": "near"}[material]
        if mirrored:
            near = swap(near)
        if mode == 1:
            return near
        if not geometry or winding == 0:
            return "both"
        if mode in (2, 4) and perfect_hull:
            if winding < 0 or light_inside_bounds:
                return "both"
            return near
        if mode == 4:
            return "both"
        return "near" if (winding < 0) != mirrored else "far"

    for material in ("front", "back", "two"):
        if expected_faces(0, material, True, False) != "both":
            raise AssertionError("Caster culling mode 0 must be unconditionally two-sided")
    if expected_faces(1, "front", False, True) != "near":
        raise AssertionError("Caster culling mode 1 must force the near-shell orientation")
    if expected_faces(1, "back", True, False) != "far":
        raise AssertionError("Back-sided material orientation must reverse forced near-shell culling")
    if expected_faces(2, "front", True, False) != "near":
        raise AssertionError("AUTO keeps the near shell of a sealed hull whose bounds exclude the light")
    if expected_faces(2, "front", True, True) != "both":
        raise AssertionError("AUTO must store both sides of a sealed hull that encloses the light")
    if expected_faces(2, "front", True, False, winding=-1) != "both":
        raise AssertionError("AUTO must store both sides of a mirrored sealed hull")
    # the stencil rule: an open caster keeps the triangles that face away from
    # the light, whatever side its material shows
    for material in ("front", "back", "two"):
        if expected_faces(2, material, False, False) != "far":
            raise AssertionError("AUTO must store the away-facing triangles of open geometry")
        if expected_faces(3, material, True, False) != "far":
            raise AssertionError("Mode 3 must apply the stencil rule to every caster")
    if expected_faces(2, "front", False, False, winding=-1) != "near":
        raise AssertionError("A mirrored transform must swap the discarded face")
    if expected_faces(2, "front", False, False, mirrored=True) != "near":
        raise AssertionError("A mirrored projection must swap the discarded face")
    if expected_faces(2, "front", False, False, winding=-1, mirrored=True) != "far":
        raise AssertionError("A mirrored transform under a mirrored projection cancels out")
    if expected_faces(2, "front", True, False, mirrored=True) != "far":
        raise AssertionError("A sealed hull's near shell must follow a mirrored projection")
    if expected_faces(2, "front", False, False, winding=0) != "both":
        raise AssertionError("A transform with no usable winding must store both sides")
    if expected_faces(4, "front", False, False) != "both" or expected_faces(4, "front", True, False) != "near":
        raise AssertionError("Mode 4 must keep the earlier automatic rule")

    require(
        classification_h,
        "static const int SHADOWMAP_CASTER_CULLING_MAX = 4;",
        "five caster culling modes",
    )
    shared_faces = braced_body(
        classification,
        "shadowMapCasterFaces_t R_ShadowMapCasterFaces(",
        "shared caster face policy",
    )
    require_order(
        shared_faces,
        (
            "if ( mode == 0 )",
            "return SHADOWMAP_CASTER_FACES_BOTH;",
            "materialCull == CT_TWO_SIDED ? SHADOWMAP_CASTER_FACES_BOTH",
            "materialCull == CT_BACK_SIDED ? SHADOWMAP_CASTER_FACES_FAR",
            "if ( windingMirrored )",
            "nearShell = R_ShadowMapSwapCasterFaces( nearShell );",
            "if ( mode == 1 )",
            "return nearShell;",
            "if ( !haveGeometry )",
            "R_ShadowMapCasterTransformWinding( modelMatrix )",
            "if ( winding == 0 )",
            "( mode == 4 || ( mode == 2 && !R_ShadowMapLightStoresFarShell( vLight ) ) ) && perfectHull",
            "winding < 0 || R_ShadowMapLightOriginInsideCasterBounds( vLight,",
            "return nearShell;",
            "if ( mode == 4 )",
            "const bool swapped = ( winding < 0 ) != windingMirrored;",
            "return swapped ? SHADOWMAP_CASTER_FACES_NEAR",
            ": SHADOWMAP_CASTER_FACES_FAR;",
        ),
        "sealed hulls keep the near shell, open geometry follows the stencil rule",
    )
    culling_mode = braced_body(
        classification,
        "int R_ShadowMapCasterCullingMode(",
        "shared caster culling mode",
    )
    require(
        culling_mode,
        "idMath::ClampInt( 0, SHADOWMAP_CASTER_CULLING_MAX,",
        "one clamp for every user of the culling mode",
    )
    for source, label in ((gl, "OpenGL"), (vk, "Vulkan"), (domain, "packet builder")):
        if "r_shadowMapCasterCulling.GetInteger()" in source:
            raise AssertionError(f"{label} must read the culling mode through R_ShadowMapCasterCullingMode")

    projected_cpp = read("src/renderer/ShadowMapProjected.cpp")
    clip_matrix = braced_body(
        projected_cpp,
        "void R_ShadowMapClipPlanesToGLMatrix(",
        "projected shadow clip matrix",
    )
    require_order(
        clip_matrix,
        (
            "const float wNormalLen = clipPlanes[3].Normal().Length();",
            "matrix[14] = ( wNormalLen > idMath::FLOAT_EPSILON ) ? -( LIGHT_CLIP_EPSILON * wNormalLen ) : 0.0f;",
        ),
        "perspective shadow maps near-clip at LIGHT_CLIP_EPSILON along w while orthographic maps keep z = 0",
    )
    mirror = braced_body(
        projected_cpp,
        "bool R_ShadowMapClipPlanesMirrorWinding(",
        "projection handedness",
    )
    require_order(
        mirror,
        (
            "clipPlanes[0].Normal()",
            "clipPlanes[1].Normal()",
            "idVec3 away = clipPlanes[3].Normal();",
            "away.LengthSqr() <= 0.0f",
            "away = clipPlanes[2].Normal();",
            "return determinant > 0.0;",
        ),
        "a projection is mirrored when det(S, T, away) > 0 (opposite of an unmirrored camera/NormalVectors frame)",
    )
    light_mirror = braced_body(
        projected_cpp,
        "bool R_ShadowMapLightMirrorsCasterWinding(",
        "per-light projection handedness",
    )
    require_order(
        light_mirror,
        (
            "R_ClassifyShadowMapLight( vLight ).pointLight",
            "return false;",
            "R_ShadowMapBuildBaseClipPlanesForLight( vLight, clipPlanes );",
            "return R_ShadowMapClipPlanesMirrorWinding( clipPlanes );",
        ),
        "cube faces are unmirrored cameras; every projected map answers directly from its clip-plane determinant",
    )
    faces_selftest = braced_body(
        projected_cpp,
        "bool R_ShadowMapCasterFacesSelfTest(",
        "in-engine caster face self-test",
    )
    for token in (
        "R_ShadowMapBuildClipPlanes( lightProject, clipPlanes );",
        "verifyProjectedAwayTriangle",
        "R_ShadowMapClipPlanesToGLMatrix( clipPlanes, clipMat );",
        "R_ShadowMapBuildDistantPointClipPlanes( &light, clipPlanes, NULL )",
        "R_ShadowMapBuildParallelClipPlanes( &light, clipPlanes )",
        "R_ShadowMapCasterFaces( c.mode,",
    ):
        require(faces_selftest, token, "the self-test covers every projection kind, projected triangle winding, near-clip, and the face table")
    require(
        read("src/renderer/ModernShadowPlanner.cpp"),
        "if ( !R_ShadowMapCasterFacesSelfTest() ) {",
        "rendererShadowProjectedDiagnosticSelfTest runs the caster face self-test",
    )

    gl_faces = braced_body(
        gl,
        "static int RB_ShadowMapCasterFacesCullFace(",
        "OpenGL face mapping",
    )
    require_order(
        gl_faces,
        (
            "case SHADOWMAP_CASTER_FACES_NEAR:",
            "GL_FRONT",
            "case SHADOWMAP_CASTER_FACES_FAR:",
            "GL_BACK",
        ),
        "OpenGL discards its front face for the near shell and its back face for the far one",
    )
    gl_cull = braced_body(
        gl,
        "static void RB_ShadowMapApplyCasterCull(",
        "direct OpenGL caster culling",
    )
    require_order(
        gl_cull,
        (
            "RB_ShadowMapCasterFacesCullFace(",
            "R_ShadowMapCasterFaces( R_ShadowMapCasterCullingMode(),",
            "backEnd.vLight, g_shadowMapCasterWindingMirrored,",
            "casterGeo != NULL && casterGeo->perfectHull, modelMatrix,",
            "materialCull ) );",
        ),
        "direct OpenGL culling asks the shared policy",
    )
    gl_reset = braced_body(
        gl,
        "static void RB_ShadowMapResetCasterCull(",
        "OpenGL caster pass start",
    )
    require_order(
        gl_reset,
        (
            "g_shadowMapCasterWindingMirrored =",
            "R_ShadowMapLightMirrorsCasterWinding( backEnd.vLight );",
            "g_shadowMapCasterCullApplied = -1;",
        ),
        "each OpenGL caster pass takes its light's projection handedness",
    )
    gl_shared_cull = braced_body(
        gl,
        "static void RB_SharedWorldInteractionGLApplyMapCasterCull(",
        "shared OpenGL caster culling",
    )
    require_order(
        gl_shared_cull,
        (
            "caster.cull == RENDERER_CULL_NONE ? CT_TWO_SIDED",
            "R_ShadowMapCasterFaces( pass.casterCullMode, pass.legacyViewLight,",
            "pass.casterWindingMirrored, true, caster.perfectHull,",
        ),
        "shared OpenGL culling asks the shared policy",
    )
    vk_faces = braced_body(
        vk,
        "static VkCullModeFlags VK_ShadowMap_CasterFacesCullMode(",
        "Vulkan face mapping",
    )
    require_order(
        vk_faces,
        (
            "case SHADOWMAP_CASTER_FACES_NEAR:",
            "return VK_CULL_MODE_FRONT_BIT;",
            "case SHADOWMAP_CASTER_FACES_FAR:",
            "return VK_CULL_MODE_BACK_BIT;",
            "return VK_CULL_MODE_NONE;",
        ),
        "Vulkan discards its front face for the near shell and its back face for the far one",
    )
    vk_cull = braced_body(
        vk,
        "static VkCullModeFlags VK_ShadowMap_CasterCullMode(",
        "direct Vulkan caster culling",
    )
    require_order(
        vk_cull,
        (
            "const bool haveGeometry = casterGeo != NULL && surf != NULL",
            "VK_ShadowMap_CasterFacesCullMode(",
            "R_ShadowMapCasterFaces( R_ShadowMapCasterCullingMode(), vLight,",
            "windingMirrored,",
            "haveGeometry && casterGeo->perfectHull,",
        ),
        "direct Vulkan culling asks the shared policy",
    )
    vk_draw = braced_body(
        vk,
        "static bool VK_ShadowMap_DrawResolvedCaster(",
        "direct Vulkan caster draw",
    )
    require_order(
        vk_draw,
        (
            "if ( ctx.windingLight != vLight )",
            "ctx.windingMirrored = R_ShadowMapLightMirrorsCasterWinding( vLight );",
            "VK_ShadowMap_CasterCullMode( vLight, ctx.windingMirrored, surf,",
        ),
        "each Vulkan light works its projection handedness out once",
    )
    vk_shared_cull = braced_body(
        vk,
        "static VkCullModeFlags VK_ClassicShadow_EffectiveCull(",
        "shared Vulkan caster culling",
    )
    require_order(
        vk_shared_cull,
        (
            "casterPlan.cullMode == VK_CULL_MODE_NONE",
            "R_ShadowMapCasterFaces( pass.casterCullMode, pass.legacyViewLight,",
            "pass.casterWindingMirrored, true,",
            "casterPlan.caster->perfectHull,",
        ),
        "shared Vulkan culling asks the shared policy",
    )
    # the policy lives in one place: no site decides a face from the mode itself
    for body, label in (
        (gl_cull, "direct OpenGL"),
        (gl_shared_cull, "shared OpenGL"),
        (vk_cull, "direct Vulkan"),
        (vk_shared_cull, "shared Vulkan"),
    ):
        for forbidden in ("== 2", "perfectHull ||", "R_ShadowMapLightOriginInsideCasterBounds"):
            if forbidden in body:
                raise AssertionError(f"{label} caster culling re-implements the shared policy: {forbidden!r}")
    require_order(
        domain,
        (
            "pass.casterCullMode = R_ShadowMapCasterCullingMode();",
            "pass.casterWindingMirrored =",
            "R_ShadowMapLightMirrorsCasterWinding( viewLight );",
        ),
        "shared passes carry the culling mode and the projection handedness",
    )

    gl_signature = braced_body(
        gl,
        "static int RB_ShadowMapBuildPassSignatureForView(",
        "OpenGL world-scoped cache signature",
    )
    for token in (
        "renderWorld->mapFileCRC",
        "RB_ShadowMapMapNameHash( viewDef )",
        "vLight->shadowMapIncompleteMapMask",
        "vLight->shadowMapHybridIncompleteMask",
        "vLight->shadowMapPrelightMapMissingMask",
        "R_ShadowMapPointFarDistance( vLight )",
        "vLight->lightDef->parms.lightCenter[i]",
    ):
        require(gl_signature, token, "OpenGL world-scoped cache signature")

    for token in (
        "unsigned int\t\t\t\t\tcacheKeyHitMask;",
        "unsigned int\t\t\t\t\tplannedCacheUpdateKeyMask;",
    ):
        require(arb2_parity_h, token, "canonical ARB2 cache estimate ABI")
    cache_estimate = braced_body(
        gl,
        "static void RB_ShadowMapEstimateArb2CachePass(",
        "canonical ARB2 cache estimate",
    )
    require_order(
        cache_estimate,
        (
            "const unsigned int passMask",
            "RB_ShadowMapCachePassKind( vLight, passKind )",
            "const unsigned int cacheKeyMask",
            "RB_ShadowMapStaticCacheableReadOnly( vLight, cachePassKind",
            "RB_ShadowMapBuildPassSignatureForView( vLight, viewDef, cachePassKind",
            "estimate.cacheKeyHitMask |= cacheKeyMask;",
            "estimate.plannedCacheUpdateKeyMask & cacheKeyMask",
            "estimate.cacheHitPassMask |= passMask;",
            "estimate.freshUpdatePasses++;",
            "estimate.plannedCacheUpdateKeyMask |= cacheKeyMask;",
        ),
        "requested receiver masks remain separate from canonical cache keys",
    )
    cache_admission = braced_body(
        gl,
        "static void RB_ShadowMapBuildUpdateAdmissions(",
        "canonical ARB2 update admission cost",
    )
    require_compact(
        cache_admission,
        """const int cost = estimate.freshUpdatePasses
            + estimate.budgetFallbackPasses;""",
        "simplified canonical update admission cost",
    )
    for obsolete_cost in (
        "collapsedFreshUpdatePasses",
        "estimate.freshUpdatePassMask & SHADOWMAP_ARB2_CACHE_PASS_GLOBAL",
    ):
        if obsolete_cost in cache_admission:
            raise AssertionError(
                f"Obsolete LOCAL/GLOBAL admission collapse survived: {obsolete_cost}"
            )
    gl_cache_view = braced_body(
        gl,
        "bool RB_ShadowMapPrepareCacheView(",
        "OpenGL map transition invalidation",
    )
    require_order(
        gl_cache_view,
        (
            "renderWorld->mapFileCRC",
            "RB_ShadowMapMapNameHash( viewDef )",
            # one world's entries and history, not every world's
            # (ShadowMapCacheWorlds.h, renderer_shadow_cache_worlds.py)
            "R_ShadowMapCacheWorldEnter( g_shadowMapCacheWorlds, renderWorld,",
            "RB_ShadowMapForgetCacheWorld( renderWorld );",
            "g_activeProjectedShadowMapCache = NULL;",
            "g_activePointShadowMapCache = NULL;",
            "g_shadowMapDepthImage = NULL;",
            "g_pointShadowMapColorImage = NULL;",
            "memset( &g_projectedShadowMapState, 0",
            "g_projectedTranslucentShadowPassReady = false;",
            "g_pointTranslucentShadowPassReady = false;",
            "g_shadowMapCacheRenderWorld = renderWorld;",
        ),
        "OpenGL map transition invalidates cache, aliases, and moment readiness",
    )

    projected_scratch = braced_body(
        gl,
        "static void RB_ShadowMapSelectProjectedScratchResources(",
        "projected-only scratch selection",
    )
    point_scratch = braced_body(
        gl,
        "static void RB_ShadowMapSelectPointScratchResources(",
        "point-only scratch selection",
    )
    for token in (
        "g_activeProjectedShadowMapCache = NULL;",
        "g_shadowMapDepthImage = g_shadowMapScratchDepthImage;",
        "g_shadowMapRenderTexture = g_shadowMapScratchRenderTexture;",
    ):
        require(projected_scratch, token, "projected-only scratch selection")
    for forbidden in ("g_activePointShadowMapCache", "g_pointShadowMap"):
        if forbidden in projected_scratch:
            raise AssertionError(
                f"Projected scratch selection invalidates point provenance: {forbidden}"
            )
    for token in (
        "g_activePointShadowMapCache = NULL;",
        "g_pointShadowMapColorImage = g_pointShadowMapScratchColorImages[tier];",
        "g_pointShadowMapDepthImage = g_pointShadowMapScratchDepthImages[tier];",
        "g_pointShadowMapRenderTexture = g_pointShadowMapScratchRenderTextures[tier];",
    ):
        require(point_scratch, token, "point-only scratch selection")
    for forbidden in ("g_activeProjectedShadowMapCache", "g_shadowMapDepthImage"):
        if forbidden in point_scratch:
            raise AssertionError(
                f"Point scratch selection invalidates projected provenance: {forbidden}"
            )
    direct_schedule = braced_body(
        gl,
        "static shadowMapSchedule_t RB_ShadowMapSchedulePass(",
        "type-specific direct scratch selection",
    )
    require_order(
        direct_schedule,
        (
            "if ( pointLight )",
            "RB_ShadowMapSelectPointScratchResources( RB_ShadowMapPointSizeForLight( vLight ) );",
            "else",
            "RB_ShadowMapSelectProjectedScratchResources();",
            "schedule.cacheable =",
        ),
        "point and projected scratch aliases are selected independently",
    )

    point_storage = braced_body(
        gl,
        "static bool RB_ShadowMapPointCacheEntryStorageValid(",
        "point-cube physical storage validation",
    )
    # A cube is depth only unless something samples its packed colour, so the
    # colour image's identity is checked where it exists and its presence has
    # to match what the receivers need.
    require_order(
        braced_body(
            gl,
            "static bool RB_ShadowMapPointCacheEntryColorValid(",
            "point-cube colour storage validation",
        ),
        (
            "entry->colorImage != NULL",
            "entry->colorStorageGeneration != 0",
            "entry->colorImage->GetStorageGeneration()",
            "entry->colorImage->IsLoaded()",
            "!entry->colorImage->IsDefaulted()",
            "entry->colorImage->GetDeviceHandle() != 0",
            "entry->colorImage->GetOpts().textureType == TT_CUBIC",
            "entry->colorImage->GetOpts().format",
            "entry->highPrecision ? FMT_RGBA16F : FMT_RGBA8",
        ),
        "point-cube colour identity is generation/type/format exact",
    )
    require_order(
        point_storage,
        (
            "entry->depthImage != NULL",
            "entry->renderTexture != NULL",
            "( entry->colorImage != NULL ) == RB_PointShadowMapColorCubeNeeded()",
            "entry->colorImage == NULL",
            "RB_ShadowMapPointCacheEntryColorValid( entry )",
            "( entry->renderTexture->GetNumColorImages() > 0 )",
            "== ( entry->colorImage != NULL )",
            "entry->depthStorageGeneration != 0",
            "entry->depthImage->GetStorageGeneration()",
            "entry->depthImage->IsLoaded()",
            "!entry->depthImage->IsDefaulted()",
            "entry->depthImage->GetDeviceHandle() != 0",
            "entry->depthImage->GetOpts().textureType == TT_CUBIC",
            "entry->depthImage->GetOpts().format == FMT_DEPTH",
            "entry->renderTexture->GetWidth() == entry->size",
            "entry->renderTexture->GetHeight() == entry->size",
        ),
        "point-cube storage identity is generation/type/format/dimension exact",
    )
    for field in ("lightOrigin[3];", "farDistance;"):
        require(gl, field, "point-cube render-time projection provenance")
    point_active = braced_body(
        gl,
        "static bool RB_ShadowMapActivePointCacheContentReady(",
        "active point-cube provenance validation",
    )
    require_order(
        point_active,
        (
            "entry->farDistance > 0.0f",
            "entry->lightOrigin[0]",
            "entry->colorStorageGeneration == 0",
            "entry->depthStorageGeneration == 0",
            "entry->colorImage->GetStorageGeneration()",
            "entry->depthImage->GetStorageGeneration()",
        ),
        "active point cubes require published projection and storage provenance",
    )
    point_projection = braced_body(
        gl,
        "static bool RB_ShadowMapPointCacheEntryProjectionMatches(",
        "point-cube render-time projection identity",
    )
    require_order(
        point_projection,
        (
            "entry->farDistance == R_ShadowMapPointFarDistance( vLight )",
            "entry->lightOrigin[0] == vLight->globalLightOrigin[0]",
            "entry->lightOrigin[1] == vLight->globalLightOrigin[1]",
            "entry->lightOrigin[2] == vLight->globalLightOrigin[2]",
        ),
        "compatible point history cannot cross light-origin or far-plane changes",
    )
    point_history = braced_body(
        gl,
        "static pointShadowMapCacheEntry_t *RB_ShadowMapNewestCompatiblePointEntry(",
        "point-cube admission history compatibility",
    )
    require_order(
        point_history,
        (
            "requiredSize = RB_ShadowMapPointSizeForLight( vLight )",
            "requiredHighPrecision = RB_PointShadowMapHighPrecisionEnabled()",
            "requiredDepthCompare = RB_PointShadowMapDepthCompareEnabled()",
            "RB_ShadowMapPointCacheEntryStorageValid( entry )",
            "entry->size == requiredSize",
            "entry->highPrecision == requiredHighPrecision",
            "entry->depthCompare == requiredDepthCompare",
            "RB_ShadowMapPointCacheEntryProjectionMatches( entry, vLight )",
            "entry->lastUpdatedFrame > newest->lastUpdatedFrame",
            "newest = entry;",
            "return newest;",
        ),
        "point-cube history selects the newest projection-compatible allocation",
    )
    projected_storage = braced_body(
        gl,
        "static bool RB_ShadowMapProjectedCacheEntryStorageValid(",
        "projected-atlas physical storage validation",
    )
    require_order(
        projected_storage,
        (
            "entry->atlasStorageGeneration != 0",
            "g_shadowMapAtlasDepthImage != NULL",
            "g_shadowMapAtlasRenderTexture != NULL",
            "g_shadowMapAtlasDepthImage->GetStorageGeneration()",
            "entry->atlasStorageGeneration",
            "g_shadowMapAtlasDepthImage->IsLoaded()",
            "!g_shadowMapAtlasDepthImage->IsDefaulted()",
            "g_shadowMapAtlasDepthImage->GetDeviceHandle() != 0",
            "g_shadowMapAtlasDepthImage->GetOpts().textureType == TT_2D",
            "g_shadowMapAtlasDepthImage->GetOpts().format == FMT_DEPTH",
            "g_shadowMapAtlasRenderTexture->GetWidth() > 0",
            "g_shadowMapAtlasRenderTexture->GetHeight() > 0",
        ),
        "projected cache entries require the atlas allocation they rendered into",
    )
    for lookup_name in (
        "static projectedShadowMapCacheEntry_t *RB_ShadowMapFindProjectedCacheEntry(",
        "static projectedShadowMapCacheEntry_t *RB_ShadowMapNewestProjectedGlobalEntry( const int lightIndex ) {",
    ):
        require(
            braced_body(gl, lookup_name, "projected cache lookup generation gate"),
            "RB_ShadowMapProjectedCacheEntryStorageValid( entry )",
            "projected cache lookups reject stale atlas allocations",
        )
    direct_cache_completion = braced_body(
        gl,
        "static void RB_ShadowMapCompleteCacheUpdate(",
        "direct projected cache storage publication",
    )
    require_order(
        direct_cache_completion,
        (
            "entry->lastUpdatedFrame = tr.frameCount;",
            "entry->atlasStorageGeneration = g_shadowMapAtlasDepthImage != NULL",
            "g_shadowMapAtlasDepthImage->GetStorageGeneration()",
            "entry->state = g_projectedShadowMapState;",
        ),
        "direct projected cache publication stamps the rendered atlas allocation",
    )
    require_order(
        direct_cache_completion,
        (
            "entry->lightOrigin[0] = vLight->globalLightOrigin[0];",
            "entry->lightOrigin[1] = vLight->globalLightOrigin[1];",
            "entry->lightOrigin[2] = vLight->globalLightOrigin[2];",
            "entry->farDistance = R_ShadowMapPointFarDistance( vLight );",
            "entry->lastUpdatedFrame = tr.frameCount;",
            "entry->colorStorageGeneration = entry->colorImage != NULL",
            "entry->depthStorageGeneration = entry->depthImage != NULL",
        ),
        "direct point-cache publication stamps projection and storage provenance",
    )
    shared_cache_completion = braced_body(
        gl,
        "static void RB_SharedWorldInteractionGLCompleteSealedCacheUpdate(",
        "shared projected cache storage publication",
    )
    require_order(
        shared_cache_completion,
        (
            "entry->lastUpdatedFrame = tr.frameCount;",
            "entry->atlasStorageGeneration = preparedPass.projectedDepthImage != NULL",
            "preparedPass.projectedDepthImage->GetStorageGeneration()",
            "entry->state = pass.projected.state;",
        ),
        "shared projected cache publication stamps the rendered atlas allocation",
    )
    require_order(
        shared_cache_completion,
        (
            "entry->lightOrigin[0] = pass.point.lightOrigin[0];",
            "entry->lightOrigin[1] = pass.point.lightOrigin[1];",
            "entry->lightOrigin[2] = pass.point.lightOrigin[2];",
            "entry->farDistance = pass.point.farDistance;",
            "entry->lastUpdatedFrame = tr.frameCount;",
            "entry->colorStorageGeneration = entry->colorImage != NULL",
            "entry->depthStorageGeneration = entry->depthImage != NULL",
        ),
        "shared point-cache publication stamps sealed projection and storage provenance",
    )
    shared_projected_match = braced_body(
        gl,
        "static bool RB_SharedWorldInteractionGLProjectedEntryMatches(",
        "shared projected cache generation revalidation",
    )
    require_order(
        shared_projected_match,
        (
            "entry->atlasStorageGeneration != 0",
            "entry->atlasStorageGeneration",
            "preparedPass.sampleStorageGeneration",
        ),
        "shared projected consumption preserves cache-to-storage provenance",
    )
    shared_point_match = braced_body(
        gl,
        "static bool RB_SharedWorldInteractionGLPointEntryMatches(",
        "shared point-cache projection revalidation",
    )
    require_order(
        shared_point_match,
        (
            "entry->lightOrigin[0] == pass.point.lightOrigin[0]",
            "entry->lightOrigin[1] == pass.point.lightOrigin[1]",
            "entry->lightOrigin[2] == pass.point.lightOrigin[2]",
            "entry->farDistance == pass.point.farDistance",
            "entry->colorStorageGeneration != 0",
            "entry->depthStorageGeneration != 0",
        ),
        "shared point-cache consumption preserves projection and storage provenance",
    )
    point_bindings = braced_body(
        gl,
        "bool RB_ShadowMapTextureBindings(",
        "point-cube bind-time identity export",
    )
    require_order(
        point_bindings,
        (
            "bindings.pointAtlasLightIndex = -1;",
            "bindings.pointAtlasContentFrame = -1;",
            "RB_ShadowMapActivePointCacheContentReady()",
            "bindings.pointAtlasLightIndex = g_activePointShadowMapCache->lightIndex;",
            "bindings.pointAtlasSignature = g_activePointShadowMapCache->signature;",
            "bindings.pointAtlasContentFrame = g_activePointShadowMapCache->lastUpdatedFrame;",
        ),
        "point sampler binding carries exact cache provenance",
    )
    for field in (
        "pointAtlasLightIndex;",
        "pointAtlasSignature;",
        "pointAtlasContentFrame;",
    ):
        require(tr_local, field, "renderer point-cube binding ABI")

    for declaration in (
        "bool RB_ShadowMapProjectedAtlasSlotForLight( const viewLight_t *vLight,",
        "const viewDef_t *viewDef, shadowMapArb2AtlasSlot_t &slot );",
        "bool RB_ShadowMapProjectedAtlasSlotMarkUsed( int lightDefIndex,",
        "int signature, std::uint64_t storageGeneration,",
        "int cellX, int cellY, int cellSpan );",
    ):
        require(arb2_parity_h, declaration, "exact projected-atlas provenance API")
    require(arb2_parity_h, "storageGeneration;", "projected-atlas slot generation ABI")
    projected_slot_export = braced_body(
        gl,
        "bool RB_ShadowMapProjectedAtlasSlotForLight(",
        "exact projected-atlas provenance export",
    )
    require_order(
        projected_slot_export,
        (
            "viewDef->renderWorld == NULL",
            "g_shadowMapCacheRenderWorld != viewDef->renderWorld",
            "g_shadowMapCacheMapFileCRC != viewDef->renderWorld->mapFileCRC",
            "g_shadowMapCacheMapNameHash != RB_ShadowMapMapNameHash( viewDef )",
            "g_shadowMapAtlasDepthImage->IsDefaulted()",
            "g_shadowMapAtlasDepthImage->GetOpts().textureType != TT_2D",
            "g_shadowMapAtlasDepthImage->GetOpts().format != FMT_DEPTH",
            "RB_ShadowMapBuildPassSignatureForView(",
            "SHADOWMAP_PASS_GLOBAL, false",
            "RB_ShadowMapFindProjectedCacheEntry(",
            "lightDefIndex, SHADOWMAP_PASS_GLOBAL, signature",
            "slot.signature = entry->signature;",
            "slot.storageGeneration = entry->atlasStorageGeneration;",
            "slot.lastUpdatedFrame = entry->lastUpdatedFrame;",
            "slot.valid = true;",
        ),
        "projected slot export requires the exact current GLOBAL signature",
    )
    if "RB_ShadowMapNewestProjectedGlobalEntry(" in projected_slot_export:
        raise AssertionError(
            "Projected provenance export must not select a merely newest stale sibling"
        )
    projected_slot_pin = braced_body(
        gl,
        "bool RB_ShadowMapProjectedAtlasSlotMarkUsed(",
        "exact projected-atlas residency pin",
    )
    require_order(
        projected_slot_pin,
        (
            "RB_ShadowMapFindProjectedCacheEntry(",
            "lightDefIndex, SHADOWMAP_PASS_GLOBAL, signature",
            "entry->atlasStorageGeneration != storageGeneration",
            "entry->atlasCellX != cellX",
            "entry->atlasCellY != cellY",
            "entry->atlasCellSpan != cellSpan",
            "return false;",
            "entry->lastUsedFrame = tr.frameCount;",
            "return true;",
        ),
        "projected slot pin revalidates signature, storage generation, and physical cell identity",
    )

    point_cube_export = braced_body(
        gl,
        "bool RB_ShadowMapPointCubeForLight(",
        "exact point-cube provenance export",
    )
    require_order(
        point_cube_export,
        (
            "viewDef->renderWorld == NULL",
            "g_shadowMapCacheRenderWorld != viewDef->renderWorld",
            "g_shadowMapCacheMapFileCRC != viewDef->renderWorld->mapFileCRC",
            "g_shadowMapCacheMapNameHash != RB_ShadowMapMapNameHash( viewDef )",
            "!RB_ShadowMapActivePointCacheContentReady()",
            "RB_ShadowMapBuildPassSignatureForView(",
            "SHADOWMAP_PASS_GLOBAL",
            "entry->lightIndex != cube.lightIndex",
            "entry->signature != signature",
            "cube.lastUpdatedFrame = entry->lastUpdatedFrame;",
            "return true;",
        ),
        "point cube export is scoped to exact world, light, pass, and signature",
    )

    point_cube_mark_used = braced_body(
        gl,
        "void RB_ShadowMapPointCubeMarkUsed(",
        "exact point-cube residency pin",
    )
    require_order(
        point_cube_mark_used,
        (
            "RB_ShadowMapActivePointCacheContentReady()",
            "g_activePointShadowMapCache->lightIndex == lightDefIndex",
            "lastUsedFrame = tr.frameCount;",
        ),
        "only the selected valid point cube can be pinned",
    )

    hybrid_available = braced_body(
        gl,
        "static bool RB_ShadowMapHybridAvailableForPass( const viewLight_t *vLight,\n\t\tconst shadowMapPassKind_t passKind )",
        "direct ARB2 hybrid availability",
    )
    require_order(
        hybrid_available,
        (
            "RB_ShadowMapReceiverMaskForPass( passKind )",
            "vLight->shadowMapIncompleteMapMask",
            "vLight->shadowMapPrelightMapMissingMask",
            "incompleteMapMask & receiverMask",
            "vLight->shadowMapPrelightMapMissingMask & receiverMask",
            "vLight->shadowMapHybridIncompleteMask & receiverMask",
            "vLight->globalShadowMapStencilSupplements != NULL",
            "passKind == SHADOWMAP_PASS_GLOBAL",
            "vLight->localShadowMapStencilSupplements != NULL",
        ),
        "direct hybrid accepts only exact ordinary supplement ownership",
    )
    hybrid_stencil = braced_body(
        gl,
        "static bool RB_ShadowMapPrepareMappedReceiverStencil(",
        "direct ARB2 mapped supplement stencil",
    )
    require_order(
        hybrid_stencil,
        (
            "if ( !hybrid )",
            "glStencilFunc( GL_ALWAYS, 128, 255 );",
            "vLight->globalShadowMapStencilSupplements",
            "passKind == SHADOWMAP_PASS_GLOBAL",
            "vLight->localShadowMapStencilSupplements",
            "globalSupplements == NULL && localSupplements == NULL",
            "glScissor(",
            "glClear( GL_STENCIL_BUFFER_BIT );",
            "VPROG_STENCIL_SHADOW",
            "RB_StencilShadowPass( globalSupplements );",
            "RB_StencilShadowPass( localSupplements );",
            "glStencilFunc( GL_GEQUAL, 128, 255 );",
        ),
        "direct hybrid clears and stamps only the missing caster supplements",
    )
    direct_shadow_pass = braced_body(
        gl,
        "static void RB_ShadowMapRunPass(",
        "direct ARB2 incomplete-map failover",
    )
    map_or_hybrid = braced_body(
        gl,
        "static bool RB_ShadowMapMapOrHybridAvailableForPass(\n\t\tconst viewLight_t *vLight",
        "shared direct/estimator completeness predicate",
    )
    require_order(
        map_or_hybrid,
        (
            "RB_ShadowMapReceiverMaskForPass( passKind )",
            "vLight->shadowMapIncompleteMapMask",
            "vLight->shadowMapPrelightMapMissingMask",
            "if ( !mapIncomplete )",
            "RB_ShadowMapHybridAvailableForPass(",
            "*hybridOut = hybrid;",
            "return hybrid;",
        ),
        "complete maps or exact hybrids share one fail-closed predicate",
    )
    require_order(
        direct_shadow_pass,
        (
            "RB_ShadowMapMapOrHybridAvailableForPass(",
            "vLight, passKind, &hybrid",
            "passKind == SHADOWMAP_PASS_GLOBAL",
            "g_shadowMapGlobalPassHybrid = hybrid;",
            "if ( !mapOrHybridAvailable )",
            "RB_ShadowMapMarkStencilFallbackSticky( vLight );",
            "if ( !deferReceiverDraw )",
            "RB_ShadowMapSchedulePass(",
        ),
        "incomplete direct maps fail closed before scheduling unless hybrid-complete",
    )
    if direct_shadow_pass.count("RB_ShadowMapPrepareMappedReceiverStencil(") != 2:
        raise AssertionError(
            "Direct ARB2 must stamp hybrid supplements on both cache reuse and fresh map paths"
        )
    reuse_path = braced_body(
        direct_shadow_pass,
        "if ( schedule.action == SHADOWMAP_SCHEDULE_REUSE )",
        "direct ARB2 cache-reuse mask failover",
    )
    require_order(
        reuse_path,
        (
            "RB_ShadowMapPrepareMappedReceiverStencil(",
            "const bool maskOk = receiverStencilReady",
            "if ( maskOk )",
            "RB_ShadowMapMarkStencilFallbackSticky( vLight );",
            "RB_ShadowMapStencilFallback(",
        ),
        "hybrid cache reuse falls back to full stencil if the mapped mask fails",
    )
    fresh_mask_start = direct_shadow_pass.find("bool maskOk = false;")
    if fresh_mask_start < 0:
        raise AssertionError("Missing fresh direct ARB2 receiver-mask result")
    require_order(
        direct_shadow_pass[fresh_mask_start:],
        (
            "RB_ShadowMapPrepareMappedReceiverStencil(",
            "maskOk = receiverStencilReady",
            "const bool mapped =",
            "if ( mapped )",
            "RB_ShadowMapMarkStencilFallbackSticky( vLight );",
            "RB_ShadowMapStencilFallback(",
        ),
        "fresh hybrid map mask failure falls back to full stencil",
    )
    direct_entry = braced_body(
        gl,
        "void RB_ARB2_DrawInteractions( void )",
        "direct ARB2 translucent hybrid handoff",
    )
    require_order(
        direct_entry,
        (
            "g_shadowMapGlobalPassHybrid = false;",
            "RB_ShadowMapRunPass( vLight, SHADOWMAP_PASS_GLOBAL",
            "g_shadowMapGlobalPassMapped != SHADOWMAP_GLOBAL_MAPPED_NONE",
            "RB_ShadowMapPrepareMappedReceiverStencil( vLight",
            "SHADOWMAP_PASS_GLOBAL",
            "g_shadowMapGlobalPassHybrid",
            "const bool translucentMaskOk = receiverStencilReady",
            "if ( translucentMaskOk )",
            "else",
            "RB_ShadowMapMarkStencilFallbackSticky( vLight );",
            "RB_ShadowMapStencilFallback( vLight",
        ),
        "translucent mapped receivers restamp hybrid supplements and fail closed",
    )

    require(
        modern_h,
        "unsigned int\t\tarb2CacheKeyHitMask;",
        "modern descriptor canonical cache-key provenance",
    )
    modern_single_resource = braced_body(
        modern,
        "static bool R_ModernShadowPlanner_Arb2SingleResourceComplete(",
        "modern single-resource ownership fail-closed gate",
    )
    require_order(
        modern_single_resource,
        (
            "vLight->localInteractions != NULL",
            "activeReceiverMask |= SHADOWMAP_RECEIVER_MASK_LOCAL;",
            "vLight->globalInteractions != NULL",
            "vLight->translucentInteractions != NULL",
            "activeReceiverMask |= SHADOWMAP_RECEIVER_MASK_GLOBAL;",
            "vLight->shadowMapIncompleteMapMask",
            "vLight->shadowMapHybridIncompleteMask",
            "vLight->shadowMapPrelightMapMissingMask",
            "incompleteMapMask & activeReceiverMask",
            "vLight->localShadowMapCasters != NULL",
            "vLight->localShadowMapDynamicCasters != NULL",
            "vLight->localTranslucentShadowMapCasters != NULL",
            "vLight->globalShadowMapStencilSupplements != NULL",
            "vLight->localShadowMapStencilSupplements != NULL",
            "return activeReceiverMask != 0;",
        ),
        "modern projected and point resources cannot collapse receiver ownership or stencil supplements",
    )

    modern_point_resource = braced_body(
        modern,
        "static void R_ModernShadowPlanner_ResolveArb2AtlasSlot(",
        "modern exact point-cube planner resolution",
    )
    require_order(
        modern_point_resource,
        (
            "descriptor.arb2AtlasSlotReady = false;",
            "descriptor.arb2AtlasSignature = 0;",
            "descriptor.arb2AtlasStorageGeneration = 0;",
            "descriptor.arb2PointCubeReady = false;",
            "descriptor.arb2PointCubeSignature = 0;",
            "descriptor.arb2PointCubeContentFrame = -1;",
            "descriptor.arb2CacheKeyHitMask & SHADOWMAP_ARB2_CACHE_PASS_GLOBAL",
            "vLight->shadowMapDynamicCasterCount == 0",
            "R_ModernShadowPlanner_Arb2SingleResourceComplete( vLight )",
            "if ( descriptor.pointLight )",
            "RB_ShadowMapPointCubeForLight( vLight, viewDef, cube )",
            "cube.size != descriptor.resolution",
            "descriptor.arb2PointCubeSignature = cube.signature;",
            "descriptor.arb2PointCubeContentFrame = cube.lastUpdatedFrame;",
            "descriptor.arb2PointCubeReady = true;",
            "RB_ShadowMapProjectedAtlasSlotForLight( vLight, viewDef, slot )",
            "descriptor.arb2AtlasSignature = slot.signature;",
            "descriptor.arb2AtlasStorageGeneration = slot.storageGeneration;",
            "descriptor.arb2AtlasContentFrame = slot.lastUpdatedFrame;",
            "descriptor.arb2AtlasSlotReady = true;",
        ),
        "modern descriptors require exact complete static GLOBAL physical content",
    )
    require(
        modern_h,
        "arb2AtlasStorageGeneration;",
        "modern projected-atlas generation provenance ABI",
    )

    modern_cache_isolation = braced_body(
        modern,
        "static bool R_ModernShadowPlanner_CanIsolateArb2CacheOwnership(",
        "modern physical shadow resource isolation",
    )
    require_order(
        modern_cache_isolation,
        (
            "descriptor.pointLight",
            "descriptor.arb2PointCubeReady",
            "descriptor.arb2AtlasSlotReady",
            "descriptor.modernReceiverSamplingReady && !physicalResourceReady",
        ),
        "cache isolation follows point-cube or projected-atlas provenance",
    )

    vk_backend = read("src/renderer/Vulkan/vk_Backend.cpp")
    vk_projected_slot_stub = braced_body(
        vk_backend,
        "bool RB_ShadowMapProjectedAtlasSlotForLight(",
        "Vulkan fail-closed GL projected-slot provenance stub",
    )
    require_order(
        vk_projected_slot_stub,
        (
            "(void)vLight; (void)viewDef;",
            "memset( &slot, 0, sizeof( slot ) );",
            "return false;",
        ),
        "Vulkan must not advertise the GL projected atlas",
    )
    vk_projected_pin_stub = braced_body(
        vk_backend,
        "bool RB_ShadowMapProjectedAtlasSlotMarkUsed(",
        "Vulkan fail-closed GL projected-slot pin stub",
    )
    require_order(
        vk_projected_pin_stub,
        (
            "(void)lightDefIndex; (void)signature; (void)cellX; (void)cellY;",
            "(void)storageGeneration; (void)cellSpan;",
            "return false;",
        ),
        "Vulkan projected-slot pin cannot validate GL residency",
    )
    vk_point_cube_stub = braced_body(
        vk_backend,
        "bool RB_ShadowMapPointCubeForLight(",
        "Vulkan fail-closed GL point-cube provenance stub",
    )
    require_order(
        vk_point_cube_stub,
        (
            "memset( &cube, 0, sizeof( cube ) );",
            "return false;",
        ),
        "Vulkan must not advertise the GL point cube",
    )
    vk_point_mark_stub = braced_body(
        vk_backend,
        "void RB_ShadowMapPointCubeMarkUsed(",
        "Vulkan no-op GL point-cube residency stub",
    )
    require(vk_point_mark_stub, "(void)lightDefIndex;", "Vulkan point-cube pin is a no-op")

    clustered = read("src/renderer/ModernClusteredLighting.cpp")
    clustered_flags = braced_body(
        clustered,
        "static int R_ModernClusteredLighting_ShadowDescriptorFlags(",
        "clustered shadow physical-resource flag",
    )
    require(
        clustered_flags,
        "shadow.arb2AtlasSlotReady || shadow.arb2PointCubeReady",
        "point cubes and projected atlas cells share the GPU provenance flag",
    )
    clustered_copy = braced_body(
        clustered,
        "static void R_ModernClusteredLighting_CopyPlannerShadowDescriptor(",
        "clustered point-cube freshness handoff",
    )
    require_order(
        clustered_copy,
        (
            "src.pointLight",
            "src.arb2PointCubeContentFrame",
            "src.arb2AtlasContentFrame",
            "src.arb2AtlasSlotReady || src.arb2PointCubeReady",
        ),
        "clustered descriptors carry exact point or projected resource freshness",
    )
    clustered_apply = braced_body(
        clustered,
        "static void R_ModernClusteredLighting_ApplyShadowDescriptor(",
        "clustered per-light physical-resource gate",
    )
    require_order(
        clustered_apply,
        (
            "bool projectedSlotReady = shadow->arb2AtlasSlotReady;",
            "RB_ShadowMapProjectedAtlasSlotMarkUsed(",
            "shadow->lightDefIndex, shadow->arb2AtlasSignature",
            "shadow->arb2AtlasStorageGeneration",
            "shadow->arb2AtlasCellX, shadow->arb2AtlasCellY",
            "shadow->arb2AtlasCellSpan",
            "const bool projectedSlotBlocked",
            "projectedSlotBlocked || pointCubeBlocked",
            "stats.shadowAtlasSlotBlockedLights++;",
        ),
        "projected resource identity is revalidated before modern consumption",
    )
    require_order(
        clustered_apply,
        (
            "const bool projectedSlotBlocked",
            "const bool pointCubeBlocked",
            "!shadow->arb2PointCubeReady",
            "projectedSlotBlocked || pointCubeBlocked",
            "MODERN_SHADOW_FALLBACK_RESOURCE_UNAVAILABLE",
            "RB_ShadowMapPointCubeMarkUsed( shadow->lightDefIndex )",
        ),
        "clustered point lights fail closed without their exact cube",
    )
    clustered_lossless = braced_body(
        clustered,
        "bool R_ModernClusteredLighting_FrameLossless(",
        "clustered frame lossless physical-resource guard",
    )
    require(
        clustered_lossless,
        "rg_clusteredLightingStats.shadowAtlasSlotBlockedLights == 0",
        "slot pin/bind failure blocks visible modern ownership",
    )
    gl_cache_gate = braced_body(
        gl,
        "static bool RB_ShadowMapStaticCacheable(",
        "OpenGL mutable-caster cache gate",
    )
    gl_cache_read_gate = braced_body(
        gl,
        "static bool RB_ShadowMapStaticCacheableReadOnly(",
        "OpenGL mutable-caster read gate",
    )
    for gate in (gl_cache_gate, gl_cache_read_gate):
        require(gate, "vLight->shadowMapStaticCasterCount <= 0", "only opaque static depth is resident")
        if "shadowMapAlphaCasterCount > 0" in gate:
            raise AssertionError("Live cutouts must not disable opaque projected cache composition")
    interaction = read("src/renderer/Interaction.cpp")
    classification = braced_body(interaction, "static bool R_ShadowMapCasterIsDynamic(", "live caster classification")
    require_compact(classification, "if ( R_ShadowMapCutoutCoverageAnimates( shader ) ) { return true; }",
                    "a cutout whose coverage can animate is always live")
    require(interaction, "R_ShadowMapCasterIsDynamic( entityDef, shadowShader )", "cutout chain routing")
    signature_record = require_shared_caster_classification(interaction, "cutout signature exclusion")
    require_order(
        signature_record,
        ("if ( dynamicCaster ) {", "return;", "hash = R_ShadowMapCutoutCoverageSignature( shader, hash );"),
        "cutout signature exclusion",
    )
    stats_reset = braced_body(gl, "static void RB_ShadowMapStatsReset( void )", "shadow frame reset")
    require(stats_reset, "RB_ShadowMapPrepareCacheView( backEnd.viewDef );", "per-view cache scope check")

    modern_cache_owner = braced_body(
        modern_executor,
        "static const viewDef_t *R_ModernGLExecutor_ShadowCacheOwnerView(",
        "modern OpenGL shadow cache owner selection",
    )
    require_order(
        modern_cache_owner,
        (
            "packetFrame.NumScenes() - 1",
            "viewDef->renderWorld == NULL",
            "!viewDef->isSubview",
            "return fallback;",
        ),
        "modern OpenGL root-view cache owner selection",
    )
    modern_prepare = braced_body(
        modern_executor,
        "void R_ModernGLExecutor_PrepareFrame(",
        "modern OpenGL pre-plan cache transition",
    )
    require_order(
        modern_prepare,
        (
            "R_ModernGLExecutor_ShadowCacheOwnerView( packetFrame )",
            "RB_ShadowMapPrepareCacheView( shadowCacheOwnerView )",
            "R_ModernGLExecutor_ResetPassOwnershipTable( \"frame-start\" )",
            "R_ModernShadowPlanner_PrepareFrame( packetFrame, shadowPlanningRequested );",
        ),
        "modern OpenGL cache transition precedes planning",
    )
    require_compact(
        modern_prepare,
        """rg_modernGLShadowTextureBindingsCurrent = shadowCacheOwnerView != NULL
            && !RB_ShadowMapPrepareCacheView( shadowCacheOwnerView );""",
        "modern GL first-frame and map-transition binding freshness assignment",
    )
    modern_shadow_bind_marker = "static bool R_ModernGLExecutor_BindModernShadowTextures("
    modern_shadow_bind_definition = modern_executor.find(
        modern_shadow_bind_marker,
        modern_executor.find(modern_shadow_bind_marker) + len(modern_shadow_bind_marker),
    )
    if modern_shadow_bind_definition < 0:
        raise AssertionError("Missing modern OpenGL shadow binding definition")
    modern_shadow_bindings = braced_body(
        modern_executor[modern_shadow_bind_definition:],
        modern_shadow_bind_marker,
        "modern OpenGL transition-frame binding guard",
    )
    require_order(
        modern_shadow_bindings,
        (
            "RB_ShadowMapTextureBindings( bindings );",
            "R_ModernGLExecutor_PointCubeDescriptorReady( bindings )",
            "if ( !rg_modernGLShadowTextureBindingsCurrent )",
            "bindings.projectedPersistentAtlas.ready = false;",
            "bindings.pointAtlas.ready = false;",
            "bindings.projectedMoments[i].ready = false;",
            "bindings.pointMoments[i].ready = false;",
            "if ( !exactPointCubeReady )",
            "if ( bindings.projectedPersistentAtlasReady )",
        ),
        "modern OpenGL transition frame cannot expose stale atlas resources",
    )
    modern_exact_point_mismatch = braced_body(
        modern_shadow_bindings,
        "if ( !exactPointCubeReady )",
        "modern OpenGL exact point-cube mismatch clear",
    )
    require_order(
        modern_exact_point_mismatch,
        (
            "bindings.pointAtlas.ready = false;",
            "bindings.pointAtlasReady = false;",
            "for ( int i = 0; i < RENDERER_SHADOW_TEXTURE_MOMENT_COUNT; ++i )",
            "bindings.pointMoments[i].ready = false;",
            "bindings.pointMomentsReady = false;",
        ),
        "point cube and moments fail closed together on exact-descriptor mismatch",
    )

    modern_point_descriptor_gate = braced_body(
        modern_executor,
        "static bool R_ModernGLExecutor_PointCubeDescriptorReady(",
        "modern GL exact point-cube descriptor gate",
    )
    require_order(
        modern_point_descriptor_gate,
        (
            "bindings.pointAtlasReady",
            "R_ModernShadowPlanner_DescriptorByIndex(",
            "descriptor->pointLight",
            "descriptor->arb2PointCubeReady",
            "bindings.pointAtlasLightIndex == descriptor->lightDefIndex",
            "bindings.pointAtlasSignature",
            "descriptor->arb2PointCubeSignature",
            "bindings.pointAtlasContentFrame",
            "descriptor->arb2PointCubeContentFrame",
            "bindings.pointAtlas.width == descriptor->resolution",
            "bindings.pointAtlas.height == descriptor->resolution",
            "descriptor->modernReceiverSamplingReady",
            "descriptor->policy == MODERN_SHADOW_POLICY_MAPPED",
            "descriptor->policy == MODERN_SHADOW_POLICY_CACHE_REUSE",
        ),
        "modern GL advertises a point cube only for a consumable exact descriptor",
    )
    modern_single_point_cube = braced_body(
        modern_executor,
        "static bool R_ModernGLExecutor_ModernVisibleShadowReceiversReady(",
        "modern GL single point-cube ownership constraint",
    )
    duplicate_point_descriptor = braced_body(
        modern_single_point_cube,
        "if ( distinctPointLightDefs[i] == descriptor->lightDefIndex )",
        "modern GL duplicate point-light descriptor deduplication",
    )
    require_order(
        duplicate_point_descriptor,
        ("seen = true;", "break;"),
        "duplicate descriptors for one point light share its cube",
    )
    unseen_point_descriptor = braced_body(
        modern_single_point_cube,
        "if ( !seen )",
        "modern GL distinct point-light accounting",
    )
    require_order(
        unseen_point_descriptor,
        (
            "distinctPointLightDefCount < static_cast<int>( sizeof( distinctPointLightDefs ) / sizeof( distinctPointLightDefs[0] ) )",
            "distinctPointLightDefs[distinctPointLightDefCount++] = descriptor->lightDefIndex;",
            "distinctPointLightOverflow = true;",
            "consumablePointLights++;",
        ),
        "only distinct point lights consume the single-cube budget and overflow fails closed",
    )
    if modern_single_point_cube.count("consumablePointLights++") != 1:
        raise AssertionError(
            "Point-cube ownership must count each distinct light exactly once"
        )
    point_cube_overflow = braced_body(
        modern_single_point_cube,
        "if ( consumablePointLights > 1 || distinctPointLightOverflow )",
        "modern GL second-point-light fail-closed gate",
    )
    require_order(
        point_cube_overflow,
        (
            "blockedLights += Max( 1, consumablePointLights - 1 );",
            "stats.modernVisibleShadowPointConstraintLights = consumablePointLights;",
        ),
        "multiple distinct point lights cannot share the one bound samplerCube",
    )
    require_order(
        modern_single_point_cube,
        (
            "if ( consumablePointLights > 1 || distinctPointLightOverflow )",
            "stats.modernVisibleShadowBlockedLights = blockedLights;",
            "if ( blockedLights > 0 )",
            "return false;",
        ),
        "point-cube constraint blocks modern visible ownership",
    )
    require(
        modern_shader,
        "mapType == MODERN_SHADOW_MAP_POINT && ModernClusterShadowFlag(descriptor, MODERN_SHADOW_FLAG_ATLAS_SLOT) && descriptor.freshness.y > 0.5",
        "modern point shader rejects missing or stale cube provenance",
    )

    atlas_grid = braced_body(gl, "static int RB_ShadowMapAtlasGridDim( void )", "physical atlas grid")
    require_order(
        atlas_grid,
        (
            "g_shadowMapAtlasRenderTexture->GetWidth()",
            "g_shadowMapAtlasRenderTexture->GetHeight()",
            "atlasSize / g_shadowMapAtlasCellSize",
            "gridDim > 0",
        ),
        "physical atlas grid bounds",
    )

    def atlas_grid_dim(width: int, height: int, cell: int) -> int:
        if cell <= 0:
            return 0
        raw = min(width, height) // cell
        return min(8, max(1, raw)) if raw > 0 else 0

    atlas_cases = {
        (4096, 2048, 512): 4,
        (4095, 4096, 512): 7,
        (256, 512, 512): 0,
        (8192, 8192, 512): 8,
        (4096, 4096, 0): 0,
    }
    for inputs, expected in atlas_cases.items():
        actual = atlas_grid_dim(*inputs)
        if actual != expected:
            raise AssertionError(
                f"Physical atlas grid case {inputs} produced {actual}, expected {expected}"
            )

    atlas_find = braced_body(
        gl,
        "static bool RB_ShadowMapAtlasFindFreeBlock(",
        "bounded atlas block allocation",
    )

    cache_expire = braced_body(
        gl,
        "static void RB_ShadowMapExpireCaches( void )",
        "live OpenGL cache limit enforcement",
    )
    require_order(
        cache_expire,
        (
            "RB_ShadowMapProjectedCacheSlotLimit()",
            "RB_ShadowMapPointCacheSlotLimit()",
            "RB_ShadowMapProjectedCacheEntryStorageValid(",
            "i >= projectedLimit",
            "g_projectedShadowMapCache[i].valid = false;",
            "RB_ShadowMapPointCacheEntryStorageValid(",
            "i >= pointLimit",
            "g_pointShadowMapCache[i].valid = false;",
        ),
        "live OpenGL cache generation, limit, and residency enforcement",
    )
    cache_estimate_counts = braced_body(
        gl,
        "static void RB_ShadowMapArb2CacheSlotCountsReadOnly(",
        "ARB2 cache-estimate live-storage counts",
    )
    require_order(
        cache_estimate_counts,
        (
            "RB_ShadowMapProjectedCacheEntryStorageValid(",
            "estimate.projectedCacheSlotsUsed++;",
            "RB_ShadowMapPointCacheEntryStorageValid(",
            "estimate.pointCacheSlotsUsed++;",
        ),
        "ARB2 cache estimates exclude generation-stale metadata",
    )
    for stale_flag in (
        "g_projectedShadowMapCache[i].valid",
        "g_pointShadowMapCache[i].valid",
    ):
        if stale_flag in cache_estimate_counts:
            raise AssertionError(
                "ARB2 cache estimates must validate physical storage, not raw cache metadata: "
                + stale_flag
            )
    require_order(
        atlas_find,
        (
            "span <= 0 || span > gridDim",
            "y + span <= gridDim",
            "x + span <= gridDim",
            "occupied[y + by][x + bx]",
        ),
        "bounded atlas block allocation",
    )
    atlas_live_occupancy = braced_body(
        atlas_find,
        "if ( !RB_ShadowMapProjectedCacheEntryStorageValid( &entry ) )",
        "projected-atlas live-storage occupancy gate",
    )
    require(
        atlas_live_occupancy,
        "continue;",
        "stale projected-atlas generation excluded from occupancy",
    )
    require_order(
        atlas_find,
        (
            "RB_ShadowMapProjectedCacheEntryStorageValid( &entry )",
            "occupied[y][x] = true;",
            "occupied[y + by][x + bx]",
        ),
        "only live projected-atlas storage reserves cells before free-block search",
    )

    timed_begin = braced_body(
        gl,
        "static void RB_ShadowMapBeginTimedPhase(",
        "non-nested OpenGL shadow timing begin",
    )
    require_order(
        timed_begin,
        (
            "RB_ShadowMapGpuTimerQueriesAvailable()",
            "R_RendererMetrics_PauseGpuTimer( timerSlot )",
            "RB_ShadowMapBeginGpuTimerQuery(",
            "timedPhase.gpuTimerQuery == NULL && timedPhase.parentGpuTimerPaused",
            "R_RendererMetrics_ResumeGpuTimer(",
        ),
        "non-nested OpenGL shadow timing begin",
    )
    timed_end = braced_body(
        gl,
        "static float RB_ShadowMapEndTimedPhase(",
        "non-nested OpenGL shadow timing end",
    )
    require_order(
        timed_end,
        (
            "RB_ShadowMapEndGpuTimerQuery( timedPhase.gpuTimerQuery );",
            "if ( timedPhase.parentGpuTimerPaused )",
            "R_RendererMetrics_ResumeGpuTimer(",
        ),
        "inner query completion before parent timer resume",
    )


def validate_exact_static_cache_and_admission_contract() -> None:
    header = read("src/renderer/Vulkan/vk_ShadowMap.h")
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    resources_known_good = braced_body(
        shadow_map,
        "bool VK_ShadowMap_ResourcesKnownGood(",
        "Vulkan shadow resource truth",
    )
    require_order(
        resources_known_good,
        (
            "vkShadowProjectedResourcesOkGeneration != tr.videoRestartCount",
            "return false;",
            """pointLight
                && vkShadowPointResourcesOkGeneration
                    != tr.videoRestartCount""",
            "return false;",
        ),
        "generation-gated Vulkan shadow resource truth",
    )
    # The front-end elision gate (R_ShadowMapLightWillUseShadowMaps) may only
    # shed a light's stencil volumes once both class generations prove out, so
    # the two guarded falses must precede the single trailing true.
    if resources_known_good.count("return false;") != 2 or not compact(
        resources_known_good
    ).endswith("return true; }"):
        raise AssertionError(
            "Vulkan resource truth must report generation truth: two guarded falses then true"
        )

    # A per-view admission miss lands after the front end has already elided
    # volumes, so every unresolved receiver must still draw unshadowed. The
    # 2026-07-24 fail-closed shape (dropping the light contribution) is what
    # forced the conservative gate; it must not return.
    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    for unresolved_receiver_fallback in (
        """if ( !localReceiverDrawn && vLight->localInteractions != NULL ) {""",
        """if ( !globalOpaqueReceiverDrawn
            && vLight->globalInteractions != NULL ) {""",
        "translucentUsesUnshadowedFallback",
    ):
        require_compact(
            interactions,
            unresolved_receiver_fallback,
            "unresolved Vulkan receivers draw unshadowed instead of vanishing",
        )

    require_compact(
        header,
        """static const int VK_SHADOW_MAX_POINT_CUBES =
            VK_SHADOW_MAX_LIGHTS * VK_SHADOW_RECEIVER_PASS_COUNT;""",
        "point scratch capacity for every admitted receiver ownership",
    )
    require_compact(
        header,
        "static const int VK_SHADOW_MAX_CACHE_SLOTS = SHADOWMAP_POINT_CACHE_MAX_SLOTS;",
        "static cache records sized for a whole view of point lights",
    )
    for obsolete_gate in (
        "VK_SHADOW_MAX_POINT_LIGHTS",
        "pointLightsUsed",
    ):
        if obsolete_gate in header or obsolete_gate in shadow_map:
            raise AssertionError(
                f"Vulkan point admission must not retain the old arbitrary light gate {obsolete_gate!r}"
            )

    projected_entry = braced_body(
        shadow_map,
        "typedef struct vkProjectedShadowCacheEntry_s",
        "projected static-cache entry",
    )
    require_order(
        projected_entry,
        (
            "bool valid;",
            "bool reserved;",
            "int generation;",
            "const idRenderWorldLocal *renderWorld;",
            "int lightIndex;",
            "vkShadowReceiverPass_t passKind;",
            "int signature;",
            "int tileSize;",
            "int lastUsedFrame;",
            "shadowMapProjectedLightState_t projectedState;",
            "VkImage image;",
            "VkImageLayout layout;",
        ),
        "projected exact resident metadata",
    )
    point_entry = braced_body(
        shadow_map,
        "typedef struct vkPointShadowCacheEntry_s",
        "point static-cache entry",
    )
    require_order(
        point_entry,
        (
            "bool valid;",
            "bool reserved;",
            "int generation;",
            "const idRenderWorldLocal *renderWorld;",
            "int lightIndex;",
            "vkShadowReceiverPass_t passKind;",
            "int signature;",
            "int size;",
            "int lastUsedFrame;",
            "float pointFar;",
            "float lightOrigin[ 3 ];",
            "vkPointShadowCube_t cube;",
        ),
        "point exact resident metadata",
    )

    state = braced_body(
        shadow_map,
        "typedef struct vkShadowMapState_s",
        "Vulkan shadow-map state",
    )
    require_order(
        state,
        (
            "vkPointShadowCube_t pointCubes[ VK_SHADOW_MAX_POINT_CUBES ];",
            "vkProjectedShadowCacheEntry_t projectedCache[ VK_SHADOW_MAX_CACHE_SLOTS ];",
            "vkPointShadowCacheEntry_t pointCache[ VK_SHADOW_MAX_CACHE_SLOTS ];",
            "shadowMapCacheWorlds_t cacheWorlds;",
            "int pointCubesUsed;",
            "int freshUpdates;",
        ),
        "separate scratch, projected-resident, and point-resident storage",
    )

    signature = braced_body(
        shadow_map,
        "static int VK_ShadowMap_BuildPassSignatureForView(",
        "exact shadow-cache signature",
    )
    for token, context in (
        ("viewDef != NULL ? viewDef->renderWorld : NULL", "render-world identity"),
        ("viewDef->renderWorld->mapFileCRC", "map-file identity"),
        ("VK_ShadowMap_MapNameHash( viewDef )", "map-name identity"),
        ("VK_ShadowMap_LightIndex( vLight )", "light identity"),
        ("static_cast<int>( passKind )", "ownership identity"),
        ("static_cast<int>( classification.lightClass )", "light-class identity"),
        ("vLight->shadowMapCasterSignature", "caster-content identity"),
        ("resourceSize", "resource-size identity"),
        ("R_ShadowMapPointFarDistance( vLight )", "point far-envelope identity"),
        ("vLight->lightDef->parms.lightCenter[ i ]", "point center identity"),
        ("vLight->globalLightOrigin[ i ]", "receiver light-origin identity"),
        ("vLight->lightRadius[ i ]", "light-radius identity"),
        ("vLight->lightProject[ planeIndex ][ component ]", "projected-light identity"),
    ):
        require(signature, token, f"exact shadow-cache {context}")

    projected_find = braced_body(
        shadow_map,
        "static int VK_ShadowMap_FindProjectedCacheEntry(",
        "exact projected cache lookup",
    )
    require_order(
        projected_find,
        (
            "entry.valid && !entry.reserved",
            "entry.generation == tr.videoRestartCount",
            "entry.renderWorld == renderWorld",
            "entry.lightIndex == lightIndex",
            "entry.passKind == passKind",
            "entry.signature == signature",
            "entry.tileSize == tileSize",
            "VK_ShadowMap_ProjectedEntryHoldsContent( entry )",
            "entry.lastUsedFrame = backEnd.frameCount;",
            "entry.reserved = true;",
            "return i;",
        ),
        "exact projected cache lookup and hit reservation",
    )
    # A resident tile holds its content in either layout a use leaves it in.
    require_order(
        braced_body(
            shadow_map,
            "static bool VK_ShadowMap_ProjectedEntryHoldsContent(",
            "resident projected tile content layouts",
        ),
        (
            "entry.image != VK_NULL_HANDLE",
            "entry.layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL",
            "entry.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL",
        ),
        "resident projected tile content layouts",
    )
    point_find = braced_body(
        shadow_map,
        "static int VK_ShadowMap_FindPointCacheEntry(",
        "exact point cache lookup",
    )
    require_order(
        point_find,
        (
            "entry.valid && !entry.reserved",
            "entry.generation == tr.videoRestartCount",
            "entry.renderWorld == renderWorld",
            "entry.lightIndex == lightIndex",
            "entry.passKind == passKind",
            "entry.signature == signature",
            "entry.size == size",
            "entry.cube.image != VK_NULL_HANDLE",
            """entry.cube.layout
                == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL""",
            "entry.lastUsedFrame = backEnd.frameCount;",
            "entry.reserved = true;",
            "return i;",
        ),
        "exact point cache lookup and hit reservation",
    )

    lookup_definitions = [
        line.strip().split("(", 1)[0].split()[-1]
        for line in shadow_map.splitlines()
        if line.startswith("static int VK_ShadowMap_Find") and "Cache" in line
    ]
    if lookup_definitions != [
        "VK_ShadowMap_FindProjectedCacheEntry",
        "VK_ShadowMap_FindPointCacheEntry",
    ]:
        raise AssertionError(
            f"Vulkan cache scheduling must expose only exact class lookups; got {lookup_definitions!r}"
        )
    for stale_identifier in (
        "FindAny",
        "FindStale",
        "AllowStale",
        "allowStale",
        "anySignature",
        "staleSignature",
    ):
        if stale_identifier in shadow_map:
            raise AssertionError(
                f"Vulkan cache scheduling must not contain stale/any-signature path {stale_identifier!r}"
            )

    static_gate = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_StaticCacheable(",
        "opaque static-only cache gate",
    )
    require_compact(
        static_gate,
        """const bool haveDynamicCasters = vLight != NULL
            && ( vLight->shadowMapDynamicCasterCount > 0
                || vLight->globalShadowMapDynamicCasters != NULL
                || vLight->localShadowMapDynamicCasters != NULL );""",
        "dynamic caster cache exclusion",
    )
    for exclusion in (
        "dynamicsDefeatCache",
        "vLight->shadowMapCasterCount <= 0",
        "vLight->shadowMapStaticCasterCount <= 0",
        "vLight->shadowMapTranslucentCasterCount > 0",
        "vLight->globalTranslucentShadowMapCasters != NULL",
        "vLight->localTranslucentShadowMapCasters != NULL",
    ):
        require(static_gate, exclusion, f"opaque static-only exclusion {exclusion}")
    # GL parity: view-fitted CSM reuse is an opt-in cvar gate, not a
    # structural exclusion. AllocateProjectedPass restores the resident fit
    # along with the tiles. The exact signature also includes that fit;
    # copying cached depth still has a cost even when its coverage is current.
    require_compact(
        static_gate,
        """if ( !pointLight && cascadeCount > 1
            && !r_shadowMapCacheCSM.GetBool() ) {
            return false;
        }""",
        "projected CSM cache gate",
    )
    require(
        static_gate,
        "r_shadowMapStaticHysteresisFrames.GetInteger()",
        "static-cache dynamic hysteresis",
    )

    projected_limit = braced_body(
        shadow_map,
        "static int VK_ShadowMap_ProjectedCacheSlotLimit(",
        "projected cache-size policy",
    )
    point_limit = braced_body(
        shadow_map,
        "static int VK_ShadowMap_PointCacheSlotLimit(",
        "point cache-size policy",
    )
    require(
        projected_limit,
        "r_shadowMapProjectedCacheSize.GetInteger()",
        "projected cache-size cvar",
    )
    # The point limit is the shared policy both backends size their cube cache
    # with: the slot cvar, bounded by the memory cvar and the record count.
    require_order(
        point_limit,
        (
            "R_ShadowMapPointCacheSlotLimit( VK_ShadowMap_PointSizeValue(),",
            "VK_ShadowMap_DepthBytesPerPixel()",
            "VK_SHADOW_MAX_CACHE_SLOTS",
        ),
        "point cache-size policy",
    )
    shared_point_limit = braced_body(
        read("src/renderer/ShadowMapClassification.cpp"),
        "int R_ShadowMapPointCacheSlotLimit(",
        "shared point cache-size policy",
    )
    require_order(
        shared_point_limit,
        (
            "r_shadowMapPointCacheSize.GetInteger()",
            "r_shadowMapPointCacheMegs.GetInteger()",
        ),
        "shared point cache-size cvars",
    )

    begin_cache_view = braced_body(
        shadow_map,
        "static void VK_ShadowMap_BeginCacheView(",
        "per-view cache invalidation",
    )
    require_order(
        begin_cache_view,
        (
            "renderWorld->mapFileCRC",
            "VK_ShadowMap_MapNameHash( viewDef )",
            "VK_ShadowMap_ProjectedCacheSlotLimit()",
            "VK_ShadowMap_PointCacheSlotLimit()",
            # the setting counted at 60 frames a second, scaled to the display
            # rate: two seconds at the default whatever the frame rate
            "const int residentFrames = R_ShadowMapResidentFrames();",
            # one world's entries and history, not every world's
            "R_ShadowMapCacheWorldEnter( vkShadow.cacheWorlds, renderWorld,",
            "VK_ShadowMap_ForgetCacheWorld( renderWorld );",
            "projected.reserved = false;",
            "i >= projectedLimit",
            "projected.generation != tr.videoRestartCount",
            "backEnd.frameCount - projected.lastUsedFrame",
            "point.reserved = false;",
            "i >= pointLimit",
            "point.generation != tr.videoRestartCount",
            "backEnd.frameCount - point.lastUsedFrame",
        ),
        "map/generation/residency cache invalidation",
    )

    cache_pass_kind = braced_body(
        shadow_map,
        "static vkShadowReceiverPass_t VK_ShadowMap_CachePassKind(",
        "LOCAL/GLOBAL cache canonicalization",
    )
    require_compact(
        cache_pass_kind,
        """R_ShadowMapOwnershipsShareResidentDepth(
                vLight->localShadowMapCasters != NULL,
                vLight->localTranslucentShadowMapCasters != NULL,
                vLight->localShadowMapDynamicCasters != NULL,
                VK_ShadowMap_ComposesLocalCasters( vLight ) )""",
        "canonicalization across every local caster class",
    )
    require_order(
        cache_pass_kind,
        (
            "R_ShadowMapOwnershipsShareResidentDepth(",
            "return VK_SHADOW_RECEIVER_GLOBAL;",
            "return requestedPass;",
        ),
        "safe LOCAL/GLOBAL canonical identity",
    )
    has_local_casters = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_HasLocalCasters(",
        "LOCAL/GLOBAL runtime resource alias",
    )
    require_compact(
        has_local_casters,
        """return vLight->localShadowMapCasters != NULL
            || vLight->localShadowMapDynamicCasters != NULL
            || vLight->localTranslucentShadowMapCasters != NULL;""",
        "runtime alias check across every local caster class",
    )

    # Point cubes are one size, so their cache is a count of slots and the
    # least recently used one gives way.
    require_order(
        braced_body(
            shadow_map,
            "static int VK_ShadowMap_AllocPointCacheEntry(",
            "point cache LRU allocation",
        ),
        (
            "if ( entry.reserved )",
            "continue;",
            "if ( !entry.valid )",
            "selected = i;",
            "entry.lastUsedFrame",
            "vkShadow.pointCache[ selected ].lastUsedFrame",
            "VK_ShadowMap_EnsurePointCacheCube( selected, targetSize )",
            "VK_ShadowMap_ClearPointEntryMetadata(",
            "vkShadow.pointCache[ selected ].reserved = true;",
            "return selected;",
        ),
        "point cache LRU allocation",
    )
    # Projected tiles differ in size, so their cache is bounded by the texels
    # it holds: an idle image of the wanted size is taken as it is, and room
    # for a new one comes from idle images first, then from the least
    # recently used tiles no light on screen is using.
    require_order(
        braced_body(
            shadow_map,
            "static int VK_ShadowMap_OldestEvictableProjectedEntry(",
            "projected cache LRU victim",
        ),
        (
            "if ( entry.reserved ) {",
            "continue;",
            "if ( !entry.valid ) {",
            "continue;",
            "entry.lastUsedFrame >= backEnd.frameCount - 1",
            "continue;",
            "vkShadow.projectedCache[ oldest ].lastUsedFrame",
            "return oldest;",
        ),
        "projected cache LRU victim",
    )
    require_order(
        braced_body(
            shadow_map,
            "static int VK_ShadowMap_AllocProjectedCacheEntry(",
            "projected cache memory-bounded allocation",
        ),
        (
            "const long long budget = R_ShadowMapProjectedCacheTexelBudget();",
            "!R_ShadowMapProjectedCacheAdmits( budget, 0, tileSize )",
            "return -1;",
            "if ( entry.reserved || entry.valid ) {",
            "continue;",
            "entry.blockSize == blockSize",
            "entry.imageTileSize == tileSize",
            "selected = i;",
            "long long resident = VK_ShadowMap_ProjectedCacheTexels();",
            # nothing is released for a block that would not fit even then
            "long long reclaimable = 0;",
            "entry.lastUsedFrame < backEnd.frameCount - 1",
            "reclaimable += VK_ShadowMap_ProjectedEntryTexels( entry );",
            "resident - reclaimable, tileSize ) ) {",
            "return -1;",
            "!R_ShadowMapProjectedCacheAdmits( budget, resident,",
            "i != idle && !entry.valid && !entry.reserved",
            "VK_ShadowMap_ReleaseProjectedCacheImage( entry );",
            "while ( idle < 0 || !R_ShadowMapProjectedCacheAdmits( budget,",
            "VK_ShadowMap_OldestEvictableProjectedEntry( limit );",
            "return -1;",
            "if ( victim.blockSize == blockSize",
            "victim.imageTileSize == tileSize",
            "selected = oldest;",
            "VK_ShadowMap_ReleaseProjectedCacheImage( victim );",
            "selected = idle;",
            "VK_ShadowMap_EnsureProjectedCacheImage( selected, tileSize, blockSize )",
            "VK_ShadowMap_ClearProjectedEntryMetadata(",
            "vkShadow.projectedCache[ selected ].reserved = true;",
            "return selected;",
        ),
        "projected cache memory-bounded allocation",
    )

    schedule = braced_body(
        shadow_map,
        "static vkShadowSchedule_t VK_ShadowMap_SchedulePass(",
        "exact cache and fresh-update admission",
    )
    require_compact(
        schedule,
        """const int incompleteStencilMask =
            vLight->shadowMapIncompleteStencilMask |
            ( vLight->shadowMapPrelightStencilRequiredMask
                & ~vLight->shadowMapPrelightStencilReadyMask );
        const bool mapRequiredForCorrectness =
            !stencilFallbackAvailable ||
            ( incompleteStencilMask & receiverMask ) != 0;""",
        "map-only and stencil-less-target correctness override",
    )
    policy2_position = schedule.find("subviewPolicy >= 2")
    cache_gate_position = schedule.find("schedule.cacheable =")
    lookup_position = schedule.find("if ( schedule.cacheable )")
    policy1_position = schedule.find("subviewPolicy >= 1")
    budget_position = schedule.find("const int updateBudget")
    fresh_position = schedule.find("vkShadow.freshUpdates++;")
    cache_alloc_position = schedule.rfind("if ( schedule.cacheable )")
    if not (
        0 <= policy2_position < cache_gate_position <= lookup_position
        < policy1_position < budget_position < fresh_position < cache_alloc_position
    ):
        raise AssertionError(
            "Subview policy 2, exact lookup, policy 1 fallback, budget, and fresh admission are out of order"
        )
    policy2_block = schedule[policy2_position:cache_gate_position]
    exact_lookup_block = schedule[lookup_position:policy1_position]
    policy1_block = schedule[policy1_position:budget_position]
    budget_block = schedule[budget_position:fresh_position]
    for block, context in (
        (policy2_block, "subview policy 2"),
        (policy1_block, "subview policy 1 miss"),
        (budget_block, "fresh-update budget miss"),
    ):
        require(
            block,
            "schedule.action = VK_SHADOW_SCHEDULE_FALLBACK;",
            context,
        )
        require(block, "return schedule;", context)
        require(
            block,
            "!mapRequiredForCorrectness",
            f"{context} correctness override",
        )
    require(
        exact_lookup_block,
        "VK_ShadowMap_FindPointCacheEntry(",
        "point exact lookup before subview policy 1 fallback",
    )
    require(
        exact_lookup_block,
        "VK_ShadowMap_FindProjectedCacheEntry(",
        "projected exact lookup before subview policy 1 fallback",
    )
    require_order(
        exact_lookup_block,
        (
            "if ( schedule.cacheEntry >= 0 )",
            "schedule.action = VK_SHADOW_SCHEDULE_REUSE;",
            "return schedule;",
        ),
        "exact hit admission before subview/budget fallback",
    )
    if schedule.count("VK_ShadowMap_Find") != 2:
        raise AssertionError("Vulkan scheduling must perform exactly the two exact class lookups")
    if schedule.count("vkShadow.freshUpdates++;") != 1:
        raise AssertionError("A fresh ownership map must consume the update budget exactly once")
    if "VK_ShadowMap_MarkStencilFallbackSticky" in schedule:
        raise AssertionError("Subview/budget cache misses must not become sticky")
    if "VK_SHADOW_SCHEDULE_FALLBACK" in schedule[cache_alloc_position:]:
        raise AssertionError("Optional cache-allocation failure must remain a fresh uncached update")

    prepare = braced_body(
        shadow_map,
        "int VK_ShadowMap_PrepareViewLights(",
        "per-view cache admission",
    )
    require_compact(
        prepare,
        """for ( int correctnessPhase = 0 ; correctnessPhase < 2 ;
                correctnessPhase++ ) {
            const bool requiredPhase = correctnessPhase == 0;""",
        "correctness-required light priority",
    )
    require_compact(
        prepare,
        """const bool passRequiresMap[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
            !stencilFallbackAvailable ||
                ( incompleteStencilMask &
                    SHADOWMAP_RECEIVER_MASK_LOCAL ) != 0,
            !stencilFallbackAvailable ||
                ( incompleteStencilMask &
                    SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0
        };""",
        "per-ownership stencil availability override",
    )
    require_compact(
        prepare,
        """if ( lightHasRequiredMap &&
                    !passRequiresMap[ passIndex ] ) {
                continue;
            }""",
        "mixed required/optional ownership admission",
    )
    require_order(
        prepare,
        (
            "const bool requiredPhase = correctnessPhase == 0;",
            "const bool lightHasRequiredMap =",
            "if ( lightHasRequiredMap != requiredPhase )",
            "if ( vkShadow.numLights >= VK_SHADOW_MAX_LIGHTS )",
        ),
        "correctness-required maps before bounded capacity admission",
    )
    require_order(
        prepare,
        (
            "VK_ShadowMap_AliasPass( entry, receiverPass, VK_SHADOW_RECEIVER_LOCAL );",
            "VK_ShadowMap_SchedulePass(",
            "VK_ShadowMap_AliasPass( entry, receiverPass, VK_SHADOW_RECEIVER_LOCAL );",
            "VK_ShadowMap_SchedulePass(",
        ),
        "ownership aliases before point/projected budget admission",
    )
    point_section_start = prepare.find("if ( classification.pointLight )")
    projected_section_start = prepare.find("// Match RB_ShadowMapTileSizeForLight")
    if not (0 <= point_section_start < projected_section_start):
        raise AssertionError("Could not isolate point/projected admission branches")
    for section, allocate_call, context in (
        (
            prepare[point_section_start:projected_section_start],
            "VK_ShadowMap_AllocatePointPass(",
            "point admission fallback",
        ),
        (
            prepare[projected_section_start:],
            "VK_ShadowMap_AllocateProjectedPass(",
            "projected admission fallback",
        ),
    ):
        fallback_position = section.find("VK_SHADOW_SCHEDULE_FALLBACK")
        allocation_position = section.find(allocate_call, fallback_position)
        if not (0 <= fallback_position < allocation_position):
            raise AssertionError(f"Could not isolate {context}")
        fallback_block = section[fallback_position:allocation_position]
        require(fallback_block, "continue;", context)
        if "VK_ShadowMap_MarkStencilFallbackSticky" in fallback_block:
            raise AssertionError(f"{context} must retain same-frame stencil without becoming sticky")

    resources = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_EnsureResources(",
        "transfer-capable shadow atlas",
    )
    require_compact(
        resources,
        """ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
            | VK_IMAGE_USAGE_SAMPLED_BIT
            | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
            | VK_IMAGE_USAGE_TRANSFER_DST_BIT;""",
        "projected atlas transfer source/destination usage",
    )
    projected_image = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_EnsureProjectedCacheImage(",
        "copied and sampled projected resident image",
    )
    # A resident tile is copied to and from the atlas and read where it lives.
    # Nothing ever renders into it, so it is not an attachment.
    require_compact(
        projected_image,
        """ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT
            | VK_IMAGE_USAGE_TRANSFER_DST_BIT
            | VK_IMAGE_USAGE_SAMPLED_BIT;""",
        "projected resident transfer and sampling usage",
    )
    if "VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT" in projected_image:
        raise AssertionError(
            "Projected resident tiles are never rendered into and must not be attachments"
        )
    require_order(
        projected_image,
        (
            "vmaCreateImage(",
            "ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;",
            "ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;",
            "&entry.sampleView ) != VK_SUCCESS",
            "entry.sampleView = VK_NULL_HANDLE;",
            "entry.imageSerial = ++vkShadow.projectedImageSerial;",
            "entry.layout = VK_IMAGE_LAYOUT_UNDEFINED;",
        ),
        "projected resident view, identity and initial layout tracking",
    )

    # Barriers are built by one helper and may be flushed in batches; a
    # single barrier is a batch of one.
    make_barrier = braced_body(
        shadow_map,
        "static VkImageMemoryBarrier2 VK_ShadowMap_MakeImageBarrier(",
        "shadow cache image barriers",
    )
    require_order(
        make_barrier,
        (
            "barrier.srcStageMask = srcStageMask;",
            "barrier.srcAccessMask = srcAccessMask;",
            "barrier.dstStageMask = dstStageMask;",
            "barrier.dstAccessMask = dstAccessMask;",
            "barrier.oldLayout = oldLayout;",
            "barrier.newLayout = newLayout;",
            "barrier.image = image;",
            "barrier.subresourceRange.aspectMask = VK_ShadowMap_DepthAspectMask();",
            "barrier.subresourceRange.layerCount = layerCount;",
            "return barrier;",
        ),
        "tracked depth-image layout transitions",
    )
    require_order(
        braced_body(shadow_map, "static void VK_ShadowMap_FlushImageBarriers(", "shadow cache barrier batch"),
        (
            "if ( count == 0 ) {",
            "return;",
            "dep.imageMemoryBarrierCount = count;",
            "dep.pImageMemoryBarriers = barriers;",
            "vkCmdPipelineBarrier2( cmd, &dep );",
        ),
        "a batch of tracked depth-image layout transitions is one dependency",
    )
    require_order(
        braced_body(shadow_map, "static void VK_ShadowMap_ImageBarrier(", "single shadow cache barrier"),
        (
            "VK_ShadowMap_MakeImageBarrier(",
            "image, layerCount, oldLayout, newLayout,",
            "srcStageMask, srcAccessMask, dstStageMask, dstAccessMask );",
            "VK_ShadowMap_FlushImageBarriers( cmd, &barrier, 1 );",
        ),
        "a single tracked depth-image layout transition",
    )
    copy_depth = braced_body(
        shadow_map,
        "static void VK_ShadowMap_CopyDepthTile(",
        "projected cache depth copy",
    )
    require_order(
        copy_depth,
        (
            "region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;",
            "region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;",
            "copy.srcImageLayout = srcImage == dstImage ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;",
            "copy.dstImageLayout = srcImage == dstImage ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;",
            "vkCmdCopyImage2( cmd, &copy );",
        ),
        "depth-only projected cache copy",
    )

    render = braced_body(
        shadow_map,
        "bool VK_ShadowMap_RenderAtlas(",
        "cached shadow rendering",
    )
    if render.count("VK_ShadowMap_CopyDepthTile(") != 2:
        raise AssertionError(
            "Projected caching must contain exactly one atlas-to-cache and one cache-to-atlas copy path"
        )
    # Each phase's transitions are gathered into one batch, and every batch
    # is flushed before the copies that depend on it: entries become
    # transfer destinations before the atlas is copied into them, published
    # entries leave the destination layout only after every publish copy,
    # restored entries become transfer sources (with the atlas a destination)
    # before any restore copy, and entries read in place settle after them.
    require_order(
        render,
        (
            "if ( haveCacheUpdates )",
            "VkImageMemoryBarrier2 cacheBarriers[ VK_SHADOW_MAX_CACHE_SLOTS + 1 ];",
            "cacheBarriers[ cacheBarrierCount++ ] = VK_ShadowMap_MakeImageBarrier(",
            "VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL",
            """VK_ShadowMap_AppendProjectedTransition( vkShadow.projectedCache[ pass.cacheEntry ],
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                cacheBarriers, cacheBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );""",
            "VK_ShadowMap_FlushImageBarriers( cmd, cacheBarriers, cacheBarrierCount );",
            "cacheBarrierCount = 0;",
            """VK_ShadowMap_CopyDepthTile( cmd,
                vkShadow.atlasImage,
                pass.tileX, pass.tileY,
                cache.image, 0, 0,
                VK_ShadowMap_ProjectedBlockSize( light ) );""",
            # a light's other pass copies from the entry published for it
            """VK_ShadowMap_AppendProjectedTransition( cache,
                copiedThisView
                    ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                    : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                cacheBarriers, cacheBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );""",
            "VK_ShadowMap_FlushImageBarriers( cmd, cacheBarriers, cacheBarrierCount );",
            "if ( haveCacheHits )",
            "VkImageMemoryBarrier2 hitBarriers[ VK_SHADOW_MAX_CACHE_SLOTS + 1 ];",
            "haveCacheCopies && atlasLayout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL",
            "hitBarriers[ hitBarrierCount++ ] = VK_ShadowMap_MakeImageBarrier(",
            # the hits that are not read where they live are restored first
            "|| pass.residentSet != VK_NULL_HANDLE",
            "continue;",
            """VK_ShadowMap_AppendProjectedTransition( vkShadow.projectedCache[ pass.cacheEntry ],
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                hitBarriers, hitBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );""",
            "VK_ShadowMap_FlushImageBarriers( cmd, hitBarriers, hitBarrierCount );",
            """VK_ShadowMap_CopyDepthTile( cmd,
                cache.image, 0, 0,
                vkShadow.atlasImage,
                pass.tileX, pass.tileY,
                VK_ShadowMap_ProjectedBlockSize( light ) );""",
            # a hit read where it lives moves nothing, and is settled after the copies
            "hitBarrierCount = 0;",
            "|| pass.residentSet == VK_NULL_HANDLE",
            "continue;",
            """VK_ShadowMap_AppendProjectedTransition( vkShadow.projectedCache[ pass.cacheEntry ],
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                hitBarriers, hitBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );""",
            "VK_ShadowMap_FlushImageBarriers( cmd, hitBarriers, hitBarrierCount );",
            "VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL",
            "vkShadow.atlasLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;",
        ),
        "projected resident publish/reuse transfers and final sampled layout",
    )
    # A batch holds the atlas plus one transition per cache slot at most (an
    # entry already in the wanted layout appends nothing), so every append
    # names the arrays' real capacity and none is ever dropped.
    if render.count("VK_ShadowMap_AppendProjectedTransition(") != 4:
        raise AssertionError("Projected cache transitions must all go through the batched append")
    if compact(render).count(compact("Barriers, cacheBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );")) != 2 or \
            compact(render).count(compact("hitBarriers, hitBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );")) != 2:
        raise AssertionError("Every projected cache append must name its batch's real capacity")
    if "VK_ShadowMap_TransitionProjectedEntry(" in shadow_map:
        raise AssertionError("Projected cache entries must not be transitioned outside the batches")
    if compact(render).count(compact("|| !cache->reserved")) != 2:
        raise AssertionError(
            "Projected and point exact hits must both revalidate their per-view reservation"
        )

    ensure_point_scratch = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_EnsurePointCube(",
        "point scratch cube allocation",
    )
    ensure_point_resident = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_EnsurePointCacheCube(",
        "point resident cube allocation",
    )
    require_compact(
        ensure_point_scratch,
        "VK_ShadowMap_CreatePointCube( vkShadow.pointCubes[ index ], wantedSize )",
        "scratch point cube ownership",
    )
    require_compact(
        ensure_point_resident,
        "VK_ShadowMap_CreatePointCube( vkShadow.pointCache[ index ].cube, wantedSize )",
        "identity-resident point cube ownership",
    )

    allocate_point = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_AllocatePointPass(",
        "point resident-hit and scratch allocation",
    )
    require_order(
        allocate_point,
        (
            "if ( schedule.action == VK_SHADOW_SCHEDULE_REUSE )",
            "vkShadow.pointCache[ schedule.cacheEntry ]",
            "cache.cube.sets[ frameSlot ]",
            "pass.cacheHit = true;",
            "light.tileSize = cache.size;",
            "light.pointFar = cache.pointFar;",
            "light.pointLightOrigin[ i ] = cache.lightOrigin[ i ];",
            "if ( schedule.cacheEntry >= 0 )",
            "pass.cacheUpdate = true;",
            "cache.reserved = false;",
            "VK_ShadowMap_ClaimScratchPointCube( pointSize )",
        ),
        "resident point hit state restore before fresh cache/scratch fallback",
    )
    # Moment passes are rendered later in this function (outside a classic
    # commit), so a view that owes them is not a resident-hit view.
    require_compact(
        render,
        """if ( projectedCount == projectedRestingCount && pointFreshCount == 0
            && pointComposeCount == 0
            && ( classicCommit || vkShadow.momentPasses == 0 ) ) {""",
        "resident-hit view (point cubes, projected tiles at rest, no moments owed) without GPU work",
    )
    # That return is only reached with at least one hit, and it still collects
    # the timing spans of earlier views: nothing else reads them, and a long
    # run of such views would let them age out as dropped.
    require_order(
        render,
        (
            "if ( projectedCount + pointFreshCount + pointHitCount == 0 ) {",
            "return false;",
            "if ( projectedCount == projectedRestingCount && pointFreshCount == 0",
            "&& pointComposeCount == 0",
            "&& ( classicCommit || vkShadow.momentPasses == 0 ) ) {",
            "VK_ShadowGpuTiming_BeginView( classicCommit",
            "? vkClassicShadowTransaction.frameSlot",
            ": VK_Exec_ActiveFrameSlot() );",
            "VK_ShadowMap_FinalizeCachePasses( viewDef );",
            "return true;",
            "VkCommandBuffer cmd = classicCommit",
        ),
        "the resident-hit return collects earlier timing spans and records nothing",
    )

    finalize = braced_body(
        shadow_map,
        "static void VK_ShadowMap_FinalizeCachePasses(",
        "post-render cache metadata publication",
    )
    require_order(
        finalize,
        (
            "if ( pass.cacheHit )",
            "vkShadow.pointCache[",
            "pass.cacheEntry ].reserved = false;",
            "vkShadow.projectedCache[",
            "pass.cacheEntry ].reserved = false;",
            "if ( !pass.cacheUpdate )",
            "cache.cube.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL",
            "cache.valid = true;",
            "cache.reserved = false;",
            "cache.generation = tr.videoRestartCount;",
            "cache.renderWorld = viewDef->renderWorld;",
            "cache.signature = pass.cacheSignature;",
            "cache.size = light.tileSize;",
            "cache.pointFar = light.pointFar;",
            "cache.lightOrigin[ originIndex ]",
            # an update rests its tile as a transfer source or shader read-only
            "if ( !VK_ShadowMap_ProjectedEntryHoldsContent( cache ) )",
            "cache.valid = true;",
            "cache.reserved = false;",
            "cache.generation = tr.videoRestartCount;",
            "cache.renderWorld = viewDef->renderWorld;",
            "cache.signature = pass.cacheSignature;",
            "cache.tileSize = light.tileSize;",
            "cache.projectedState = light.projectedState;",
        ),
        "successful point/projected cache metadata publication",
    )
    if shadow_map.count("cache.valid = true;") != finalize.count(
        "cache.valid = true;"
    ):
        raise AssertionError(
            "Resident cache metadata must only become valid inside the final publication step"
        )

    resume_position = render.rfind("const bool resumedMainRendering")
    failure_position = render.find("if ( !resumedMainRendering )", resume_position)
    abandon_position = render.find("VK_ShadowMap_AbandonPreparedLights();", failure_position)
    success_position = render.find("} else {", abandon_position)
    finalize_position = render.find(
        "VK_ShadowMap_FinalizeCachePasses( viewDef );",
        success_position,
    )
    if not (
        0 <= resume_position < failure_position < abandon_position
        < success_position < finalize_position
    ):
        raise AssertionError(
            "Fresh cache metadata must publish only after main rendering resumes successfully"
        )


def validate_packed_shadow_geometry() -> None:
    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    header_gate = braced_body(
        interactions,
        "static bool VK_Inter_PackedShadowHeaderValid(",
        "packed shadow header validation",
    )
    require_order(
        header_gate,
        (
            "const int64_t headerWords = static_cast<int64_t>( numPrimBatches ) * 2;",
            "const int64_t requiredWords = static_cast<int64_t>( tri->numIndexes ) + headerWords;",
            "if ( requiredWords > tri->numAllocedIndices )",
            "if ( noCaps < 0 || withCaps < 0",
            "( noCaps % 3 ) != 0",
            "( withCaps % 3 ) != 0",
            "noCaps > withCaps",
            "withCaps > tri->numIndexes - total",
            "return total == tri->numIndexes;",
        ),
        "packed shadow header validation",
    )

    packed_draw = braced_body(
        interactions,
        "static bool VK_Inter_DrawPackedShadowSurface(",
        "packed shadow surface drawing",
    )
    require_compact(
        packed_draw,
        "indexCount = drawCaps ? totalIndexCount : noCaps;",
        "packed shadow cap selection",
    )
    require_compact(
        packed_draw,
        """skinPackedVertices
            && !VK_Inter_MD5RSkinShadowPosition( *vertexBuffer, sourceVertex, batch,
                tri, range.transformBase, position )""",
        "packed shadow CPU skinning",
    )
    require_order(
        packed_draw,
        (
            "for ( int batchIndex = 0 ; batchIndex < numBatches ; batchIndex++ )",
            "idTempArray<shadowCache_t> verts(",
            "idTempArray<glIndex_t> indexes(",
            "VK_Exec_BindRawShadowGeometry(",
            "bool drewAnything = false;",
            "vkCmdDrawIndexed(",
        ),
        "prevalidated packed shadow upload and draw",
    )

    stencil_pass = braced_body(
        interactions,
        "static bool VK_StencilShadowPass(",
        "stencil shadow volume rendering",
    )
    require_order(
        stencil_pass,
        (
            "const bool packedPrimBatches = R_TriHasPrimBatchMesh( tri );",
            "if ( !packedPrimBatches",
            "VK_Exec_BindShadowGeometry( cmd, interPass.slot, tri )",
            # a mirrored surface's volume winds the other way: its stencil
            # faces swap, for packed and classic volumes alike
            "const bool surfaceMirrored = VK_Exec_SurfaceMirrored( surf );",
            "const VkStencilFaceFlags surfFrontFace = surfaceMirrored ? backSidedFace : frontSidedFace;",
            "const VkStencilFaceFlags surfBackFace = surfaceMirrored ? frontSidedFace : backSidedFace;",
            "if ( packedPrimBatches )",
            """VK_Inter_DrawPackedShadowSurface( surf, packedCapInclusive, external,
                surfFrontFace, surfBackFace, true )""",
            """VK_Inter_DrawPackedShadowSurface( surf, packedCapInclusive, external,
                surfFrontFace, surfBackFace, false )""",
            "interPass.volumeSkipCount++;",
            "continue;",
        ),
        "packed/classic stencil geometry dispatch (r_showShadows colors packed volumes too)",
    )

    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    raw_bind = braced_body(
        executor,
        "bool VK_Exec_BindRawShadowGeometry(",
        "transient packed shadow geometry binding",
    )
    require_order(
        raw_bind,
        (
            "verts == NULL || indexes == NULL || numVerts <= 0 || numIndexes <= 0",
            "VK_Ring_Alloc( vkExec.vertexRings[ slot ], verts,",
            "if ( vertexOffset < 0 )",
            "VK_Ring_Alloc( vkExec.indexRings[ slot ], indexes,",
            "if ( indexOffset < 0 )",
            "vkCmdBindVertexBuffers(",
            "vkCmdBindIndexBuffer(",
        ),
        "transient packed shadow geometry binding",
    )


def validate_fail_closed_target_and_stencil_behavior() -> None:
    render_init = read("src/renderer/RenderSystem_init.cpp")
    gl_backend = read("src/renderer/draw_arb2.cpp")
    require(
        render_init,
        'idCVar r_vkShadowFallbackTest( "r_vkShadowFallbackTest", "0"',
        "default-off Vulkan shadow fallback injection",
    )
    require(
        read("src/renderer/RendererBootstrap.cpp"),
        '{ "r_vkShadowFallbackTest", &r_vkShadowFallbackTest, 0 }',
        "default-safety Vulkan shadow fallback injection",
    )
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    target_has_stencil = braced_body(
        executor,
        "bool VK_Exec_ActiveTargetHasStencil(",
        "active render-target stencil query",
    )
    require_compact(
        target_has_stencil,
        """return vkExec.frameOpen
            && vkExec.activeDepthAttachmentView != VK_NULL_HANDLE
            && vkExec.activePipelineTarget.stencilFormat != VK_FORMAT_UNDEFINED;""",
        "active render-target stencil query",
    )

    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    require(
        interactions,
        "!r_vkShadowFallbackTest.GetBool()",
        "forced missing-stencil fallback coverage",
    )
    draw_lights = braced_body(
        interactions,
        "void VK_Interactions_DrawLights(",
        "Vulkan light interactions",
    )
    require_order(
        draw_lights,
        (
            "const bool activeTargetHasStencil = VK_Exec_ActiveTargetHasStencil();",
            """interPass.pipelineStencilShadow = activeTargetHasStencil
                ? VK_Exec_StencilShadowPipeline() : VK_NULL_HANDLE;""",
            """const int incompleteMapMask =
                vLight->shadowMapIncompleteMapMask
                | vLight->shadowMapPrelightMapMissingMask;""",
            """const int incompleteStencilMask =
                vLight->shadowMapIncompleteStencilMask
                | ( vLight->shadowMapPrelightStencilRequiredMask
                    & ~vLight->shadowMapPrelightStencilReadyMask );""",
            "const bool localReceiverNeedsFallback =",
            "const bool globalOpaqueReceiverNeedsFallback =",
            "const bool translucentReceiverNeedsFallback =",
            "const bool globalReceiverNeedsFallback =",
            "const bool missingRequiredShadow =",
            "const bool localStencilOwnershipComplete =",
            "const bool globalStencilOwnershipComplete =",
            "const bool localEmptyFallback =",
            "const bool globalEmptyFallback =",
            "const bool localStencilFallback =",
            "const bool globalStencilFallback =",
            "const bool anyStencilFallback =",
            "if ( missingRequiredShadow && unresolvedBeforeSubmit )",
            "if ( anyStencilFallback )",
            """const drawSurf_t *localGlobalVolumes =
                    localMapNeedsSupplement
                        ? vLight->globalShadowMapStencilSupplements
                        : vLight->globalShadows;""",
            "VK_StencilShadowPass( localGlobalVolumes );",
            "VK_DrawInteractionChain( vLight->localInteractions );",
            """const drawSurf_t *globalGlobalVolumes =
                    ( globalOpaqueMapNeedsSupplement ||
                        translucentMapNeedsSupplement )
                        ? vLight->globalShadowMapStencilSupplements
                        : vLight->globalShadows;""",
            """const drawSurf_t *globalLocalVolumes =
                    ( globalOpaqueMapNeedsSupplement ||
                        translucentMapNeedsSupplement )
                        ? vLight->localShadowMapStencilSupplements
                        : vLight->localShadows;""",
            "VK_StencilShadowPass( globalGlobalVolumes );",
            "VK_StencilShadowPass( globalLocalVolumes );",
            "VK_DrawInteractionChain( vLight->globalInteractions );",
            "if ( !localReceiverDrawn && vLight->localInteractions != NULL )",
            "if ( !globalOpaqueReceiverDrawn && vLight->globalInteractions != NULL )",
            "const bool translucentUsesStencilFallback =",
            "const bool translucentUsesEmptyFallback =",
            "const bool translucentUsesUnshadowedFallback =",
            "const bool drawTranslucentReceiver =",
            "if ( drawTranslucentReceiver )",
            # translucent receivers are not in the depth buffer: they never
            # take the opaque chains' light depth-bounds test
            "VK_DrawInteractionChain( vLight->translucentInteractions, false, false );",
        ),
        "fail-closed receiver and stencil fallback gates",
    )
    if compact(interactions).count(compact("VK_DrawInteractionChain( vLight->translucentInteractions, false, false );")) != 2             or "VK_DrawInteractionChain( vLight->translucentInteractions );" in interactions:
        raise AssertionError("Every translucent receiver chain must be drawn as a non-opaque chain")
    require_compact(
        braced_body(interactions, "static void VK_DrawInteractionChain(", "interaction chain walk"),
        "if ( opaqueChain && vkCtx.depthBoundsSupported",
        "only opaque chains may use the light depth bounds",
    )
    for forbidden in ("requiredStencilMask", "stencilShadowLight"):
        if forbidden in draw_lights:
            raise AssertionError(
                f"Vulkan fallback must remain per receiver ownership, not whole-light state: {forbidden}"
            )
    for snippet, label in (
        (
            """const bool stencilResourcesReady =
                activeTargetHasStencil &&
				interPass.pipelineStencilShadow != VK_NULL_HANDLE &&
				!r_vkShadowFallbackTest.GetBool();""",
            "stencil target and pipeline readiness",
        ),
        (
            """const bool localEmptyFallback =
                localReceiverNeedsFallback &&
                localStencilOwnershipComplete &&
                vLight->globalShadows == NULL;""",
            "LOCAL complete-empty fallback",
        ),
        (
            """const bool globalEmptyFallback =
                globalReceiverNeedsFallback &&
                globalStencilOwnershipComplete &&
                vLight->globalShadows == NULL &&
                vLight->localShadows == NULL;""",
            "GLOBAL complete-empty fallback",
        ),
        # #258: a receiver whose map never came still draws the volumes it
        # has when its stencil ownership is incomplete only because some
        # casters are map-only; drawing the light unshadowed was worse. A map
        # supplement is not a full fallback and keeps its own completeness.
        (
            """const bool localPartialStencil =
                localReceiverNeedsFallback &&
                !localStencilOwnershipComplete &&
                vLight->globalShadows != NULL;""",
            "LOCAL partial stencil fallback",
        ),
        (
            """const bool globalPartialStencil =
                globalReceiverNeedsFallback &&
                !globalOpaqueMapNeedsSupplement &&
                !translucentMapNeedsSupplement &&
                !globalStencilOwnershipComplete &&
                ( vLight->globalShadows != NULL || vLight->localShadows != NULL );""",
            "GLOBAL partial stencil fallback",
        ),
        (
            """const bool localStencilFallback =
                localReceiverNeedsStencil &&
                !localEmptyFallback &&
                ( localStencilOwnershipComplete || localPartialStencil ) &&
                stencilResourcesReady;""",
            "LOCAL nonempty stencil fallback",
        ),
        (
            """const bool globalStencilFallback =
                globalReceiverNeedsStencil &&
                !globalEmptyFallback &&
                ( globalStencilOwnershipComplete || globalPartialStencil ) &&
                stencilResourcesReady;""",
            "GLOBAL nonempty stencil fallback",
        ),
        (
            """globalStencilPassComplete =
                globalVolumePassComplete &&
                localVolumePassComplete;""",
            "GLOBAL two-pass runtime completion",
        ),
        (
            """const bool runtimeMissingRequiredShadow =
                ( localStencilFallback &&
                    !localReceiverDrewWithStencil )
                || ( globalStencilFallback &&
                    !globalStencilPassComplete );""",
            "late stencil submission degradation gate",
        ),
    ):
        require_compact(draw_lights, snippet, label)
    require(
        draw_lights,
        "stencil shadow volume submission incomplete; affected light receivers fall back unshadowed",
        "late stencil submission diagnostic",
    )
    # The hybrid ray-traced path (RT-03) draws each chain once and leaves the
    # light before any map or stencil ownership; the per-ownership fallback
    # cardinality is that of the walk after it.
    rt_start = draw_lights.find("if ( interPass.rtShadowsActive ) {")
    ownership_start = draw_lights.find("// Phase F2a/F2b ownership parity")
    if rt_start < 0 or ownership_start < rt_start:
        raise AssertionError("The ray-traced receiver path must precede the map/stencil ownership walk")
    rt_path = draw_lights[rt_start:ownership_start]
    ownership_walk = draw_lights[ownership_start:]
    require_order(
        rt_path,
        (
            "VK_DrawInteractionChain( vLight->localInteractions );",
            "VK_DrawInteractionChain( vLight->globalInteractions );",
            "VK_DrawInteractionChain( vLight->translucentInteractions, false, false );",
            "continue;",
        ),
        "ray-traced receivers draw each chain once and skip the ownership walk",
    )
    expected_draw_counts = {
        "VK_DrawInteractionChain( vLight->localInteractions );": (4, 1),
        "VK_DrawInteractionChain( vLight->globalInteractions );": (4, 1),
        "VK_DrawInteractionChain( vLight->translucentInteractions, false, false );": (1, 1),
    }
    for call, (expected_count, expected_rt_count) in expected_draw_counts.items():
        actual_count = ownership_walk.count(call)
        if actual_count != expected_count:
            raise AssertionError(
                f"Per-ownership fallback draw cardinality changed for {call!r}: "
                f"{actual_count} != {expected_count}"
            )
        actual_rt_count = rt_path.count(call)
        if actual_rt_count != expected_rt_count:
            raise AssertionError(
                f"Ray-traced receiver draw cardinality changed for {call!r}: "
                f"{actual_rt_count} != {expected_rt_count}"
            )
    require_compact(
        draw_lights,
        """const bool translucentReceiverNeedsShadow = shadowingEnabled
            && vLight->translucentInteractions != NULL
            && ( hasGlobalCasters || hasLocalCasters
                || ( incompleteMapMask
                    & SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0 )
            && ( globalShadowState != NULL
                ? r_shadowMapTranslucentReceivers.GetBool()
                : r_stencilTranslucentShadows.GetBool() );""",
        "GLOBAL-owned translucent fallback selection",
    )
    require(
        draw_lights,
        "required shadow resource unavailable; affected light receivers fall back unshadowed",
        "unshadowed shadow-degradation diagnostic",
    )

    shared = read("src/renderer/tr_local.h")
    for token in (
        "SHADOWMAP_RECEIVER_MASK_LOCAL = 1 << 0",
        "SHADOWMAP_RECEIVER_MASK_GLOBAL = 1 << 1",
        "shadowMapIncompleteMapMask",
        "shadowMapIncompleteStencilMask",
        "shadowMapHybridIncompleteMask",
        "globalShadowMapStencilSupplements",
        "localShadowMapStencilSupplements",
        "shadowMapPrelightMapMissingMask",
        "shadowMapPrelightStencilRequiredMask",
        "shadowMapPrelightStencilReadyMask",
    ):
        require(shared, token, "shared ownership-completeness state")

    interaction_header = read("src/renderer/Interaction.h")
    require_order(
        interaction_header,
        (
            "bool shadowStencilEligible;",
            "bool shadowStencilUsesPrelight;",
        ),
        "cached stencil-fallback provenance",
    )

    frontend = read("src/renderer/Interaction.cpp")
    interaction_domain = read("src/renderer/ClassicInteractionDomain.cpp")
    require_compact(
        frontend,
        """hash = R_ShadowMapHashInt( hash, entityDef->lastModifiedFrameNum );
        hash = R_ShadowMapHashInt( hash, entityDef->dynamicModelFrameCount );""",
        "settled dynamic-model caster signature revision",
    )
    moments_support = braced_body(
        frontend,
        "static bool R_TranslucentShadowMapMomentsSupportedForLight(",
        "translucent shadow moment backend gate",
    )
    # Vulkan answers the moment tier from its own capability, never from
    # stale OpenGL state; the GL module keeps its GLSL/draw-buffer gate.
    require_order(
        moments_support,
        (
            'cvarSystem->GetCVarString( "r_actualRenderApi" )',
            'idStr::Icmp( activeRenderApi, "vulkan" ) == 0',
            "#ifdef OPENQ4_RENDERER_VK_MODULE",
            "return VK_ShadowMap_TranslucentMomentsAvailable();",
            "#else",
            "return false;",
            "r_shadowMapTranslucentMoments.GetBool()",
        ),
        "Vulkan translucent-moment tier answered by the Vulkan module",
    )
    require_order(
        frontend,
        (
            "sint->shadowStencilEligible =",
            "sint->shadowStencilUsesPrelight =",
            "bool admittedShadowMapCaster = false;",
            "bool linkedShadowMapCaster = false;",
            """admittedShadowMapCaster =
                allowShadowMapCaster ||
                allowTranslucentShadowMapCaster;""",
            "linkedShadowMapCaster = true;",
            "vLight->shadowMapPrelightStencilRequiredMask |=",
            "vLight->shadowMapPrelightMapMissingMask |=",
            "} else if ( mapMissingCasterNeedsStencil )",
            "vLight->shadowMapIncompleteMapMask |=",
            "vLight->shadowMapIncompleteStencilMask |=",
            "mapMissingNeedsVisibleVolume = true;",
            "R_CullLocalBox(",
            "if ( mapMissingNeedsVisibleVolume )",
            "R_EnsureInteractionShadowCache(",
            "localShadowMapStencilSupplements",
            "globalShadowMapStencilSupplements",
        ),
        "front-end map/stencil ownership completeness",
    )
    require_compact(
        re.sub(r'//[^\n]*', '', frontend),
        """const bool mapMissingCasterNeedsStencil =
            shadowMapCasterPolicyActive &&
            !sint->shadowStencilUsesPrelight &&
            !linkedShadowMapCaster &&
            ( admittedShadowMapCaster ||
                ( sint->shadowStencilEligible &&
                    ( !sint->pointEmitterCasterSkip || shadowTris != NULL ) &&
                    !sint->shadowVolumeBuiltEmpty ) );""",
        "actual-caster map completeness provenance",
    )
    require_compact(
        frontend,
        """const bool forcePointEmitterStencilGeneration =
            pointMapPolicyActive &&
            sint->shadowStencilEligible &&
            R_ShouldSkipPointLightEmitterCaster( shader, tri,
                shadowMapLocalLightOrigin, lightDef->parms.lightRadius );""",
        "point-emitter stencil generation probe",
    )
    require_compact(
        interaction_domain,
        """( geometry.skinningMode != GEOMETRY_SKINNING_NONE
            && geometry.skinningMode != GEOMETRY_SKINNING_CPU )""",
        "CPU-skinned shared interaction geometry admission",
    )
    require_compact(
        frontend,
        """const bool suppressRegeneratedShadowVolume =
            surfaceCanCastStencilShadowVolume && shadowLODAdmitted &&
            ( surfaceCanCastDedicatedShadowMap ||
                surfaceCanCastTranslucentShadowMap ) &&
            !entityNeverMapped &&
            volumeIsRegenerated &&
            !forcePointEmitterStencilGeneration &&
            R_ShadowMapLightWillUseShadowMaps( lightDef );""",
        "point-emitter volume probe before dynamic elision",
    )
    per_surface_volume_gate = braced_body(
        frontend,
        "bool R_ShadowMapsNeedPerSurfaceStencilVolumes(",
        "backend-neutral mapped per-surface stencil-volume policy",
    )
    require_order(
        per_surface_volume_gate,
        (
            "!r_shadows.GetBool()",
            "!r_useShadowMap.GetBool()",
            # a prelight-only light keeps its combined volume: it has no
            # per-surface volumes and no map casters to replace it with
            "lightDef->parms.noShadows || lightDef->parms.noDynamicShadows",
            "return false;",
            "lightDef->parms.pointLight",
            "!r_shadowMapPointLights.GetBool()",
            "return false;",
            "return true;",
        ),
        "backend-neutral mapped per-surface stencil-volume policy",
    )

    require_compact(
        gl_backend,
        """static pointShadowMapCacheEntry_t *RB_ShadowMapAllocPointCacheEntry(
        const bool allowEviction = true, const int wantedSize = 0 )""",
        "GL point shadow cache non-evicting transaction allocator",
    )
    require_compact(
        gl_backend,
        """if ( !allowEviction || oldest == NULL ) {
        return NULL;
    }
    oldest->valid = false;""",
        "GL point shadow cache transaction spill",
    )
    require_compact(
        gl_backend,
        """schedule.pointEntry = RB_ShadowMapAllocPointCacheEntry( false, pass.point.faceSize );""",
        "GL sealed point shadow transaction cache preservation",
    )
    require_compact(
        gl_backend,
        """schedule.projectedEntry = RB_ShadowMapAllocProjectedCacheEntry(
            cellSpan, false );""",
        "GL sealed projected shadow transaction cache preservation",
    )
    # A projected cache miss re-renders into the light's own idle entry and
    # atlas cell. A map that changes cell on each rebuild flips receivers on
    # the comparison threshold, and an entry used this frame must stay put.
    recycle = braced_body(
        gl_backend,
        "static projectedShadowMapCacheEntry_t *RB_ShadowMapRecycleProjectedCacheEntry(",
        "GL projected shadow cache cell reuse",
    )
    require_order(
        recycle,
        (
            "RB_ShadowMapProjectedCacheEntryStorageValid( entry )",
            "entry->lightIndex == lightIndex",
            "entry->passKind == static_cast<int>( passKind )",
            "entry->atlasCellSpan == cellSpan",
            "entry->lastUsedFrame != tr.frameCount",
            "newest->valid = false;",
        ),
        "GL projected shadow cache reuses only the light's own idle entry",
    )
    for recycle_call in (
        """schedule.projectedEntry = RB_ShadowMapRecycleProjectedCacheEntry(
            cacheLightIndex, passKind, cellSpan );
        if ( schedule.projectedEntry == NULL ) {""",
        """schedule.projectedEntry = RB_ShadowMapRecycleProjectedCacheEntry( lightIndex, passKind, RB_ShadowMapAtlasSpanForLight( vLight ) );
            if ( schedule.projectedEntry == NULL ) {""",
    ):
        require_compact(gl_backend, recycle_call, "GL projected shadow miss keeps the light's atlas cell")
    if "r_actualRenderApi" in per_surface_volume_gate:
        raise AssertionError(
            "Mapped per-surface prelight retention must not be Vulkan-only"
        )
    require_compact(
        frontend,
        """sint->shadowStencilUsesPrelight =
            sint->shadowStencilEligible &&
            R_LightHasRealPrelightModel( lightDef->parms ) &&
            model->IsStaticWorldModel() &&
            r_useOptimizedShadows.GetBool() &&
            !R_ShadowMapsNeedPerSurfaceStencilVolumes( lightDef );""",
        "mapped backend-neutral optimized-prelight split",
    )
    render_system = read("src/renderer/RenderSystem.cpp")
    require_order(
        render_system,
        (
            "if ( r_shadows.IsModified()",
            "|| r_useShadowMap.IsModified()",
            "|| r_useOptimizedShadows.IsModified()",
            "|| r_lod_shadows_percent.IsModified()",
            "|| r_shadowMapPointLights.IsModified()",
            "|| r_shadowMapConservativeCasters.IsModified()",
            "r_shadows.ClearModified();",
            "r_useShadowMap.ClearModified();",
            "r_useOptimizedShadows.ClearModified();",
            "r_lod_shadows_percent.ClearModified();",
            "r_shadowMapPointLights.ClearModified();",
            "r_shadowMapConservativeCasters.ClearModified();",
            "primaryWorld->FreeInteractions();",
        ),
        "live shadow representation rebuild",
    )
    require_compact(
        frontend,
        """const bool volumeElidedForShadowMaps =
            shadowTris != NULL &&
            !shadowMapCasterOnly &&
            R_ShadowMapLightWillUseShadowMaps( lightDef );""",
        "caster-only fallback-volume retention",
    )
    require_compact(
        frontend,
        """if ( !shadowMapCasterOnly &&
                r_useShadowCulling.GetBool() &&
                !R_ShouldDisableEntityCullingForLevelshot() &&
                !shadowTris->bounds.IsCleared() )""",
        "caster-only conservative full-light volume culling",
    )
    require_order(
        frontend,
        (
            "const bool linkedFullShadowVolume = R_LinkLightSurf(",
            "!linkedFullShadowVolume )",
            "const bool linkedStencilSupplement = R_LinkLightSurf(",
            "if ( !linkedStencilSupplement )",
            "vLight->shadowMapHybridIncompleteMask |=",
        ),
        "successful full and supplement volume linking",
    )

    prelight_source = read("src/renderer/tr_light.cpp")
    prelight_start = prelight_source.find(
        "static void R_AddOptimizedPrelightShadows("
    )
    prelight_end = prelight_source.find(
        "\n/*\n=================\nR_AddLightSurfaces", prelight_start
    )
    if prelight_start < 0 or prelight_end < 0:
        raise AssertionError(
            "Could not isolate optimized-prelight completeness resolution"
        )
    prelight = prelight_source[prelight_start:prelight_end]
    if "ShadowMapStencilSupplements" in prelight:
        raise AssertionError(
            "Combined optimized prelight volumes must remain full-fallback-only"
        )
    require_order(
        prelight,
        (
            "R_ShadowMapsNeedPerSurfaceStencilVolumes(",
            "return;",
            "idRenderModel *prelightModel = R_ViewLightPrelightModel( vLight );",
        ),
        "mapped Vulkan combined-prelight bypass",
    )
    require_order(
        prelight,
        (
            "vLight->shadowMapPrelightStencilRequiredMask = 0;",
            "vLight->shadowMapPrelightMapMissingMask = 0;",
            "const bool linkedPrelightVolume = R_LinkLightSurf(",
            "vLight->shadowMapIncompleteMapMask |=",
            "if ( linkedPrelightVolume )",
            "vLight->shadowMapPrelightStencilReadyMask |=",
        ),
        "optimized-prelight completeness resolution",
    )

    map_admission = braced_body(
        prelight_source,
        "bool R_ShadowMapLightWillUseShadowMaps(",
        "front-end shadow-map stencil-elision admission",
    )
    # A mapped prelit light casts from per-surface volumes like any other, so
    # it sheds them the same way. What an atlas light cannot count on is its
    # tile: it keeps its volumes unless the view's atlas lights all fit.
    require_order(
        map_admission,
        (
            """const bool pointLightPath = lightDef->parms.pointLight && !lightDef->parms.parallel
                && !R_ShadowMapUsesDistantPointProjection( lightDef->parms );""",
            """if ( pointLightPath ) {
                if ( !r_shadowMapPointLights.GetBool() || !glConfig.cubeMapAvailable ) {
                    return false;
                }""",
            # a point light's cube pool has its own gate (validate_point_pool_pressure_contract)
            "if ( !RB_ShadowMapPointPoolHasRoom() ) {",
            "} else if ( !R_ShadowMapAtlasHoldsView() ) {",
            "return false;",
            "if ( !RB_ShadowMapResourcesKnownGood( pointLightPath ) ) { return false; }",
        ),
        "atlas lights shed their volumes only in a view whose atlas holds them all",
    )
    if "R_LightHasRealPrelightModel" in map_admission:
        raise AssertionError(
            "A mapped prelit light has per-surface volumes and must shed them like any other light"
        )
    if "protectStaticWorldNoSelfReceivers" in prelight:
        raise AssertionError(
            "Combined optimized prelights cannot conditionally lose LOCAL receiver ownership"
        )
    require_compact(
        prelight,
        """const bool linkedPrelightVolume = R_LinkLightSurf(
            &vLight->globalShadows,
            tri, NULL, light, NULL, vLight->scissorRect, true /* FIXME? */ );""",
        "optimized-prelight retail global-shadow routing",
    )
    require_compact(
        prelight,
        """vLight->shadowMapPrelightStencilReadyMask |=
            vLight->shadowMapPrelightStencilRequiredMask &
            ( SHADOWMAP_RECEIVER_MASK_LOCAL |
                SHADOWMAP_RECEIVER_MASK_GLOBAL );""",
        "optimized-prelight complete receiver readiness",
    )

    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    map_complete = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_MapOrHybridOwnershipComplete(",
        "mapped or hybrid ownership completeness gate",
    )
    require_order(
        map_complete,
        (
            "VK_ShadowMap_ReceiverMask( receiverPass )",
            "vLight->shadowMapIncompleteMapMask",
            "vLight->shadowMapPrelightMapMissingMask",
            "if ( ( incompleteMapMask & receiverMask ) == 0 )",
            "vLight->shadowMapHybridIncompleteMask",
            "vLight->shadowMapPrelightMapMissingMask",
            "vLight->globalShadowMapStencilSupplements != NULL",
            "vLight->localShadowMapStencilSupplements != NULL",
        ),
        "mapped or hybrid ownership completeness gate",
    )
    if shadow_map.count("!VK_ShadowMap_MapOrHybridOwnershipComplete(") != 2:
        raise AssertionError(
            "Point and projected receiver scheduling must both gate incomplete map/hybrid ownership"
        )

    abandon = braced_body(
        shadow_map,
        "void VK_ShadowMap_AbandonPreparedLights(",
        "prepared-shadow abandonment",
    )
    release_prepared = braced_body(
        shadow_map,
        "static void VK_ShadowMap_ReleasePreparedLights(",
        "prepared-shadow release transaction",
    )
    require_compact(
        abandon,
        "VK_ShadowMap_ReleasePreparedLights( true );",
        "prepared-shadow abandonment",
    )
    require_order(
        release_prepared,
        (
            "if ( markSticky && vkShadow.lights[ i ].valid )",
            "VK_ShadowMap_MarkStencilFallbackSticky(",
            "vkShadow.lights[ i ].passes[ passIndex ]",
            "vkShadow.lights[ i ].valid = false;",
        ),
        "prepared-shadow release transaction",
    )

    render = braced_body(
        shadow_map,
        "bool VK_ShadowMap_RenderAtlas(",
        "shadow-map caster rendering",
    )
    require_order(
        render,
        (
            "const bool resumedMainRendering = VK_Exec_BeginMainRendering( false );",
            "if ( !resumedMainRendering )",
            "VK_ShadowMap_AbandonPreparedLights();",
            "return resumedMainRendering;",
        ),
        "main-rendering resume failure",
    )


def validate_dynamic_caster_composition_contract() -> None:
    """GL SHADOWMAP_RENDER_STATIC_ONLY / _COMPOSE_DYNAMIC parity.

    A light with a moving caster must keep its resident entry, which holds
    STATIC depth only, and draw the dynamic chains over the published or
    restored tile (projected) or over a scratch copy of the resident cube
    (point). Re-rendering the whole static scene every frame is the
    behaviour this replaces, so the pieces that make the split safe are
    pinned here rather than left to reading.
    """
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    header = read("src/renderer/Vulkan/vk_ShadowMap.h")

    require_compact(
        header,
        "bool composeDynamic;",
        "projected compose flag on the ownership pass state",
    )

    cacheable = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_StaticCacheable(",
        "static cache admission",
    )
    # Dynamics compose, so they must not defeat or invalidate the cache --
    # except for a point cube that cannot compose, which regenerates instead.
    # The opt-in shared stream consumes the composed passes (allowCacheCompose),
    # so its switch must not change the rule: while it did, classic Vulkan
    # regenerated what it otherwise composed and its frame moved by a level.
    require_compact(
        cacheable,
        """const bool dynamicsDefeatCache = haveDynamicCasters
            && pointLight && !VK_ShadowMap_PointComposeAvailable();""",
        "dynamics keep the cache unless the light cannot compose",
    )
    if "r_rendererSharedWorldInteraction" in cacheable:
        raise AssertionError(
            "The shared interaction switch must not change classic static cacheability"
        )
    require_compact(
        cacheable,
        """if ( dynamicsDefeatCache ) {
            VK_ShadowMap_InvalidateLightCaches( renderWorld, lightIndex );
        }""",
        "only a cache-defeating class invalidates resident entries",
    )
    if compact(cacheable).count(compact("|| haveDynamicCasters")) != 0:
        raise AssertionError(
            "Projected dynamic casters must no longer reject static cacheability outright"
        )
    require_compact(
        cacheable,
        """if ( pointLight && !VK_ShadowMap_PointComposeAvailable()
                && backEnd.frameCount - history->lastDynamicFrame
                    < Max( 0,
                            r_shadowMapStaticHysteresisFrames.GetInteger() ) ) {""",
        "static hysteresis applies only to a point cube that regenerates",
    )
    read_only = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_StaticCacheableReadOnly(",
        "side-effect-free static cache admission",
    )
    require_order(
        read_only,
        (
            """const bool pointRegenerates = pointLight
                && !VK_ShadowMap_PointComposeAvailable();""",
            "if ( haveDynamicCasters && pointRegenerates ) {",
            "if ( history != NULL && pointRegenerates",
        ),
        "the admission estimate predicts the same cacheability the walk decides",
    )

    allocate = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_AllocateProjectedPass(",
        "projected ownership allocation",
    )
    require_compact(
        allocate,
        """pass.composeDynamic = ( pass.cacheHit || pass.cacheUpdate )
            && VK_ShadowMap_PassHasDynamicCasters( light.vLight,
                    receiverPass );""",
        "cached projected passes owe their dynamic casters a compose draw",
    )

    dynamic_chains = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_PassHasDynamicCasters(",
        "ownership dynamic caster presence",
    )
    require_order(
        dynamic_chains,
        (
            "if ( vLight->globalShadowMapDynamicCasters != NULL )",
            "return true;",
            """return receiverPass == VK_SHADOW_RECEIVER_GLOBAL
                && vLight->localShadowMapDynamicCasters != NULL;""",
        ),
        "LOCAL maps see global dynamics, GLOBAL maps add local dynamics",
    )

    render = braced_body(
        shadow_map,
        "bool VK_ShadowMap_RenderAtlas(",
        "shadow-map caster rendering",
    )
    # An exact hit normally skips caster validation because the update that
    # published the signature proved it. A composed hit still draws live
    # casters, so it must prove the pipeline and representability again.
    require_compact(
        render,
        """} else if ( pass.composeDynamic
                && ( casterPipeline == VK_NULL_HANDLE
                    || !VK_ShadowMap_PassCastersRepresentable(
                            light, receiverPass ) ) ) {""",
        "composed cache hits revalidate their live dynamic casters",
    )
    require_order(
        render,
        (
            # publication copies the static-only tile out first ...
            "VK_ShadowMap_CopyDepthTile( cmd, vkShadow.atlasImage, pass.tileX, pass.tileY, cache.image, 0, 0, VK_ShadowMap_ProjectedBlockSize( light ) );",
            # ... then a resident hit restores its static tile ...
            "VK_ShadowMap_CopyDepthTile( cmd, cache.image, 0, 0, vkShadow.atlasImage, pass.tileX, pass.tileY, VK_ShadowMap_ProjectedBlockSize( light ) );",
            # ... and only then do the dynamics compose over both.
            "if ( projectedComposeCount > 0 && casterPipeline != VK_NULL_HANDLE )",
            "depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;",
            """VK_ShadowMap_DrawPassCasters( ctx, light, receiverPass, cascadeIndex,
                VK_SHADOW_CHAINS_DYNAMIC_ONLY )""",
            "vkCmdEndRendering( cmd );",
        ),
        "compose runs after publication and restore, never before",
    )
    if "VK_ATTACHMENT_LOAD_OP_LOAD" not in render:
        raise AssertionError(
            "The compose scope must preserve the cached tile instead of clearing it"
        )

    # Point lights compose too (GL RB_RenderPointShadowMap render modes): the
    # resident cube keeps static depth, and each view copies it to a scratch
    # cube and draws the live chains over the copy.
    available = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_PointComposeAvailable( void ) {",
        "point compose availability",
    )
    require_compact(
        available,
        "return r_shadowMapPointCompose.GetBool();",
        "a point cube composes whether or not the sealed stream may own the view",
    )
    create_cube = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_CreatePointCube(",
        "point cube creation",
    )
    require_compact(
        create_cube,
        """ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
            | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;""",
        "resident and scratch cubes can be the two ends of the composed copy",
    )
    claim = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_ClaimPointComposeTarget(",
        "composed point target claim",
    )
    require_order(
        claim,
        (
            "VK_ShadowMap_ClaimScratchPointCube( targetSize )",
            "pass.composeDynamic = true;",
            "pass.cubeIndex = cubeIndex;",
            "pass.pointSet = pointSet;",
        ),
        "a composed pass samples a scratch cube and keeps its entry as the static source",
    )
    allocate_point = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_AllocatePointPass(",
        "point ownership allocation",
    )
    require_order(
        allocate_point,
        (
            """const bool composeDynamic = VK_ShadowMap_PointComposeAvailable()
                && VK_ShadowMap_PassHasDynamicCasters( light.vLight,
                        receiverPass );""",
            "pass.cacheHit = true;",
            """if ( composeDynamic
                && ( cache.size != cache.cube.faceSize
                    || !VK_ShadowMap_ClaimPointComposeTarget( pass,
                            frameSlot, cache.size ) ) ) {""",
            "VK_ShadowMap_CancelScheduledPass( schedule, true );",
            "pass.cacheUpdate = true;",
            """if ( !composeDynamic
                || VK_ShadowMap_ClaimPointComposeTarget( pass,
                        frameSlot, light.tileSize ) ) {""",
            "VK_ShadowMap_CancelScheduledPass( schedule, true );",
        ),
        "cached point passes with live casters claim a composed target or fail whole",
    )
    copy_cube = braced_body(
        shadow_map,
        "static void VK_ShadowMap_CopyDepthCube(",
        "resident cube copy",
    )
    for token in (
        "region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;",
        "region.srcSubresource.layerCount = 6;",
        "region.dstSubresource.layerCount = 6;",
        "copy.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;",
        "copy.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;",
    ):
        require_compact(copy_cube, token, "all six faces of depth in one copy")
    # A composed hit is GPU work: it must not take the pure-hit early return,
    # it needs the solid alpha descriptor, and it revalidates its live casters.
    require_compact(
        render,
        """if ( pointCasterPipeline == VK_NULL_HANDLE
                || VK_ShadowMap_PointComposeTarget( pass )
                    == NULL
                || !VK_ShadowMap_PassCastersRepresentable(
                        light, receiverPass ) ) {""",
        "composed point hits revalidate their live casters and their target",
    )
    require_compact(
        render,
        """const int casterPassCount = projectedFreshCount + pointFreshCount
            + projectedComposeCount + pointComposeCount;""",
        "composed point passes bind the solid alpha descriptor",
    )
    require_order(
        render,
        (
            "if ( pointFreshCount > 0 || pointComposeCount > 0 ) {",
            "const bool composePass = pass.composeDynamic;",
            """if ( pass.cacheHit && !composePass ) {
                continue;
            }""",
            "const bool renderCube = !pass.cacheHit && !pass.sharesStatic;",
            # the static chains alone are published ...
            """drawCubeFaces( *cube, VK_ATTACHMENT_LOAD_OP_CLEAR,
                composePass ? VK_SHADOW_CHAINS_STATIC_ONLY
                    : VK_SHADOW_CHAINS_ALL );""",
            "if ( composePass && pass.valid ) {",
            # ... copied whole to the scratch cube (both pre-copy
            # transitions in one batch, flushed before the copy) ...
            "const VkImageMemoryBarrier2 preCopyBarriers[ 2 ] = {",
            "VK_ShadowMap_MakeImageBarrier( cube->image, 6,",
            "VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,",
            "VK_ShadowMap_MakeImageBarrier( composeTarget->image, 6,",
            "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,",
            "VK_ShadowMap_FlushImageBarriers( cmd, preCopyBarriers, 2 );",
            """VK_ShadowMap_CopyDepthCube( cmd, cube->image,
                composeTarget->image, faceSize );""",
            # ... the resident cube returns to its sampled layout, and the
            # copy becomes a depth attachment, before anything is drawn ...
            "const VkImageMemoryBarrier2 postCopyBarriers[ 2 ] = {",
            """VK_ShadowMap_MakeImageBarrier( cube->image, 6,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT,""",
            """VK_ShadowMap_MakeImageBarrier( composeTarget->image, 6,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT,""",
            "VK_ShadowMap_FlushImageBarriers( cmd, postCopyBarriers, 2 );",
            "cube->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;",
            # ... and only the live chains are drawn over the copy.
            """drawCubeFaces( *composeTarget, VK_ATTACHMENT_LOAD_OP_LOAD,
                VK_SHADOW_CHAINS_DYNAMIC_ONLY );""",
            "vkShadow.composePasses++;",
            "cube = composeTarget;",
            "cube->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;",
        ),
        "point compose: static publish, whole-cube copy, live chains over the copy",
    )
    overlay_cube = braced_body(
        shadow_map,
        "static const vkPointShadowCube_t *VK_ShadowMap_OverlayPassCube(",
        "overlay point cube resolution",
    )
    require_order(
        overlay_cube,
        (
            "VK_ShadowMap_PointComposeTarget( pass );",
            "return composed;",
            "return &vkShadow.pointCache[ pass.cacheEntry ].cube;",
        ),
        "the overlay shows the composed cube the receivers sampled",
    )


def validate_csm_static_cache_contract() -> None:
    """r_shadowMapCacheCSM parity.

    A cached CSM light's resident content is the whole contiguous cascade
    block, not one tile. Copying or matching a single tile would restore a
    quarter of the cascades and leave the rest holding whatever the atlas
    row-scan last put there, so the physical block edge is part of both the
    slot's identity and every transfer.
    """
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    block_size = braced_body(
        shadow_map,
        "static int VK_ShadowMap_ProjectedBlockSize(",
        "projected resident block edge",
    )
    require_compact(
        block_size,
        """return light.tileSize
            * idMath::ClampInt( 1, 2, light.projectedState.atlasDiv );""",
        "block edge is tileSize * atlasDiv",
    )

    require_compact(
        shadow_map,
        "int blockSize;",
        "resident entries record their physical block edge",
    )

    ensure_image = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_EnsureProjectedCacheImage(",
        "projected cache image creation",
    )
    require_order(
        ensure_image,
        (
            # a slot reused at a different block edge retires its image first
            "if ( entry.image != VK_NULL_HANDLE && entry.blockSize != blockSize )",
            "VK_ShadowMap_ReleaseProjectedCacheImage( entry );",
            # the same block made of other tiles keeps its image at the new cost
            "entry.imageTileSize = tileSize;",
            "return true;",
            "ici.extent.width = (uint32_t)blockSize;",
            "ici.extent.height = (uint32_t)blockSize;",
            "entry.blockSize = blockSize;",
            "entry.imageTileSize = tileSize;",
        ),
        "block-sized resident images retire on a size change",
    )
    require_order(
        braced_body(
            shadow_map,
            "static void VK_ShadowMap_ReleaseProjectedCacheImage(",
            "projected cache image release",
        ),
        (
            # behind the frame fence: an earlier view of the recording frame
            # may have copied with it or read it where it lives, and a device
            # wait cannot cover that. The view goes with its image.
            "VK_Device_DeferDestroy( entry.image, entry.sampleView, VK_NULL_HANDLE, entry.allocation );",
            "entry.image = VK_NULL_HANDLE;",
            "entry.sampleView = VK_NULL_HANDLE;",
            "entry.layout = VK_IMAGE_LAYOUT_UNDEFINED;",
            "entry.blockSize = 0;",
            "entry.imageTileSize = 0;",
            "VK_ShadowMap_ClearProjectedEntryMetadata( entry );",
        ),
        "a released resident image retires behind the frame fence",
    )

    find_entry = braced_body(
        shadow_map,
        "static int VK_ShadowMap_FindProjectedCacheEntry(",
        "projected exact resident lookup",
    )
    require_compact(
        find_entry,
        "&& entry.blockSize == blockSize",
        "an exact hit must match the physical block edge",
    )

    schedule = braced_body(
        shadow_map,
        "static vkShadowSchedule_t VK_ShadowMap_SchedulePass(",
        "projected cache scheduling",
    )
    require_compact(
        schedule,
        """const int projectedBlockSize = resourceSize
            * idMath::ClampInt( 1, 2, atlasDiv );""",
        "scheduling derives the cascade block edge",
    )
    for threaded in (
        "schedule.signature, resourceSize, projectedBlockSize );",
        "VK_ShadowMap_AllocProjectedCacheEntry( resourceSize, projectedBlockSize );",
    ):
        require_compact(
            schedule, threaded, "block edge reaches lookup and allocation"
        )

    render = braced_body(
        shadow_map,
        "bool VK_ShadowMap_RenderAtlas(",
        "cached shadow rendering",
    )
    require_compact(
        render,
        "|| cache->blockSize != VK_ShadowMap_ProjectedBlockSize( light )",
        "a resident hit revalidates the physical block edge",
    )
    finalize = braced_body(
        shadow_map,
        "static void VK_ShadowMap_FinalizeCachePasses(",
        "resident entry publication",
    )
    require_compact(
        finalize,
        "cache.blockSize = VK_ShadowMap_ProjectedBlockSize( light );",
        "publication records the physical block edge",
    )

    validate_pass = braced_body(
        shadow_map,
        "static bool VK_ClassicShadow_ValidatePhysicalPass(",
        "sealed-stream physical reconciliation",
    )
    require_compact(
        validate_pass,
        "&& cache->blockSize == VK_ShadowMap_ProjectedBlockSize( light )",
        "the sealed stream reconciles the same block edge",
    )


def validate_shadow_debug_mode_contract() -> None:
    """r_shadowMapDebugMode parity with glprogs/shadow_interaction.fs.

    The visualizations are only useful if they describe the sample the lit
    path actually took and if mode 0 costs nothing, so the selector reaches
    both receiver classes through the shadow ABI, the views run after
    sampling, and every debug branch is gated behind an explicit mode test.
    """
    projected = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    point = read("src/renderer/Vulkan/shaders/interaction_shadow_point.frag")
    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    # The selector rides the shadow block, not a pipeline variant.
    for source, context in (
        (projected, "projected receiver debug ABI"),
        (point, "point receiver debug ABI"),
    ):
        require_compact(
            source,
            "vec4 debugParams;",
            context,
        )
        require_compact(
            source,
            """bool ShadowDebugModeIs(float mode) {
                return abs(shadow.debugParams.x - mode) < 0.5;
            }""",
            context,
        )

    # std140 mirrors must grow with the block or the shader reads garbage.
    require_compact(
        interactions,
        "float debugParams[ 4 ];",
        "std140 debug selector mirrors",
    )
    require_compact(
        interactions,
        """static_assert( sizeof( vkShadowBlock_t ) == 512,
            "projected shadow std140 block must remain 32 vec4s" );""",
        "projected block size follows the debug selector and moments",
    )
    require_compact(
        interactions,
        """static_assert( sizeof( vkPointShadowBlock_t ) == 160,
            "point shadow std140 block must remain 10 vec4s" );""",
        "point block size follows the debug selector and moments",
    )

    # Every block writer uploads it: the sealed stream and the legacy walker,
    # projected and point. A writer that forgot would silently show mode 0.
    if interactions.count("debugParams[ 0 ] = VK_ShadowMap_DebugModeValue();") != 4:
        raise AssertionError(
            "All four shadow block writers must upload the debug selector"
        )
    require_compact(
        interactions,
        """static float VK_ShadowMap_DebugModeValue( void ) {
            return (float)idMath::ClampInt( 0, SHADOWMAP_DEBUGMODE_COUNT - 1,
                    r_shadowMapDebugMode.GetInteger() );
        }""",
        "one clamped source for the uploaded debug selector",
    )

    # Mode 10 is a caster-side view: it belongs to the shadow pass, not the
    # receiver, exactly as RB_ShadowMapPolygonFactor/-Offset do it.
    require_compact(
        shadow_map,
        """const bool casterOffsetOff = idMath::ClampInt( 0,
            SHADOWMAP_DEBUGMODE_COUNT - 1,
            r_shadowMapDebugMode.GetInteger() )
                == SHADOWMAP_DEBUGMODE_CASTER_OFFSET_OFF;""",
        "caster-offset debug view",
    )
    require_compact(
        shadow_map,
        """ctx.slopeFactor = casterOffsetOff
            ? 0.0f : r_shadowMapPolygonFactor.GetFloat();""",
        "caster-offset debug view zeroes the slope term",
    )

    # The visualizations must run AFTER the sample, so the cascade they
    # describe is the one that was shaded.
    projected_main = braced_body(projected, "void main(", "projected receiver main")
    require_order(
        projected_main,
        (
            "SampleShadowFactor()",
            "if (ShadowVisualDebugMode())",
            "outColor = ShadowDebugOutput();",
            # the classic path asks once; a debug view samples every fragment
            "bool debugView = ShadowVisualDebugMode();",
            "if (lit || debugView) {",
            "light *= SampleShadowFactor();",
            "if (debugView) {",
            "outColor = ShadowDebugOutput();",
        ),
        "projected views replace the lit output after sampling",
    )
    point_main = braced_body(point, "void main(", "point receiver main")
    require_order(
        point_main,
        (
            "SampleShadowFactor()",
            "if (ShadowVisualDebugMode())",
            "outColor = PointShadowDebugOutput();",
            # the classic path asks once; a debug view samples every fragment
            "bool debugView = ShadowVisualDebugMode();",
            "if (lit || debugView) {",
            "light *= SampleShadowFactor();",
            "if (debugView) {",
            "outColor = PointShadowDebugOutput();",
        ),
        "point views replace the lit output after sampling",
    )

    # The selected cascade and its split blend are recorded during sampling.
    sample_factor = braced_body(
        projected, "float SampleShadowFactor(", "projected cascade selection"
    )
    require_order(
        sample_factor,
        (
            "gShadowCascadeIndex = cascadeIndex;",
            "gShadowCascadeBlend = 0.0;",
            "gShadowCascadeBlend = blend;",
        ),
        "the views describe the shaded cascade",
    )

    # Coordinate rejection is classified once, shared by sampling and the
    # invalid-mask view, so the two cannot disagree.
    project_coord = braced_body(
        projected, "bool ProjectShadowCoord(", "projected coordinate rejection"
    )
    require_order(
        project_coord,
        (
            "gShadowDebugState = max(gShadowDebugState, 1.0);",
            "gShadowDebugState = max(gShadowDebugState, 2.0);",
            "return true;",
        ),
        "rejection classes recorded for the invalid-mask view",
    )
    sample_cascade = braced_body(
        projected, "float SampleShadowCascade(", "projected cascade sampling"
    )
    require_compact(
        sample_cascade,
        "if (!ProjectShadowCoord(shadowCoord, localUv, depth))",
        "sampling and the views project through one helper",
    )

    # The suppression views alter the sample instead of replacing the output.
    # The projected receiver computes both of its biases once per cascade
    # (ShadowBiases); bias-off zeroes the receiver and the per-tap footprint.
    require_compact(
        braced_body(projected, "float ShadowReceiverBias(", "projected receiver bias"),
        """float receiverBias, footprintBias;
        ShadowBiases(cascadeIndex, receiverBias, footprintBias);
        return receiverBias;""",
        "projected receiver bias delegates to the per-cascade biases",
    )
    receiver_bias = braced_body(
        projected, "void ShadowBiases(", "projected receiver bias"
    )
    require_compact(
        receiver_bias,
        """if (ShadowDebugModeIs(kShadowDebugBiasOff)) {
            receiverBias = 0.0;
            footprintBias = 0.0;
            return;
        }""",
        "bias-off view",
    )
    require_compact(
        receiver_bias,
        """float normalBias = ShadowDebugModeIs(kShadowDebugReceiverPlaneBiasOff)
            ? 0.0 : shadow.biasParams.y;""",
        "receiver-plane-bias-off view",
    )
    point_bias = braced_body(
        point, "float ShadowReceiverBias(", "point receiver bias"
    )
    require_compact(
        point_bias,
        """if (ShadowDebugModeIs(kShadowDebugBiasOff)) {
            return 0.0;
        }""",
        "point bias-off view",
    )

    # Mode 0 must not pay for any of this: every debug read is behind a test.
    for source, context in (
        (projected, "projected receiver"),
        (point, "point receiver"),
    ):
        for guarded in ("ShadowDebugModeIs(", "shadow.debugParams.x"):
            if guarded not in source:
                raise AssertionError(
                    f"{context} lost its guarded debug selector {guarded!r}"
                )


def validate_update_admission_contract() -> None:
    """RB_ShadowMapBuildUpdateAdmissions parity.

    A limited r_shadowMapMaxUpdatesPerView spent in view-light-list order lets
    an off-screen light consume the budget a large, stale, on-screen one
    needed. Score first, then admit greedily. The estimate runs before the
    scheduling walk, so it must not reserve a slot, age a history, or
    invalidate an entry -- the walk would then see state it did not create.
    """
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    build = braced_body(
        shadow_map,
        "static void VK_ShadowMap_BuildUpdateAdmissions(",
        "importance-ordered update admission",
    )
    require_order(
        build,
        (
            # an unlimited budget or a policy that already forbids fresh
            # renders needs no ordering at all
            "const int updateBudget = r_shadowMapMaxUpdatesPerView.GetInteger();",
            "if ( updateBudget <= 0",
            "r_shadowMapSubviewPolicy.GetInteger() ) > 0 )",
            "VK_ShadowMap_EstimateUpdateCost( vLight, viewDef, cost, staleness )",
            # GL's score: screen coverage, staleness, camera inside the light
            """candidates[ candidateCount ].score = scissorArea / 32
                + staleness * 512
                + ( vLight->viewInsideLight ? 8192 : 0 );""",
            # everything fits: first-come order is already correct
            "if ( candidateCount == 0 || totalCost <= updateBudget )",
            "return;",
            # (score desc, lightIndex asc), then greedy admission
            """while ( j >= 0
                && ( candidates[ j ].score < key.score
                    || ( candidates[ j ].score == key.score
                        && candidates[ j ].lightIndex
                            > key.lightIndex ) ) )""",
            "int remaining = updateBudget;",
            "if ( candidates[ i ].cost > remaining && vkShadowAdmittedLightCount > 0 )",
            "continue;",
            "remaining = Max( 0, remaining - candidates[ i ].cost );",
            "vkShadowAdmissionsActive = true;",
        ),
        "importance-ordered update admission",
    )

    # The estimate must be side-effect free. FindProjectedCacheEntry and
    # FindPointCacheEntry reserve; StaticCacheable ages history and can
    # invalidate. The read-only peers exist for exactly that reason.
    estimate = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_EstimateUpdateCost(",
        "read-only update-cost estimate",
    )
    for mutating in (
        "VK_ShadowMap_FindProjectedCacheEntry(",
        "VK_ShadowMap_FindPointCacheEntry(",
        "VK_ShadowMap_AllocProjectedCacheEntry(",
        "VK_ShadowMap_AllocPointCacheEntry(",
        "VK_ShadowMap_StaticCacheable(",
        "VK_ShadowMap_InvalidateLightCaches(",
    ):
        if mutating in estimate:
            raise AssertionError(
                f"The admission estimate must not call the mutating {mutating!r}"
            )
    for read_only in (
        "VK_ShadowMap_StaticCacheableReadOnly(",
        "VK_ShadowMap_PeekPointCacheEntry(",
        "VK_ShadowMap_PeekProjectedCacheEntry(",
    ):
        require(estimate, read_only, "read-only admission estimate")

    history_const = braced_body(
        shadow_map,
        "static const vkShadowLightHistory_t *VK_ShadowMap_FindLightHistoryConst(",
        "pure light-history lookup",
    )
    for mutating in ("oldest", "= backEnd.frameCount", "history.valid = true"):
        if mutating in history_const:
            raise AssertionError(
                "The const history lookup must never claim or evict a slot"
            )

    # Staleness needs the frame the CONTENT was written, not the frame a view
    # last touched the slot; a cache hit refreshes the latter every frame.
    for entry_marker, context in (
        ("typedef struct vkProjectedShadowCacheEntry_s", "projected entry"),
        ("typedef struct vkPointShadowCacheEntry_s", "point entry"),
    ):
        entry = braced_body(shadow_map, entry_marker, context)
        require_compact(
            entry,
            "int lastUpdatedFrame;",
            f"{context} records its content write",
        )
    finalize = braced_body(
        shadow_map,
        "static void VK_ShadowMap_FinalizeCachePasses(",
        "resident entry publication",
    )
    if finalize.count("lastUpdatedFrame = backEnd.frameCount;") != 2:
        raise AssertionError(
            "Both resident classes must stamp their content-write frame on publication"
        )

    # Ordering decides WHICH lights spend a limited budget; the running count
    # still decides when it is gone, and a required map bypasses both.
    schedule = braced_body(
        shadow_map,
        "static vkShadowSchedule_t VK_ShadowMap_SchedulePass(",
        "budget admission gate",
    )
    require_compact(
        schedule,
        """const bool admissionDenied = updateBudget > 0
            && vkShadowAdmissionsActive
            && !VK_ShadowMap_UpdateAdmitted( lightIndex );""",
        "scheduling honours the admission list",
    )
    require_compact(
        schedule,
        """if ( updateBudget > 0
                && ( vkShadow.freshUpdates >= updateBudget || admissionDenied )
                && !mapRequiredForCorrectness ) {""",
        "a correctness-required map still bypasses the budget",
    )

    prepare = braced_body(
        shadow_map,
        "int VK_ShadowMap_PrepareViewLights(",
        "per-view admission build",
    )
    require_order(
        prepare,
        (
            "VK_ShadowMap_BeginCacheView( viewDef );",
            "VK_ShadowMap_BuildUpdateAdmissions( viewDef );",
        ),
        "admissions are built before any light can claim the budget",
    )


def validate_shadow_report_and_storage_honesty() -> None:
    """r_shadowMapReport depth, and cvars that cannot lie about Vulkan.

    A report that prints zeroes for work a backend never does reads as "fast"
    rather than "not implemented", so the two GL-only timing cvars and the
    GL-only point storage cvar announce themselves instead.
    """
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    init = read("src/renderer/RenderSystem_init.cpp")

    report = braced_body(
        shadow_map,
        "static void VK_ShadowMap_ReportViewCache(",
        "per-view shadow report",
    )
    require_order(
        report,
        (
            "if ( r_shadowMapReport.GetInteger() < 1 )",
            "r_shadowMapReportInterval.GetInteger()",
            "vkShadow.admissionDenied,",
            "vkShadow.atlasTilesRendered,",
            "vkShadow.atlasTilesAllocated,",
            "vkShadow.pointFacesRendered,",
            "VK_ShadowMap_ResidentBytes() / ( 1024.0 * 1024.0 ),",
            "VK_ShadowMap_ReportViewLights();",
        ),
        "the view line reports what the view actually spent",
    )
    # The timing cvars now drive real measurements, but a device without
    # usable timestamps must say so rather than printing a convincing zero.
    require_compact(
        report,
        """if ( r_shadowMapGpuTimerQueries.GetBool()
            || r_shadowMapGpuSyncTimings.GetBool() ) {""",
        "the shadow timing cvars gate the timing line",
    )
    require_compact(
        report,
        "if ( !timing.available ) {",
        "a device without usable timestamps reports unavailable",
    )
    require_compact(
        report,
        "if ( r_shadowMapPointHighPrecision.GetBool() ) {",
        "GL-only point storage cvar announces itself",
    )

    per_light = braced_body(
        shadow_map,
        "static void VK_ShadowMap_ReportViewLights(",
        "per-light shadow decisions",
    )
    require_compact(
        per_light,
        "if ( r_shadowMapReport.GetInteger() < 2 )",
        "per-light decisions are report level 2",
    )
    # Each ownership names the decision it reached, including the two that
    # only exist once composition and aliasing do.
    for outcome in (
        '"unused"',
        '"unmapped"',
        '"alias"',
        '"reuse+compose"',
        '"reuse"',
        '"publish+compose"',
        '"publish"',
        '"scratch"',
    ):
        require(per_light, outcome, "per-light ownership outcome")

    resident = braced_body(
        shadow_map,
        "static double VK_ShadowMap_ResidentBytes(",
        "resident shadow memory",
    )
    require_order(
        resident,
        (
            "vkShadow.atlasImage != VK_NULL_HANDLE",
            "projected.image != VK_NULL_HANDLE",
            "VK_ShadowMap_CubeBytes( vkShadow.pointCache[ i ].cube )",
            "VK_ShadowMap_ScratchCubeResidentBytes()",
        ),
        "every created shadow image counts toward resident memory",
    )

    # An inert cvar must not partition the cache: hashing it would discard
    # every resident point map on a toggle that changes nothing.
    signature = braced_body(
        shadow_map,
        "static int VK_ShadowMap_BuildPassSignatureForView(",
        "resident cache signature",
    )
    if "r_shadowMapPointHighPrecision.GetBool()" in signature:
        raise AssertionError(
            "Vulkan point cubes always store native depth, so the storage cvar"
            " must not partition their cache"
        )
    require(
        signature,
        "r_shadowMapPointDepthCompare.GetBool()",
        "the compare mode still partitions the point cache",
    )

    require(
        init,
        "OpenGL only: the Vulkan backend always stores native depth",
        "the point storage cvar documents its backend scope",
    )


def validate_shadow_gpu_timing_contract() -> None:
    """r_shadowMapGpuTimerQueries / r_shadowMapGpuSyncTimings on Vulkan.

    OpenGL brackets each shadow phase with glFinish. Vulkan cannot: the pass
    is being RECORDED, so there is nothing submitted to wait for. Timestamp
    spans measure it instead, and the synchronized mode is applied at readback.

    It lives in its own TU because renderer_temporal_presentation pins that
    VulkanGpuFrameTiming.cpp never waits at all -- a file-scoped guarantee
    that dynamic-resolution timing cannot block the frame.

    Two properties keep that safe. Resetting a query pair is illegal inside a
    dynamic-rendering scope, so every span opens outside one. And a wait on a
    span whose command buffer was never submitted would never return, so the
    wait is gated on an age past which the frame loop has already waited that
    slot's fence, with an age-out behind it.
    """
    timing = read("src/renderer/Vulkan/VulkanShadowTiming.cpp")
    header = read("src/renderer/Vulkan/VulkanShadowTiming.h")
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    require_compact(
        header,
        """typedef enum vkShadowTimingPhase_e {
            VK_SHADOW_TIMING_MAP_RENDER = 0,""",
        "the phase split OpenGL reports",
    )

    begin_view = braced_body(
        timing,
        "void VK_ShadowGpuTiming_BeginView(",
        "per-view shadow timing resolve",
    )
    # A span from the current frame has not been submitted; waiting on it
    # would hang, so it is only ever carried.
    require_compact(
        begin_view,
        """if ( span.frameNumber >= backEnd.frameCount ) {
            vkShadowTimingReport.pending++;
            continue;
        }""",
        "spans recorded this frame are never resolved",
    )
    # A span is read only once its frame slot has come back around. Until its
    # command buffer runs, the reset it recorded has not happened and the two
    # queries still report the slot's previous result as available: polled
    # earlier, that old result was taken for this span's.
    require_compact(
        begin_view,
        """if ( age <= VK_FRAMES_IN_FLIGHT ) {
            vkShadowTimingReport.pending++;
            continue;
        }
        VK_ShadowGpuTiming_ResolveSpan( span, i, synchronized );""",
        "a span is read only after its frame slot has retired",
    )
    require_compact(
        begin_view,
        "if ( age > VK_SHADOW_TIMING_MAX_SPAN_AGE_FRAMES ) {",
        "a span whose submission never happened is dropped, not waited on",
    )
    # A span opened and never closed holds two queries forever.
    require_compact(
        begin_view,
        """if ( !span.open
                || backEnd.frameCount - span.frameNumber
                    > VK_FRAMES_IN_FLIGHT ) {""",
        "an unclosed span is reclaimed instead of leaking its queries",
    )

    resolve = braced_body(
        timing,
        "static void VK_ShadowGpuTiming_ResolveSpan(",
        "shadow timing readback",
    )
    require_compact(
        resolve,
        """if ( synchronized ) {
            flags |= VK_QUERY_RESULT_WAIT_BIT;
        }""",
        "synchronized mode waits rather than dropping",
    )
    require_compact(
        resolve,
        """if ( result == VK_NOT_READY ) {""",
        "an unready poll is carried, not counted as zero",
    )

    begin_phase = braced_body(
        timing,
        "void VK_ShadowGpuTiming_BeginPhase(",
        "shadow timing span open",
    )
    require_order(
        begin_phase,
        (
            "const int index = VK_ShadowGpuTiming_ClaimSpan( phase );",
            # ring pressure must degrade to a lost sample, never to a stall
            "if ( index < 0 )",
            "vkShadowTimingReport.dropped++;",
            "vkCmdResetQueryPool( commandBuffer, vkShadowTimingQueryPool, firstQuery, 2 );",
            "vkCmdWriteTimestamp( commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,",
        ),
        "a span resets its queries before writing its begin timestamp",
    )

    # Every span must open outside a dynamic-rendering scope, because
    # vkCmdResetQueryPool is illegal inside one. Check each open site is
    # followed by vkCmdBeginRendering rather than preceded by it.
    render = braced_body(
        shadow_map,
        "bool VK_ShadowMap_RenderAtlas(",
        "shadow pass timing spans",
    )
    compact_render = compact(render)
    for opened_before_scope in (
        # fresh projected scope
        """VK_ShadowGpuTiming_BeginPhase( cmd,
            VK_SHADOW_TIMING_MAP_RENDER );
            VK_ShadowMap_ImageBarrier( cmd, vkShadow.atlasImage, 1,""",
        # resident transfers
        """if ( haveCacheUpdates || haveCacheHits ) {
            VK_ShadowGpuTiming_BeginPhase( cmd,
                VK_SHADOW_TIMING_CACHE_REUSE );
        }""",
        # point cube faces, opened before the first per-face scope
        """VK_ShadowGpuTiming_BeginPhase( cmd, VK_SHADOW_TIMING_MAP_RENDER );
            vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pointCasterPipeline );""",
    ):
        require_compact(
            render,
            opened_before_scope,
            "spans open outside a dynamic-rendering scope",
        )
    # Compose is timed as MAP_RENDER, the same phase split OpenGL uses.
    if compact_render.count(
        compact("VK_ShadowGpuTiming_BeginPhase( cmd, VK_SHADOW_TIMING_MAP_RENDER )")
    ) != 3:
        raise AssertionError(
            "The fresh, compose and point regions must all be timed as MAP_RENDER"
        )
    if compact_render.count(
        compact("VK_ShadowGpuTiming_EndPhase( cmd, VK_SHADOW_TIMING_MAP_RENDER )")
    ) != 3:
        raise AssertionError( "Every MAP_RENDER span must be closed" )

    # A view whose main scope never resumes is never submitted.
    require_compact(
        render,
        "VK_ShadowGpuTiming_AbandonView();",
        "an unsubmitted view releases its spans",
    )
    require_compact(
        shadow_map,
        "VK_ShadowGpuTiming_Shutdown();",
        "the query pool retires with the shadow resources",
    )


def validate_shadow_debug_overlay_contract() -> None:
    """r_shadowMapDebugOverlay: the GL mini-map, sampled safely on Vulkan.

    The overlay reads live shadow resources from inside the scene's render
    scope, which is the only place in the module where a diagnostic touches
    the same images the receivers just sampled. Each pin below guards one way
    that could go wrong.
    """

    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    header = read("src/renderer/Vulkan/vk_ShadowMap.h")

    require(
        header,
        "void\tVK_ShadowMap_DebugOverlayDraw( const viewDef_t *viewDef );",
        "the overlay is exported for the interaction walkers' caller",
    )

    # One call site, after BOTH walkers, so the overlay covers the shared
    # ownership path, the legacy walker, and the views where neither drew a
    # light (the GL "NO MAP" state). r_skipInteractions suppresses it exactly
    # like the GL pass it belongs to.
    if executor.count("VK_ShadowMap_DebugOverlayDraw(") != 1:
        raise AssertionError(
            "The Vulkan shadow overlay must have exactly one call site, so both"
            " interaction walkers and the light-less views reach it identically"
        )
    require_order(
        executor,
        (
            "VK_ClassicInteraction_DrawOwnedView( viewDef );",
            "VK_Interactions_DrawLights( viewDef );",
            "if ( !r_skipInteractions.GetBool() ) {",
            "VK_ShadowMap_DebugOverlayDraw( viewDef );",
        ),
        "the overlay draws after the interaction dispatch, under r_skipInteractions",
    )

    overlay = braced_body(
        shadow_map,
        "void VK_ShadowMap_DebugOverlayDraw( const viewDef_t *viewDef ) {",
        "Vulkan shadow debug overlay draw",
    )
    select = braced_body(
        shadow_map,
        "static bool VK_ShadowMap_OverlaySelect( const viewDef_t *viewDef,",
        "Vulkan shadow debug overlay selection",
    )

    require(
        overlay,
        "if ( !r_shadowMapDebugOverlay.GetBool() || viewDef == NULL ) {",
        "the overlay is gated on its own cvar",
    )

    # The shadow pass interrupts the dynamic-rendering scope. Appending draws
    # to a scope that failed to resume is invalid usage, not a cosmetic bug.
    require_order(
        overlay,
        (
            "if ( !VK_Exec_MainRenderingScopeOpen() ) {",
            "return;",
            "draw.cmd = VK_Exec_ActiveCmd();",
        ),
        "the overlay proves the render scope is recording before it records",
    )
    require(
        executor,
        "bool VK_Exec_MainRenderingScopeOpen( void ) {",
        "the executor exposes the recording state the overlay checks",
    )
    require_compact(
        executor,
        "return vkExec.frameOpen && vkExec.mainScopeOpen && vkExec.cmd != VK_NULL_HANDLE;",
        "the scope query answers for the frame AND the scope",
    )

    # A stale table is worse than no table: the panel would show another
    # view's light while claiming to describe this one. Shared ownership can
    # reach a view that prepared nothing at all (shadowMapPassCount 0).
    require(
        shadow_map,
        "const viewDef_t *\tpreparedView;",
        "the module records which view produced the light table",
    )
    prepare = braced_body(
        shadow_map,
        "int VK_ShadowMap_PrepareViewLights( const viewDef_t *viewDef,",
        "prepared-view stamp",
    )
    require_order(
        prepare,
        ("vkShadow.numLights = 0;", "vkShadow.preparedView = viewDef;",
         "vkShadow.preparedFrame = backEnd.frameCount;"),
        "preparation stamps the view that owns the table",
    )
    release = braced_body(
        shadow_map,
        "static void VK_ShadowMap_ReleasePreparedLights( const bool markSticky ) {",
        "prepared-view stamp release",
    )
    require_order(
        release,
        ("vkShadow.numLights = 0;", "vkShadow.preparedView = NULL;",
         "vkShadow.preparedFrame = -1;"),
        "releasing the table clears the view that owned it",
    )
    require_order(
        select,
        (
            "if ( !VK_ShadowMap_ViewPrepared( viewDef ) ) {",
            "return false;",
        ),
        "the overlay refuses a light table another view prepared",
    )
    identity = braced_body(shadow_map, "static bool VK_ShadowMap_ViewPrepared(", "frame-arena ownership")
    require_compact(identity, "return viewDef != NULL && vkShadow.preparedView == viewDef && vkShadow.preparedFrame == backEnd.frameCount;",
                    "reused frame-arena addresses cannot revive old light records")
    require(
        overlay,
        "const bool viewPrepared = VK_ShadowMap_ViewPrepared( viewDef );",
        "the readout knows whether the view counters describe this view",
    )
    for counter in (
        "vkShadow.projectedCacheHits",
        "vkShadow.pointCacheHits",
        "vkShadow.projectedFreshUpdates",
        "vkShadow.pointFreshUpdates",
        "vkShadow.composePasses",
        "vkShadow.atlasTilesRendered",
        "vkShadow.atlasTilesAllocated",
        "vkShadow.pointFacesRendered",
        "vkShadow.budgetFallbacks",
        "vkShadow.admissionDenied",
        "vkShadow.subviewFallbacks",
    ):
        require_compact(
            overlay,
            f"viewPrepared ? {counter} : 0",
            "every displayed view counter reports zero for a view that prepared nothing",
        )

    # Both shadow descriptor families declare DEPTH_STENCIL_READ_ONLY_OPTIMAL.
    # Sampling through a descriptor whose declared layout disagrees with the
    # image is undefined, and the overlay runs after a pass that legitimately
    # leaves images in transfer/attachment layouts on some paths.
    require_compact(
        select,
        "const bool atlasReadable = vkShadow.atlasImage != VK_NULL_HANDLE"
        " && vkShadow.atlasLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;",
        "the projected panel samples the atlas only in the layout its descriptor declares",
    )
    require_compact(
        select,
        "const VkDescriptorSet atlasSet = atlasReadable"
        " ? VK_Exec_ShadowDescriptorSet() : VK_NULL_HANDLE;",
        "an unreadable atlas yields no descriptor rather than a mismatched one",
    )
    require_compact(
        select,
        "if ( cube == NULL || cube->image == VK_NULL_HANDLE"
        " || cube->layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ) {",
        "the point panel samples a cube only in the layout its descriptor declares",
    )

    # The cube resolution must agree with the render walk's, or the panel
    # would show a different image than the receivers sampled.
    pass_cube = braced_body(
        shadow_map,
        "static const vkPointShadowCube_t *VK_ShadowMap_OverlayPassCube(",
        "overlay point cube resolution",
    )
    require_order(
        pass_cube,
        (
            "if ( pass.cacheEntry >= 0 && pass.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS ) {",
            "return &vkShadow.pointCache[ pass.cacheEntry ].cube;",
            "if ( pass.cubeIndex >= 0 && pass.cubeIndex < VK_SHADOW_MAX_POINT_CUBES ) {",
            "return &vkShadow.pointCubes[ pass.cubeIndex ];",
        ),
        "the overlay resolves a pass's cube the way the point render walk does",
    )

    # An aliased pass points at the other ownership's resource, which is
    # already reachable under the name of the pass that owns it.
    require_compact(
        select,
        "if ( !pass.valid || pass.resourcePass != (vkShadowReceiverPass_t)passIndex ) { continue; }",
        "only a receiver ownership that owns its own resource is shown",
    )
    require(
        select,
        "if ( singleLight >= 0 && lightDefIndex != singleLight ) {",
        "r_singleLight selects the displayed light exactly, as it does on OpenGL",
    )

    # The interaction pass leaves a negative-height viewport for GL winding
    # parity; reusing it would flip the panel and its text. Vulkan cannot
    # query the scissor the shared walker last latched, so the overlay
    # restores the view rect explicitly instead of leaving a per-primitive one.
    require_order(
        overlay,
        (
            "viewport.height = (float)fbHeight;",
            "vkCmdSetViewport( draw.cmd, 0, 1, &viewport );",
            "vkCmdSetScissor( draw.cmd, 0, 1, &scissor );",
            "VK_Exec_SetViewScissor( draw.cmd, viewDef, fbHeight );",
        ),
        "the overlay owns its viewport/scissor and restores the view scissor",
    )
    if "viewport.height = -" in overlay:
        raise AssertionError(
            "The overlay's own viewport must be positive-height: its vertex"
            " stage maps top-left pixels straight to Vulkan clip space"
        )
    require(
        executor,
        "void VK_Exec_SetViewScissor( VkCommandBuffer cmd, const viewDef_t *viewDef, int fbHeight ) {",
        "the executor exposes the view scissor the overlay restores",
    )

    # 2D semantics over the finished scene, exactly like the GL overlay's
    # GLS_DEPTHFUNC_ALWAYS + depth/stencil disable.
    for state in (
        "vkCmdSetDepthTestEnable( draw.cmd, VK_FALSE );",
        "vkCmdSetDepthWriteEnable( draw.cmd, VK_FALSE );",
        "vkCmdSetStencilTestEnable( draw.cmd, VK_FALSE );",
        "vkCmdSetCullMode( draw.cmd, VK_CULL_MODE_NONE );",
        "vkCmdSetDepthBiasEnable( draw.cmd, VK_FALSE );",
    ):
        require(overlay, state, "the overlay latches 2D dynamic state before drawing")

    # shadowSetLayout carries the receivers' dynamic shadow block at binding 1,
    # so binding the panel set without an offset is invalid even though the
    # panel shaders never read it.
    require_compact(
        overlay,
        "vkCmdBindDescriptorSets( draw.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,"
        " draw.layout, 0, 1, &selection.panelSet, 1, &dynamicOffset );",
        "the panel set binds with the dynamic offset its layout requires",
    )
    require_order(
        overlay,
        ("if ( drawPanel ) {", "vkCmdBindDescriptorSets( draw.cmd"),
        "no descriptor set is bound when there is no panel to sample",
    )

    # A diagnostic that moves backEnd.pc changes the numbers r_rendererMetrics
    # reports while it is on, and the GL overlay's immediate-mode quads never
    # reach those counters either. Every overlay draw is emitted by the quad
    # helper, so both it and the entry point have to stay silent.
    quad = braced_body(
        shadow_map,
        "static void VK_ShadowMap_OverlayQuad( vkShadowOverlayDraw_t &draw,",
        "overlay quad emitter",
    )
    require(quad, "vkCmdDraw( draw.cmd, 6, 1, 0, 0 );", "the overlay emits its quads here")
    for source, name in ( ( overlay, "entry point" ), ( quad, "quad emitter" ) ):
        if "VK_Device_Count" in source:
            raise AssertionError(
                f"The overlay {name} must not account its own draws: it would"
                " move the renderer counters it exists to help read"
            )

    validate_shadow_debug_overlay_pipelines(executor)
    validate_shadow_debug_overlay_shaders()


def validate_shadow_debug_overlay_pipelines(executor: str) -> None:
    """The overlay's three pipelines and the layout they share."""

    require(
        executor,
        "typedef struct vkShadowOverlayPush_s {",
        "the overlay declares its own push block",
    )
    require_compact(
        executor,
        "overlayPushRange.size = sizeof( vkShadowOverlayPush_t );",
        "the overlay layout advertises its own push range",
    )
    # 128 bytes is the guaranteed maxPushConstantsSize; the overlay block must
    # stay inside it on every implementation, not just the ones tested.
    push_block = braced_body(
        executor,
        "typedef struct vkShadowOverlayPush_s {",
        "overlay push block",
    )
    vec4s = push_block.count("[ 4 ];")
    if vec4s * 16 > 128:
        raise AssertionError(
            f"The overlay push block is {vec4s * 16} bytes; the guaranteed"
            " maxPushConstantsSize is 128"
        )

    variant = braced_body(
        executor,
        "static VkPipeline VK_Exec_ShadowOverlayPipelineVariant( vkSpecialPipelineKind_t kind,",
        "overlay pipeline variant",
    )
    require_compact(
        variant,
        "vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;",
        "the overlay pipelines declare a vertex input state",
    )
    if "pVertexBindingDescriptions" in variant or "pVertexAttributeDescriptions" in variant:
        raise AssertionError(
            "The overlay generates its quad from gl_VertexIndex; binding a"
            " vertex buffer would make a diagnostic compete for the frame rings"
        )
    require_compact(
        variant,
        "GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA",
        "the overlay blends over the scene like the GL overlay's GL_State",
    )
    require_compact(
        variant,
        "vkExec.shadowOverlayPipelineLayout, false, false, target",
        "the overlay pipelines keep the scene's color attachment",
    )

    # Three variants: the two panels differ only in the view type they declare
    # for the raw sampler, and the text variant needs no sampler at all so the
    # "NO MAP" readout can draw with nothing bound.
    for kind in (
        "VK_SPECIAL_SHADOW_OVERLAY_PANEL",
        "VK_SPECIAL_SHADOW_OVERLAY_POINT_PANEL",
        "VK_SPECIAL_SHADOW_OVERLAY_TEXT",
    ):
        require(executor, kind, "the overlay pipeline kinds are distinct cache keys")
    require_compact(
        executor,
        "VkPipeline VK_Exec_ShadowOverlayPanelPipeline( bool pointLight ) {"
        " return pointLight"
        " ? VK_Exec_ShadowOverlayPipelineVariant( VK_SPECIAL_SHADOW_OVERLAY_POINT_PANEL,"
        " vkExec.shadowOverlayPointFragModule )"
        " : VK_Exec_ShadowOverlayPipelineVariant( VK_SPECIAL_SHADOW_OVERLAY_PANEL,"
        " vkExec.shadowOverlayFragModule ); }",
        "the light class picks the panel variant whose sampler view type matches",
    )
    require_compact(
        executor,
        "plci.setLayoutCount = 1; plci.pSetLayouts = &vkExec.shadowSetLayout;"
        " plci.pPushConstantRanges = &overlayPushRange;",
        "the overlay layout reuses the shadow receiver set layout at slot 0",
    )


def validate_shadow_debug_overlay_shaders() -> None:
    """The three overlay shaders and their committed SPIR-V registration."""

    panel = read("src/renderer/Vulkan/shaders/shadow_debug_overlay.frag")
    point_panel = read("src/renderer/Vulkan/shaders/shadow_debug_overlay_point.frag")
    text = read("src/renderer/Vulkan/shaders/shadow_debug_overlay_text.frag")
    vertex = read("src/renderer/Vulkan/shaders/shadow_debug_overlay.vert")

    require(
        vertex,
        "kCorners[gl_VertexIndex]",
        "the overlay quad comes from the vertex index, not a vertex buffer",
    )
    # Vulkan clip space already puts y = -1 at the top row, so the GL vertex
    # program's flip must NOT be reproduced here.
    require(
        vertex,
        "vec2 clip = pixel / extent * 2.0 - 1.0;",
        "top-left pixels map straight to Vulkan clip space",
    )

    # Binding 2 is the raw (compare-disabled, NEAREST) sampler. Binding 0 is
    # the LEQUAL compare sampler, whose result is a shadow test, not the
    # stored depth the panel is supposed to show.
    require(
        panel,
        "layout(set = 0, binding = 2) uniform sampler2D shadowRawMap;",
        "the projected panel reads stored depth through the raw sampler",
    )
    require(
        point_panel,
        "layout(set = 0, binding = 2) uniform samplerCube shadowRawMap;",
        "the point panel reads stored depth through the raw cube sampler",
    )
    for source, name in (
        (panel, "projected panel"),
        (point_panel, "point panel"),
        (text, "text"),
    ):
        if "binding = 0" in source or "Shadow " in source:
            raise AssertionError(
                f"The overlay {name} shader must not sample the compare"
                " sampler: a shadow-test result is not the stored depth"
            )

    # The "NO MAP" readout has to draw when there is no shadow resource at
    # all, so its shader may not statically use a descriptor.
    if "uniform sampler" in text:
        raise AssertionError(
            "The overlay text shader must declare no sampler, or the 'NO MAP'"
            " state would need a descriptor set that does not exist"
        )
    require(
        text,
        "const uvec2 kFont[44]",
        "the 5x7 font lives in exactly one shader",
    )
    for source, name in ((panel, "projected panel"), (point_panel, "point panel")):
        if "kFont" in source:
            raise AssertionError(
                f"The overlay {name} shader must not duplicate the font: the"
                " text variant owns every glyph and solid fill"
            )

    # Vulkan point cubes always store native depth (r_shadowMapPointHighPrecision
    # is OpenGL-only), so the packed two-channel decode the GL overlay needs
    # must not be carried over.
    if "UnpackDepth" in point_panel or "1.0 / 255.0" in point_panel:
        raise AssertionError(
            "Vulkan point cubes store native depth; the overlay must not decode"
            " the OpenGL packed-color encoding"
        )

    # The cascade grid must line up with the panel's own edges wherever in the
    # atlas the light's block landed, so it is computed in panel-local space
    # while only the sample coordinate comes from the block rect.
    require(
        panel,
        "vec2 sampleUv = mix(pc.uvRect.xy, pc.uvRect.zw, fragLocal);",
        "the sampled coordinate spans the light's atlas block",
    )
    require_compact(
        panel,
        "float tileIndex = floor(fragLocal.x * divisions)"
        " + floor(fragLocal.y * divisions) * divisions;",
        "the cascade grid is panel-local, not atlas-local",
    )
    if "uvRect" in panel.split("float tileIndex")[1]:
        raise AssertionError(
            "The panel's cascade grid must not depend on the block rect, or it"
            " would drift with the light's atlas allocation"
        )

    pin = read("tools/tests/vk_shader_header_pin.py")
    committed = read("src/renderer/Vulkan/shaders/gui_shaders_spv.h")
    for shader, array in (
        ("shadow_debug_overlay.vert", "vk_shadow_debug_overlay_vert_spv"),
        ("shadow_debug_overlay.frag", "vk_shadow_debug_overlay_frag_spv"),
        ("shadow_debug_overlay_point.frag", "vk_shadow_debug_overlay_point_frag_spv"),
        ("shadow_debug_overlay_text.frag", "vk_shadow_debug_overlay_text_frag_spv"),
    ):
        require(pin, f'"{shader}"', "every overlay shader is pinned to the committed header")
        require(committed, f"{array}[]", "every overlay shader is embedded in the committed header")


def validate_projection_cache_precision_and_derivatives() -> None:
    # Numerical regressions execute in rendererShadowProjectedDiagnosticSelfTest.
    # Pin both integrations so neither can revert to its quantized cache helper.
    for path, helper, signature in (
        ("src/renderer/draw_arb2.cpp", "static int RB_ShadowMapHashFloat(",
         "static int RB_ShadowMapBuildPassSignatureForView("),
        ("src/renderer/Vulkan/vk_ShadowMap.cpp", "static int VK_ShadowMap_HashFloat(",
         "static int VK_ShadowMap_BuildPassSignatureForView("),
    ):
        source = read(path)
        require_compact(braced_body(source, helper, path),
                        "return R_ShadowMapHashFloat( hash, value );", path)
        require(braced_body(source, signature, path),
                "R_ShadowMapProjectedStateHash( hash, projectedState )", path)

    if "static int R_ShadowMapHashFloat(" in read("src/renderer/Interaction.cpp"):
        raise AssertionError("Caster transforms must use the shared exact float hash")

    require_compact(read("src/renderer/Vulkan/vk_Interactions.cpp"),
                    "const bool shadowingEnabled = r_shadows.GetBool() "
                    "&& vLight->lightShader->LightCastsShadows() "
                    "&& ( vLight->lightDef == NULL || !vLight->lightDef->parms.noShadows )",
                    "authored no-shadows lights never require a shadow fallback")

    library = read("src/renderer/ModernGLShaderLibrary.cpp")
    if "dFdx(depth)" in library or "dFdy(depth)" in library:
        raise AssertionError("Shadow depth derivatives must not execute inside light/cascade branches")
    require(library, "ModernClusterPrepareShadowDerivatives(viewPosition);",
            "deferred receiver derivatives")
    if library.count("ModernClusterPrepareShadowDerivatives(ModernClusterFromEyeSpace(vViewPosition));") != 2:
        raise AssertionError("Opaque/alpha-test and transparent forward receivers both need derivatives")
    forward = library[library.index("if ( kind == MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE ||"):]
    require_order(forward, ("ModernClusterPrepareShadowDerivatives(", "if (texel.a <= 0.0) discard;"),
                  "forward derivatives precede alpha discard")
    require(library, "shadowMatrix * vec4(gModernShadowPositionDx, 0.0)",
            "directional derivative excludes depth-plane translation")


def validate_gl_shadow_coverage_contract() -> None:
    source = read("src/renderer/draw_arb2.cpp")
    schedule = braced_body(source, "static shadowMapSchedule_t RB_ShadowMapSchedulePass(", "GL scheduling")
    require(schedule, "shadowMapIncompleteStencilMask", "map-only casters override optional budgets")
    require(schedule, "shadowMapPrelightStencilRequiredMask", "prelight coverage participates in scheduling")
    require(schedule, "subviewPolicy >= 2 && !mapRequired", "subview stencil fallback requires coverage")
    require(schedule, "( budgetExhausted || admissionDenied || subviewDenied ) && !mapRequired",
            "budget/admission fallback requires coverage")
    # Changed membership (a stopped door starts moving or a portal reveals
    # another caster) must never turn a signature miss into resident reuse.
    denied = braced_body(schedule,
        "if ( ( budgetExhausted || admissionDenied || subviewDenied ) && !mapRequired )",
        "GL denied update")
    if "SHADOWMAP_SCHEDULE_REUSE" in denied or "CacheEntry" in denied:
        raise AssertionError("Budget/subview misses must not revive obsolete door depth")
    require(denied, "schedule.action = SHADOWMAP_SCHEDULE_FALLBACK;", "current complete stencil coverage")
    admission = braced_body(source, "static void RB_ShadowMapBuildUpdateAdmissions(", "GL admission")
    require(admission, "candidates[i].cost > remaining && g_shadowMapAdmittedLightCount > 0",
            "a two-pass light can make progress within a budget of one")
    require(read("src/renderer/Vulkan/vk_ShadowMap.h"), "VK_SHADOW_MAX_LIGHTS = 256;",
            "stock door/portal views exceed the old 64-light table")
    require(read("src/renderer/Vulkan/vk_ShadowMap.cpp"),
            "VK_SHADOW_MAX_ADMITTED_LIGHTS = VK_SHADOW_MAX_LIGHTS;",
            "update admission must cover the expanded light table")
    for chain, render in (("RB_ShadowMapDrawCasterChain", "RB_RenderShadowMap"),
                          ("RB_PointShadowMapDrawCasterChain", "RB_RenderPointShadowMap")):
        body = braced_body(source, f"static bool {chain}(", chain)
        require_compact(body, "if ( !RB_ShadowMapResolveCasterDrawData( surf, casterGeo, ambientCache ) ) { return false; }",
                        "any missing caster fails its ownership")
        render_body = braced_body(source, f"static bool {render}(", render)
        if chain == "RB_ShadowMapDrawCasterChain":
            # 82b5a343b: the projected light's still chains (primary and
            # secondary) are drawn together, without short-circuiting, so the
            # whole-light cache can store them before the moving chains join;
            # their result still decides the map, and a partial still scene is
            # never cached.
            require_compact(render_body,
                            f"const bool staticOk = {chain}( primaryCasters, cascadeIndex, useHashedAlpha ) "
                            f"& {chain}( secondaryCasters, cascadeIndex, useHashedAlpha ); "
                            "allCastersRendered &= staticOk;",
                            "all four caster chains participate")
            require_compact(render_body, "if ( wholeLightTile ) { // store the still scenery before moving casters join it if ( staticOk ) {",
                            "a partial still scene is never cached")
            dynamic = ("tertiaryCasters", "quaternaryCasters")
        else:
            dynamic = ("primaryCasters", "secondaryCasters", "tertiaryCasters", "quaternaryCasters")
        for casters in dynamic:
            require(render_body, f"allCastersRendered &= {chain}( {casters},", "all four caster chains participate")
        require(render_body, "return allCastersRendered;", "partial maps are never published or sampled")


def validate_map_investigation_repairs() -> None:
    interaction = read("src/renderer/Interaction.cpp")
    material = read("src/renderer/Material.cpp")
    for directive in ('else if ( !token.Icmp( "noShadows" ) )',
                      'else if ( !token.Icmp( "DECAL_MACRO" ) )'):
        policy = braced_body(material, directive, "authored shadow opt-out")
        require(policy, "MF_NOSHADOWS | MF_NOSHADOWS_EXPLICIT", "authored shadow opt-out provenance")
    stencil_policy = braced_body(interaction, "static bool R_TranslucentStencilCasterEligible(",
                                "translucent stencil admission")
    require(stencil_policy, "!shader->ExplicitlyDisablesShadows()", "translucent options preserve noShadows")
    for signature in ("void idInteraction::CreateInteraction(",
                      "static bool R_ShadowMapShaderCanCastStencilParityTranslucent("):
        require(braced_body(interaction, signature, "translucent caster policy consumer"),
                "R_TranslucentStencilCasterEligible(", "shared stencil/map translucent admission")
    moments = braced_body(interaction, "static bool R_ShadowMapMaterialPolicyCanCastTranslucent(",
                         "translucent moment admission")
    require(moments, "!policy.explicitlyDisablesShadows", "moment casters preserve authored opt-outs")
    require_compact(interaction, """
        const bool shadowMapCasterPolicyActive =
            r_shadows.GetBool() && r_useShadowMap.GetBool() &&
            ( !vLight->pointLight || vLight->parallel || r_shadowMapPointLights.GetBool() );
        """, "shadows-off frames must not latch missing-caster fallback")
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    point_pipeline = braced_body(executor, "VkPipeline VK_Exec_PointCasterPipeline(", "point caster pipeline")
    if "depthClampSupported" in point_pipeline:
        raise AssertionError("Point casters must clip geometry crossing the light origin")
    for shader in ("shadow_caster.frag", "shadow_point_caster.frag"):
        source = read("src/renderer/Vulkan/shaders/" + shader)
        body = braced_body(source, "void main()", shader)
        alpha = body.index("if (pc.params.x != 0.0)")
        if body.index("dFdx(") > alpha or body.index("dFdy(") > alpha:
            raise AssertionError(f"{shader}: caster derivatives must precede cutout discard")
    gl = read("src/renderer/draw_arb2.cpp")
    if "GL_SelectTextureNoClient( 6 + i )" in gl:
        raise AssertionError("Moment unit 8 must not index the eight-unit legacy state array")
    binding = braced_body(gl, "static void RB_ShadowMapBindMomentTexture(", "moment binding")
    require(binding, "unit < MAX_MULTITEXTURE_UNITS", "tracked moment unit bounds")
    require(binding, "glBindTexture( target,", "extra GLSL moment sampler binding")
    require(binding, "glActiveTextureARB( GL_TEXTURE0_ARB );", "extra sampler restores tracked active unit")


def validate_vulkan_receiver_scan_contract() -> None:
    # FPS-03: the Vulkan front end keeps a light's stencil volumes only while a
    # receiver may use authored GLSL lighting. A finished interaction's NULL
    # slot (no geometry, no shader, outside the light) receives nothing and must
    # not keep them; an unbuilt interaction stays unknown; an interaction being
    # built answers for every surface of its model. The verdict is memoized per
    # view light, so every interaction state change must reach the memo: it is
    # corrected from the interaction that changed (FPS-08), never left stale.
    light = read("src/renderer/tr_light.cpp")
    admission = braced_body(light, "bool R_ShadowMapLightWillUseShadowMaps(",
                            "front-end shadow-map stencil-elision admission")
    require_compact(admission, "if ( !R_ShadowMapReceiversAllowMaps( lightDef ) ) { return false; }",
                    "Vulkan receiver scan gates volume elision")
    if "surfaces[i].shader == NULL" in admission:
        raise AssertionError("a finished interaction's NULL slot must not keep every stencil volume of the light")
    scan = braced_body(light, "static bool R_ShadowMapReceiversAllowMaps(", "Vulkan receiver scan")
    # An unbuilt interaction that may still link receivers in this view keeps
    # the light unknown. Three cannot: an entity outside the view set, an
    # interaction already visited and left unbuilt, an entity the view does not
    # see. One still waiting for its visible entity's turn is answered by that
    # entity's model: the model itself when static, the remembered verdict of
    # the model it last drew when it animates.
    require_order(scan, ("vLight->shadowMapReceiverScanValid", "return vLight->shadowMapReceiverScanAllowsMaps;",
                         "VK_MaterialPrograms_NeedsStencilGeneration()",
                         "const idInteraction *blocker = R_ShadowMapReceiverScanBlocker( lightDef, generation );",
                         "const bool allowsMaps = blocker == NULL;",
                         "vLight->shadowMapReceiverScanValid = true;",
                         "vLight->shadowMapReceiverScanAllowsMaps = allowsMaps;",
                         "vLight->shadowMapReceiverScanBlocker = blocker;"),
                  "memoized Vulkan receiver scan remembers the interaction its verdict rests on")
    whole = braced_body(light, "static const idInteraction *R_ShadowMapReceiverScanBlocker(", "whole receiver scan")
    require_order(whole, ("inter = lightDef->firstInteraction; inter != NULL; inter = inter->lightNext",
                          "if ( R_ShadowMapInteractionBlocksMaps( inter, generation ) ) {", "return inter;", "return NULL;"),
                  "the whole scan stops at the first interaction that blocks maps")
    blocks = braced_body(light, "static bool R_ShadowMapInteractionBlocksMaps(", "one interaction's receiver verdict")
    require_order(blocks, ("if ( inter->IsDeferred() ) {",
                           "if ( entityDef->viewCount != tr.viewCount || inter->unbuiltVisitView == tr.viewCount ) {",
                           "return false;",
                           "if ( entityDef->viewEntity == NULL || entityDef->viewEntity->scissorRect.IsEmpty() ) {",
                           "return false;",
                           "if ( hModel != NULL && hModel->IsDynamicModel() == DM_STATIC && entityDef->parms.callback == NULL ) {",
                           "R_ShadowMapNoteEntityModel( entityDef, hModel );",
                           "if ( R_EntityReceiverVerdict( entityDef, generation, entityNeedsStencil )",
                           "&& !entityNeedsStencil ) {",
                           "return false;", "return true;",
                           "return R_InteractionReceiverNeedsStencil( inter, generation );"),
                  "an unbuilt interaction that may still gain receivers in the view keeps its light unknown")
    # One interaction changing corrects the memo in place. Allowed: only that
    # interaction can block. Blocked: the verdict stands while its blocker still
    # blocks, and is given up (never guessed) once it does not, or when the
    # blocker leaves the list. Outside a view's front end it is simply dropped.
    changed = braced_body(light, "void R_ShadowMapReceiverScanChanged(", "receiver scan correction")
    require_order(changed, ("lightDef->viewCount != tr.viewCount", "#ifdef OPENQ4_RENDERER_VK_MODULE",
                            "if ( tr.viewDef == NULL || inter == NULL || r_shadowMapReceiverScanIncremental.GetInteger() == 0 ) {",
                            "vLight->shadowMapReceiverScanValid = false;",
                            "const bool listed = !leavingList && ( inter->lightPrev != NULL || lightDef->firstInteraction == inter );",
                            "if ( vLight->shadowMapReceiverScanAllowsMaps ) {",
                            "if ( listed ) {",
                            "if ( R_ShadowMapInteractionBlocksMaps( inter, generation ) ) {",
                            "vLight->shadowMapReceiverScanAllowsMaps = false;",
                            "vLight->shadowMapReceiverScanBlocker = inter;",
                            "bool stillBlocked = blocker != NULL && ( blocker != inter || listed );",
                            "stillBlocked = R_ShadowMapInteractionBlocksMaps( blocker, generation );",
                            "if ( !stillBlocked ) {",
                            "vLight->shadowMapReceiverScanValid = false;",
                            "#else", "vLight->shadowMapReceiverScanValid = false;"),
                  "a changed interaction corrects the memoized verdict or gives it up")
    if "shadowMapReceiverScanAllowsMaps = true" in changed:
        raise AssertionError("only a whole scan may conclude that a light's receivers allow maps")
    model_verdict = braced_body(light, "static bool R_ModelReceiverNeedsStencil(", "whole-model receiver verdict")
    require_order(model_verdict, ("surf->geometry == NULL",
                                  "R_RemapShaderBySkin( surf->shader, parms.customSkin, parms.customShader ), NULL )",
                                  "return true;"),
                  "a model answers for every surface with geometry, under the entity's skin and shader")
    verdict = braced_body(light, "static bool R_InteractionReceiverNeedsStencil(", "per-interaction receiver verdict")
    require_order(verdict, ("if ( inter->buildModel != NULL ) {",
                            "R_ModelReceiverNeedsStencil( inter->buildModel, inter->entityDef->parms );",
                            "VK_MaterialPrograms_NeedsStencil( inter->surfaces[i].shader, NULL );"),
                  "building interactions answer for the whole model, built ones for their filled slots")
    # The remembered verdict is only as good as the identity it was taken for.
    entity_verdict = braced_body(light, "static bool R_EntityReceiverVerdict(", "remembered entity receiver verdict")
    require_order(entity_verdict, ("def->stencilReceiverGeneration != generation",
                                   "def->stencilReceiverModel != def->parms.hModel",
                                   "def->stencilReceiverSkin != def->parms.customSkin",
                                   "def->stencilReceiverShader != def->parms.customShader",
                                   "return false;", "needed = def->stencilReceiverNeeded;"),
                  "a remembered verdict stands only for the same model, skin, shader and program generation")
    note = braced_body(light, "void R_ShadowMapNoteEntityModel(", "entity receiver verdict recorder")
    require_order(note, ("#ifdef OPENQ4_RENDERER_VK_MODULE",
                         "def->stencilReceiverInstance == model",
                         "def->stencilReceiverInstanceFrame == def->dynamicModelFrameCount",
                         "def->stencilReceiverNeeded = R_ModelReceiverNeedsStencil( model, def->parms );"),
                  "the verdict is taken again from every model instance")
    require(braced_body(light, "void R_AddModelSurfaces(", "view entity submission"),
            "R_ShadowMapNoteEntityModel( vEntity->entityDef, model );",
            "a visible entity whose interactions are all culled still records its model")

    interaction = read("src/renderer/Interaction.cpp")
    for marker, context, report in (
            ("idInteraction *idInteraction::AllocAndLink(", "new unbuilt interaction",
             "R_ShadowMapReceiverScanChanged( ldef, interaction, false );"),
            ("void idInteraction::FreeSurfaces(", "freed surfaces",
             "R_ShadowMapReceiverScanChanged( this->lightDef, this, false );"),
            ("void idInteraction::Unlink(", "unlinked or emptied interaction",
             "R_ShadowMapReceiverScanChanged( this->lightDef, this, true );")):
        require(braced_body(interaction, marker, context), report,
                f"{context} reports itself to the memoized receiver scan")
    if "shadowMapReceiverScanValid" in interaction:
        raise AssertionError("only tr_light.cpp may write the receiver scan memo")
    # The scan may rest on the interaction that leaves: it has to hear before
    # the links go, and an allocation only once the interaction is on the list.
    require_order(braced_body(interaction, "void idInteraction::Unlink(", "unlinked or emptied interaction"),
                  ("R_ShadowMapReceiverScanChanged( this->lightDef, this, true );",
                   "this->lightDef->firstInteraction = this->lightNext;", "this->lightNext = this->lightPrev = NULL;"),
                  "an interaction leaving its light's list is reported while it is still on it")
    require_order(braced_body(interaction, "idInteraction *idInteraction::AllocAndLink(", "new unbuilt interaction"),
                  ("ldef->firstInteraction = interaction;", "R_ShadowMapReceiverScanChanged( ldef, interaction, false );"),
                  "a new interaction is reported once it is on its light's list")
    # Only an interaction AddActiveInteraction leaves unbuilt in this view may be
    # skipped; freeing its surfaces makes it unknown again.
    active = braced_body(interaction, "void idInteraction::AddActiveInteraction(", "interaction submission")
    require_order(active, ("struct unbuiltVisitMark_t {", "if ( inter->IsDeferred() ) {",
                           "inter->unbuiltVisitView = tr.viewCount;",
                           "R_ShadowMapReceiverScanChanged( inter->lightDef, inter, false );",
                           "} unbuiltVisitMark = { this };", "CreateInteraction( model );"),
                  "unbuilt-visit mark is recorded on every return of the only interaction builder")
    require_order(braced_body(interaction, "void idInteraction::FreeSurfaces(", "freed surfaces"),
                  ("this->numSurfaces = -1;", "this->unbuiltVisitView = -1;",
                   "R_ShadowMapReceiverScanChanged( this->lightDef, this, false );"),
                  "freed surfaces forget the unbuilt visit before the scan is told")
    create = braced_body(interaction, "void idInteraction::CreateInteraction(", "interaction creation")
    require_order(create, ("R_ShadowMapNoteEntityModel( entityDef, model );",
                           "buildModel = model;", "R_ShadowMapReceiverScanChanged( lightDef, this, false );",
                           "const bool suppressRegeneratedShadowVolume =", "buildModel = NULL;",
                           "R_ShadowMapReceiverScanChanged( lightDef, this, false );", "MakeEmpty();"),
                  "interaction creation brackets its slots with the build model")

    programs = read("src/renderer/Vulkan/vk_MaterialPrograms.cpp")
    for marker in ("void VK_MaterialPrograms_Reload()", "void VK_MaterialPrograms_Shutdown()"):
        require(braced_body(programs, marker, marker), "++nativeFamilyGeneration;",
                f"{marker} invalidates cached NeedsStencil verdicts")


def validate_live_cutout_and_point_culling_contract() -> None:
    gl = read("src/renderer/draw_arb2.cpp")
    cache_view = braced_body(gl, "bool RB_ShadowMapPrepareCacheView(", "shadow cache view ownership")
    require_compact(cache_view, "if ( viewDef == NULL || viewDef->renderWorld == NULL ) { return false; }",
                    "2D views must not evict the world shadow cache")
    require_order(cache_view, ("viewDef->renderWorld == NULL", "RB_ShadowMapForgetCacheWorld( renderWorld );"),
                  "ignore non-world views before cache mutation")
    interaction = read("src/renderer/Interaction.cpp")
    emitter = braced_body(interaction, "static bool R_CachedShouldSkipPointLightEmitterCaster(", "emitter exception")
    require_compact(emitter, "!( sint->shadowStencilEligible && !sint->shadowStencilUsesPrelight && sint->shadowTris != NULL )",
                    "real emitter blockers must remain in depth maps")
    for path, signature in (
        ("src/renderer/draw_arb2.cpp", "static int RB_ShadowMapBuildPassSignatureForView("),
        ("src/renderer/Vulkan/vk_ShadowMap.cpp", "static int VK_ShadowMap_BuildPassSignatureForView("),
    ):
        body = braced_body(read(path), signature, "static depth identity")
        for live_count in ("shadowMapDynamicCasterCount", "shadowMapAlphaCasterCount", "shadowMapCasterCount"):
            if live_count in body:
                raise AssertionError(f"{path}: live caster counts must not invalidate opaque static depth")
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    point = braced_body(vk, "static int VK_ShadowMap_DrawPointCasterChain(", "point face rejection")
    require_order(point, ("R_ShadowMapCasterOutsidePointFace", "VK_Exec_BindTriGeometry"),
                  "reject irrelevant faces before geometry binding/upload")
    # cascade and point-face rejection read the caster's bounds: a deformed surface carries
    # the bounds of its deformed vertices, not the zero box of its cleared allocation
    require_order(
        braced_body(read("src/renderer/tr_deform.cpp"), "static void R_FinishDeform(", "deform finish"),
        (
            "if ( !newTri || !ac || newTri->numVerts <= 0 ) {",
            "SIMDProcessor->MinMax( newTri->bounds[0], newTri->bounds[1], ac, newTri->numVerts );",
            "drawSurf->geo = newTri;",
        ),
        "deformed casters are culled by the bounds of their deformed vertices",
    )
    for gate_name in ("VK_ShadowMap_StaticCacheable", "VK_ShadowMap_StaticCacheableReadOnly"):
        gate = braced_body(vk, "static bool " + gate_name + "(", gate_name)
        if "shadowMapAlphaCasterCount > 0" in gate:
            raise AssertionError("Live cutouts must allow projected static depth composition")
    prepare = braced_body(vk, "int VK_ShadowMap_PrepareViewLights(", "prepare shadow maps")
    if "VK_ShadowMap_ReportViewCache" in prepare:
        raise AssertionError("Reports before rendering hide actual cube-face and composition costs")
    diagnostics = braced_body(vk, "void VK_ShadowMap_DebugOverlayDraw(", "completed-view diagnostics")
    require_order(diagnostics, ("VK_ShadowMap_ReportViewCache", "!r_shadowMapDebugOverlay.GetBool()"),
                  "completed-view reports work with visual overlay disabled")


def validate_translucent_moment_contract() -> None:
    """r_shadowMapTranslucentMoments on Vulkan: the GL moment caster and
    resolve, a frame-boundary moment atlas, and both receivers."""
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")

    available = braced_body(shadow_map, "bool VK_ShadowMap_TranslucentMomentsAvailable(",
                            "Vulkan moment tier")
    for token in ("VK_ShadowMap_MomentsRequested()", "vkShadow.momentAtlasFailedSize == 0",
                  "VK_Exec_MomentCasterModulesReady()"):
        require(available, token, "Vulkan moment tier")
    require(braced_body(shadow_map, "static bool VK_ShadowMap_MomentsRequested(", "moment request"),
            "r_shadowMapTranslucentMoments.GetBool()", "moment request")

    # Every shadow set names the atlas, so it changes only idle, at a frame
    # boundary, and its views are swapped out before they are destroyed.
    lifecycle = braced_body(shadow_map, "static void VK_ShadowMap_UpdateMomentAtlas(",
                            "moment atlas lifecycle")
    require_order(lifecycle, (
        "VK_ShadowMap_EnsureMomentPlaceholder()",
        "vkDeviceWaitIdle( vkCtx.device );",
        "VK_ShadowMap_PublishMomentViews();",
        "VK_ShadowMap_DestroyMomentAtlas();",
        "VK_ShadowMap_CreateMomentAtlas( wantedSize )",
        "VK_ShadowMap_PublishMomentViews();",
    ), "moment atlas lifecycle")
    require_order(braced_body(shadow_map, "void VK_ShadowMap_BeginFrame(", "shadow frame begin"), (
        "VK_GuiExecutor_FrameIsOpen()",
        "VK_ShadowMap_UpdateMomentAtlas();",
    ), "moment atlas at the frame boundary")
    require(braced_body(shadow_map, "static void VK_ShadowMap_RecordMomentClear(", "moment clear"),
            "VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL", "moment images start cleared and sampleable")

    # GL RB_RenderTranslucentShadowMap state: clear, ONE/ONE, no depth, back
    # faces culled, after the depth maps and before main rendering resumes.
    render = braced_body(shadow_map, "static void VK_ShadowMap_RenderMoments(", "moment pass")
    require_order(render, (
        "VK_ShadowMap_MomentBarrier( cmd, true );",
        "colors[ i ].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;",
        "vkCmdSetDepthTestEnable( cmd, VK_FALSE );",
        "vkCmdSetCullMode( cmd, VK_CULL_MODE_BACK_BIT );",
        "VK_FRONT_FACE_CLOCKWISE",
        "VK_FRONT_FACE_COUNTER_CLOCKWISE",
        "vkCmdEndRendering( cmd );",
        "VK_ShadowMap_MomentBarrier( cmd, false );",
    ), "moment pass state")
    require_order(braced_body(shadow_map, "bool VK_ShadowMap_RenderAtlas(", "shadow atlas render"), (
        "VK_Exec_EndMainRendering();",
        "VK_ShadowMap_RenderMoments( cmd, ctx.slot, whiteSet );",
        "VK_Exec_BeginMainRendering( false );",
    ), "moments between the depth maps and the resumed scope")
    require(braced_body(shadow_map, "static bool VK_ShadowMap_PassHasCasters(", "pass casters"),
            "VK_ShadowMap_PassHasTranslucentCasters( vLight, receiverPass )",
            "a translucent-only pass still maps (GL RB_ShadowMapRunPass)")
    require(braced_body(shadow_map, "int VK_ShadowMap_PrepareViewLights(", "prepare lights"),
            "VK_ShadowMap_AllocateMomentBlocks();", "moment blocks per view")
    # depthUV addresses the image the receivers sample: the atlas, or the pass's
    # own resident block when it is read where it lives
    require_order(
        braced_body(shadow_map, "static int VK_ShadowMap_PackMomentBlocks(", "moment packing"),
        (
            "const int depthEdge = pass.residentSet != VK_NULL_HANDLE",
            "? light.tileSize * atlasDiv : vkShadow.atlasSize;",
            "pass.momentAtlas[ 0 ] = scale * (float)depthEdge * invMoment;",
        ),
        "projected moment blocks mirror their depth blocks",
    )

    pipeline = braced_body(executor, "VkPipeline VK_Exec_MomentCasterPipeline(", "moment pipeline")
    for token in ("target.colorCount = 3;", "VK_FORMAT_R16G16B16A16_SFLOAT",
                  "GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE, vkExec.fogBlendPipelineLayout",
                  "offsetof( idDrawVert, color )"):
        require(pipeline, token, "moment caster pipeline")
    # the atlas sets, and the one writer of every cube and resident-tile set
    for writer in ("bool VK_Exec_UpdateShadowAtlasDescriptors(", "bool VK_Exec_WriteShadowImageSet("):
        body = braced_body(executor, writer, writer)
        require(body, "VK_Exec_ShadowMomentViewsPublished()", writer)
        require(body, "VK_Exec_WriteShadowMomentBindings(", writer)

    for writer_token in ("memcpy( block.momentAtlas, passState->momentAtlas",
                         "memcpy( pointBlock.momentRect, passState->momentAtlas"):
        require(interactions, writer_token, "receiver moment mapping")

    caster = read("src/renderer/Vulkan/shaders/shadow_moment_caster.glsl")
    require_compact(caster, "outMomentR = vec4(tau.r, tau.r * d, tau.r * d2, tau.r * d2 * d);",
                    "GL moment layout")
    resolve = read("src/renderer/Vulkan/shaders/shadow_moment_resolve.glsl")
    require_compact(resolve, "return exp(-min(tau * max(params.x, 0.0), 16.0));", "GL moment resolve")
    projected = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    point = read("src/renderer/Vulkan/shaders/interaction_shadow_point.frag")
    require(projected, "layout(set = 7, binding = 5) uniform sampler2D shadowMomentMapB;", "projected moments")
    require(projected, "light *= SampleTranslucentShadow();", "projected classic receiver")
    require(projected, "packed *= SampleTranslucentShadow();", "projected PBR receiver")
    require(point, "layout(set = 7, binding = 5) uniform sampler2D shadowMomentMapB;", "point moments")
    require(point, "light *= SamplePointTranslucentShadow();", "point classic receiver")
    require(point, "packed *= SamplePointTranslucentShadow();", "point PBR receiver")


def validate_point_cache_parity_and_receiver_cost_contract() -> None:
    """Point lights are the dominant shadowing class in Quake 4. Their cube
    cache must hold a whole dense view, compose live casters over static
    depth instead of re-rendering six faces, and never thrash; diagnostics
    must cost nothing while they are off; the receiver must not pay for
    fragments the light does not reach; and the stencil rules mapped lights
    replace (prelight-only lights, the prelight's global ownership) must hold.
    """
    classification_h = read("src/renderer/ShadowMapClassification.h")
    classification = read("src/renderer/ShadowMapClassification.cpp")
    gl = read("src/renderer/draw_arb2.cpp")
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    init = read("src/renderer/RenderSystem_init.cpp")
    interaction = read("src/renderer/Interaction.cpp")

    require(classification_h, "static const int SHADOWMAP_POINT_CACHE_MAX_SLOTS = 96;",
        "point cube cache record bound")
    require(classification_h, "static const int SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS = 12;",
        "point cube cache budget floor")
    slot_limit = braced_body(classification, "int R_ShadowMapPointCacheSlotLimitFor(",
        "point cache slot policy")
    require_order(
        slot_limit,
        (
            "requested <= SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS",
            "return requested;",
            "budgetBytes / entryBytes",
            "Max( SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS, budgetSlots )",
        ),
        "point cache slot policy",
    )
    require(init, 'idCVar r_shadowMapPointCacheSize( "r_shadowMapPointCacheSize", "64"',
        "point cache default holds a dense view")
    require(init, 'idCVar r_shadowMapPointCacheMegs( "r_shadowMapPointCacheMegs", "512"',
        "point cache memory bound")
    migration = braced_body(init, "static void R_MigrateLegacyShadowMapPointCacheSize(",
        "legacy twelve-slot migration")
    require_order(
        migration,
        (
            "r_shadowMapPointCacheDefaultsMigrated.GetBool()",
            "r_shadowMapPointCacheSize.GetInteger() == 12",
            "r_shadowMapPointCacheSize.SetInteger( 64 );",
            "r_shadowMapPointCacheDefaultsMigrated.SetBool( true );",
        ),
        "legacy twelve-slot migration",
    )
    require(init, "R_MigrateLegacyShadowMapPointCacheSize();", "migration runs at startup")

    require_compact(gl, "g_pointShadowMapCache[SHADOWMAP_POINT_CACHE_MAX_SLOTS];",
        "GL point cache records")
    gl_limit = braced_body(gl, "static int RB_ShadowMapPointCacheSlotLimit( void ) {",
        "GL point cache slot limit")
    require(gl_limit, "R_ShadowMapPointCacheSlotLimit( RB_ShadowMapPointSizeValue(),",
        "GL point cache slot limit")
    # Neither backend may evict a cube a light still on screen is using: the
    # victim misses later in the same view and evicts the next one in turn.
    gl_alloc = braced_body(gl, "static pointShadowMapCacheEntry_t *RB_ShadowMapAllocPointCacheEntry(",
        "GL point cache allocation")
    require_order(
        gl_alloc,
        (
            "if ( !entry->valid ) {",
            "entry->lastUsedFrame >= tr.frameCount - 1",
            "continue;",
            "if ( !allowEviction || oldest == NULL ) {",
        ),
        "GL point cache allocation",
    )
    vk_alloc = braced_body(vk, "static int VK_ShadowMap_AllocPointCacheEntry(",
        "Vulkan point cache allocation")
    require_order(
        vk_alloc,
        (
            "if ( entry.reserved ) {",
            "if ( !entry.valid ) {",
            "entry.lastUsedFrame >= backEnd.frameCount - 1",
            "continue;",
        ),
        "Vulkan point cache allocation",
    )
    gl_recycle = braced_body(gl, "static pointShadowMapCacheEntry_t *RB_ShadowMapRecyclePointCacheEntry(",
        "GL point cache same-light recycle")
    require_order(
        gl_recycle,
        (
            "entry->lightIndex == lightIndex",
            "entry->passKind == static_cast<int>( passKind )",
            "entry->lastUsedFrame != tr.frameCount",
            "newest->valid = false;",
        ),
        "GL point cache same-light recycle",
    )

    # GL composes live casters over a copy of the cached static cube.
    gl_cacheable = braced_body(gl, "static bool RB_ShadowMapStaticCacheable(",
        "GL static cacheability")
    require_compact(
        gl_cacheable,
        """const bool dynamicsDefeatCache = pointLight && vLight->shadowMapDynamicCasterCount > 0
        && !RB_ShadowMapPointComposeAvailable();""",
        "GL point lights compose instead of defeating the cache",
    )
    gl_point_render = braced_body(gl, "static bool RB_RenderPointShadowMap(",
        "GL point cube render modes")
    require_order(
        gl_point_render,
        (
            "const bool composeMode = renderMode == SHADOWMAP_RENDER_COMPOSE_DYNAMIC;",
            "!RB_ShadowMapPointCacheEntryStorageValid( composeFrom )",
            "g_shadowMapStats.composePasses++;",
            "g_shadowMapStats.shadowMapUpdates++;",
            "composeFrom->renderTexture->MakeCurrent( cubeFace )",
            "glBlitFramebuffer( 0, 0, shadowMapWidth, shadowMapHeight,",
            "glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );",
            "if ( drawStaticChains ) {",
            "if ( drawDynamicChains ) {",
        ),
        "GL point cube compose",
    )
    gl_run_pass = braced_body(gl, "static void RB_ShadowMapRunPass(", "GL shadow pass driver")
    require_order(
        gl_run_pass,
        (
            "schedule.pointEntry != NULL && RB_ShadowMapPointComposeAvailable()",
            "SHADOWMAP_RENDER_COMPOSE_DYNAMIC, schedule.pointEntry );",
            "composePlanned ? SHADOWMAP_RENDER_STATIC_ONLY : SHADOWMAP_RENDER_FULL;",
            "SHADOWMAP_RENDER_COMPOSE_DYNAMIC, schedule.pointEntry );",
        ),
        "GL point compose scheduling",
    )
    gl_pass_kind = braced_body(gl, "static shadowMapPassKind_t RB_ShadowMapCachePassKind(",
        "GL cache ownership identity")
    require_order(
        gl_pass_kind,
        (
            "const bool bakesDynamics = vLight->localShadowMapDynamicCasters != NULL",
            "&& R_ClassifyShadowMapLight( vLight ).pointLight",
            "&& !RB_ShadowMapPointComposeAvailable();",
            "return R_ShadowMapOwnershipsShareResidentDepth(",
            "vLight->localShadowMapCasters != NULL,",
            "vLight->localTranslucentShadowMapCasters != NULL,",
            "vLight->localShadowMapDynamicCasters != NULL,",
            "!bakesDynamics )",
            "? SHADOWMAP_PASS_GLOBAL : passKind;",
        ),
        "composed ownerships share one static entry",
    )

    # Timer queries exist for the report; they must not run without it.
    gl_timers = braced_body(gl, "static bool RB_ShadowMapGpuTimerQueriesAvailable( void ) {",
        "GL shadow timer query gate")
    require_order(
        gl_timers,
        (
            "!r_shadowMapGpuTimerQueries.GetBool()",
            "r_shadowMapReport.GetInteger() <= 0 && !r_shadowMapDebugOverlay.GetBool()",
            "return false;",
        ),
        "GL shadow timer query gate",
    )
    gl_restore = braced_body(gl, "static void RB_ShadowMapRestoreViewViewport( void ) {",
        "GL view viewport restore")
    require_order(
        gl_restore,
        ("RB_TileOffsetX() + backEnd.viewDef->viewport.x1", "RB_TileOffsetY() + backEnd.viewDef->viewport.y1"),
        "shadow passes restore the tiled-capture offset",
    )
    if gl.count("RB_ShadowMapRestoreViewViewport();") != 5:
        raise AssertionError("every GL shadow-map pass must restore the view viewport through the shared helper")

    # A caster stays live for a quarter second of frames, not one frame.
    require(classification_h, "static const int SHADOWMAP_DYNAMIC_CASTER_WINDOW_MSEC = 250;",
        "live caster window")
    dynamic = braced_body(interaction, "static bool R_ShadowMapCasterIsDynamic(",
        "live caster classification")
    require(dynamic, "const int recentFrame = R_ShadowMapLiveCasterSinceFrame();",
        "live caster window spans a game tic at any display rate")
    require(read("src/renderer/RenderSystem.cpp"), "R_ShadowMapBeginFrame( Sys_Milliseconds() );",
        "live caster window follows rendered frames")
    # The window is counted in frames from a frame time that drops at once on
    # a fast frame, so it can grow by several frames between two frames. Taken
    # afresh each frame as "this frame less the window", a caster that had
    # just aged out was live again for a frame or two, and each visit took it
    # out of its lights' static maps and put it back. The frame a change must
    # postdate therefore never moves back.
    if "tr.frameCount - R_ShadowMapDynamicCasterFrames()" in interaction:
        raise AssertionError("The live caster window must be read through R_ShadowMapLiveCasterSinceFrame")
    classification_cpp = read("src/renderer/ShadowMapClassification.cpp")
    require_order(
        braced_body(classification_cpp, "int R_ShadowMapAdvanceLiveCasterSince(", "live caster window latch"),
        (
            "const int fromWindow = frame - windowFrames;",
            "if ( frame < updatedFrame ) {",
            "return fromWindow;",
            "return Max( liveSince, fromWindow );",
        ),
        "the oldest live frame never moves back, except when the frame counter starts again",
    )
    require_order(
        braced_body(classification_cpp, "void R_ShadowMapBeginFrame(", "live caster window per frame"),
        (
            "R_ShadowMapUpdateFrameWindows( nowMsec );",
            "shadowMapLiveCasterSinceFrame = R_ShadowMapAdvanceLiveCasterSince(",
            "tr.frameCount, shadowMapDynamicCasterFrames );",
            "shadowMapLiveCasterUpdatedFrame = tr.frameCount;",
        ),
        "the latch advances once a frame, from the window of that frame",
    )
    require_order(
        braced_body(classification_cpp, "bool R_ShadowMapCachePolicySelfTest(", "cache policy self-test"),
        (
            "liveSince = R_ShadowMapAdvanceLiveCasterSince( liveSince, updated, frame, 15 );",
            "if ( liveSince != 985 ) {",
            "const int next = R_ShadowMapAdvanceLiveCasterSince( liveSince, updated, frame, 30 );",
            "if ( next < liveSince || next != Max( 985, frame - 30 ) ) {",
            "R_ShadowMapAdvanceLiveCasterSince( liveSince, updated, 1041, 4 ) != 1037",
            "R_ShadowMapAdvanceLiveCasterSince( liveSince, updated, 10, 30 ) != -20",
        ),
        "the latch is exercised by the in-engine self-test",
    )
    require(read("src/renderer/ModernShadowPlanner.cpp"), "R_ShadowMapCachePolicySelfTest()",
        "cache policy self-test runs with the shadow diagnostics")

    # Stencil rules a mapped light replaces.
    per_surface = braced_body(interaction, "bool R_ShadowMapsNeedPerSurfaceStencilVolumes(",
        "prelight-only lights keep their prelight")
    require(per_surface, "lightDef->parms.noShadows || lightDef->parms.noDynamicShadows",
        "prelight-only lights keep their prelight")
    require_order(
        interaction,
        (
            "const bool prelightOwnsShadows =",
            "r_useOptimizedShadows.GetBool() &&",
            "entityDef->parms.hModel->IsStaticWorldModel() &&",
            "R_LightHasRealPrelightModel( lightDef->parms );",
            "const bool materialNoSelfShadow = !prelightOwnsShadows",
            "&& R_InteractionMaterialNoSelfShadow( entityDef, shadowShader, shadowMapCasterPolicyActive );",
        ),
        "static world under a prelit light keeps the prelight's global ownership",
    )
    # 3f1bec35e (#238): the material's noSelfShadow flag still decides
    # ownership, except for opted-in skinned models under a mapped light.
    require_compact(
        braced_body(interaction, "static bool R_InteractionMaterialNoSelfShadow(", "material noSelfShadow ownership"),
        "if ( !material->TestMaterialFlag( MF_NOSELFSHADOW ) ) { return false; }",
        "a material without noSelfShadow never takes its ownership",
    )
    # #237: the world gun in a player's hands asks for the entity-level
    # noSelfShadow its owner's body and head ask for, or the self-shadow
    # option promotes the gun alone onto noSelfShadow props.
    weapon = read("src/game/Weapon.cpp")
    require(
        braced_body(weapon, "void rvWeapon::InitWorldModel( void ) {", "world model setup"),
        "worldModelRenderEntity->noSelfShadow = true;",
        "a player's world gun keeps its owner's noSelfShadow rule when it is set up",
    )
    require(
        braced_body(weapon, "void rvWeapon::Think ( void ) {", "weapon think"),
        "worldModel->GetRenderEntity()->noSelfShadow = true;",
        "a player's world gun keeps its owner's noSelfShadow rule after a restore",
    )
    require(read("src/game/Player.cpp"), "renderEntity.noSelfShadow = true;",
        "a player's body keeps the entity-level noSelfShadow rule")
    require_compact(
        read("src/game/gamesys/SysCvar.cpp"),
        """return cvarSystem->GetCVarBool( "r_useShadowMap" )
        && cvarSystem->GetCVarBool( "r_shadowMapPointLights" );""",
        "corpse shadows need every light class mapped",
    )

    # Receivers: no shadow work for unlit fragments, a balanced five-tap ring,
    # and the default nine taps as one pass over a four-by-four texel block.
    gl_point = read("content/baseoq4/pak0/glprogs/shadow_point_interaction.fs")
    gl_projected = read("content/baseoq4/pak0/glprogs/shadow_interaction.fs")
    vk_point = read("src/renderer/Vulkan/shaders/interaction_shadow_point.frag")
    vk_projected = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    require_order(
        gl_point,
        (
            "float SamplePointShadowGrid( vec3 direction, float depth ) {",
            "perTexel = 4.0 * depth * texelScale * ( planeSlope + texelScale ) >= bias * 0.5;",
            "return lit * ( 1.0 / 9.0 );",
            "PointShadowPlaneCompare( texel, depth, bias, texelScale );",
            "return lit * ( 1.0 / 9.0 );",
            "return SamplePointShadowGrid( direction, depth );",
            # PBR: only the reached fragments (or a debug view) filter
            "bool pbrLit = max( pbrReach.r, max( pbrReach.g, pbrReach.b ) ) > 0.0 || ShadowVisualDebugMode();",
            "pbrShadow = vec3( 1.0 ) * SamplePointShadow() * SamplePointTranslucentShadow();",
            # classic: unlit fragments leave before any shadow work, and a
            # debug view shows every fragment from the cube itself
            "bool debugView = ShadowVisualDebugMode();",
            "if ( !debugView && max( lightAtten.r, max( lightAtten.g, lightAtten.b ) ) <= 0.0 ) {",
            "discard;",
            "bool lit = max( light.r, max( light.g, light.b ) ) > 0.0;",
            "if ( !lit && !debugView ) {",
            "discard;",
            "if ( debugView ) {",
            "gl_FragColor = PointShadowDebugOutput();",
            "light *= SamplePointShadow();",
        ),
        "GL point receiver grid kernel and unlit early-out",
    )
    # (that view reads no state the filter leaves behind)
    require_order(
        braced_body(gl_point, "vec4 PointShadowDebugOutput()", "GL point debug views"),
        (
            "float depth = length( vPointShadowVector ) / uPointShadowFar;",
            "vec3 direction = SafeNormalize( vPointShadowVector );",
            "float storedDepth = RawPointShadowDepth( direction );",
        ),
        "the GL point debug views sample the cube themselves",
    )
    require_order(
        vk_point,
        (
            "float SamplePointShadowGrid(vec3 direction, float depth) {",
            "perTexel = 4.0 * depth * texelScale * (planeSlope + texelScale) >= bias * 0.5;",
            "PointShadowPlaneCompare(texel, depth, bias, texelScale);",
            "return SamplePointShadowGrid(direction, depth);",
            "bool lit = max(reach.r, max(reach.g, reach.b)) > 0.0 || ShadowVisualDebugMode();",
            "shadowFactor = SampleShadowFactor();",
            "bool debugView = ShadowVisualDebugMode();",
            "bool lit = max(light.r, max(light.g, light.b)) > 0.0;",
            "if (lit || debugView) {",
            "light *= SampleShadowFactor();",
        ),
        "Vulkan point receiver grid kernel and unlit early-out",
    )
    require_order(
        gl_projected,
        (
            "bool pbrLit = max( pbrReach.r, max( pbrReach.g, pbrReach.b ) ) > 0.0 || ShadowVisualDebugMode();",
            "pbrShadowInfo = SampleShadow();",
            "bool debugView = ShadowVisualDebugMode();",
            "if ( !debugView && max( lightAtten.r, max( lightAtten.g, lightAtten.b ) ) <= 0.0 ) {",
            "discard;",
            "bool lit = max( light.r, max( light.g, light.b ) ) > 0.0;",
            "if ( !lit && !debugView ) {",
            "discard;",
            "if ( lit || debugView ) {",
            "shadowInfo = SampleShadow();",
        ),
        "GL projected receiver unlit early-out",
    )
    require_order(
        vk_projected,
        (
            "bool lit = max(reach.r, max(reach.g, reach.b)) > 0.0 || ShadowVisualDebugMode();",
            "shadowFactor = SampleShadowFactor();",
            "bool debugView = ShadowVisualDebugMode();",
            "bool lit = max(light.r, max(light.g, light.b)) > 0.0;",
            "if (lit || debugView) {",
            "light *= SampleShadowFactor();",
        ),
        "Vulkan projected receiver unlit early-out",
    )
    # the ring's second pair is the first pair mirrored through the centre
    for shader, ring_taps, context in (
        (
            gl_point,
            (
                "direction + tapTangent * o1.x + tapBitangent * o1.y",
                "direction + tapTangent * o2.x + tapBitangent * o2.y",
                "direction - tapTangent * o1.x - tapBitangent * o1.y",
                "direction - tapTangent * o2.x - tapBitangent * o2.y",
                "return shadow * ( 1.0 / 5.0 );",
            ),
            "GL point",
        ),
        (
            gl_projected,
            (
                "clamp( uv + o1 * tap, clampMin, clampMax ), ringCompareDepth );",
                "clamp( uv + o2 * tap, clampMin, clampMax ), ringCompareDepth );",
                "clamp( uv - o1 * tap, clampMin, clampMax ), ringCompareDepth );",
                "clamp( uv - o2 * tap, clampMin, clampMax ), ringCompareDepth );",
                "return vec4( shadow * ( 1.0 / 5.0 ), localUv.x, localUv.y, depth );",
            ),
            "GL projected",
        ),
    ):
        require_order(
            shader,
            (
                "if ( uShadowFilterTaps <= 5.0 ) {",
                "o1 = rotation * kShadowFiveTapRingA;",
                "o2 = rotation * kShadowFiveTapRingB;",
            ) + ring_taps,
            f"{context} receiver balanced five-tap ring",
        )
    require(
        read("content/baseoq4/pak0/glprogs/shadow_point_caster.fs"),
        "clamp( depth, 0.0, 65024.0 / 65025.0 )",
        "packed point depth cannot wrap to the nearest value at the far envelope",
    )


def validate_stencil_elision_contract() -> None:
    """A mapped light sheds the stencil work it no longer draws.

    Three things kept that from happening for most lights: a prelit light
    never shed anything, a dynamic model's volumes were never left out
    (the test looked at the instantiated snapshot, which is always static),
    and a caster the camera had moved away from dropped out of the map while
    its volume stayed, which read as a caster the map cannot hold and turned
    the light to stencil for good.
    """
    light = read("src/renderer/tr_light.cpp")
    interaction = read("src/renderer/Interaction.cpp")
    classification = read("src/renderer/ShadowMapClassification.cpp")
    classification_h = read("src/renderer/ShadowMapClassification.h")

    require(read("src/renderer/tr_local.h"),
            "bool R_ShadowMapLightWillUseShadowMaps( const idRenderLightLocal *lightDef, const bool applySubviewPolicy = true );",
            "the admission can be asked for every view of the frame")
    admission = braced_body(light, "bool R_ShadowMapLightWillUseShadowMaps(",
                            "front-end shadow-map stencil-elision admission")
    require_compact(admission,
        """if ( applySubviewPolicy && tr.viewDef != NULL && tr.viewDef->isSubview
                && r_shadowMapSubviewPolicy.GetInteger() > 0 ) {""",
        "only the subview clause differs between the views of a frame")

    # The atlas is allocated per view; an atlas light sheds its volumes only
    # when every atlas light of the view is certain of a block: two each at
    # the smallest tile it may be given, which is the most the finished view
    # can ask for (validate_atlas_tile_assignment_contract pins the rest).
    holds = braced_body(light, "static bool R_ShadowMapAtlasHoldsView(", "per-view atlas capacity")
    require_order(
        holds,
        (
            "const viewDef_t *viewDef = tr.viewDef != NULL ? tr.viewDef : backEnd.viewDef;",
            "const int count = R_ShadowMapGatherAtlasRequests( viewDef, false, atlasSize, requests, NULL );",
            "cachedHolds = count >= 0 && R_ShadowMapFitAtlasTiles( atlasSize, requests, count );",
        ),
        "two blocks at the smallest tile for every atlas light of the view against what the atlas holds",
    )
    require(classification_h, "int R_ShadowMapAtlasBlockCapacity( int atlasSize, int tileSize, int atlasDiv );",
            "shared atlas capacity policy")
    capacity = braced_body(classification, "int R_ShadowMapAtlasBlockCapacity(", "atlas block capacity")
    require_order(capacity, ("R_ShadowMapAtlasBlockEdge( tileSize, atlasDiv )", "R_ShadowMapAtlasRootEdge( atlasSize )",
                             "return 0;", "rootEdge / blockEdge", "perRow * perRow"), "atlas block capacity")
    selftest = braced_body(classification, "bool R_ShadowMapCachePolicySelfTest(", "shared policy self-test")
    for case in ("R_ShadowMapAtlasBlockCapacity( 4096, 2048, 1 ) != 4",
                 "R_ShadowMapAtlasBlockCapacity( 8192, 4096, 1 ) != 4",
                 "R_ShadowMapAtlasBlockCapacity( 4096, 1024, 1 ) != 16",
                 "R_ShadowMapAtlasBlockCapacity( 16384, 4096, 2 ) != 4"):
        require(selftest, case, "the self-test pins each preset's atlas capacity")

    # Dynamic volumes are left out by the entity's own model, and come back
    # when the light returns to stencil.
    #
    # So are the volumes under a light that moves. Every interaction of such
    # a light is built again each time it moves, static geometry included,
    # and under a shadow map none of those volumes is drawn: storage2's
    # spinning alarm lights built 27 a frame. The mark is the engine's own
    # (lightHasMoved, which also drops the light's prelight), not the moving
    # window: a light that settles keeps the surfaces it was given, and they
    # are built again with volumes if it returns to stencil.
    #
    # A static model under a light that never moved keeps its volumes. They
    # are built once and make that light's stencil fallback instant.
    create = braced_body(interaction, "void idInteraction::CreateInteraction(", "interaction creation")
    require_order(
        create,
        (
            "shadowVolumesSuppressed = false;",
            """const bool entityModelIsDynamic =
                entityDef->parms.hModel != NULL &&
                entityDef->parms.hModel->IsDynamicModel() != DM_STATIC;""",
            """const bool volumeIsRegenerated =
                entityModelIsDynamic || lightDef->lightHasMoved;""",
            "if ( suppressRegeneratedShadowVolume ) {",
            "interactionGenerated = true;",
            "shadowVolumesSuppressed = true;",
            "} else if ( sint->shadowStencilEligible ) {",
        ),
        "volumes that are regenerated with their interaction are left out while the light renders shadow maps",
    )
    update_light = braced_body(read("src/renderer/RenderWorld.cpp"), "void idRenderWorldLocal::UpdateLightDef(",
                               "light update")
    require_order(
        update_light,
        (
            "light->lightHasMoved = true;",
            "light->lastMovedFrameNum = tr.frameCount;",
            "R_FreeLightDefDerivedData( light );",
        ),
        "a light that moves is marked before its interactions are freed",
    )
    if "model->IsDynamicModel() != DM_STATIC" in create:
        raise AssertionError(
            "The instantiated snapshot is always static: ask the entity's own model whether it is dynamic"
        )
    active = braced_body(interaction, "void idInteraction::AddActiveInteraction(", "interaction submission")
    require_order(
        active,
        (
            "dynamicModelFrameCount = entityDef->dynamicModelFrameCount;",
            """if ( !IsDeferred() && shadowVolumesSuppressed
                    && !R_ShadowMapLightWillUseShadowMaps( lightDef, false ) ) {
                FreeSurfaces();
            }""",
            "if ( IsDeferred() ) {",
            "CreateInteraction( model );",
        ),
        "surfaces built without volumes are built again when the light returns to stencil",
    )
    for marker, context in (("idInteraction::idInteraction( void ) {", "new interaction"),
                            ("idInteraction *idInteraction::AllocAndLink(", "linked interaction"),
                            ("void idInteraction::FreeSurfaces(", "freed surfaces")):
        require(braced_body(interaction, marker, context), "shadowVolumesSuppressed",
                f"{context} forgets suppressed volumes")

    # A receiver pass with nothing to cast is not a map that failed. Both
    # back ends used to send its light to the stencil fallback: OpenGL marked
    # it, let it go after the clean views and marked it again, for as long as
    # the light was in view; Vulkan marked it in every view and never let it
    # go. Restoring volume generation helps only where stencil has a volume
    # for that ownership: one linked in this view, or one the front end left
    # out because the light was going to render shadow maps. The front end
    # records the second per receiver ownership, and a noSelfShadow caster's
    # volume counts for global receivers only.
    require(read("src/renderer/tr_local.h"), "int\t\t\t\t\t\tshadowMapElidedStencilMask;",
            "view lights carry the ownerships whose stencil volumes were left out")
    require_order(
        active,
        (
            """const bool volumeElidedForShadowMaps =
                shadowTris != NULL &&
                !shadowMapCasterOnly &&
                R_ShadowMapLightWillUseShadowMaps( lightDef );""",
            """const bool volumeSuppressedForShadowMaps =
                shadowTris == NULL &&
                shadowVolumesSuppressed &&
                sint->shadowStencilEligible &&
                !sint->shadowStencilUsesPrelight;""",
            "if ( volumeElidedForShadowMaps || volumeSuppressedForShadowMaps ) {",
            "vLight->shadowMapElidedStencilMask |= shadowReceiverMask;",
        ),
        "a volume left out for the map is recorded for the ownerships it would have shadowed",
    )
    empty_rule = braced_body(classification, "bool R_ShadowMapEmptyPassNeedsStencil(", "empty pass rule")
    require_order(
        empty_rule,
        (
            "if ( globalVolumesLinked ) {",
            "return true;",
            "if ( localVolumesLinked && ( receiverMask & SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0 ) {",
            "return true;",
            "return ( elidedStencilMask & receiverMask ) != 0;",
        ),
        "global volumes shadow both ownerships, local ones the global receivers only",
    )
    require_order(
        braced_body(classification, "bool R_ShadowMapEmptyPassHasStencilVolumes(", "empty pass rule for a view light"),
        (
            "vLight->globalShadows != NULL, vLight->localShadows != NULL,",
            "vLight->shadowMapElidedStencilMask, receiverMask );",
        ),
        "the rule reads the view light's linked chains and its left-out mask",
    )
    for case in ("R_ShadowMapEmptyPassNeedsStencil( false, false, 0, local )",
                 "R_ShadowMapEmptyPassNeedsStencil( false, false, global, local )",
                 "!R_ShadowMapEmptyPassNeedsStencil( false, false, global, global )",
                 "!R_ShadowMapEmptyPassNeedsStencil( false, true, 0, global )",
                 "R_ShadowMapEmptyPassNeedsStencil( true, false, 0, local )"):
        require(selftest, case, "the self-test covers the empty pass rule")
    gl_run = braced_body(read("src/renderer/draw_arb2.cpp"), "static void RB_ShadowMapRunPass(",
                         "GL shadow-map pass")
    require_order(
        gl_run,
        (
            "if ( !haveOpaqueCasters && !haveStencilShadowSurfs && !haveTranslucentCasters ) {",
            """if ( R_ShadowMapEmptyPassHasStencilVolumes( vLight,
                    passKind == SHADOWMAP_PASS_LOCAL
                        ? SHADOWMAP_RECEIVER_MASK_LOCAL
                        : SHADOWMAP_RECEIVER_MASK_GLOBAL ) ) {""",
            "RB_ShadowMapMarkStencilFallbackSticky( vLight );",
            "RB_ShadowMapPassReport( vLight, passKind, pointLight, SHADOWMAP_PASS_RESULT_NO_SHADOW_SURFS,",
            # a pass with volumes and no map caster is the stencil-only light, and stays held
            "if ( !haveOpaqueCasters && !haveTranslucentCasters ) {",
            "RB_ShadowMapMarkStencilFallbackSticky( vLight );",
        ),
        "OpenGL holds a light for an empty pass only where stencil has a volume",
    )
    empty_branch = gl_run[gl_run.index("if ( !haveOpaqueCasters && !haveStencilShadowSurfs && !haveTranslucentCasters ) {"):
                          gl_run.index("if ( !haveOpaqueCasters && !haveTranslucentCasters ) {")]
    if "R_ShadowMapLightWillUseShadowMaps" in empty_branch:
        raise AssertionError("An empty pass must not be marked on the light's intent to map alone")
    vk_shadow = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    require_order(
        vk_shadow,
        (
            """const bool passStencilVolumes[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
                R_ShadowMapEmptyPassHasStencilVolumes( vLight, SHADOWMAP_RECEIVER_MASK_LOCAL ),
                R_ShadowMapEmptyPassHasStencilVolumes( vLight, SHADOWMAP_RECEIVER_MASK_GLOBAL )
            };""",
            """if ( ( passNeeded[ VK_SHADOW_RECEIVER_LOCAL ] && passStencilVolumes[ VK_SHADOW_RECEIVER_LOCAL ] )
                    || ( passNeeded[ VK_SHADOW_RECEIVER_GLOBAL ] && passStencilVolumes[ VK_SHADOW_RECEIVER_GLOBAL ] ) ) {
                VK_ShadowMap_MarkStencilFallbackSticky( vLight );
            }""",
        ),
        "Vulkan holds a light without map casters only where stencil has a volume",
    )
    held = """if ( !passHasCasters[ passIndex ] ) {
                if ( passStencilVolumes[ passIndex ] ) {
                    VK_ShadowMap_MarkStencilFallbackSticky( vLight );
                }
                continue;
            }"""
    if compact(vk_shadow).count(compact(held)) != 2:
        raise AssertionError("Both Vulkan ownership loops must hold an empty pass only where stencil has a volume")
    if compact("if ( !passHasCasters[ passIndex ] ) { VK_ShadowMap_MarkStencilFallbackSticky( vLight );") in compact(vk_shadow):
        raise AssertionError("A Vulkan pass without casters must not mark its light unconditionally")

    # The map and the stencil volume agree on which casters LOD admitted: a
    # surface with a volume is always a map caster. The map may hold more (a
    # static caster of a still light, whatever the distance), never less.
    require_compact(
        active,
        """const bool casterLODAdmitted = sint->shadowStencilEligible
            || ( lightHoldsStill && !dynamicCasterSurf )
            || R_CachedInteractionShadowLODAdmitted( sint, entityDef );""",
        "a surface with a stencil volume stays a map caster",
    )
    # dynamicCasterSurf is this surface's own live verdict (the one its chain
    # and signature use), so the LOD exemption is the same rule as before
    require_shared_caster_classification(read("src/renderer/Interaction.cpp"), "map LOD admission verdict")
    require_order(
        active,
        (SHARED_CASTER_CLASSIFICATION, "const bool casterLODAdmitted = sint->shadowStencilEligible"),
        "the LOD exemption reads the verdict of the surface it admits",
    )
    if compact(active).count(compact("casterLODAdmitted;")) != 2:
        raise AssertionError("opaque and translucent map admission must both use the agreed LOD verdict")
    if active.count("R_CachedInteractionShadowLODAdmitted( sint, entityDef )") != 1:
        raise AssertionError("map caster admission must not ask this view's LOD apart from the stencil verdict")


def validate_atlas_tile_assignment_contract() -> None:
    """A tile size per atlas light, so the atlas holds a view at every tier.

    Quality and Ultra cut four tiles of r_shadowMapSize and a light with both
    receiver ownerships takes two. A view of three projected lights left one
    on stencil for the rest of the level on Vulkan (convoy2's start does) and
    re-rendering every view on OpenGL. The front end now sizes each light's
    tile once the view is finished; both back ends read that size and cut
    blocks that fit by construction.
    """
    light = read("src/renderer/tr_light.cpp")
    classification = read("src/renderer/ShadowMapClassification.cpp")
    classification_h = read("src/renderer/ShadowMapClassification.h")
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    gl = read("src/renderer/draw_arb2.cpp")

    # the policy: full size while the view fits, then one halving at a time
    # from the lights that cover the least, never below the floor
    fit = braced_body(classification, "bool R_ShadowMapFitAtlasTiles(", "atlas tile fit")
    require_order(
        fit,
        (
            "const long long capacity = rootEdge * rootEdge;",
            "requests[order[slot - 1]].extent >= requests[i].extent",
            "while ( demand > capacity ) {",
            "for ( int i = 0; i < count && demand > capacity; ++i ) {",
            "const int smaller = request.tileSize / 2;",
            "if ( smaller < request.minTileSize || smaller < 1 ) {",
            "request.tileSize = smaller;",
            "if ( !halved ) {",
            "return demand <= capacity;",
        ),
        "lights give up resolution one halving at a time, smallest extent first",
    )
    require_compact(
        braced_body(classification, "int R_ShadowMapAtlasMinTileSize(", "atlas tile floor"),
        "return Min( tileSize, Max( 128, tileSize / 4 ) );",
        "no light is cut below a quarter of its tile or 128",
    )
    tile = braced_body(classification, "int R_ShadowMapProjectedTileSize(", "per-light tile size")
    require_order(
        tile,
        (
            "const int maxTileSize = maxBlockSize / Max( 1, atlasDiv );",
            "if ( maxTileSize < 128 ) {",
            "vLight->shadowMapTileSize > 0",
            "? vLight->shadowMapTileSize : r_shadowMapSize.GetInteger();",
            "return idMath::ClampInt( 128, maxTileSize, wanted );",
        ),
        "back ends read the assigned tile, else r_shadowMapSize",
    )
    selftest = braced_body(classification, "bool R_ShadowMapCachePolicySelfTest(", "shared policy self-test")
    for case in (
        "R_ShadowMapAtlasBlockEdge( 1500, 1 ) != 2048",
        "R_ShadowMapAtlasRootEdge( 6000 ) != 4096",
        "R_ShadowMapAtlasMinTileSize( 2048 ) != 512",
        "fits[0].tileSize != 2048 || fits[1].tileSize != 2048",
        "three[0].tileSize != 2048 || three[1].tileSize != 1024 || three[2].tileSize != 1024",
        "!R_ShadowMapFitAtlasTiles( 4096, many, 32 )",
        "R_ShadowMapFitAtlasTiles( 4096, many, 33 )",
        # the spotlight that halved before the sun takes its tile back from
        # the three quarters of the atlas the sun's one halving frees
        "cascaded[0].tileSize != 1024 || cascaded[1].tileSize != 2048",
        "cascadedBoth[0].tileSize != 1024 || cascadedBoth[1].tileSize != 2048",
        "full[0].tileSize != 1024 || full[1].tileSize != 1024 || full[2].tileSize != 2048",
    ):
        require(selftest, case, "the self-test pins the atlas fit")
    require_order(
        braced_body(classification, "bool R_ShadowMapFitAtlasTiles(", "atlas fit"),
        (
            "wanted[i] = requests[i].tileSize;",
            "while ( demand > capacity ) {",
            "for ( int i = count - 1; i >= 0 && demand <= capacity; --i ) {",
            "while ( request.tileSize * 2 <= wanted[order[i]] ) {",
            "if ( demand - before + after > capacity ) {",
            "request.tileSize /= 2;",
            "demand += after - before;",
            "return demand <= capacity;",
        ),
        "room a round frees beyond its need goes back, largest light first",
    )
    require(classification_h, "static const int SHADOWMAP_ATLAS_MAX_REQUESTS = 64;", "atlas request bound")

    # the front end: counted before the interactions are known, assigned after
    gather = braced_body(light, "static int R_ShadowMapGatherAtlasRequests(", "atlas request gathering")
    require_order(
        gather,
        (
            "!R_ShadowMapsNeedPerSurfaceStencilVolumes( lightDef )",
            "if ( classification.pointLight ) {",
            "const int tileSize = R_ShadowMapProjectedTileSize( NULL, atlasDiv, atlasSize );",
            "int passes = 2;",
            "if ( interactionsKnown ) {",
            "passes = ( localReceivers ? 1 : 0 ) + ( globalReceivers ? 1 : 0 );",
            "if ( passes == 2 && !localCasters ) {",
            "if ( count >= SHADOWMAP_ATLAS_MAX_REQUESTS ) {",
            "return -1;",
            "if ( classification.ordinaryProjectedLight ) {",
            "extent = 2.0f * Max( parms.right.Length(), parms.up.Length() );",
            "request.minTileSize = R_ShadowMapAtlasMinTileSize( tileSize );",
            "const int targetTileSize = interactionsKnown",
            "R_ShadowMapAdaptiveProjectedTargetSize( viewDef, vLight, tileSize )",
            "request.tileSize = targetTileSize;",
        ),
        "two blocks at the floor before interactions are known, the real ownerships at full size after",
    )
    assign = braced_body(light, "void R_ShadowMapAssignAtlasTiles(", "atlas tile assignment")
    require_order(
        assign,
        (
            "R_ShadowMapGatherAtlasRequests( viewDef, true, atlasSize, requests, lights );",
            "R_ShadowMapFitAtlasTiles( atlasSize, requests, count );",
            "lights[i]->shadowMapTileSize = requests[i].tileSize;",
        ),
        "the finished view's atlas lights are sized together",
    )
    require_order(
        read("src/renderer/tr_main.cpp"),
        ("R_RemoveUnecessaryViewLights();", "R_ShadowMapAssignAtlasTiles( tr.viewDef );", "R_SortDrawSurfs();"),
        "tiles are assigned once the view's lights are final",
    )

    # every consumer reads the same per-light size
    require_compact(
        braced_body(gl, "static int RB_ShadowMapTileSizeForLight(", "GL projected tile size"),
        """return R_ShadowMapProjectedTileSize( vLight, RB_ShadowMapAtlasDivForLight( vLight ),
            glConfig.maxTextureSize );""",
        "OpenGL reads the assigned tile",
    )
    require_compact(
        vk,
        "resourceSize = R_ShadowMapProjectedTileSize( vLight, atlasDiv, atlasEdge );",
        "the Vulkan admission estimate reads the assigned tile",
    )
    require_compact(
        braced_body(read("src/renderer/ClassicInteractionDomain.cpp"), "static int ShadowMapProjectedTileSize(",
                    "sealed projected tile size"),
        "return R_ShadowMapProjectedTileSize( viewLight, atlasDiv, Min( maxTextureSize, atlasSize ) );",
        "the sealed stream reads the assigned tile",
    )

    # Vulkan: resident tiles of different sizes coexist, and a tile a light
    # on screen is using is not evicted
    if "projectedCacheTileSize" in vk or "VK_ShadowMap_EnsureProjectedCacheConfiguration" in vk:
        raise AssertionError("one tile size for the whole projected cache throws every resident tile away when a light's differs")
    vk_alloc = braced_body(vk, "static int VK_ShadowMap_OldestEvictableProjectedEntry(", "Vulkan projected cache eviction")
    require_order(
        vk_alloc,
        ("if ( entry.reserved ) {", "if ( !entry.valid ) {", "entry.lastUsedFrame >= backEnd.frameCount - 1", "continue;"),
        "Vulkan projected cache eviction",
    )

    gl_alloc = braced_body(gl, "static projectedShadowMapCacheEntry_t *RB_ShadowMapAllocProjectedCacheEntry(",
                           "GL projected cache allocation")
    require_order(
        gl_alloc,
        ("if ( !entry->valid ) {", "entry->lastUsedFrame >= tr.frameCount - 1", "continue;",
         "if ( oldest == NULL || entry->lastUsedFrame < oldest->lastUsedFrame ) {"),
        "GL projected cache allocation",
    )

    # OpenGL: a cell is the smallest tile, blocks sit on multiples of their
    # span, and the scratch target keeps its size
    ensure = braced_body(gl, "static bool RB_ShadowMapEnsureResources(", "GL projected resources")
    require_order(
        ensure,
        (
            "const int atlasCellSize = R_ShadowMapAtlasMinTileSize(",
            "static int scratchSizedForSetting = 0;",
            "width < shadowMapSize || height < shadowMapSize",
            "scratchSizedForSetting != setting",
            "tr.ResizeRenderTexture( g_shadowMapScratchRenderTexture, shadowMapSize, shadowMapSize );",
        ),
        "a cell is the smallest tile, and the scratch target only grows within a setting",
    )
    require(gl, "static const int SHADOWMAP_ATLAS_MAX_GRID = 32;", "atlas grid bound")
    require_compact(
        braced_body(gl, "static int RB_ShadowMapAtlasSpanForBlock(", "atlas cell span"),
        "return ( blockPixels + g_shadowMapAtlasCellSize - 1 ) / g_shadowMapAtlasCellSize;",
        "a block spans the cells it covers",
    )
    require_order(
        braced_body(gl, "static bool RB_ShadowMapAtlasFindFreeBlock(", "atlas free block search"),
        ("for ( int y = 0; y + span <= gridDim; y += span ) {", "for ( int x = 0; x + span <= gridDim; x += span ) {"),
        "blocks sit on multiples of their own span",
    )
    require_compact(
        braced_body(gl, "static bool RB_ShadowMapEnsureTranslucentResources(", "GL moment target"),
        """const int shadowMapSize = Max( shadowMapTileSize * shadowMapAtlasDiv,
            g_shadowMapScratchRenderTexture != NULL ? g_shadowMapScratchRenderTexture->GetWidth() : 0 );""",
        "the moment target matches the scratch depth target it is sampled with",
    )


def validate_projected_cache_memory_bound_contract() -> None:
    """The projected cache is bounded by tile texels, not by a count of entries.

    A view's atlas tiles are no longer one size. Eight slots held eight full
    maps, and held no more than eight of the quarter-area ones a crowded view
    is cut to, so that view's remaining passes drew their static casters again
    every view. r_shadowMapProjectedCacheSize now counts full-size maps' worth,
    and a map cut down takes its share of one.

    A map is counted by its tile. Counting a cascaded light's block of four
    tiles as four starved every other light as soon as cascade caching was on
    (door-portal: two cached blocks filled the cache and the flashlight's map
    was drawn again every view), where one slot had always been enough.

    Only Vulkan needs the bound. OpenGL caches into the atlas, which is
    allocated whole: holding part of it back would save nothing.
    """
    policy_h = read("src/renderer/ShadowMapClassification.h")
    policy = read("src/renderer/ShadowMapClassification.cpp")
    gl = read("src/renderer/draw_arb2.cpp")
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    require(policy_h, "static const int SHADOWMAP_PROJECTED_CACHE_MAX_SLOTS = 64;", "projected cache record count")
    require_compact(
        braced_body(policy, "long long R_ShadowMapProjectedCacheTexelBudgetFor(", "projected cache budget"),
        """const long long tiles = idMath::ClampInt( 0, 16, cacheSize );
        const long long edge = idMath::ClampInt( 128, 4096, tileSize );
        return tiles * edge * edge;""",
        "the budget is the cvar's count of full-size tiles, in texels",
    )
    require_order(
        braced_body(policy, "long long R_ShadowMapProjectedCacheTexelBudget(", "projected cache budget cvars"),
        ("r_shadowMapProjectedCacheSize.GetInteger()", "r_shadowMapSize.GetInteger()"),
        "the budget follows both live cvars",
    )
    require_order(
        braced_body(policy, "bool R_ShadowMapProjectedCacheAdmits(", "projected cache admission"),
        ("if ( tileSize <= 0 || budgetTexels <= 0 ) {", "return false;",
         "const long long tile = static_cast<long long>( tileSize ) * tileSize;",
         "+ tile <= budgetTexels;"),
        "a map is admitted while its tile's texels fit",
    )
    require_order(
        braced_body(policy, "bool R_ShadowMapCachePolicySelfTest(", "cache policy self-test"),
        ("const long long quality = R_ShadowMapProjectedCacheTexelBudgetFor( 8, 2048 );",
         "!R_ShadowMapProjectedCacheAdmits( quality, 7 * full, 2048 )",
         "R_ShadowMapProjectedCacheAdmits( quality, 8 * full, 2048 )",
         "!R_ShadowMapProjectedCacheAdmits( quality, 31 * ( full / 4 ), 1024 )",
         "R_ShadowMapProjectedCacheAdmits( quality, 32 * ( full / 4 ), 1024 )",
         "!R_ShadowMapProjectedCacheAdmits( quality, 2 * full + 23 * ( full / 4 ), 1024 )",
         "R_ShadowMapProjectedCacheTexelBudgetFor( 0, 2048 ) != 0"),
        "eight full maps, thirty-two half-size ones, a mix, and none at 0",
    )

    # neither back end counts entries with the cvar any more
    for source, marker, limit, context in (
        (vk, "static int VK_ShadowMap_ProjectedCacheSlotLimit(",
         "? Min( SHADOWMAP_PROJECTED_CACHE_MAX_SLOTS, VK_SHADOW_MAX_CACHE_SLOTS )", "Vulkan projected records"),
        (gl, "static int RB_ShadowMapProjectedCacheSlotLimit(",
         "? SHADOWMAP_PROJECTED_CACHE_MAX_SLOTS : 0;", "OpenGL projected records"),
    ):
        body = braced_body(source, marker, context)
        require_order(body, ("r_shadowMapProjectedCacheSize.GetInteger() > 0", limit), context)
        if "ClampInt" in body:
            raise AssertionError(f"{context}: the cvar is a memory bound, not a count of entries")
    require(gl, "static projectedShadowMapCacheEntry_t\tg_projectedShadowMapCache[SHADOWMAP_PROJECTED_CACHE_MAX_SLOTS];",
            "OpenGL projected record array")

    # Vulkan: idle images count, and a shrunk bound is enforced at the next view
    require_order(
        braced_body(vk, "static long long VK_ShadowMap_ProjectedCacheTexels(", "Vulkan projected cache texels"),
        ("for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {", "VK_ShadowMap_ProjectedEntryTexels("),
        "every image the cache holds counts, in use or idle",
    )
    require_compact(
        braced_body(vk, "static long long VK_ShadowMap_ProjectedEntryTexels(", "Vulkan projected entry texels"),
        """return entry.image != VK_NULL_HANDLE
            ? static_cast<long long>( entry.imageTileSize ) * entry.imageTileSize
            : 0;""",
        "an image costs one tile of its map, whether its content is valid or not",
    )
    require(vk, "int\t\t\t\t\timageTileSize;", "a record keeps the tile size its image was made for")
    require_order(
        braced_body(vk, "static void VK_ShadowMap_BeginCacheView(", "Vulkan per-view cache upkeep"),
        ("const long long budget = R_ShadowMapProjectedCacheTexelBudget();",
         "long long resident = VK_ShadowMap_ProjectedCacheTexels();",
         "resident > budget ; i++ ) {",
         "if ( !projected.valid ) {",
         "VK_ShadowMap_ReleaseProjectedCacheImage( projected );",
         "while ( resident > budget ) {",
         "vkShadow.projectedCache[ oldest ].lastUsedFrame",
         "VK_ShadowMap_ReleaseProjectedCacheImage("),
        "a lowered bound releases idle images, then the least recently used tiles",
    )
    require(vk, "projectedTiles=%.2f/%.0f", "the Vulkan report states the cache against its bound")

    # OpenGL: the atlas is the bound, and the cache may fill it
    require_compact(
        braced_body(gl, "static int RB_ShadowMapAtlasCellCount(", "OpenGL atlas cells"),
        """const int gridDim = RB_ShadowMapAtlasGridDim();
        return gridDim * gridDim;""",
        "every atlas cell may hold a cached tile",
    )
    if "R_ShadowMapProjectedCacheTexelBudget(" in gl:
        raise AssertionError("OpenGL's projected cache is the atlas: a texel budget below it saves no memory")
    require_order(
        braced_body(gl, "static int RB_ShadowMapProjectedCacheCellsUsed(", "OpenGL projected cells used"),
        ("RB_ShadowMapProjectedCacheEntryStorageValid( &entry )", "cells += entry.atlasCellSpan * entry.atlasCellSpan;"),
        "resident entries count by the cells they fill",
    )
    require_order(
        braced_body(gl, "static projectedShadowMapCacheEntry_t *RB_ShadowMapAllocProjectedCacheEntry(",
                    "OpenGL projected cache allocation"),
        ("const int atlasCells = RB_ShadowMapAtlasCellCount();",
         "cellSpan <= 0 || cellSpan * cellSpan > atlasCells",
         "return NULL;",
         # nothing is evicted for a block that would not fit even then
         "int pinnedCells = 0;",
         "entry.lastUsedFrame >= tr.frameCount - 1",
         "pinnedCells += entry.atlasCellSpan * entry.atlasCellSpan;",
         "if ( pinnedCells + cellSpan * cellSpan > atlasCells ) {",
         "return NULL;",
         "if ( freeEntry != NULL && RB_ShadowMapAtlasFindFreeBlock( cellSpan, cellX, cellY ) ) {",
         "oldest->valid = false;"),
        "a block is placed where the atlas has room, else the least recently used tile gives way",
    )
    require(gl, "projectedCells=%d/%d", "the OpenGL report states the cache against the atlas")

    require(
        read("src/renderer/RenderSystem_init.cpp"),
        'idCVar r_shadowMapProjectedCacheSize( "r_shadowMapProjectedCacheSize", "8", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, '
        '"how many full-size (r_shadowMapSize) static projected-light shadow maps the cache keeps; '
        'a map cut down for a crowded view takes its share of one, and 0 turns the cache off.',
        "the cvar says what it counts, and keeps its default",
    )


def validate_depth_only_point_cube_contract() -> None:
    """OpenGL point cubes carry no colour image while nothing samples it.

    A cube's colour image holds radial depth packed into RGBA for receivers
    that compare by hand. With hardware compare, which is the default, the
    receiver reads the depth cube through a shadow sampler and the colour was
    written, cached and copied for nothing: half the memory of every cube.
    The colour cube stays wherever something does read it.
    """
    gl = read("src/renderer/draw_arb2.cpp")

    needed = braced_body(gl, "static bool RB_PointShadowMapColorCubeNeeded(", "point colour cube need")
    require_order(
        needed,
        (
            # the switch, and the fallback for a driver whose depth-only cube target is incomplete
            "if ( !r_shadowMapPointDepthOnly.GetBool() ) {",
            "return true;",
            "g_pointShadowMapDepthOnlyAvailableGeneration == tr.videoRestartCount && !g_pointShadowMapDepthOnlyAvailable",
            "return true;",
            # every consumer of the packed colour
            "return !RB_PointShadowMapDepthCompareEnabled()",
            "|| r_shadowMapDebugOverlay.GetBool()",
            "|| r_rendererSharedWorldInteraction.GetBool()",
            "|| r_rendererModernVisible.GetBool()",
            "|| r_rendererModernVisibleDepth.GetBool()",
            "|| r_rendererModernDeferred.GetBool()",
            "|| r_rendererForwardPlus.GetBool();",
        ),
        "the colour cube stays for every receiver that decodes it",
    )
    # the consumers the predicate names really are the ones that read the colour image
    require_compact(
        gl,
        """if ( RB_PointShadowMapDepthCompareEnabled() && g_pointShadowMapDepthImage != NULL ) {
            g_pointShadowMapDepthImage->Bind();""",
        "the classic receiver samples the depth cube under hardware compare",
    )
    require_compact(
        braced_body(gl, "bool RB_ShadowMapTextureBindings(", "modern shadow bindings"),
        "idImage *pointAtlasImage = g_pointShadowMapColorImage;",
        "the modern programs decode the colour cube",
    )
    require_order(
        braced_body(gl, "static bool RB_SharedWorldInteractionGLAssignPointCacheResource(", "sealed point resource"),
        ("entry->colorImage == NULL", "return false;"),
        "the shared interaction stream requires both images",
    )

    # A cube changes shape whole. Its images and its target are made and
    # resized together; keeping the depth image across a change wrapped a new
    # target around whatever size it had been left at, and door-point, which
    # lowers the cube size and then toggles the debug overlay, could no longer
    # compose its light (the cached cube came back at 512 beside a 256 scratch).
    require_order(
        braced_body(gl, "static void RB_PointShadowMapReleaseCube(", "point cube release"),
        (
            "RB_ShadowMapDestroyRenderTexture( renderTexture );",
            "RB_ShadowMapPurgeImage( colorImage );",
            "colorImage = NULL;",
            "RB_ShadowMapPurgeImage( depthImage );",
            "depthImage = NULL;",
        ),
        "a cube gives up both images and its target together",
    )

    # resources: no colour image, no colour attachment
    ensure = braced_body(gl, "static bool RB_PointShadowMapEnsureResources(", "point cube resources")
    require_order(
        ensure,
        (
            "RB_PointShadowMapLoadProgram() || !RB_PointShadowMapLoadCasterProgram()",
            # read after the programs settled hardware compare for the generation
            "const bool wantColor = RB_PointShadowMapColorCubeNeeded();",
            "if ( ( *colorImage != NULL ) != wantColor",
            "( ( *renderTexture )->GetNumColorImages() > 0 ) != wantColor",
            "RB_PointShadowMapReleaseCube( *colorImage, *depthImage, *renderTexture );",
            "if ( wantColor && *colorImage == NULL ) {",
            "if ( *depthImage == NULL ) {",
            "tr.CreateRenderTexture( wantColor ? *colorImage : NULL, *depthImage );",
            # the size is checked for a new target as for an old one
            "if ( *renderTexture != NULL",
            "( *renderTexture )->GetWidth() != shadowMapSize || ( *renderTexture )->GetHeight() != shadowMapSize",
            "tr.ResizeRenderTexture( *renderTexture, shadowMapSize, shadowMapSize );",
            "g_pointShadowMapColorImage = *colorImage;",
            "const bool resourcesOk = ( !wantColor || *colorImage != NULL )",
        ),
        "a cube is built with a colour image only when one is needed, at the current size",
    )

    # a change of configuration gives the old cubes back at once
    require_order(
        braced_body(gl, "static void RB_PointShadowMapSyncColorCubes(", "point cube configuration change"),
        (
            "const bool wantColor = RB_PointShadowMapColorCubeNeeded();",
            "g_pointShadowMapCubesHaveColor == wantColor",
            "return;",
            "RB_PointShadowMapReleaseCube( g_pointShadowMapScratchColorImages[tier],",
            "g_pointShadowMapScratchDepthImages[tier], g_pointShadowMapScratchRenderTextures[tier] );",
            "RB_PointShadowMapReleaseCube( entry.colorImage, entry.depthImage, entry.renderTexture );",
            "entry.depthStorageGeneration = 0;",
            "entry.valid = false;",
            "g_activePointShadowMapCache = NULL;",
            "g_pointShadowMapCubesHaveColor = wantColor;",
        ),
        "cubes made for the other configuration are released, not left for slot reuse",
    )
    require_order(
        gl,
        ("RB_PointShadowMapSyncColorCubes();", "RB_ShadowMapExpireCaches();", "RB_ShadowMapCountCacheSlots();"),
        "the configuration is settled before a view looks anything up",
    )

    # the memory bound counts what a cube really costs
    require_compact(
        braced_body(gl, "static int RB_ShadowMapPointCacheSlotLimit( void ) {", "GL point cache slot limit"),
        """const int bytesPerTexel = !RB_PointShadowMapColorCubeNeeded() ? 4
            : ( RB_PointShadowMapHighPrecisionEnabled() ? 12 : 8 );
        return R_ShadowMapPointCacheSlotLimit( RB_ShadowMapPointSizeValue(),
            bytesPerTexel, SHADOWMAP_POINT_CACHE_MAX_SLOTS );""",
        "a depth-only cube is four bytes a texel",
    )

    # the caster pass: an incomplete depth-only target falls back to colour cubes
    render = braced_body(gl, "static bool RB_RenderPointShadowMap(", "point cube render")
    require_order(
        render,
        (
            "g_pointShadowMapRenderTexture->MakeCurrent( 0 );",
            "if ( g_pointShadowMapRenderTexture->IsKnownIncomplete() ) {",
            "if ( g_pointShadowMapRenderTexture->GetNumColorImages() == 0 ) {",
            "RB_PointShadowMapDisableDepthOnlyForGeneration();",
            "return false;",
            # the static cube is copied without a colour plane it does not have
            "const GLbitfield composeCopyMask = GL_DEPTH_BUFFER_BIT",
            "g_pointShadowMapRenderTexture->GetNumColorImages() > 0 ? GL_COLOR_BUFFER_BIT : 0",
        ),
        "a depth-only cube renders and composes without a colour plane, and fails closed",
    )
    # the modern copy reads the colour attachment
    require_order(
        braced_body(gl, "bool RB_ModernShadowMapRender(", "modern current shadow map"),
        (
            "pointCopyTarget->GetNumColorImages() == 0",
            "complete = false;",
            "glReadBuffer( GL_COLOR_ATTACHMENT0 );",
        ),
        "the modern copy never reads a colour attachment that is not there",
    )

    require(gl, "pointColorCube=%d", "the report states whether cubes carry colour")
    require(
        read("src/renderer/RenderSystem_init.cpp"),
        'idCVar r_shadowMapPointDepthOnly( "r_shadowMapPointDepthOnly", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,',
        "depth-only cubes are on by default and can be switched off",
    )
    require(
        read("docs/user/shadow-mapping.md"),
        "| `r_shadowMapPointDepthOnly` | `1` |",
        "the switch is documented",
    )


def validate_static_cutout_caster_contract() -> None:
    """A cutout caster is live only while its coverage can change.

    Every perforated caster used to be live, because cutout coverage can
    change without an entity update. A light that reaches one then copied its
    cached map and redrew the cutouts every view. In convoy2's start view
    eleven of the fourteen point lights composed each frame, and nine of
    eleven projected passes, had no other live caster: the registers their
    wire caps read are literals and their alpha images are plain, so the
    result was the same every frame.

    The rule asks about the registers the coverage is read from, one by one.
    idMaterial::ConstantRegisters() is not asked: it would refuse a cutout for
    an animated glow stage that does not move its holes, and its answer follows
    r_useConstantMaterials. (When this rule was written it was also NULL for
    every material; material_constant_registers_contract.py pins its repair.)
    """
    policy = read("src/renderer/ShadowMapClassification.cpp")
    interaction = read("src/renderer/Interaction.cpp")
    gl = read("src/renderer/draw_arb2.cpp")
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    animates = braced_body(policy, "bool R_ShadowMapCutoutCoverageAnimates(", "cutout coverage policy")
    require_order(
        animates,
        (
            "if ( shader == NULL || shader->Coverage() != MC_PERFORATED ) {",
            "return false;",
            # the switch, and a deform moves the geometry itself
            "if ( !r_shadowMapStaticCutouts.GetBool() || shader->Deform() != DFRM_NONE ) {",
            "return true;",
            "if ( pStage == NULL || !pStage->hasAlphaTest ) {",
            "continue;",
            # stage condition, alpha scale, alpha reference, texture matrix
            "if ( !R_ShadowMapCutoutStageRegistersConstant( shader, pStage ) ) {",
            "return true;",
            # a video or a render target changes under a constant material
            "if ( pStage->texture.cinematic != NULL || pStage->texture.dynamic != DI_STATIC ) {",
            "return true;",
            # an image still to come is not the coverage that will be baked
            "if ( image == NULL || !image->IsLoaded() || image->IsDefaulted() ) {",
            "return true;",
            "return false;",
        ),
        "a cutout is static only with literal coverage registers, plain loaded alpha images and no deform",
    )
    registers = braced_body(policy, "static bool R_ShadowMapCutoutStageRegistersConstant(", "cutout stage registers")
    require_order(
        registers,
        (
            "!shader->GetConstantRegisterValue( pStage->conditionRegister, value )",
            "!shader->GetConstantRegisterValue( pStage->color.registers[3], value )",
            "!shader->GetConstantRegisterValue( pStage->alphaTestRegister, value )",
            "return false;",
            "if ( pStage->texture.hasMatrix ) {",
            "!shader->GetConstantRegisterValue( pStage->texture.matrix[row][column], value )",
            "return false;",
            "return true;",
        ),
        "every register the coverage is read from has to be a parse-time literal",
    )
    if "ConstantRegisters()" in animates or "ConstantRegisters()" in registers.replace("idMaterial::ConstantRegisters()", ""):
        raise AssertionError("whole-material constness refuses cutouts with an animated glow stage; ask per register")
    material = read("src/renderer/Material.cpp")
    require_order(
        braced_body(material, "bool idMaterial::GetConstantRegisterValue(", "per-register constness"),
        ("registerIndex < EXP_REG_NUM_PREDEFINED", "return false;",
         "if ( ops[i].c == registerIndex ) { return false; }", "value = expressionRegisters[registerIndex];"),
        "a register is a literal when it is not predefined and no expression writes it",
    )

    # everything the two caster paths read to evaluate coverage is covered by that rule
    for source, marker, context in (
        (gl, "static void RB_PointShadowMapDrawPerforatedCaster(", "OpenGL cutout caster"),
        (vk, "static bool VK_ShadowMap_DrawResolvedCaster(", "Vulkan cutout caster"),
    ):
        body = braced_body(source, marker, context)
        for register in ("regs[ pStage->conditionRegister ]", "regs[ pStage->color.registers[ 3 ] ]"
                         if source is vk else "regs[ pStage->color.registers[3] ]"):
            require(body, register, f"{context} reads coverage from material registers")
    require(
        braced_body(gl, "static bool RB_PointShadowMapPrepareAlphaTestStage(", "OpenGL cutout stage"),
        "regs[ pStage->alphaTestRegister ]",
        "the alpha reference is a register",
    )
    require_order(
        braced_body(vk, "static bool VK_ShadowMap_PerforatedCasterSupported(", "Vulkan cutout support"),
        ("pStage->texture.cinematic != NULL", "pStage->texture.dynamic != DI_STATIC"),
        "Vulkan refuses the animated images the static rule excludes",
    )

    # one rule decides the chain and the signature; the static chains draw cutouts as cutouts
    classification = braced_body(interaction, "static bool R_ShadowMapCasterIsDynamic(", "live caster classification")
    require_order(
        classification,
        ("if ( R_ShadowMapCutoutCoverageAnimates( shader ) ) {", "return true;",
         "entityDef->lastModifiedFrameNum >= recentFrame"),
        "a static cutout is then as live as its entity",
    )
    record = require_shared_caster_classification(interaction, "caster signature")
    require_order(
        record,
        ("const bool dynamicCaster ) {",
         "if ( dynamicCaster ) {", "return;",
         "hash = R_ShadowMapCutoutCoverageSignature( shader, hash );",
         "entityDef->lastModifiedFrameNum"),
        "what a static cutout's baked coverage depends on is in the map's signature",
    )
    require_order(
        braced_body(policy, "int R_ShadowMapCutoutCoverageSignature(", "cutout coverage signature"),
        ("image->GetStorageGeneration()", "pStage->alphaTestMode",
         "r_shadowMapHashedAlpha.GetBool()", "r_shadowMapStableAlphaHash.GetBool()"),
        "alpha image storage and the hashed-alpha settings change the signature",
    )
    require_order(
        braced_body(gl, "static bool RB_PointShadowMapDrawCasterChain(", "OpenGL point caster chain"),
        ("shader->Coverage() == MC_PERFORATED", "RB_PointShadowMapDrawPerforatedCaster( surf, casterGeo, ac );"),
        "every OpenGL chain draws a cutout through its alpha stages",
    )
    require_order(
        braced_body(vk, "static bool VK_ShadowMap_DrawResolvedCaster(", "Vulkan caster tail"),
        ("shader->Coverage() == MC_PERFORATED", "VK_ShadowMap_PerforatedCasterSupported( surf, true,"),
        "every Vulkan chain draws a cutout through its alpha stages",
    )

    require(
        read("src/renderer/RenderSystem_init.cpp"),
        'idCVar r_shadowMapStaticCutouts( "r_shadowMapStaticCutouts", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,',
        "static cutouts are on by default and can be switched off",
    )
    require(
        read("docs/user/shadow-mapping.md"),
        "| `r_shadowMapStaticCutouts` | `1` |",
        "the switch is documented",
    )


def validate_source_plane_cascade_contract() -> None:
    """A view slice that reaches behind a cascaded light's source plane is cut
    where the light begins. It used to collapse the light to one map.

    Looking up past the height of an outdoor lamp (mcc_landing's outdoor_Main
    at Quality), one sample with a negative w traded three fitted cascades
    for a map of the whole light at 66 units a texel. The fit now bounds the
    part of the slice in front of the plane: its corners there and the points
    where its edges cross the plane.
    """
    projected = read("src/renderer/ShadowMapProjected.cpp")
    near_w = braced_body(projected, "static float R_ShadowMapLightNearW(", "light near w")
    require_order(
        near_w,
        (
            "if ( parms.pointLight ) {",
            "parms.origin + local * parms.axis",
            "lightDef->frustumTris->verts[i].xyz",
            "if ( !( nearW > SHADOWMAP_CASCADE_W_EPSILON ) || nearW >= idMath::INFINITY ) {",
            "return SHADOWMAP_CASCADE_W_EPSILON;",
        ),
        "the plane is where the light's own volume begins, or the old epsilon",
    )
    bounds = braced_body(projected, "static bool R_ShadowMapBuildCascadeBounds(", "cascade bounds")
    require_order(
        bounds,
        (
            "const float wClip = R_ShadowMapLightNearW( vLight, baseClipPlanes );",
            "if ( clip.w <= wEpsilon || clip.w < wClip ) {",
            "fit.mixedWSigns = ( fit.positiveWPoints > 0 && fit.negativeWPoints > 0 );",
            "SHADOWMAP_SLICE_EDGES[edge][0]",
            "if ( ( wa >= wClip ) == ( wb >= wClip ) ) {",
            "const idVec4 crossing = cornerClip[a] + ( cornerClip[b] - cornerClip[a] ) * t;",
            "planeCrossings++;",
            "if ( fit.validPoints + planeCrossings < 4 ) {",
            "fit.fallbackReason = SHADOWMAP_PROJECTED_FALLBACK_INSUFFICIENT_VALID_SAMPLES;",
        ),
        "a slice is bounded by its corners in front of the plane and its edges' crossings",
    )
    fit = braced_body(projected, "static void R_BuildShadowMapProjectedLightStateFit(", "projected state fit")
    if "SHADOWMAP_PROJECTED_FALLBACK_MIXED_W_SIGNS" in fit:
        raise AssertionError("A slice behind the source plane must not collapse the light's cascades")
    selftest = braced_body(projected, "bool R_ShadowMapCascadeSourcePlaneSelfTest(", "source-plane self-test")
    require_order(
        selftest,
        (
            "R_ShadowMapCascadeSourcePlaneCase(",
            "if ( receivers < 1000 || cutSlices < 4 || mixedSlices < 2 ) {",
        ),
        "the self-test's views reach behind the source",
    )
    case = braced_body(projected, "static bool R_ShadowMapCascadeSourcePlaneCase(", "source-plane case")
    require_order(
        case,
        (
            "if ( !state.valid || state.cascadeFallback || state.cascadeCount != cascades",
            "state.worldTexelSize[0] < state.worldTexelSize[cascades - 1] * 0.25f",
            "R_ShadowMapBuildSliceCorners( &view, state.sliceNear[cascade], state.sliceFar[cascade], corners );",
            "R_ShadowMapTransformPointToClip( receiver, state.clipPlanes[cascade], clip );",
        ),
        "every point of a slice inside the light lands inside the slice's crop",
    )
    planner = read("src/renderer/ModernShadowPlanner.cpp")
    require(planner, "if ( !R_ShadowMapCascadeSourcePlaneSelfTest() ) {", "diagnostic self-test runs the source-plane case")
    ready = braced_body(planner, "static bool R_ModernShadowPlanner_ProjectedFallbackReasonReady(", "planner fallback contract")
    if "projectedNegativeWPoints == 0" in ready:
        raise AssertionError("A fitted light may have samples behind its source plane")
    # A far-shell light scales its receiver bias to nothing; zero is valid there.
    require_compact(
        planner,
        "( descriptor.receiverBiasScale <= 0.0f && descriptor.cascadeBiasScale[cascadeIndex] == 0.0f )",
        "planner accepts the zero bias scale of a far-shell light",
    )


def validate_second_audit_followups_contract() -> None:
    """The 27 November audit's follow-ups: off-screen live casters, idle
    Vulkan shadow memory, one front face per caster pass."""
    interaction = read("src/renderer/Interaction.cpp")
    skips = braced_body(interaction, "static bool R_ShadowMapOffscreenLiveCasterSkips(", "off-screen live caster skip")
    require_order(
        skips,
        (
            "!r_shadowMapCullOffscreenLiveCasters.GetBool()",
            # a sun's filter reaches past the frustum's edge
            "vLight->parallel || R_ShadowMapUsesDistantPointProjection( lightDef->parms )",
            "return false;",
            # only what no cached map holds: the one live-caster rule, asked
            # for the entity alone
            "return R_ShadowMapCasterIsDynamic( entityDef, NULL );",
        ),
        "only a changing caster of a near light is skipped",
    )
    add = braced_body(interaction, "void idInteraction::AddActiveInteraction(", "active interaction")
    require_order(
        add,
        (
            "if ( CullInteractionByViewFrustum( tr.viewDef->viewFrustum ) ) {",
            "if ( !shadowMapConservativeCandidate ) {",
            "if ( R_ShadowMapOffscreenLiveCasterSkips( vLight, lightDef, entityDef ) ) {",
            "R_RecordShadowMapRejectedCaster( vLight, SHADOWMAP_CASTER_REJECT_OFFSCREEN_LIVE );",
            "return;",
            "shadowMapViewFrustumCulled = true;",
            # before the model is built
            "idRenderModel *model = R_EntityDefDynamicModel( entityDef );",
        ),
        "the skip comes before the dynamic model is built",
    )

    vulkan = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    idle = braced_body(vulkan, "static void VK_ShadowMap_ReleaseIdleResources(", "idle shadow memory")
    require_order(
        idle,
        (
            "now - vkShadow.pointUsedMsec > VK_SHADOW_IDLE_RELEASE_MSEC",
            "now - vkShadow.mappedUsedMsec > VK_SHADOW_IDLE_RELEASE_MSEC",
            "now - vkShadow.projectedUsedMsec > VK_SHADOW_IDLE_RELEASE_MSEC",
            "vkDeviceWaitIdle( vkCtx.device );",
            "VK_ShadowMap_DestroyPointCubes();",
            "VK_Exec_UpdateShadowAtlasDescriptors( VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE );",
            "VK_ShadowMap_DestroyAtlas();",
            "VK_ShadowMap_DestroyProjectedCaches();",
        ),
        "each class of shadow memory is released on wall time, device idle",
    )
    begin_frame = braced_body(vulkan, "void VK_ShadowMap_BeginFrame(", "shadow frame start")
    require_order(
        begin_frame,
        (
            "VK_GuiExecutor_FrameIsOpen()",
            "if ( !vkShadow.resizePending ) {",
            "VK_ShadowMap_ReleaseIdleResources();",
        ),
        "idle memory is released between frames, never under a recording one",
    )
    require(vulkan, "vkShadow.pointUsedMsec = vkShadow.mappedUsedMsec;", "a prepared point light marks its class used")
    require(vulkan, "vkShadow.projectedUsedMsec = vkShadow.mappedUsedMsec;", "a prepared projected light marks its class used")

    # One front face for a caster pass on OpenGL, as on Vulkan: the shared
    # face verdict already answers for a reflected model.
    gl = read("src/renderer/draw_arb2.cpp")
    for marker, context in (
        ("static bool RB_ShadowMapDrawCasterChain(", "projected caster chain"),
        ("static bool RB_PointShadowMapDrawCasterChain(", "point caster chain"),
    ):
        chain = braced_body(gl, marker, context)
        require(chain, "RB_SetSurfaceWinding( NULL );", f"{context} keeps one front face")
        if "RB_SetSurfaceWinding( backEnd.currentSpace );" in chain:
            raise AssertionError(f"OpenGL {context} must not turn the front face per caster")
    classification = read("src/renderer/ShadowMapClassification.cpp")
    faces = braced_body(classification, "shadowMapCasterFaces_t R_ShadowMapCasterFaces(", "shared caster face policy")
    require_order(
        faces,
        (
            "if ( mode == 1 ) {",
            "if ( haveGeometry && R_ShadowMapCasterTransformWinding( modelMatrix ) < 0 ) {",
            "return R_ShadowMapSwapCasterFaces( nearShell );",
            "return nearShell;",
        ),
        "the forced near shell answers for a reflected model too",
    )
    for marker, context in (
        ("static bool RB_RenderTranslucentShadowMap(", "projected moment pass"),
        ("static bool RB_RenderPointTranslucentShadowMap(", "point moment pass"),
    ):
        require(braced_body(gl, marker, context), "IsKnownIncomplete()", f"OpenGL {context} proves its framebuffer")
    # A cube face that cannot bind abandons the point moment pass, so its
    # receivers sample no moments rather than another light's faces.
    point_moments = braced_body(gl, "static bool RB_RenderPointTranslucentShadowMap(", "point moment pass")
    require_order(
        point_moments,
        (
            "bool allFacesRendered = true;",
            "if ( !g_pointTranslucentShadowMapRenderTexture->MakeCurrent( cubeFace ) ) {",
            "allFacesRendered = false;",
            "break;",
            "RB_ShadowMapRestoreReceiverTarget();",
            "g_pointTranslucentShadowPassReady = allFacesRendered;",
            "return allFacesRendered;",
        ),
        "OpenGL point moment pass is ready only when every face rendered",
    )
    if "g_pointTranslucentShadowPassReady = true;" in point_moments:
        raise AssertionError("OpenGL point moment pass must not mark a partial pass ready")
    # The Modern GL corridor's shadow-mapped batch puts the caller's backEnd
    # back, but its own draws stay in the counters r_rendererMetrics reports.
    batch_end = braced_body(gl, "void RB_ARB2_EndModernClassicShadowMappedBatch(", "corridor shadow batch end")
    require_order(
        batch_end,
        (
            "const backEndCounters_t batchCounters = backEnd.pc;",
            "backEnd = b.savedBackend;",
            "backEnd.pc = batchCounters;",
            "backEnd.pc.maxLightValue = b.savedBackend.pc.maxLightValue;",
            "backEnd.c_copyFrameBuffer = batchFrameBufferCopies;",
            "backEnd.c_copyDepthBuffer = batchDepthBufferCopies;",
        ),
        "OpenGL corridor shadow batch keeps its draw counters across the backEnd restore",
    )


def validate_point_pool_pressure_contract() -> None:
    """A point light keeps its stencil volumes while the back end's cube pool
    is close to full, so a pass that finds no cube falls back to stencil
    shadows and is never drawn without any.

    Vulkan's scratch cube pool is bounded by memory. At the top shadow level
    its 1024 cubes leave it 21, Nexus Hub 2's hall sits at that limit, and a
    light that overflowed had had its volumes elided: one frame unshadowed.
    Projected lights are spared the same by R_ShadowMapAtlasHoldsView.
    """
    light = read("src/renderer/tr_light.cpp")
    will_use = braced_body(light, "bool R_ShadowMapLightWillUseShadowMaps(", "front-end elision gate")
    require_order(
        will_use,
        (
            "if ( pointLightPath ) {",
            "if ( !RB_ShadowMapPointPoolHasRoom() ) {",
            "return false;",
            "} else if ( !R_ShadowMapAtlasHoldsView() ) {",
            "if ( !RB_ShadowMapResourcesKnownGood( pointLightPath ) ) { return false; }",
        ),
        "a point light sheds its volumes only while its pool has room",
    )
    require(read("src/renderer/tr_local.h"), "bool RB_ShadowMapPointPoolHasRoom( void );", "back-end hook")
    vulkan = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    room = braced_body(vulkan, "bool VK_ShadowMap_PointPoolHasRoom(", "Vulkan point pool room")
    require_order(
        room,
        (
            "if ( !vkShadowPointPoolPressureSeen ) {",
            "return true;",
            "Sys_Milliseconds() - vkShadowPointPoolPressureMsec > VK_SHADOW_POINT_POOL_PRESSURE_HOLD_MSEC",
        ),
        "pressure is held for a while after the last crowded view",
    )
    prepare = braced_body(vulkan, "int VK_ShadowMap_PrepareViewLights(", "Vulkan light preparation")
    require_order(
        prepare,
        (
            "const int scratchLimit = VK_ShadowMap_ScratchCubeLimit();",
            "if ( vkShadow.pointCubesUsed + Max( 4, scratchLimit / 4 ) > scratchLimit ) {",
            "VK_ShadowMap_NotePointPoolPressure();",
            "return prepared;",
        ),
        "a view that leaves less than a quarter of the pool free reports pressure",
    )
    require_compact(
        read("src/renderer/Vulkan/vk_Backend.cpp"),
        "bool RB_ShadowMapPointPoolHasRoom( void ) { return VK_ShadowMap_PointPoolHasRoom(); }",
        "Vulkan answers from its pool",
    )
    # OpenGL draws a light's receivers as soon as its cube is rendered: one
    # scratch cube serves every uncached light and no view exhausts it.
    require_compact(
        read("src/renderer/draw_arb2.cpp"),
        "bool RB_ShadowMapPointPoolHasRoom( void ) { return true; }",
        "OpenGL's pool always has room",
    )


def validate_point_cache_budget_by_cube_size_contract() -> None:
    """Point cubes above 512 texels a side get three times
    r_shadowMapPointCacheMegs, for the cache and for Vulkan's scratch pool.

    The figure was sized for 512 cubes, 64 of which fit in 512 MiB. The top
    shadow level draws 1024 cubes, four times the texels: the same figure held
    21, half of Nexus Hub 2's hall, and the rest were rendered again every
    frame. The rule lives in the renderer and follows the cube size, so the
    presets' closed footprint does not grow.
    """
    classification = read("src/renderer/ShadowMapClassification.cpp")
    budget = braced_body(classification, "int R_ShadowMapPointCacheBudgetMegsFor(", "point cache budget")
    require_order(
        budget,
        (
            "const int megs = Max( 0, configuredMegs );",
            "if ( faceSize <= SHADOWMAP_POINT_CACHE_BASE_FACE_SIZE ) {",
            "return megs;",
            "return megs * SHADOWMAP_POINT_CACHE_LARGE_CUBE_BUDGET_SCALE;",
        ),
        "larger cubes get a multiple of the configured figure",
    )
    header = read("src/renderer/ShadowMapClassification.h")
    require(header, "static const int SHADOWMAP_POINT_CACHE_BASE_FACE_SIZE = 512;", "the size the figure is for")
    require(header, "static const int SHADOWMAP_POINT_CACHE_LARGE_CUBE_BUDGET_SCALE = 3;", "the scale")
    limit = braced_body(classification, "int R_ShadowMapPointCacheSlotLimit(", "shared point cache-size policy")
    require_compact(
        limit,
        "R_ShadowMapPointCacheBudgetMegsFor( r_shadowMapPointCacheMegs.GetInteger(), faceSize ),",
        "the cache's slot limit takes the scaled figure",
    )
    scratch = braced_body(read("src/renderer/Vulkan/vk_ShadowMap.cpp"),
                          "static int VK_ShadowMap_ScratchCubeLimit(", "scratch cube ceiling")
    require_compact(
        scratch,
        """R_ShadowMapPointCacheBudgetMegsFor(
            r_shadowMapPointCacheMegs.GetInteger(),
            VK_ShadowMap_PointSizeValue() )""",
        "Vulkan's scratch pool takes the same scaled figure",
    )
    selftest = braced_body(classification, "bool R_ShadowMapCachePolicySelfTest(", "shared policy self-test")
    for case in (
        "R_ShadowMapPointCacheBudgetMegsFor( 512, 512 ) != 512",
        "R_ShadowMapPointCacheBudgetMegsFor( 512, 1024 ) != 1536",
        "R_ShadowMapPointCacheSlotLimitFor( 64, 512, 1024, 4, maxSlots ) != 21",
    ):
        require(selftest, case, "the self-test pins the budget rule")


def validate_pbr_receiver_reach_contract() -> None:
    """A PBR receiver skips the shadow filter where the light does not reach.

    The PBR light evaluation builds its radiance from the light's falloff and
    projection samples, so where their product is black the result is black
    whatever the shadow says. The classic receivers already test this; the PBR
    branch of the same four shaders ran the whole filter first.
    """
    for path, sampler in (
        ("content/baseoq4/pak0/glprogs/shadow_interaction.fs", "pbrShadowInfo = SampleShadow();"),
        ("content/baseoq4/pak0/glprogs/shadow_point_interaction.fs",
         "pbrShadow = vec3( 1.0 ) * SamplePointShadow() * SamplePointTranslucentShadow();"),
    ):
        require_order(
            read(path),
            (
                "vec3 pbrReach = texture2DProj( uLightFalloffMap, vLightFalloffTexCoord ).rgb",
                "* texture2DProj( uLightProjectionMap, vLightProjectionTexCoord ).rgb;",
                "bool pbrLit = max( pbrReach.r, max( pbrReach.g, pbrReach.b ) ) > 0.0 || ShadowVisualDebugMode();",
                "if ( pbrLit ) {",
                sampler,
                "gl_FragColor = vec4( OpenQ4PBRDirect( pbrShadow ), OpenQ4PBRAlpha() );",
            ),
            f"{path}: the PBR branch filters only where the light reaches",
        )
    for path, translucent in (
        ("src/renderer/Vulkan/shaders/interaction_shadow.frag", "packed *= SampleTranslucentShadow();"),
        ("src/renderer/Vulkan/shaders/interaction_shadow_point.frag", "packed *= SamplePointTranslucentShadow();"),
    ):
        require_order(
            read(path),
            (
                "vec3 reach = textureProj(lightFalloffMap, vLightFalloffTexCoord).rgb",
                "* textureProj(lightProjectionMap, vLightProjectionTexCoord).rgb;",
                "bool lit = max(reach.r, max(reach.g, reach.b)) > 0.0 || ShadowVisualDebugMode();",
                "float shadowFactor = 1.0;",
                "if (lit) {",
                "shadowFactor = SampleShadowFactor();",
                "diffuseTexCoord, specularTexCoord, shadowFactor);",
                "if (lit) {",
                translucent,
            ),
            f"{path}: the PBR branch filters only where the light reaches",
        )
    # The skip is exact only while the evaluation multiplies by the same two samples.
    require_order(
        read("src/renderer/Vulkan/shaders/pbr_direct.glsl"),
        (
            "vec3 radiance = PBRClassicLightIrradianceColor(",
            "textureProj(lightFalloffMap, vLightFalloffTexCoord).rgb",
            "* textureProj(lightProjectionMap, vLightProjectionTexCoord).rgb",
            "* inter.diffuseColor.rgb) * shadowFactor;",
        ),
        "Vulkan PBR radiance is the light's falloff and projection times the shadow",
    )
    require_order(
        read("src/renderer/draw_pbr.cpp"),
        (
            "vec3 radiance = PBRClassicLightIrradianceColor(",
            "texture2DProj( uLightFalloffMap, vLightFalloffTexCoord ).rgb",
            "* texture2DProj( uLightProjectionMap, vLightProjectionTexCoord ).rgb",
            "* uDiffuseColor.rgb ) * shadow;",
        ),
        "OpenGL PBR radiance is the light's falloff and projection times the shadow",
    )


def validate_hybrid_receiver_report_contract() -> None:
    """OpenGL counts the receiver passes drawn against the stencil of casters
    their map cannot hold, and the passes that follow honour that stencil.

    No stock view takes this path, so the report is the way to tell that a
    test view does.
    """
    arb2 = read("src/renderer/draw_arb2.cpp")
    prepare = braced_body(arb2, "static bool RB_ShadowMapPrepareMappedReceiverStencil(", "hybrid receiver stencil")
    require_order(
        prepare,
        (
            "g_shadowMapReceiverStencilSupplement = false;",
            "glClear( GL_STENCIL_BUFFER_BIT );",
            "RB_StencilShadowPass( globalSupplements );",
            "RB_StencilShadowPass( localSupplements );",
            "glStencilFunc( GL_GEQUAL, 128, 255 );",
            "g_shadowMapReceiverStencilSupplement = true;",
            "g_shadowMapStats.hybridReceiverPasses++;",
        ),
        "the supplement is stencilled, flagged and counted",
    )
    if arb2.count("glStencilFunc( g_shadowMapReceiverStencilSupplement ? GL_GEQUAL : GL_ALWAYS, 128, 255 );") != 2:
        raise AssertionError("both mapped receiver draws test the supplement stencil")
    require(arb2, "farSlot=%d/%d hybrid=%d", "the shadow report prints the hybrid pass count")


def validate_sun_penumbra_contract() -> None:
    """A sun-like light's PCSS-lite penumbra is the caster-to-receiver gap
    times the source's apparent size (r_shadowMapSunAngle).

    The point-source rule divides the gap by the blocker's depth, which for a
    parallel light is its height in the light's box and for a distant point
    light thousands of units, so sunlight hardly ever softened. Both renderers
    turn the gap in stored depth into texels at the receiver with one scale
    per cascade: OpenGL is handed it, Vulkan (whose block is full) carries the
    tangent in the fraction of the receiver-plane flag's slot and builds the
    same scale from the cascade rows.
    """
    init = read("src/renderer/RenderSystem_init.cpp")
    require(init, 'idCVar r_shadowMapSunAngle( "r_shadowMapSunAngle", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,', "the sun's apparent diameter")
    header = read("src/renderer/ShadowMapClassification.h")
    require(header, "float\t\t\t\tsunPenumbraTan;", "the filter settings carry the tangent")
    require(header, "static const float SHADOWMAP_SUN_PENUMBRA_MAX_TAN = 0.25f;", "the tangent stays under the flag")
    settings = braced_body(
        read("src/renderer/ShadowMapClassification.cpp"),
        "shadowMapProjectedFilterSettings_t R_ShadowMapProjectedFilterSettings(",
        "projected filter settings",
    )
    require_order(
        settings,
        (
            "const bool sunLike = classification.projectedLight && vLight != NULL",
            "&& ( vLight->parallel || classification.distantPointLight );",
            "if ( sunLike && settings.filterMode == 2 ) {",
            "r_shadowMapSunAngle.GetFloat() ) * 0.5f );",
            "settings.sunPenumbraTan = idMath::ClampFloat( 0.0f, SHADOWMAP_SUN_PENUMBRA_MAX_TAN, idMath::Tan( halfAngle ) );",
        ),
        "only parallel and distant point lights get a sun's penumbra",
    )
    require(read("src/renderer/ClassicInteractionDomain.cpp"), "HashFloat( hash, projected.filter.sunPenumbraTan );", "the pass hash follows the sun size")

    projected = read("src/renderer/ShadowMapProjected.cpp")
    scales = braced_body(projected, "void R_ShadowMapProjectedSunPenumbraScales(", "sun penumbra scales")
    require_order(
        scales,
        (
            "scales[cascadeIndex] = 0.0f;",
            "if ( !state.valid || state.tileSize <= 0 || !( sunPenumbraTan > 0.0f ) ) {",
            "const idVec3 depthAxis = planes[3].Normal();",
            "R_ShadowMapRowAcrossDepthLength( planes[0].Normal(), depthAxis ),",
            "R_ShadowMapRowAcrossDepthLength( planes[1].Normal(), depthAxis ) );",
            "const float depthRate = planes[2].Normal().Length();",
            "scales[cascadeIndex] = sunPenumbraTan * 0.5f * static_cast<float>( state.tileSize ) * across / depthRate;",
        ),
        "texels of penumbra per unit of stored depth, at w = 1",
    )
    selftest = braced_body(projected, "bool R_ShadowMapDistantNormalOffsetSelfTest(", "distant normal offset self-test")
    require_order(
        selftest,
        (
            "const float sunTan = idMath::Tan( DEG2RAD( 0.5f ) );",
            "R_ShadowMapProjectedSunPenumbraScales( state, sunTan, sunScales );",
            "const float sunTexels = ( clip.z - blockerClip.z ) * sunScales[cascade] / clip.w;",
            "const float sunExpected = sunGap * sunTan / measured;",
            "R_ShadowMapProjectedSunPenumbraScales( parallelState, sunTan, parallelSun );",
            "const float parallelExpected = sunGap * sunTan / parallelState.worldTexelSize[0];",
        ),
        "the self-test measures the penumbra through the map's planes",
    )

    arb2 = read("src/renderer/draw_arb2.cpp")
    require(arb2, 'g_shadowMapProgram.shadowSunPenumbra = glGetUniformLocationARB( programObject, "uShadowSunPenumbra" );', "OpenGL uniform")
    require_compact(
        arb2,
        "R_ShadowMapProjectedSunPenumbraScales( g_projectedShadowMapState, filterSettings.sunPenumbraTan, sunPenumbra );",
        "OpenGL legacy receiver upload",
    )
    require_compact(
        arb2,
        "R_ShadowMapProjectedSunPenumbraScales( pass.projected.state, pass.projected.filter.sunPenumbraTan, sunPenumbra );",
        "OpenGL domain receiver upload",
    )
    gl = read("content/baseoq4/pak0/glprogs/shadow_interaction.fs")
    require(gl, "uniform float uShadowSunPenumbra[4];", "OpenGL receiver uniform")
    gl_search = braced_body(gl, "float ProjectedPCSSRadius(", "OpenGL PCSS blocker search")
    require_order(
        gl_search,
        (
            "float sunPenumbra = CascadeSunPenumbra( cascadeIndex );",
            "float searchRadius = max( sunPenumbra > 0.0 ? uShadowPCSSMaxRadius : uShadowPCSSLightRadius, 0.5 );",
            "float penumbraRadius = sunPenumbra > 0.0",
            "? separation * sunPenumbra / max( receiverW, 1.0e-4 )",
            ": separation / max( averageBlocker, 1.0e-4 ) * uShadowPCSSLightRadius;",
            "return clamp( max( baseRadius, penumbraRadius ), baseRadius, maxRadius );",
        ),
        "OpenGL sun penumbra rule",
    )

    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    pack = braced_body(interactions, "static float VK_Inter_PcssFlagAndSun(", "Vulkan flag and tangent packing")
    require_order(
        pack,
        (
            "return ( receiverPlaneBias ? 1.0f : 0.0f )",
            "+ idMath::ClampFloat( 0.0f, SHADOWMAP_SUN_PENUMBRA_MAX_TAN, sunPenumbraTan );",
        ),
        "the tangent rides below the flag",
    )
    if interactions.count("block.pcssParams[ 3 ] = VK_Inter_PcssFlagAndSun(") != 2:
        raise AssertionError("both Vulkan projected block uploads pack the sun tangent")
    require_compact(
        interactions,
        "block.pcssParams[ 3 ] = VK_Inter_PcssFlagAndSun( mapPass.projected.receiverPlaneBias, mapPass.projected.filter.sunPenumbraTan );",
        "Vulkan domain block upload",
    )
    vulkan = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    require_order(
        braced_body(vulkan, "float ShadowSunTan(", "Vulkan sun tangent"),
        ("return shadow.pcssParams.w - (shadow.pcssParams.w > 0.5 ? 1.0 : 0.0);",),
        "what is left of the slot below the flag",
    )
    require_order(
        braced_body(vulkan, "float SunPenumbraScale(", "Vulkan sun penumbra scale"),
        (
            "vec3 s = shadow.shadowRow0[index].xyz;",
            "vec3 t = shadow.shadowRow1[index].xyz;",
            "vec3 wAxis = shadow.shadowRow3[index].xyz;",
            "s -= wAxis * (dot(s, wAxis) / wAxisSqr);",
            "t -= wAxis * (dot(t, wAxis) / wAxisSqr);",
            "float across = min(length(s) * tileTexels.x, length(t) * tileTexels.y);",
            "float depthRate = length(shadow.shadowRow2[index].xyz);",
            "return sunTan * 0.5 * across / depthRate;",
        ),
        "Vulkan builds the scale OpenGL is handed",
    )
    require_order(
        braced_body(vulkan, "float ProjectedPCSSRadius(", "Vulkan PCSS blocker search"),
        (
            "float sunPenumbra = SunPenumbraScale(cascadeIndex, tileTexels);",
            "float searchRadius = max(sunPenumbra > 0.0",
            "? shadow.pcssParams.y : shadow.pcssParams.x, 0.5);",
        ),
        "Vulkan sun search reach",
    )
    # every reader of the flag still reads it as "> 0.5"
    if "shadow.pcssParams.w > 1.5" in vulkan or "shadow.pcssParams.w == 1.0" in vulkan:
        raise AssertionError("the receiver-plane flag is the slot's whole part")
    require(read("docs/user/shadow-mapping.md"), "`r_shadowMapSunAngle`", "the player guide lists the setting")


def validate_cascade_stable_extent_contract() -> None:
    """A cascade sized by its view slice's bounding sphere keeps its scale
    while the view turns (r_shadowMapCascadeStableExtent nearest cascades).

    The tight light-space box changes shape with the view's direction, and
    each ladder step it crosses resamples the cascade's shadow edges: eight
    times per cascade in a turn at Air Defense 1. The sphere's size is taken
    over everywhere a turn can put its centre, so it follows the eye's place
    alone, and its extents use a finer ladder.
    """
    projected = read("src/renderer/ShadowMapProjected.cpp")
    box = braced_body(projected, "static bool R_ShadowMapSliceStableBox(", "stable slice box")
    require_order(
        box,
        (
            "nearRadiusSqr = Max( nearRadiusSqr,",
            "farRadiusSqr = Max( farRadiusSqr,",
            "const float depth = idMath::ClampFloat( sliceNear, sliceFar,",
            "const float cornerDistance = idMath::Sqrt( sliceFar * sliceFar + farRadiusSqr );",
            "const float wMin = eyeClip.w - cornerDistance * divideLength;",
            # near the plane the light begins at the tight fit serves
            "!( wMin > wClip ) || !( wMin > eyeClip.w * 0.5f )",
            "return false;",
            "const float wCentreMin = eyeClip.w - depth * divideLength;",
            "const float swing = depth * ( row - divide * eyeNdc[axis] ).Length() / wCentreMin;",
            "( row - divide * ( eyeNdc[axis] - swing ) ).Length(),",
            "( row - divide * ( eyeNdc[axis] + swing ) ).Length() );",
            "extent[axis] = radius * reach / wMin;",
        ),
        "the sphere's size is bounded over a whole turn, from the eye",
    )
    bounds = braced_body(projected, "static bool R_ShadowMapBuildCascadeBounds(", "cascade bounds")
    require_order(
        bounds,
        (
            "if ( stabilize && stableExtentWanted && sampleCount >= 8",
            "&& R_ShadowMapSliceStableBox( viewDef, samplePoints, sliceNear, sliceFar,",
            # the slice's own points are kept whatever the bound says
            "ndcMins.x = Min( ndcMins.x, stableCentre[0] - stableExtent[0] );",
            "ndcMaxs.x = Max( ndcMaxs.x, stableCentre[0] + stableExtent[0] );",
            "tileSize, stabilize, stableExtent[0] );",
            "tileSize, stabilize, stableExtent[1] );",
        ),
        "a stable cascade is the union of its slice's box and the sphere's",
    )
    axis = braced_body(projected, "static void R_ShadowMapFitCascadeAxis(", "cascade axis fit")
    require_order(
        axis,
        (
            "Min( 1.0f, Max( 0.0f, floorExtent ) )",
            "floorExtent > 0.0f ? SHADOWMAP_CASCADE_STABLE_EXTENT_LADDER : SHADOWMAP_CASCADE_EXTENT_LADDER );",
        ),
        "a stable extent is kept at the projection's edge and uses the finer ladder",
    )
    fit = braced_body(projected, "static void R_BuildShadowMapProjectedLightStateFit(", "projected state fit")
    require(
        fit,
        "const bool stableExtent = cascadeIndex < r_shadowMapCascadeStableExtent.GetInteger();",
        "the nearest cascades take the stable extent first",
    )
    selftest = braced_body(projected, "bool R_ShadowMapCascadeTurnSelfTest(", "cascade turn self-test")
    require(selftest, "if ( stableTotal != 0 || tightTotal < 12 ) {", "no scale change in a full turn")
    require(
        read("src/renderer/ModernShadowPlanner.cpp"),
        "if ( !R_ShadowMapCascadeTurnSelfTest() ) {",
        "the diagnostic self-test runs the turn",
    )
    require(
        read("src/renderer/RenderSystem_init.cpp"),
        'idCVar r_shadowMapCascadeStableExtent( "r_shadowMapCascadeStableExtent", "2", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,',
        "the setting counts cascades: the two nearest by default, the owner's choice of 27 November 2026",
    )


def validate_ci_registration() -> None:
    validator = read("tools/validation/openq4_validate.py")
    commit = read(".github/workflows/commit-validation.yml")
    push = read(".github/workflows/push-verification.yml")

    if validator.count("renderer_vulkan_shadow_compatibility.py") != 1:
        raise AssertionError(
            "Local validation runner must register the Vulkan shadow compatibility test exactly once"
        )

    for workflow, context in (
        (commit, "commit validation workflow"),
        (push, "push verification workflow"),
    ):
        if workflow.count(TEST_PATH) != 2:
            raise AssertionError(f"{context} must compile and directly run {TEST_PATH}")
        require(workflow, f"python {TEST_PATH}", context)


def validate_static_signature_view_independence_contract() -> None:
    """A light's static caster signature does not follow the camera.

    The signature names the depth a light's cached maps hold. It used to hash,
    for each static caster, whether the view also saw that caster's stencil
    volume (a caster kept for the map alone is "expanded"). That bit flips as
    the player walks past a caster, the depth it writes does not change, and
    every flip rendered all of the light's maps again: on a walk through hub2
    half of the shadow maps rendered fresh, on both renderers, were for this.

    The caster's identity, material, geometry and placement stay hashed, and
    the count of expanded casters is still kept for the reports.
    """
    interaction = read("src/renderer/Interaction.cpp")
    record = require_shared_caster_classification(interaction, "static caster signature")
    require_order(
        record,
        (
            # the routing verdict, not a second classification
            "const bool dynamicCaster ) {",
            # counted for the reports, live or static
            "if ( expandedCaster ) {",
            "vLight->shadowMapExpandedCasterCount++;",
            # live casters never reach the signature
            "if ( dynamicCaster ) {",
            "return;",
            "hash = R_ShadowMapHashInt( hash, entityDef != NULL ? entityDef->index : -1 );",
            # the material's decl index names it; its name where it has none
            "if ( shader != NULL && shader->Index() >= 0 ) {",
            "hash = R_ShadowMapHashInt( hash, shader->Index() );",
            "hash = R_ShadowMapHashString( hash, shader != NULL ? shader->GetName() : NULL );",
            "hash = R_ShadowMapHashInt( hash, translucent ? 1 : 0 );",
            "hash = R_ShadowMapCutoutCoverageSignature( shader, hash );",
            "hash = R_ShadowMapHashInt( hash, casterTris->numVerts );",
            "hash = R_ShadowMapHashInt( hash, casterTris->numIndexes );",
            "hash = R_ShadowMapHashInt( hash, entityDef->lastModifiedFrameNum );",
            "hash = R_ShadowMapHashInt( hash, entityDef->dynamicModelFrameCount );",
            "hash = R_ShadowMapHashFloat( hash, entityDef->modelMatrix[i] );",
        ),
        "what a static caster contributes to the signature",
    )
    # Nor does it follow the order the casters arrive in. They reach a light
    # in the order their entities are walked, R_SortViewEntities orders
    # entities that share a model by the address the frame gave each view
    # entity, and two such casters change places as the camera moves. Chained
    # into one running hash, the same set of casters then had another
    # signature and every map of a still light rendered again. Each caster is
    # hashed from the same start, its bits are spread, and the results are
    # added: a sum is the same in any order.
    require_order(
        record,
        (
            "int hash = static_cast<int>( 2166136261u );",
            "hash = R_ShadowMapHashInt( hash, entityDef != NULL ? entityDef->index : -1 );",
            "hash = R_ShadowMapHashFloat( hash, entityDef->modelMatrix[i] );",
            "unsigned int mixed = static_cast<unsigned int>( hash );",
            "mixed *= 0x85ebca6bu;",
            "mixed *= 0xc2b2ae35u;",
            "vLight->shadowMapCasterSignature = static_cast<int>(",
            "static_cast<unsigned int>( vLight->shadowMapCasterSignature ) + mixed );",
        ),
        "the static signature is a sum of per-caster hashes",
    )
    chained = [
        line.strip() for line in record.splitlines()
        if "shadowMapCasterSignature" in line and "+ mixed" not in line
        and "vLight->shadowMapCasterSignature = static_cast<int>(" not in line
        and not line.strip().startswith("//")
    ]
    if chained:
        raise AssertionError(
            "A caster's hash must not start from the light's running signature: " + chained[0]
        )
    require_order(
        read("src/renderer/tr_light.cpp"),
        (
            "const size_t leftEntityKey = reinterpret_cast<size_t>( left );",
            "qsort( sortedEntities, count, sizeof( sortedEntities[0] ), R_QsortViewEntitiesByModel );",
        ),
        "the entity order the signature must not depend on",
    )
    hashed = [line for line in record.splitlines() if "Hash" in line and "expandedCaster" in line]
    if hashed:
        raise AssertionError(
            "The caster-only state follows the view and must not enter the static signature: " + hashed[0].strip()
        )
    # The state only decides stencil work: whether the volume is linked and culled.
    add = braced_body(interaction, "void idInteraction::AddActiveInteraction(", "active interaction")
    require_compact(
        add,
        "const bool shadowMapCasterOnly = ( shadowScissorWasEmpty || shadowMapViewFrustumCulled ) && shadowMapConservativeCandidate;",
        "caster-only is a property of the view",
    )
    for backend in ("src/renderer/Vulkan/vk_ShadowMap.cpp",):
        source = read(backend)
        for token in ("surf->scissorRect", "caster->scissorRect"):
            if token in source:
                raise AssertionError(f"{backend} must not read a caster's view scissor when it draws a map")

    # Which static casters a still light's map holds does not follow the
    # camera either. The shadow LOD drops a far entity's shadow to save drawing
    # it every frame; a static caster is drawn into the map once, and admitted
    # by distance it rendered the map again each time the player crossed its
    # range. A light that moves draws its map every frame and keeps the LOD.
    # lightHoldsStill is hoisted out of the surface loop; it is false only
    # where no surface reaches map admission (no shadows, suppressed, or no
    # map caster policy), and those surfaces leave the loop before it.
    require_order(
        add,
        (
            "const bool lightHoldsStill = ( interactionHasShadows && !shadowSuppressed && shadowMapCasterPolicyActive )",
            "? !R_ShadowMapLightIsMoving( lightDef, tr.frameCount )",
            ": false;",
            "for ( int i = 0; i < numSurfaces; i++ ) {",
            "if ( !interactionHasShadows || shadowSuppressed ) {",
            "continue;",
            "if ( shadowMapCasterPolicyActive ) {",
            SHARED_CASTER_CLASSIFICATION,
            "const bool casterLODAdmitted = sint->shadowStencilEligible",
            "|| ( lightHoldsStill && !dynamicCasterSurf )",
            "|| R_CachedInteractionShadowLODAdmitted( sint, entityDef );",
        ),
        "a static caster of a still light is a map caster at any distance",
    )

    # A model's first snapshot is not the model moving. Counted as a change,
    # a still machine or a corpse stood outside the static map for a quarter
    # of a second when first seen and rendered the map again on joining it.
    dynamic = braced_body(interaction, "static bool R_ShadowMapCasterIsDynamic(", "live caster rule")
    require_order(
        dynamic,
        (
            "if ( entityDef->lastModifiedFrameNum >= recentFrame ) {",
            "return true;",
            "return hasDynamicGeometry && entityDef->dynamicModelRegenFrame >= recentFrame;",
        ),
        "a caster is live while it is updated or its snapshot is replaced",
    )
    if "dynamicModelFrameCount >= recentFrame" in dynamic:
        raise AssertionError("A first dynamic-model snapshot must not class a caster as live")
    light = read("src/renderer/tr_light.cpp")
    require_order(
        braced_body(light, "idRenderModel *R_EntityDefDynamicModel(", "dynamic model snapshot"),
        (
            "if ( !def->dynamicModel ) {",
            "const bool replacesSnapshot = def->cachedDynamicModel != NULL;",
            "def->cachedDynamicModel = model->InstantiateDynamicModel(",
            "def->dynamicModelFrameCount = tr.frameCount;",
            "if ( replacesSnapshot ) {",
            "def->dynamicModelRegenFrame = tr.frameCount;",
        ),
        "only a snapshot that replaces an earlier one is stamped as a change",
    )
    require(read("src/rendergeo/RenderGeometry.h"), "dynamicModelRegenFrame;", "entity field")
    require(read("src/rendergeo/RenderGeometryLocalDefs.cpp"), "dynamicModelRegenFrame\t= 0;", "entity field starts at zero")
    # the signature still follows every snapshot, first or not
    require(record, "hash = R_ShadowMapHashInt( hash, entityDef->dynamicModelFrameCount );",
            "a new snapshot still changes the signature")


def validate_receiver_stock_lighting_parity_contract() -> None:
    """A shadow receiver lights a stock surface exactly as the unshadowed
    interaction does: a shadow map may only take light away.

    OpenGL's two receivers normalized the stock normal-map sample, which the
    classic interaction and the three Vulkan interactions use as stored. A
    filtered sample is shorter than a unit vector wherever the bump detail
    turns, so every such edge was lit harder with shadow maps on than with
    stencil shadows or with none.
    """
    classic = read("content/baseoq4/pak0/glprogs/material_interaction.fs")
    require_order(
        braced_body(classic, "vec3 DecodeStockLocalNormal(", "classic stock normal"),
        ("return vec3( bumpSample.a, bumpSample.g, bumpSample.b ) * 2.0 - 1.0;",),
        "the classic interaction uses the stock normal as stored",
    )
    require(
        braced_body(classic, "float StockSpecularTerm(", "classic stock specular"),
        "return specular * specular * 2.0;",
        "the classic stock specular term carries its doubling",
    )
    for name in ("shadow_interaction.fs", "shadow_point_interaction.fs"):
        shader = read(f"content/baseoq4/pak0/glprogs/{name}")
        require_order(
            braced_body(shader, "vec3 DecodeLocalNormal(", f"{name} normal decode"),
            (
                "if ( uMaterialEnhanced < 0.5 ) {",
                "return vec3( bumpSample.a, bumpSample.g, bumpSample.b ) * 2.0 - 1.0;",
                "localNormalXY *= max( uMaterialNormalScale, 0.0 );",
            ),
            f"{name}: the stock normal as stored, the enhanced one rebuilt",
        )
        if "SafeNormalize( vec3( bumpSample.a, bumpSample.g, bumpSample.b )" in shader:
            raise AssertionError(f"{name} must not normalize the stock normal-map sample")
        require(
            braced_body(shader, "float LegacySpecularTerm(", f"{name} stock specular"),
            "return specular * specular * 2.0;",
            f"{name}: the stock specular term as the classic interaction has it",
        )
        require(
            shader,
            "return specularSample * uSpecularColor.rgb * CelSpecularTerm( LegacySpecularTerm( halfAngle, localNormal ) );",
            f"{name}: cel banding steps the same specular value as the classic interaction",
        )
    for name in ("interaction.frag", "interaction_shadow.frag", "interaction_shadow_point.frag"):
        require(
            read(f"src/renderer/Vulkan/shaders/{name}"),
            ": vec3(bumpSample.a, bumpSample.g, bumpSample.b) * 2.0 - 1.0;",
            f"{name}: the stock normal as stored",
        )


def validate_shared_static_cube_contract() -> None:
    """One resident entry holds the static depth of both ownerships of a light.

    The LOCAL map of a light takes its global casters, the GLOBAL map its local
    (noSelfShadow) ones as well. A resident cache entry holds static depth only:
    live casters are drawn over a copy of it in each view. So the two entries
    are the same whenever no local caster is static, which is the ordinary case
    of a character standing in a light. OpenGL has always kept one entry then.
    Vulkan kept one for each ownership, rendered both when the static depth
    changed, and gave the LOCAL entry another name each time a character walked
    into the light or out of it.

    The rule is one function for both back ends. On Vulkan the GLOBAL pass of
    such a light owns no entry: it names the LOCAL pass's, which that pass
    restores, reads in place or publishes in the same view, and composes over a
    copy: in a scratch cube for a point light, in an atlas block for a projected
    one.
    """
    classification = read("src/renderer/ShadowMapClassification.cpp")
    rule = braced_body(classification, "bool R_ShadowMapOwnershipsShareResidentDepth(", "shared resident depth rule")
    require_order(
        rule,
        (
            "if ( localStaticCasters || localTranslucentCasters ) {",
            "return false;",
            "return !localDynamicCasters || dynamicsComposed;",
        ),
        "the ownerships share an entry while no local caster is drawn into it",
    )
    selftest = braced_body(classification, "bool R_ShadowMapCachePolicySelfTest(", "shared policy self-test")
    for case in ("R_ShadowMapOwnershipsShareResidentDepth( false, false, false, false )",
                 "R_ShadowMapOwnershipsShareResidentDepth( false, false, true, true )",
                 "!R_ShadowMapOwnershipsShareResidentDepth( false, false, true, false )",
                 "!R_ShadowMapOwnershipsShareResidentDepth( true, false, false, true )",
                 "!R_ShadowMapOwnershipsShareResidentDepth( false, true, false, true )"):
        require(selftest, case, "the self-test covers the shared resident depth rule")

    header = read("src/renderer/Vulkan/vk_ShadowMap.h")
    require(header, "bool\t\t\t\tsharesStatic;", "a pass can name another pass's resident cube")
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    composes = braced_body(vk, "static bool VK_ShadowMap_ComposesLocalCasters(", "which lights share a cube")
    require_order(
        composes,
        (
            "vLight->localShadowMapDynamicCasters == NULL ) {",
            "return false;",
            "return !R_ClassifyShadowMapLight( vLight ).pointLight",
            "|| VK_ShadowMap_PointComposeAvailable();",
        ),
        "a light that composes its live local casters: a projected one always, a point one while it may",
    )
    share = braced_body(vk, "static bool VK_ShadowMap_SharePointStaticCube(", "sharing the LOCAL cube")
    require_order(
        share,
        (
            "light.passes[ VK_SHADOW_RECEIVER_LOCAL ];",
            "!VK_ShadowMap_ComposesLocalCasters( light.vLight )",
            # no static or translucent local caster: both ownerships have the one identity
            "VK_SHADOW_RECEIVER_LOCAL ) != VK_SHADOW_RECEIVER_GLOBAL",
            "!owner.valid",
            "owner.resourcePass != VK_SHADOW_RECEIVER_LOCAL",
            "!( owner.cacheHit || owner.cacheUpdate )",
            "light.tileSize != vkShadow.pointCache[ owner.cacheEntry ].cube.faceSize",
            "return false;",
            "pass.resourcePass = VK_SHADOW_RECEIVER_GLOBAL;",
            "pass.sharesStatic = true;",
            "pass.cacheHit = owner.cacheHit;",
            "pass.cacheEntry = owner.cacheEntry;",
            "pass.cacheSignature = owner.cacheSignature;",
            "if ( !VK_ShadowMap_ClaimPointComposeTarget( pass, frameSlot, light.tileSize ) ) {",
            "return false;",
            "return true;",
        ),
        "the GLOBAL pass names the LOCAL pass's cube and takes a scratch cube for its copy",
    )
    if "cacheUpdate = true" in share or "VK_ShadowMap_AllocPointCacheEntry" in share:
        raise AssertionError("A pass that shares a cube must not publish or allocate one")
    # the LOCAL pass is prepared first, then aliased, then shared, and only then scheduled alone
    require_order(
        vk,
        (
            "VK_ShadowMap_AliasPass( entry, receiverPass, VK_SHADOW_RECEIVER_LOCAL );",
            """if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
                    && VK_ShadowMap_SharePointStaticCube( entry ) ) {
                continue;
            }""",
            """VK_ShadowMap_SchedulePass(
                            vLight, viewDef, receiverPass,
                            stencilFallbackAvailable,
                            true, pointSize, 1, 1 );""",
        ),
        "a point light's GLOBAL pass shares before it is scheduled on its own",
    )
    # A projected light does the same with its atlas block for the copy.
    share_tile = braced_body(vk, "static bool VK_ShadowMap_ShareProjectedStaticTile(", "sharing the LOCAL tile")
    require_order(
        share_tile,
        (
            "light.passes[ VK_SHADOW_RECEIVER_LOCAL ];",
            "!VK_ShadowMap_ComposesLocalCasters( light.vLight )",
            "VK_SHADOW_RECEIVER_LOCAL ) != VK_SHADOW_RECEIVER_GLOBAL",
            "!owner.valid",
            "!( owner.cacheHit || owner.cacheUpdate )",
            "return false;",
            "if ( !VK_ShadowMap_AllocTileBlock(",
            "return false;",
            "pass.resourcePass = VK_SHADOW_RECEIVER_GLOBAL;",
            "pass.sharesStatic = true;",
            "pass.cacheHit = owner.cacheHit;",
            "pass.cacheEntry = owner.cacheEntry;",
            "pass.composeDynamic = true;",
            "VK_ShadowMap_SetProjectedPassRects( light, pass, tileX, tileY,",
            "light.invAtlasSize[ 0 ] );",
            "return true;",
        ),
        "the GLOBAL pass names the LOCAL pass's tile and takes an atlas block for its copy",
    )
    if "cacheUpdate = true" in share_tile or "residentSet =" in share_tile:
        raise AssertionError("A pass that shares a tile neither publishes one nor reads one in place")
    require_order(
        vk,
        (
            """if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
                    && VK_ShadowMap_ShareProjectedStaticTile( entry ) ) {
                continue;
            }""",
            """VK_ShadowMap_SchedulePass(
                            vLight, viewDef, receiverPass,
                            stencilFallbackAvailable, false,""",
        ),
        "a projected light's GLOBAL pass shares before it is scheduled on its own",
    )
    render_atlas = braced_body(vk, "bool VK_ShadowMap_RenderAtlas(", "Vulkan shadow map recording")
    require_order(
        render_atlas,
        (
            # counted as a composed pass, not a fresh one, in a view where the LOCAL pass publishes
            "if ( pass.sharesStatic ) {",
            "if ( !owner.valid || !owner.cacheUpdate",
            "|| owner.cacheEntry != pass.cacheEntry",
            "projectedComposeCount++;",
            "projectedFreshCount++;",
            # the fresh scope neither clears nor renders its block
            "if ( !pass.valid || pass.cacheHit || pass.sharesStatic || pass.resourcePass != p ) continue;",
            """if ( !pass.valid || pass.cacheHit || pass.sharesStatic
                    || pass.resourcePass
                        != receiverPass ) {
                continue;
            }""",
            # it is restored by a copy, from an entry that was resident or was published above
            """if ( !pass.valid
                    || !( pass.cacheHit || pass.sharesStatic )
                    || pass.resourcePass
                        != (vkShadowReceiverPass_t)passIndex""",
            "haveCacheCopies = true;",
            # publish: entries become destinations (one batch), then the copies
            "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,",
            "VK_ShadowMap_FlushImageBarriers( cmd, cacheBarriers, cacheBarrierCount );",
            "VK_ShadowMap_CopyDepthTile( cmd,",
            "vkShadow.atlasImage,",
            "pass.tileX, pass.tileY,",
            "VK_ShadowMap_FlushImageBarriers( cmd, cacheBarriers, cacheBarrierCount );",
            # restore: the sources' transitions are flushed before any copy
            """if ( !pass.valid || !( pass.cacheHit || pass.sharesStatic )
                    || pass.residentSet != VK_NULL_HANDLE""",
            "VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,",
            "VK_ShadowMap_FlushImageBarriers( cmd, hitBarriers, hitBarrierCount );",
            "cache.image, 0, 0,",
            # and only then are the entries read in place given the layout their receivers sample
            """if ( !pass.valid || !pass.cacheHit
                    || pass.residentSet == VK_NULL_HANDLE""",
            "VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,",
            "VK_ShadowMap_FlushImageBarriers( cmd, hitBarriers, hitBarrierCount );",
            "GL SHADOWMAP_RENDER_COMPOSE_DYNAMIC (draw_arb2.cpp): every cached",
        ),
        "a sharing projected pass is restored before its light's in-place entry is settled",
    )
    # It renders no static face: the LOCAL pass left the cube rendered or resident.
    require(vk, "const bool renderCube = !pass.cacheHit && !pass.sharesStatic;",
            "a sharing pass does not render the resident cube again")
    invalidate = braced_body(vk, "static void VK_ShadowMap_InvalidatePassResource(", "pass invalidation")
    require_order(
        invalidate,
        (
            # its own failure leaves the owner's cube alone
            "if ( !owner.sharesStatic && owner.cacheEntry >= 0",
            "VK_ShadowMap_ClearPointEntryMetadata(",
            "if ( pass.valid && pass.resourcePass == resourcePass ) {",
            # and the owner's failure takes it along
            """if ( pass.valid && pass.sharesStatic
                    && resourcePass == VK_SHADOW_RECEIVER_LOCAL ) {
                pass.valid = false;
            }""",
        ),
        "a sharing pass neither clears the owner's entry nor outlives it",
    )
    estimate = braced_body(vk, "static bool VK_ShadowMap_EstimateUpdateCost(", "update cost estimate")
    require_order(
        estimate,
        (
            "&& !VK_ShadowMap_HasLocalCasters( vLight )",
            """if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL && cacheable
                    && VK_ShadowMap_ComposesLocalCasters( vLight )""",
            "continue;",
            "cost++;",
        ),
        "a shared GLOBAL map is not counted as a second render",
    )
    for label in ('"reuse+compose+shared"', '"shared+compose"'):
        require(vk, label, "the report names a pass that shares the LOCAL cube")
    movers = read("tools/tests/renderer_shadow_mapping_movers.py")
    require(movers, '("reuse", "publish", "scratch", "alias", "shared")',
            "the mover scenarios accept a shared GLOBAL pass as mapped")


def validate_moving_light_cache_bypass_contract() -> None:
    """A moving light draws its shadow maps directly, on both renderers.

    The static cache keeps a light's still casters so that a view only has to
    draw the moving ones over them. A light that itself moves has a new map
    every view: through the cache, each view published a map the next could
    not use, copied it, and drew the live casters over the copy, and took a
    cache record to do it. On one route through hub2 two lights riding the
    data router did that 590 times in 504 views.

    "Moving" is the light's shape changing (origin, axes, radius, projection),
    stamped apart from lastModifiedFrameNum, which also follows a colour that
    animates. A light whose colour alone changes keeps its cache.
    """
    policy = read("src/renderer/ShadowMapClassification.cpp")
    require_order(
        braced_body(policy, "bool R_ShadowMapLightIsMoving(", "moving light rule"),
        (
            "lightDef != NULL && lightDef->lastMovedFrameNum > 0",
            "&& lightDef->lastMovedFrameNum >= frame - shadowMapMovingLightFrames;",
        ),
        "a light is moving while its shape changed within two game tics",
    )
    # Not the casters' quarter second: a light that has stopped would draw its
    # maps afresh every frame for that long before it was cached again.
    require_order(
        braced_body(policy, "int R_ShadowMapMovingLightFramesFor(", "moving light window"),
        (
            "static_cast<double>( SHADOWMAP_MOVING_LIGHT_WINDOW_MSEC ) / frameMsec ) + 1.0;",
            "return Max( 2, static_cast<int>( frames ) );",
        ),
        "the window bridges two game tics",
    )
    require(policy, "static const int SHADOWMAP_MOVING_LIGHT_WINDOW_MSEC = 70;", "seventy milliseconds")
    require_order(
        braced_body(policy, "bool R_ShadowMapMovingLightSkipsCache(", "cache bypass rule"),
        (
            "!r_shadowMapCacheMovingLights.GetBool() && vLight != NULL",
            "&& R_ShadowMapLightIsMoving( vLight->lightDef, frame );",
        ),
        "the bypass has a comparison switch",
    )
    # the stamp is set where a light update finds the shape changed, and only there
    world = read("src/renderer/RenderWorld.cpp")
    require_order(
        world,
        (
            "rlight->origin == light->parms.origin &&",
            "justUpdate = true;",
            "light->lightHasMoved = true;",
            # the geometry alone: the shape test above also fails for a
            # dropped prelight model, on every update of a light that once moved
            "if ( !( rlight->origin == light->parms.origin && rlight->axis == light->parms.axis",
            "&& rlight->lightRadius == light->parms.lightRadius",
            "&& rlight->parallel == light->parms.parallel ) ) {",
            "light->lastMovedFrameNum = tr.frameCount;",
            "R_FreeLightDefDerivedData( light );",
            "light->lastModifiedFrameNum = tr.frameCount;",
        ),
        "a change of shape stamps the move; any update stamps the modification",
    )
    if world.count("lastMovedFrameNum = tr.frameCount;") != 1:
        raise AssertionError("Only a change of the light's shape counts as a move")
    require(read("src/rendergeo/RenderGeometryLocalDefs.cpp"), "lastMovedFrameNum = 0;", "a new light has not moved")

    # all four cacheable rules ask first, so the planner's estimate agrees with the draw
    guard = "if ( R_ShadowMapMovingLightSkipsCache( vLight, backEnd.frameCount ) ) { return false; }"
    for path, markers in (
            ("src/renderer/Vulkan/vk_ShadowMap.cpp",
             ("static bool VK_ShadowMap_StaticCacheable(", "static bool VK_ShadowMap_StaticCacheableReadOnly(")),
            ("src/renderer/draw_arb2.cpp",
             ("static bool RB_ShadowMapStaticCacheable(", "static bool RB_ShadowMapStaticCacheableReadOnly("))):
        source = read(path)
        for marker in markers:
            body = braced_body(source, marker, marker)
            require_order(
                body,
                (
                    "if ( R_ShadowMapMovingLightSkipsCache( vLight, backEnd.frameCount ) ) {",
                    "return false;",
                ),
                f"{path}: {marker} refuses a moving light",
            )
            # before any other statement of the rule
            if compact(body).find(compact("R_ShadowMapMovingLightSkipsCache(")) > 400:
                raise AssertionError(f"{path}: {marker} must refuse a moving light before anything else")
    # the distance rule for static casters uses the same notion of a still light
    # (hoisted out of the surface loop; its false arm covers only surfaces
    # that never reach map admission, see the view-independence contract)
    require_compact(
        read("src/renderer/Interaction.cpp"),
        "const bool lightHoldsStill = ( interactionHasShadows && !shadowSuppressed && shadowMapCasterPolicyActive )"
        " ? !R_ShadowMapLightIsMoving( lightDef, tr.frameCount ) : false;",
        "the static-caster rule and the cache agree on what a still light is",
    )
    require_compact(
        read("src/renderer/RenderSystem_init.cpp"),
        'idCVar r_shadowMapCacheMovingLights( "r_shadowMapCacheMovingLights", "0", CVAR_RENDERER | CVAR_BOOL,',
        "off by default, not archived",
    )
    require(read("docs/user/shadow-mapping.md"), "`r_shadowMapCacheMovingLights`", "the switch is in the user guide")


def validate_stencil_fallback_release_contract() -> None:
    """A light leaves the stencil fallback once it stops failing.

    A light whose shadow map fails builds its stencil volumes again so that it
    has a fallback. It keeps trying its map in every view, so it is not stuck
    on stencil shadows, but the flag was never cleared and one bad frame cost
    the light its volume elision for the rest of the level.

    The light now counts the views it goes through with nothing asking for the
    fallback. A failed pass in either renderer, or a caster its map cannot
    hold, restarts the count, so a light that keeps failing is never released
    and never flickers; a light out of view is not counted at all. The release
    is decided before any of the light's interactions are looked at for a
    view, so that a view never has some volumes and not others.
    """
    light = read("src/renderer/tr_light.cpp")
    set_view = braced_body(light, "viewLight_t *R_SetLightDefViewLight(", "light set up for a view")
    require_order(
        set_view,
        (
            "if ( light->viewCount == tr.viewCount ) {",
            "return light->viewLight;",
            "light->viewCount = tr.viewCount;",
            "if ( light->shadowMapStencilFallbackSticky ) {",
            "const int holdViews = r_shadowMapStencilFallbackViews.GetInteger();",
            "if ( holdViews > 0",
            "&& ++light->shadowMapStencilFallbackCleanViews > holdViews ) {",
            "light->shadowMapStencilFallbackSticky = false;",
            "light->shadowMapStencilFallbackCleanViews = 0;",
            "vLight = (viewLight_t *)R_ClearedFrameAlloc( sizeof( *vLight ) );",
        ),
        "the release is decided once a view, before the light's interactions",
    )
    if light.count("shadowMapStencilFallbackSticky = false;") != 1:
        raise AssertionError("A light leaves the stencil fallback in one place only")

    # everything that asks for the fallback restarts the count
    interaction = read("src/renderer/Interaction.cpp")
    require_compact(
        interaction,
        """lightDef->shadowMapStencilFallbackSticky = true;
            lightDef->shadowMapStencilFallbackFrame = tr.frameCount;
            lightDef->shadowMapStencilFallbackCleanViews = 0;""",
        "a caster the map cannot hold restarts the count",
    )
    for path, marker in (("src/renderer/draw_arb2.cpp", "static void RB_ShadowMapMarkStencilFallbackSticky("),
                         ("src/renderer/Vulkan/vk_ShadowMap.cpp", "void VK_ShadowMap_MarkStencilFallbackSticky(")):
        require_order(
            braced_body(read(path), marker, "back-end failure mark"),
            (
                "if ( vLight == NULL || vLight->lightDef == NULL ) {",
                "return;",
                # before the early return for a light already marked
                "vLight->lightDef->shadowMapStencilFallbackFrame = backEnd.frameCount;",
                "vLight->lightDef->shadowMapStencilFallbackCleanViews = 0;",
                "if ( vLight->lightDef->shadowMapStencilFallbackSticky ) {",
                "return;",
                "vLight->lightDef->shadowMapStencilFallbackSticky = true;",
            ),
            f"{path}: every failed pass restarts the count, marked or not",
        )

    # A receiver that can only be shadowed by stencil volumes needs them in
    # every view it is drawn. The hold is renewed whether or not the volumes
    # are there: renewed only when they were missing, the light counted the
    # views that had them as clean and left the fallback again and again,
    # drawing those receivers unshadowed for a frame each time.
    receiver_fallbacks = braced_body(
        read("src/renderer/draw_arb2.cpp"),
        "static void RB_ShadowMapDrawReceiverFallbacks(",
        "OpenGL receiver fallback draw",
    )
    require_order(
        receiver_fallbacks,
        (
            "if ( receiverFallbackSurfaces <= 0 ) {",
            "return;",
            "RB_ShadowMapMarkStencilFallbackSticky( vLight );",
            "if ( passKind == SHADOWMAP_PASS_LOCAL ) {",
        ),
        "every view that draws a fallback receiver renews the light's hold on its volumes",
    )
    if "primaryShadowSurfs == NULL && secondaryShadowSurfs == NULL" in receiver_fallbacks:
        raise AssertionError("The receiver fallback hold must not depend on the volumes being absent")

    # A render-thread snapshot carries the flag it was taken with. Copied back
    # as it stands it would undo a release decided meanwhile; only a failure
    # stamped on the snapshot afterwards is news.
    retire = braced_body(read("src/renderer/FrameSnapshot.cpp"), "void R_RetireRenderSnapshots(", "snapshot retire")
    require_order(
        retire,
        (
            "snapshot->shadowMapStencilFallbackSticky && snapshot->world != NULL",
            "&& source->lastModifiedFrameNum == snapshot->lastModifiedFrameNum",
            "&& snapshot->shadowMapStencilFallbackFrame > source->shadowMapStencilFallbackFrame ) {",
            "source->shadowMapStencilFallbackSticky = true;",
            "source->shadowMapStencilFallbackFrame = snapshot->shadowMapStencilFallbackFrame;",
            "source->shadowMapStencilFallbackCleanViews = 0;",
        ),
        "a retiring snapshot marks the light only for a failure newer than the light knows",
    )
    header = read("src/rendergeo/RenderGeometry.h")
    for token in ("shadowMapStencilFallbackFrame;", "shadowMapStencilFallbackCleanViews;"):
        require(header, token, "light fields")
    defs = read("src/rendergeo/RenderGeometryLocalDefs.cpp")
    require_order(
        defs,
        ("shadowMapStencilFallbackSticky = false;", "shadowMapStencilFallbackFrame = 0;",
         "shadowMapStencilFallbackCleanViews = 0;"),
        "a new light starts outside the fallback",
    )
    require_compact(
        read("src/renderer/RenderSystem_init.cpp"),
        'idCVar r_shadowMapStencilFallbackViews( "r_shadowMapStencilFallbackViews", "240", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,',
        "240 views by default; 0 keeps the old behaviour",
    )
    require(read("docs/user/shadow-mapping.md"), "`r_shadowMapStencilFallbackViews`", "the setting is in the user guide")


def validate_scratch_cube_pool_contract() -> None:
    """Vulkan's scratch point cubes have a memory ceiling and are given back.

    A view takes a scratch cube for each point pass that is not read from the
    resident cache: an uncached map, or the copy a cached one composes over.
    The pool was created cube by cube up to 512 and never released. One view
    from outside the level, from where every area is visible, mapped 289 point
    lights and left 2.0 GB resident for the rest of the session, beside a cache
    bounded at 512 MiB; at the Maximum preset's 2048 faces the pool could reach
    51 GB.

    The pool now has the cache's memory figure again as its ceiling, with the
    cache's floor of twelve, and a pass beyond it fails as an allocation does.
    Cubes that no view has needed for a whole window of wall time are released
    between frames, when no command buffer in flight can still name them.
    """
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")

    limit = braced_body(vk, "static int VK_ShadowMap_ScratchCubeLimit(", "scratch cube ceiling")
    require_order(
        limit,
        (
            "const double cubeBytes = 6.0 * faceSize * faceSize",
            "* VK_ShadowMap_DepthBytesPerPixel();",
            "r_shadowMapPointCacheMegs.GetInteger()",
            "const double affordable = floor( budgetBytes / cubeBytes );",
            "return idMath::ClampInt( SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS,",
            "VK_SHADOW_MAX_POINT_CUBES, cubes );",
        ),
        "the pool's ceiling is the cache's memory figure, with its floor",
    )
    # both composed copies and uncached maps route through the bounded scratch claimer
    claim_scratch = braced_body(vk, "static int VK_ShadowMap_ClaimScratchPointCube(", "scratch cube claimer")
    require_order(
        claim_scratch,
        (
            "const int scratchLimit = VK_ShadowMap_ScratchCubeLimit();",
            "if ( vkShadow.pointCubesUsed >= scratchLimit",
            "VK_ShadowMap_EnsurePointCube( vkShadow.pointCubesUsed, wantedSize )",
            "R_ShadowMapEffectivePointCacheBudgetMegs( VK_ShadowMap_PointSizeValue() )",
            "VK_ShadowMap_ScratchCubeResidentBytes()",
        ),
        "scratch cube claimer enforces the slot ceiling and adaptive byte budget",
    )
    if vk.count("VK_ShadowMap_ClaimScratchPointCube(") < 3:
        raise AssertionError("Both composed copies and uncached maps must claim scratch cubes through the bounded claimer")
    if "vkShadow.pointCubesUsed >= VK_SHADOW_MAX_POINT_CUBES" in vk:
        raise AssertionError("No scratch cube may be claimed against the array size alone")

    # every view's use is folded into the frame's peak before it is reset
    if compact(vk).count(compact(
            "vkShadow.pointCubesPeakFrame = Max( vkShadow.pointCubesPeakFrame, vkShadow.pointCubesUsed ); "
            "vkShadow.pointCubesUsed = 0;")) != 2:
        raise AssertionError("Both view resets must record how many scratch cubes the view used")

    trim = braced_body(vk, "static void VK_ShadowMap_TrimScratchCubes(", "scratch cube trim")
    require_order(
        trim,
        (
            "vkShadow.pointCubesPeakRecent[ 0 ] = Max(",
            "Max( vkShadow.pointCubesPeakFrame, vkShadow.pointCubesUsed ) );",
            "vkShadow.pointCubesPeakFrame = 0;",
            # wall time, so a high refresh rate does not shorten the window
            "const int now = Sys_Milliseconds();",
            "if ( now - vkShadow.pointCubesWindowStart < VK_SHADOW_SCRATCH_TRIM_MSEC ) {",
            "return;",
            # what this window and the last one needed, and some to spare
            "const int needed = Max( vkShadow.pointCubesPeakRecent[ 0 ],",
            "vkShadow.pointCubesPeakRecent[ 1 ] );",
            "+ Max( VK_SHADOW_SCRATCH_SPARE_CUBES, needed / 4 );",
            "for ( int i = VK_SHADOW_MAX_POINT_CUBES - 1 ; i >= keep ; i-- ) {",
            "VK_ShadowMap_DestroyPointCube( vkShadow.pointCubes[ i ] );",
            "vkShadow.pointCubesPeakRecent[ 1 ] = vkShadow.pointCubesPeakRecent[ 0 ];",
            "vkShadow.pointCubesPeakRecent[ 0 ] = 0;",
            "vkShadow.pointCubesWindowStart = now;",
        ),
        "only cubes no view needed for a whole window are released",
    )
    # between frames only: a recording frame may have bound a cube's sets
    require_order(
        braced_body(vk, "void VK_ShadowMap_BeginFrame(", "frame begin"),
        (
            "if ( vkCtx.device == VK_NULL_HANDLE || VK_GuiExecutor_FrameIsOpen() ) {",
            "return;",
            "VK_ShadowMap_TrimScratchCubes();",
        ),
        "the trim runs between frames",
    )
    if vk.count("VK_ShadowMap_TrimScratchCubes();") != 1:
        raise AssertionError("Scratch cubes are released at the frame boundary and nowhere else")
    # a uniform cube above keep may still be named by a frame in flight when
    # adaptive tiers were on until a frame ago, and its sets are freed at once
    require_compact(
        trim,
        "vkShadow.frameSerial - vkShadow.pointCubes[ i ].lastUsedSerial "
        "> static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT ) ) {",
        "the uniform trim waits out the frames in flight",
    )
    # compose tiles are given back between frames as well, after the cubes
    require_order(
        braced_body(vk, "void VK_ShadowMap_BeginFrame(", "frame begin"),
        (
            "if ( vkCtx.device == VK_NULL_HANDLE || VK_GuiExecutor_FrameIsOpen() ) {",
            "return;",
            "VK_ShadowMap_TrimScratchCubes();",
            "VK_ShadowMap_TrimComposeTiles();",
        ),
        "the compose tile trim runs between frames",
    )
    if vk.count("VK_ShadowMap_TrimComposeTiles();") != 1:
        raise AssertionError("Compose tiles are released at the frame boundary and nowhere else")
    require_order(
        braced_body(vk, "static void VK_ShadowMap_TrimComposeTiles(", "compose tile trim"),
        (
            "const bool composeEnabled = r_vkShadowComposeDirtyRect.GetBool()",
            "&& r_vkShadowSampleResident.GetBool()",
            "&& !r_shadowMapDebugOverlay.GetBool();",
            "Max( VK_FRAMES_IN_FLIGHT, R_ShadowMapResidentFrames() ) );",
            "const unsigned int age = vkShadow.frameSerial - tile.lastUsedSerial;",
            "if ( age <= static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT )",
            "|| ( composeEnabled && age <= idleFrames ) ) {",
            "continue;",
            "VK_Exec_FreeShadowCubeSets( tile.sets );",
            "VK_Device_DeferDestroy( tile.image, tile.attachmentView, VK_NULL_HANDLE,",
            "tile.allocation, tile.sampleView );",
            "memset( &tile, 0, sizeof( tile ) );",
        ),
        "an idle compose tile waits out its frames in flight and its image follows the fence",
    )

    report = braced_body(vk, "static void VK_ShadowMap_ReportViewCache(", "cache report")
    require(report, "scratchCubes=%d/%d", "the report shows the pool against its ceiling")
    require_order(
        report,
        ("VK_ShadowMap_ScratchCubesAllocated(),", "VK_ShadowMap_ScratchCubeLimit(),"),
        "the report shows the pool against its ceiling",
    )


def validate_resident_projected_sampling_contract() -> None:
    """An exact projected hit with nothing live over it is read where it lives.

    Every reused projected pass used to be copied from its cache image into a
    block of the view's atlas, each view, only to be sampled there. A hit with
    no moving caster needs none of that: the receivers bind the cache image
    itself. A view whose maps are all of that kind records no shadow work at
    all once the images rest in the layout they are read in.

    The risks are the lifetime of the image, of its view and of the descriptor
    sets that name it. The image and view retire behind the frame fence. The
    sets belong to the cache record and are rewritten lazily, one frame slot
    at a time, and never once the recording frame has bound them.
    """
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    header = read("src/renderer/Vulkan/vk_ShadowMap.h")
    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")

    require_compact(
        vk,
        """static idCVar r_vkShadowSampleResident( "r_vkShadowSampleResident", "1", CVAR_RENDERER | CVAR_BOOL,""",
        "the switch back to the copy path, on by default",
    )
    for token in (
        "VkDescriptorSet\t\tresidentSet;",
        "float\t\t\t\tinvMapSize;",
    ):
        require(header, token, "a projected pass names the image its receivers sample")

    resident_set = braced_body(
        vk,
        "static VkDescriptorSet VK_ShadowMap_ProjectedEntryResidentSet(",
        "the resident tile's descriptor set for this frame",
    )
    if "vkClassicShadowTransaction.active" in resident_set:
        raise AssertionError(
            "The sealed shared stream must read an exact projected hit in place, as classic does"
        )
    require_order(
        resident_set,
        (
            "!r_vkShadowSampleResident.GetBool()",
            # the overlay addresses the atlas; the sealed stream reads the
            # resident tile in place as the classic receivers do
            "r_shadowMapDebugOverlay.GetBool()",
            "entry.image == VK_NULL_HANDLE",
            "entry.sampleView == VK_NULL_HANDLE",
            "return VK_NULL_HANDLE;",
            "const int slot = VK_Exec_ActiveFrameSlot();",
            "entry.setImageSerial[ slot ] != entry.imageSerial",
            # bound earlier in the frame being recorded: it must not change
            "entry.setBoundFrame[ slot ] == vkShadow.frameSerial",
            "return VK_NULL_HANDLE;",
            "VK_Exec_WriteShadowImageSet( entry.sampleView,",
            "VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,",
            "entry.sets, slot )",
            "return VK_NULL_HANDLE;",
            "entry.setImageSerial[ slot ] = entry.imageSerial;",
            "entry.setBoundFrame[ slot ] = vkShadow.frameSerial;",
            "return entry.sets[ slot ];",
        ),
        "a frame slot's set is rewritten only while nothing recorded or in flight names it",
    )
    require_order(
        braced_body(vk, "void VK_ShadowMap_BeginFrame(", "frame begin"),
        (
            "vkShadow.frameSerial++;",
            "if ( vkCtx.device == VK_NULL_HANDLE || VK_GuiExecutor_FrameIsOpen() ) {",
        ),
        "every frame begun is counted before anything can return",
    )

    allocate = braced_body(
        vk,
        "static bool VK_ShadowMap_AllocateProjectedPass(",
        "projected pass allocation",
    )
    require_order(
        allocate,
        (
            "VkDescriptorSet residentSet = VK_NULL_HANDLE;",
            # only an exact hit with nothing live to draw over it
            "if ( schedule.action == VK_SHADOW_SCHEDULE_REUSE",
            "&& !VK_ShadowMap_PassHasDynamicCasters( light.vLight, receiverPass ) ) {",
            "residentSet = VK_ShadowMap_ProjectedEntryResidentSet(",
            "vkShadow.projectedCache[ schedule.cacheEntry ] );",
            # every other pass still claims its atlas block
            "if ( residentSet == VK_NULL_HANDLE",
            "&& !VK_ShadowMap_AllocTileBlock( blockSize, tileX, tileY ) ) {",
            "pass.composeDynamic = ( pass.cacheHit || pass.cacheUpdate )",
            "pass.residentSet = residentSet;",
            "vkShadow.residentPasses++;",
            # the rects address the image that is sampled
            "VK_ShadowMap_SetProjectedPassRects( light, pass, tileX, tileY,",
            "residentSet != VK_NULL_HANDLE",
            "? 1.0f / (float)blockSize : light.invAtlasSize[ 0 ] );",
        ),
        "an in-place pass holds no atlas block and addresses its own image",
    )

    # A tile's transition is appended to its phase's batch; the record takes
    # the new layout only with the barrier that moves it there, so the
    # record and the recorded barriers never disagree.
    transition = braced_body(
        vk,
        "static bool VK_ShadowMap_AppendProjectedTransition(",
        "resident tile layout transitions",
    )
    require_order(
        transition,
        (
            "VkImageMemoryBarrier2 *barriers,",
            "uint32_t &barrierCount,",
            "const uint32_t maxBarriers ) {",
            "if ( entry.image == VK_NULL_HANDLE || entry.layout == newLayout ) {",
            "return false;",
            "const VkImageLayout layouts[ 2 ] = { entry.layout, newLayout };",
            "case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:",
            "access[ i ] = VK_ACCESS_2_TRANSFER_READ_BIT;",
            "case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:",
            "access[ i ] = VK_ACCESS_2_TRANSFER_WRITE_BIT;",
            "case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:",
            "stages[ i ] = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;",
            "access[ i ] = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;",
            "if ( barrierCount < maxBarriers ) {",
            "barriers[ barrierCount++ ] = VK_ShadowMap_MakeImageBarrier(",
            "entry.image, 1, entry.layout, newLayout,",
            "stages[ 0 ], access[ 0 ], stages[ 1 ], access[ 1 ] );",
            "entry.layout = newLayout;",
            "return true;",
            "return false;",
        ),
        "each transition names the record's last use as its source",
    )
    if transition.count("entry.layout = newLayout;") != 1:
        raise AssertionError("A resident tile's record may only follow a barrier that was appended")

    render = braced_body(vk, "bool VK_ShadowMap_RenderAtlas(", "cached shadow rendering")
    require_order(
        render,
        (
            "int projectedRestingCount = 0;",
            "|| !VK_ShadowMap_ProjectedEntryHoldsContent( *cache ) ) {",
            "projectedCount++;",
            "if ( pass.residentSet != VK_NULL_HANDLE",
            "&& cache->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {",
            "projectedRestingCount++;",
            "bool haveCacheCopies = false;",
            "bool haveResidentTransitions = false;",
            "if ( pass.residentSet == VK_NULL_HANDLE ) {",
            "haveCacheCopies = true;",
            "haveResidentTransitions = true;",
            "const bool haveCacheHits = haveCacheCopies || haveResidentTransitions;",
        ),
        "hits split into copies and in-place reads, and resting ones owe nothing",
    )

    # The record's sets and view have exactly these owners.
    destroy = braced_body(vk, "static void VK_ShadowMap_DestroyProjectedCaches(", "projected cache teardown")
    require_order(
        destroy,
        (
            "VK_Exec_FreeShadowCubeSets( entry.sets );",
            "vkDestroyImageView( vkCtx.device, entry.sampleView, NULL );",
            "vmaDestroyImage( vkCtx.allocator, entry.image,",
            "memset( vkShadow.projectedCache, 0,",
        ),
        "teardown frees the sets and the view with the image",
    )
    if vk.count("VK_Exec_FreeShadowCubeSets( entry.sets );") != 1:
        raise AssertionError("A projected record's descriptor sets are freed at cache teardown only")
    require(
        braced_body(vk, "static bool VK_ShadowMap_PublishMomentViews(", "moment view publication"),
        "VK_Exec_RefreshShadowMomentSets( vkShadow.projectedCache[ i ].sets );",
        "resident tile sets follow the moment atlas like every other shadow set",
    )

    # Receivers: the set and the texel size of the image actually sampled.
    select = braced_body(interactions, "static void VK_Inter_SelectShadowMode(", "receiver shadow set selection")
    require_compact(
        select,
        """interPass.shadowSet = ( wantMode == 2 ) ? passState->pointSet
            : ( wantMode == 1 && passState->residentSet != VK_NULL_HANDLE )
                ? passState->residentSet : interPass.shadowSetAtlas;""",
        "a projected receiver binds the resident tile when its pass reads it in place",
    )
    require_order(
        interactions,
        (
            "const bool residentMap = passState->residentSet != VK_NULL_HANDLE",
            "&& passState->invMapSize > 0.0f;",
            "block.texelSize[ 0 ] = residentMap ? passState->invMapSize : state->invAtlasSize[ 0 ];",
            "block.texelSize[ 1 ] = residentMap ? passState->invMapSize : state->invAtlasSize[ 1 ];",
        ),
        "filter taps step by the sampled image's texel",
    )

    # The pool holds a set per frame slot for every projected record as well.
    require_compact(
        executor,
        """const int shadowSetBudget = ( 1 + VK_SHADOW_MAX_POINT_CUBES
            + 2 * VK_SHADOW_MAX_CACHE_SLOTS ) * VK_FRAMES_IN_FLIGHT;""",
        "descriptor pool budget covers resident projected tiles",
    )

    report = braced_body(vk, "static void VK_ShadowMap_ReportViewCache(", "cache report")
    require(report, "composed=%d inPlace=%d fallback=%d", "the report counts in-place reads")
    require_order(
        report,
        ("vkShadow.composePasses,", "vkShadow.residentPasses,", "vkShadow.budgetFallbacks,"),
        "the report counts in-place reads",
    )


def validate_prelight_caster_contract() -> None:
    """The static world of an off-centre light casts from its stencil volume.

    A shadow map drew each world surface whole. The stencil shadow of the
    static world under a prelit light is the dmap volume, built from the world
    triangles that face away from the light and cut to it. For a light whose
    source lies outside its own box the two differ: geometry between source and
    box shadowed the box in the map only, a surface in the box's boundary plane
    cast in stencil only, and under a distant or parallel light the map stored
    the faces turned towards the light. mcc_landing's light_9083 shadowed 49%
    of a view that stencil lights, q4cmp13's suns left lit 31% that it shadows.

    Such a light now casts the static world as one caster, the front caps of
    its prelight volume in both windings, and its world surfaces stand aside
    without sending the light to its stencil fallback.
    """
    light = read("src/renderer/tr_light.cpp")

    outside = braced_body(light, "bool R_ShadowMapLightSourceOutsideVolume(", "source outside the volume")
    require_order(
        outside,
        (
            "if ( !parms.pointLight ) {",
            "if ( parms.parallel ) {",
            "return true;",
            "idMath::Fabs( parms.lightCenter[axis] ) > idMath::Fabs( parms.lightRadius[axis] )",
        ),
        "off-centre point lights and every parallel light",
    )

    build = braced_body(light, "srfTriangles_t *R_ShadowMapBuildPrelightCaster(", "prelight caster builder")
    require_order(
        build,
        (
            "const bool folded = R_ShadowMapPrelightVolumeFoldsCaps( shadowTri );",
            "const int first = folded ? 0 : shadowTri->numShadowIndexesNoFrontCaps;",
            "const int range = shadowTri->numIndexes - first;",
            "if ( first < 0 || range < 3 || range % 3 != 0",
            "return NULL;",
            "R_ShadowMapPrelightCapOnCutout(",
            "const int count = caps.Num() * 3;",
            "shadowTri->shadowVertexes[source].xyz.w != 1.0f",
            "R_AllocStaticTriSurfIndexes( tri, count * 2 );",
            "tri->indexes[i + 1] = b;",
            "tri->indexes[i + 2] = c;",
            "tri->indexes[count + i + 1] = c;",
            "tri->indexes[count + i + 2] = b;",
            "R_BoundTriSurf( tri );",
        ),
        "front caps only (recovered from a folded volume, less cutouts), on unprojected vertexes, in both windings",
    )

    caster = braced_body(light, "srfTriangles_t *R_ShadowMapPrelightCaster(", "per-light prelight caster")
    require_order(
        caster,
        (
            "const int setting = r_shadowMapPrelightCasters.GetInteger();",
            "if ( setting <= 0 || !r_useOptimizedShadows.GetBool()",
            "light->parms.noShadows || light->parms.noDynamicShadows",
            "if ( setting < 2 && !R_ShadowMapLightSourceOutsideVolume( light->parms ) ) {",
            "R_IsUsablePrelightModel( prelightModel )",
            "light->shadowMapPrelightCasterSource != shadowTri",
            "R_FreeStaticTriSurf( light->shadowMapPrelightCaster );",
            "light->shadowMapPrelightCaster = R_ShadowMapBuildPrelightCaster( shadowTri, &cutouts );",
            "return light->shadowMapPrelightCaster;",
        ),
        "rollback setting, scope, and one caster kept per light",
    )
    require_order(
        braced_body(light, "void R_RemoveUnecessaryViewLights(", "view light pruning"),
        (
            "R_AddOptimizedPrelightShadows( vLight );",
            "R_ShadowMapLinkPrelightCaster( vLight );",
            "vLight->globalShadowMapCasters = NULL;",
        ),
        "the caster is linked before a light without lit surfaces drops its chains",
    )
    require(
        braced_body(read("src/renderer/tr_lightrun.cpp"), "void R_FreeLightDefDerivedData(", "light derived data"),
        "R_FreeStaticTriSurf( ldef->shadowMapPrelightCaster );",
        "the caster is freed with its light, and with it on regenerateWorld and reloadModels",
    )

    interaction = read("src/renderer/Interaction.cpp")
    link = braced_body(interaction, "void R_ShadowMapLinkPrelightCaster(", "prelight caster link")
    require_order(
        link,
        (
            "vLight->pointLight && !vLight->parallel && !r_shadowMapPointLights.GetBool()",
            "srfTriangles_t *casterTris = R_ShadowMapPrelightCaster( lightDef );",
            "if ( !R_EnsureShadowMapCasterCaches( casterTris, NULL ) ) {",
            "lightDef->shadowMapStencilFallbackSticky = true;",
            "vLight->shadowMapStaticCasterCount++;",
            "vLight->shadowMapCasterSignature = static_cast<int>(",
            "R_LinkShadowMapCasterSurf( &vLight->globalShadowMapCasters, casterTris, NULL, NULL,",
            "tr.defaultMaterial, vLight->scissorRect );",
        ),
        "a static GLOBAL caster in the cache identity; without its caches the light goes back to stencil",
    )
    require_order(
        interaction,
        (
            "const bool worldCastsFromPrelight =",
            "prelightOwnsShadows && R_ShadowMapPrelightCaster( lightDef ) != NULL;",
            "const bool castsThroughPrelight =",
            "worldCastsFromPrelight &&",
            "!R_ShadowMapPrelightKeepsCutout( lightDef, shadowShader, sint->ambientTris ) &&",
            "( allowShadowMapCaster || sint->shadowStencilEligible );",
            "if ( castsThroughPrelight ) {",
            "linkedShadowMapCaster = true;",
            "} else if ( allowShadowMapCaster ) {",
            "const bool mapMissingCasterNeedsStencil =",
            "!linkedShadowMapCaster &&",
        ),
        "world surfaces stand aside and count as held by the map: no stencil fallback",
    )

    # A caster drawn in world space needs the whole identity matrix.
    require_order(
        braced_body(read("src/renderer/tr_main.cpp"), "void R_SetViewMatrix(", "view matrix"),
        (
            "world->modelMatrix[2*4+2] = 1;",
            "world->modelMatrix[3*4+3] = 1;",
        ),
        "the world space model matrix is a full identity",
    )

    require(
        read("src/renderer/RenderSystem_init.cpp"),
        'idCVar r_shadowMapPrelightCasters( "r_shadowMapPrelightCasters", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,',
        "the caster is on by default and can be turned off",
    )
    selftest = braced_body(light, "bool R_ShadowMapPrelightCasterSelfTest(", "prelight caster self-test")
    for token in (
        "R_ShadowMapBuildPrelightCaster( &volume );",
        "caster->numVerts == 3 && caster->numIndexes == 6",
        "first * second < 0.0f",
        "volume.numShadowIndexesNoFrontCaps = 24;",
        "verts[5].xyz.w = 0.0f;",
        "R_ShadowMapLightSourceOutsideVolume( parms )",
    ):
        require(selftest, token, "the self-test covers the caps, both windings and the two refusals")
    require(
        read("src/renderer/ModernShadowPlanner.cpp"),
        "if ( !R_ShadowMapPrelightCasterSelfTest() ) {",
        "rendererShadowProjectedDiagnosticSelfTest runs the prelight caster self-test",
    )

    scan = read("tools/tests/renderer_shadow_stencil_parity_scan.py")
    for token in ('"regenerateWorld"', '"--spawn"', '"--view"', '"distant", "nodynamic", "projected", "parallel"'):
        require(scan, token, "the parity scan rebuilds interactions per picture and reaches every light class")
    audit = read("docs/dev/shadowmapping-audit-2026-11-09.md")
    for token in ("### What the stock volumes hold", "`r_shadowMapPrelightCasters`",
                  "### A `noSelfShadow` receiver behind `noSelfShadow` world geometry"):
        require(audit, token, "the audit records the caster, its setting and the noSelfShadow image")

    # 24 November: folded caps, cutouts, the far shell and its bias
    light_source = read("src/renderer/tr_light.cpp")
    for token in ("bool R_ShadowMapPrelightVolumeFoldsCaps(", "( tri[0] & 1 ) != 0 || ( tri[1] & 1 ) != 0 || ( tri[2] & 1 ) != 0",
                  "bool R_ShadowMapPrelightKeepsCutout(", "r_shadowMapPrelightCutouts",
                  "shadowTri->numIndexes * 2 + ( r_shadowMapPrelightCutouts.GetBool() ? 1 : 0 )"):
        require(light_source, token, "folded volumes give their caps, cutouts inside the box keep their own casters")
    require(read("src/renderer/Interaction.cpp"), "!R_ShadowMapPrelightKeepsCutout( lightDef, shadowShader, sint->ambientTris )",
            "only the cutouts the caster leaves out cast surface by surface")
    classification_source = read("src/renderer/ShadowMapClassification.cpp")
    for token in ('"r_shadowMapDistantFarShell", "1"', '"r_shadowMapDistantFarShellBias", "0"',
                  "return parms.parallel || R_ShadowMapUsesDistantPointProjection( parms );"):
        require(classification_source, token, "distant and parallel lights store the far shell")
    projected_source = read("src/renderer/ShadowMapProjected.cpp")
    for token in ("return R_ShadowMapClipPlanesMirrorWinding( clipPlanes );",
                  "state.receiverBiasScale = scale;", "state.biasScale[cascadeIndex] *= scale;",
                  "state.texelDepthBias[cascadeIndex] *= scale;",
                  "* Max( 0.0f, state.receiverBiasScale );", "Caster face self-test FAILED: far-shell light"):
        require(projected_source, token, "the far-shell verdict and receiver bias live in the shared projected state")
    require(audit, "### The rest of the off-centre lights", "the audit records the folded caps, the far shell and outdoor_Main")


def validate_layered_point_cube_contract() -> None:
    """r_shadowMapPointLayered on Vulkan, and the cascade cache that was left out.

    A point cube was six rendering scopes, twelve when it publishes and composes.
    Where the device lets a vertex stage write gl_Layer the cube is bound once as
    a six-layer attachment and each draw names its face, so the faces are still
    walked one at a time with their own matrices and caster culling and hold the
    depth they held before. Measured on hub2 with ten cubes redrawn a view, the
    recording time of the shadow pass fell from 0.74 to 0.60 ms; captures are
    bit-identical. A device without the extension keeps one scope a face.

    The other OpenGL saving, the cached still scenery of the whole-light cascade
    (r_shadowMapCascadeFarCache), was prototyped and left out: on Vulkan it
    saved 20 to 176 caster draws but its tile copy cost as much GPU time as the
    drawing it replaced, and more at Ultra. The cvar stays an OpenGL switch.
    """
    selection = read("src/renderer/Vulkan/VulkanDeviceSelection.cpp")
    device = read("src/renderer/Vulkan/VulkanDevice.cpp")
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    shadow_map = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    per_face = read("src/renderer/Vulkan/shaders/shadow_point_caster.vert")
    layered = read("src/renderer/Vulkan/shaders/shadow_point_caster_layered.vert")

    require(selection, "VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME ) == 0 ) { candidate.hasShaderViewportIndexLayer = true; }",
            "the admission scan records whether a vertex stage may write gl_Layer")
    require_compact(
        device,
        """vkCtx.shaderViewportIndexLayer = selected.hasShaderViewportIndexLayer;
        if ( vkCtx.shaderViewportIndexLayer ) {
            deviceExtensions[ deviceExtensionCount++ ] = VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME;
        }""",
        "the extension is enabled only where the device offers it",
    )
    # the list has room for it: every extension the device may enable at once
    declarations = re.findall(r"const char \*deviceExtensions\[ (\d+) \];", device)
    if len(declarations) != 1:
        raise AssertionError("the device must build one extension list")
    extension_appends = device.count("deviceExtensions[ deviceExtensionCount++ ]")
    if extension_appends == 0 or extension_appends > int(declarations[0]):
        raise AssertionError(
            f"the extension list holds {declarations[0]} names but the device may enable {extension_appends}"
        )

    # The layered stage is the per-face stage plus the layer: any other
    # difference would let the two paths draw different depth.
    def statements(source: str) -> list[str]:
        body = source[source.index("layout(location = 0) in vec3 inPosition;"):]
        return [line.strip() for line in body.splitlines()
                if line.strip() and not line.strip().startswith("//")]

    layered_statements = statements(layered)
    require(layered, "#extension GL_ARB_shader_viewport_layer_array : require",
            "the layered stage declares the capability it needs")
    if layered_statements.count("gl_Layer = face;") != 1:
        raise AssertionError("the layered caster stage must name the face exactly once")
    layered_statements.remove("gl_Layer = face;")
    if layered_statements != statements(per_face):
        raise AssertionError("shadow_point_caster_layered.vert must stay shadow_point_caster.vert plus gl_Layer")
    require(read("tools/tests/vk_shader_header_pin.py"), '"shadow_point_caster_layered.vert"',
            "the committed SPIR-V header carries the layered stage")

    # The module declares a capability only the extension allows.
    require_compact(
        executor,
        """vkExec.pointCasterLayeredVertModule = VK_NULL_HANDLE;
        if ( vkCtx.shaderViewportIndexLayer ) {
            smci.codeSize = vk_shadow_point_caster_layered_vert_spv_size;""",
        "the layered module is only created with the extension",
    )
    layered_pipeline = braced_body(executor, "VkPipeline VK_Exec_PointCasterLayeredPipeline( void ) {",
                                   "layered point caster pipeline")
    require_compact(
        layered_pipeline,
        "if ( vkExec.pointCasterLayeredVertModule == VK_NULL_HANDLE || vkExec.pointCasterFragModule == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }",
        "no layered pipeline without the module",
    )
    require_compact(
        layered_pipeline,
        "VK_Exec_CreatePipeline( vkExec.pointCasterLayeredVertModule, vkExec.pointCasterFragModule, &vertexInput, 0, vkExec.pipelineLayout, true, false, target );",
        "the layered pipeline differs from the per-face one in its vertex stage alone",
    )

    create_cube = braced_body(shadow_map, "static bool VK_ShadowMap_CreatePointCube(", "point cube creation")
    require_compact(
        create_cube,
        """cube.layeredView = VK_NULL_HANDLE;
        if ( vkCtx.shaderViewportIndexLayer ) {
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            ivci.subresourceRange.aspectMask = VK_ShadowMap_DepthAspectMask();
            ivci.subresourceRange.baseArrayLayer = 0;
            ivci.subresourceRange.layerCount = 6;""",
        "a cube gets a six-layer attachment view beside its face views",
    )
    require_compact(
        braced_body(shadow_map, "static void VK_ShadowMap_DestroyPointCube(", "point cube teardown"),
        "if ( cube.layeredView != VK_NULL_HANDLE ) { vkDestroyImageView( vkCtx.device, cube.layeredView, NULL ); }",
        "the layered view goes with its cube",
    )

    render = braced_body(shadow_map, "bool VK_ShadowMap_RenderAtlas(", "shadow render")
    require_compact(
        render,
        """const VkPipeline pointCasterLayeredPipeline =
            r_shadowMapPointLayered.GetBool()
                ? VK_Exec_PointCasterLayeredPipeline() : VK_NULL_HANDLE;""",
        "the cvar and the device decide the layered path",
    )
    require_compact(
        render,
        """const bool layered =
            pointCasterLayeredPipeline != VK_NULL_HANDLE
            && target.layeredView != VK_NULL_HANDLE;""",
        "a cube without a layered view is drawn face by face",
    )
    require_order(
        render,
        (
            "if ( layered ) {",
            "depth.imageView = target.layeredView;",
            "ri.layerCount = 6;",
            "vkCmdBeginRendering( cmd, &ri );",
            "for ( int cubeFace = 0 ; cubeFace < 6 ; cubeFace++ ) {",
            "if ( !layered ) {",
            "depth.imageView = target.faceViews[ cubeFace ];",
            "ri.layerCount = 1;",
            "vkCmdBeginRendering( cmd, &ri );",
            "VK_ShadowMap_DrawPointCasterChain( ctx, vLight, faceViewMatrix,",
            "if ( !layered ) {",
            "vkCmdEndRendering( cmd );",
            "if ( layered ) {",
            "vkCmdEndRendering( cmd );",
        ),
        "one scope for the cube or one a face, around the same per-face caster walk",
    )
    # every draw still carries its face, for both walkers
    if shadow_map.count("push.depthRow[ 3 ] = static_cast<float>( cubeFace );") != 2:
        raise AssertionError("both the classic and the sealed point caster walks must name the face")

    require(shadow_map, "cubeScopes=%d", "the report counts the rendering scopes point cubes opened")
    require(shadow_map, "casterDraws=%d casterIndexes=%d", "the report carries the deterministic cost of the caster walk")
    require(shadow_map, "cpuMs=%.3f/%.3f prepare/render", "the report times the shadow pass on the recording thread")

    # The cascade cache stays an OpenGL mechanism: measured, and left out.
    if "r_shadowMapCascadeFarCache" in shadow_map:
        raise AssertionError("the Vulkan back end keeps no whole-light cascade cache")
    require(read("src/renderer/RenderSystem_init.cpp"),
            'idCVar r_shadowMapCascadeFarCache( "r_shadowMapCascadeFarCache", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "OpenGL: keep',
            "the cascade cache switch is described as an OpenGL one")
    roadmap = read("docs/dev/roadmap/vulkan.md")
    for token in ("`r_shadowMapPointLayered`", "`r_shadowMapCascadeFarCache`", "VK_EXT_shader_viewport_index_layer"):
        require(roadmap, token, "VK-06 records what landed and what was measured and left out")


def validate_depth_compare_cache_and_ase_transform_contract() -> None:
    """Pin three parity contracts guarding GL/Vulkan authored lighting:
    1. ModernGLExecutor and draw_arb2 must invalidate ARB2's shadow-map depth
       sampling cache whenever GL_TEXTURE_COMPARE_MODE is cleared directly.
    2. ASE *MESH reset in Model_ase.cpp must preserve mesh.transform populated
       by the preceding *NODE_TM block so vertex/face normals are not zeroed.
    3. Vulkan level-load material precaching must not warn or install failed
       program entries ahead of an actual draw.
    """
    draw_arb2 = read("src/renderer/draw_arb2.cpp")
    modern_gl = read("src/renderer/ModernGLExecutor.cpp")
    gles = read("src/renderer/GLES/gles_Backend.cpp")
    tr_local = read("src/renderer/tr_local.h")
    require(tr_local, "void RB_ShadowMapInvalidateDepthSamplingState( unsigned int texnum );",
            "tr_local declares the shadow-map depth-sampling cache invalidator")
    require(draw_arb2, "void RB_ShadowMapInvalidateDepthSamplingState( unsigned int texnum ) {",
            "draw_arb2 defines the shadow-map depth-sampling cache invalidator")
    require_order(
        modern_gl,
        (
            "glTexParameteri( target, GL_TEXTURE_COMPARE_MODE, GL_NONE );",
            "RB_ShadowMapInvalidateDepthSamplingState( boundTexture );",
        ),
        "ModernGLExecutor invalidates ARB2's shadow depth-sampling cache after clearing compare mode",
    )
    require_order(
        draw_arb2,
        (
            "glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );",
            "RB_ShadowMapInvalidateDepthSamplingState( atlas.image->GetDeviceHandle() );",
        ),
        "draw_arb2 invalidates its shadow depth-sampling cache after clearing compare mode on modern receiver atlases",
    )
    require(gles, "void RB_ShadowMapInvalidateDepthSamplingState( unsigned int texnum )",
            "GLES backend stubs RB_ShadowMapInvalidateDepthSamplingState for ModernGLExecutor linkage")

    model_ase = read("src/renderer/Model_ase.cpp")
    require_order(
        model_ase,
        (
            "memcpy( savedTransform, ase.currentMesh->transform, sizeof( savedTransform ) );",
            "memset( ase.currentMesh, 0, sizeof( *ase.currentMesh ) );",
            "memcpy( ase.currentMesh->transform, savedTransform, sizeof( savedTransform ) );",
        ),
        "Model_ase preserves *NODE_TM transform across the *MESH reset",
    )

    vk_mat = read("src/renderer/Vulkan/vk_MaterialPrograms.cpp")
    require_order(
        vk_mat,
        (
            "Program *Find( const newShaderStage_t *stage, bool precacheOnly = false ) {",
            "if ( precacheOnly && !sourcePairFound ) {",
            "if ( precacheOnly && !old.valid ) { return NULL; }",
            "if ( precacheOnly && !program->valid ) {",
        ),
        "Vulkan GLSL precache skips installing or warning on invalid/incomplete shaders",
    )
    require_order(
        vk_mat,
        (
            "const Program *program = Find( newStage, true );",
            "if ( program == NULL || !program->valid ) { continue; }",
            "R_ValidateGLSLProgram( newStage );",
        ),
        "VK_MaterialPrograms_Precache runs precache-only Find before marking stage valid",
    )
    require(vk_mat, "const Program *program = FindARB( vertexFile, fragmentFile, true );",
            "VK_MaterialPrograms_Precache passes precacheOnly=true to FindARB")


def validate_adaptive_resolution_and_vram_budget_contract() -> None:
    """REN-18: adaptive shadow resolution tiers, hysteresis, and VRAM auto-budgeting."""
    core = read("src/renderer/ShadowMapAdaptiveCore.h")
    cls = read("src/renderer/ShadowMapClassification.cpp")
    init = read("src/renderer/RenderSystem_init.cpp")
    gl = read("src/renderer/draw_arb2.cpp")
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    vk_img = read("src/renderer/Vulkan/vk_Image.cpp")
    vk_inter = read("src/renderer/Vulkan/vk_Interactions.cpp")
    gl_proj = read("content/baseoq4/pak0/glprogs/shadow_interaction.fs")
    gl_point = read("content/baseoq4/pak0/glprogs/shadow_point_interaction.fs")
    vk_proj = read("src/renderer/Vulkan/shaders/interaction_shadow.frag")
    vk_point = read("src/renderer/Vulkan/shaders/interaction_shadow_point.frag")

    for cvar in (
        'idCVar r_shadowMapAdaptiveResolution( "r_shadowMapAdaptiveResolution", "0"',
        'idCVar r_shadowMapAdaptiveMinSize( "r_shadowMapAdaptiveMinSize", "128"',
        'idCVar r_shadowMapAdaptiveHysteresisFrames( "r_shadowMapAdaptiveHysteresisFrames", "12"',
        'idCVar r_shadowMapAutoBudget( "r_shadowMapAutoBudget", "0"',
        'idCVar r_shadowMapAutoBudgetMegs( "r_shadowMapAutoBudgetMegs", "0"',
        'idCVar r_shadowMapDistanceFade( "r_shadowMapDistanceFade", "0"',
    ):
        require(init, cvar, "REN-18 default-off opt-in cvar")

    for fn in (
        "ShadowMapAdaptive_ComputeIdealSize",
        "ShadowMapAdaptive_ApplyHysteresis",
        "ShadowMapAdaptive_ComputeDistanceFade",
        "ShadowMapVramBudget_Update",
        "ShadowMapAdaptive_ApplyPressureStepDown",
    ):
        require(core, fn, "backend-neutral adaptive policy helper")

    require(cls, "R_ShadowMapAdaptiveAssignPointLights(", "shared front-end adaptive point tier assignment")
    require(cls, "R_ShadowMapAdaptiveProjectedTargetSize(", "shared front-end adaptive projected target size")
    # a freed light's handle can be reused: the light that takes it over starts from its own tier
    require_order(
        braced_body(read("src/renderer/RenderWorld.cpp"), "void idRenderWorldLocal::FreeLightDef(", "light free"),
        (
            "if ( QueueDefOp( PENDING_FREE_LIGHT, lightHandle ) != NULL ) {",
            "R_ShadowMapAdaptiveForgetLight( this, lightHandle );",
            "deferredFreeLightDefs.Append( light );",
        ),
        "a light drops its adaptive shadow-map tier when its free is applied, before its handle can be reused",
    )
    require(gl, "RB_ShadowMapPublishGLVramSample(", "OpenGL live VRAM telemetry")
    require(gl, "SM adaptive:", "OpenGL adaptive shadow diagnostics")
    require(vk_img, "VK_Image_GetDeviceLocalBudget(", "Vulkan device-local memory budget query")
    require(vk, "VK_ShadowMap_PublishLiveVramSample(", "Vulkan live VRAM telemetry")
    require(vk, "Vulkan shadow adaptive:", "Vulkan adaptive shadow diagnostics")
    require(vk, "serialAge <= static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT )",
            "Vulkan point cube recreation waits strictly past in-flight frames")
    require(vk_inter, "vLight->shadowMapFade >= 0.999f", "Vulkan full distance fade skips stencil fallback")
    require(gl_proj, "uniform float uShadowFade;", "OpenGL projected shadow distance fade")
    require(gl_point, "uniform float uShadowFade;", "OpenGL point shadow distance fade")
    require(vk_proj, "ApplyShadowFade(", "Vulkan projected shadow distance fade")
    require(vk_point, "ApplyPointShadowFade(", "Vulkan point shadow distance fade")
    # The default grid kernel's fast paths read the cube without
    # PointShadowCompareDepth, so each fades its own result; GL fades every tap.
    # Only the per-texel loop returns its sum unfaded: its texels are faded.
    vk_grid = braced_body(vk_point, "float SamplePointShadowGrid(vec3 direction, float depth)",
                          "Vulkan point grid kernel")
    if (vk_grid.count("return ApplyPointShadowFade(lit * (1.0 / 9.0));") != 3
            or vk_grid.count("return lit * (1.0 / 9.0);") != 1):
        raise AssertionError("Vulkan point grid kernel returns must apply the distance fade")
    require(vk_grid, "texelLit = ApplyPointShadowFade(texture(shadowCompareMap,",
            "Vulkan point grid kernel in-face texels apply the distance fade")


def validate_blue_noise_and_compose_bounds_contract() -> None:
    """One blue-noise table per renderer, and dirty rects from real bounds.

    The Void-and-Cluster generator scans the whole tile for every rank, about
    a tenth of a second per run in an optimized build. The _blueNoise image,
    the Vulkan shadow tile and the ray tracer read one cached table; only the
    native determinism test runs the uncached generators. Dirty-rect compose
    scissors a dynamic caster to its bounds, so deformed geometry carries the
    bounds of its deformed vertices (pinned with point-face culling), and
    cleared or single-point bounds dirty the whole cascade.
    """
    core = read("src/renderer/BlueNoiseCore.h")
    require(core, "inline const std::vector<uint16_t> &BlueNoiseCore_CachedRGBA16() {", "cached RGBA16 table")
    require(core, "inline const std::vector<uint8_t> &BlueNoiseCore_CachedRGBA8() {", "cached RGBA8 table")
    require(core, "BlueNoiseCore_QuantizeRGBA8( BlueNoiseCore_CachedRGBA16(), rgba8 );",
            "the RGBA8 table is quantized from the cached RGBA16 table")
    require(
        braced_body(read("src/renderer/Image_intrinsic.cpp"), "static void R_BlueNoiseImage(", "_blueNoise generator"),
        "BlueNoiseCore_CachedRGBA8();",
        "_blueNoise uploads the cached table",
    )
    vk = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    require(
        braced_body(vk, "static bool VK_ShadowMap_EnsureBlueNoise(", "Vulkan blue-noise tile"),
        "BlueNoiseCore_CachedRGBA8();",
        "the Vulkan shadow tile uploads the cached table",
    )
    require(read("src/renderer/Vulkan/vk_RayTracing.cpp"), "vkRT.blueNoiseCpu = BlueNoiseCore_CachedRGBA16();",
            "the ray tracer reads the cached table")
    for path in sorted((ROOT / "src" / "renderer").rglob("*.cpp")):
        if "BlueNoiseCore_Generate" in path.read_text(encoding="utf-8", errors="ignore"):
            raise AssertionError(f"{path.relative_to(ROOT).as_posix()} runs the uncached blue-noise generator")

    dirty = braced_body(vk, "static void VK_ShadowMap_ComputeComposeDirtyRects(", "compose dirty rects")
    if dirty.count("VK_ShadowMap_CasterBoundsUnreliable(") != 2:
        raise AssertionError("Both caster branches must dirty the whole cascade for bounds that cannot place a caster")
    require_order(
        braced_body(vk, "static bool VK_ShadowMap_CasterBoundsUnreliable(", "unreliable caster bounds"),
        (
            "if ( boundsMin[ 0 ] > boundsMax[ 0 ] || boundsMin[ 1 ] > boundsMax[ 1 ]",
            "|| boundsMin[ 2 ] > boundsMax[ 2 ] ) {",
            "return true;",
            "return boundsMin[ 0 ] == boundsMax[ 0 ] && boundsMin[ 1 ] == boundsMax[ 1 ]",
            "&& boundsMin[ 2 ] == boundsMax[ 2 ];",
        ),
        "cleared and single-point bounds dirty the whole cascade",
    )


def main() -> None:
    validate_shadow_effectiveness_image_gate()
    validate_shared_interaction_shadow_runtime_contract()
    validate_shared_interaction_shadow_profile_contract()
    validate_runtime_failure_gates()
    validate_receiver_ownership_split()
    validate_shadow_depth_format_selection()
    validate_csm_atlas_and_receiver_contract()
    validate_shadow_descriptor_abi()
    validate_shadow_filtering_contract()
    validate_projected_footprint_bias_contract()
    validate_point_receiver_world_bias_contract()
    validate_shadow_contact_and_gl_robustness_contract()
    validate_exact_static_cache_and_admission_contract()
    validate_dynamic_caster_composition_contract()
    validate_csm_static_cache_contract()
    validate_shadow_debug_mode_contract()
    validate_update_admission_contract()
    validate_shadow_report_and_storage_honesty()
    validate_shadow_gpu_timing_contract()
    validate_packed_shadow_geometry()
    validate_fail_closed_target_and_stencil_behavior()
    validate_shadow_debug_overlay_contract()
    validate_projection_cache_precision_and_derivatives()
    validate_gl_shadow_coverage_contract()
    validate_map_investigation_repairs()
    validate_vulkan_receiver_scan_contract()
    validate_live_cutout_and_point_culling_contract()
    validate_translucent_moment_contract()
    validate_point_cache_parity_and_receiver_cost_contract()
    validate_stencil_elision_contract()
    validate_atlas_tile_assignment_contract()
    validate_projected_cache_memory_bound_contract()
    validate_depth_only_point_cube_contract()
    validate_static_cutout_caster_contract()
    validate_static_signature_view_independence_contract()
    validate_shared_static_cube_contract()
    validate_moving_light_cache_bypass_contract()
    validate_stencil_fallback_release_contract()
    validate_receiver_stock_lighting_parity_contract()
    validate_scratch_cube_pool_contract()
    validate_resident_projected_sampling_contract()
    validate_prelight_caster_contract()
    validate_layered_point_cube_contract()
    validate_source_plane_cascade_contract()
    validate_second_audit_followups_contract()
    validate_point_pool_pressure_contract()
    validate_point_cache_budget_by_cube_size_contract()
    validate_cascade_stable_extent_contract()
    validate_pbr_receiver_reach_contract()
    validate_hybrid_receiver_report_contract()
    validate_sun_penumbra_contract()
    validate_depth_compare_cache_and_ase_transform_contract()
    validate_adaptive_resolution_and_vram_budget_contract()
    validate_blue_noise_and_compose_bounds_contract()
    validate_ci_registration()
    print("renderer_vulkan_shadow_compatibility: ok")


if __name__ == "__main__":
    main()
