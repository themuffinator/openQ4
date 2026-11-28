#!/usr/bin/env python3
"""The shadow map caches keep each render world's entries apart.

Both back ends key a cached shadow map by its light's index, which means
something inside one render world only. They used to remember a single world
and empty the whole cache when a view of any other world prepared, so a second
world drawn in the same frame (a GUI's model window, the level editor's
preview) emptied the game's maps every frame: 15 cached maps became none, and
at most the per-view update budget of them was drawn again.

ShadowMapCacheWorlds.h remembers each world's identity. This test compiles it
and runs the cases (a known world, a map change in the same world object, a
new world, the least recently used world giving up its slot, a wrapped frame
counter), then checks that both back ends file every entry under its world,
look entries up inside the view's world only, and empty one world at a time.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

CASES = r'''
#include <cassert>
#include <cstdio>
#include "src/renderer/ShadowMapCacheWorlds.h"

int main() {
	shadowMapCacheWorlds_t set;
	R_ShadowMapCacheWorldsClear( set );
	int game = 0, gui = 0, editor = 0;
	const void *evicted = &game;

	// a world not seen before: its pointer may be a freed world's
	assert( R_ShadowMapCacheWorldEnter( set, &game, 0x1234u, 77, 10, evicted ) == SHADOWMAP_CACHE_WORLD_NEW && evicted == 0 );
	assert( R_ShadowMapCacheWorldEnter( set, &game, 0x1234u, 77, 11, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN && evicted == 0 );

	// the defect: a second world in the same frame must leave the first alone
	assert( R_ShadowMapCacheWorldEnter( set, &gui, 0u, 5, 11, evicted ) == SHADOWMAP_CACHE_WORLD_NEW && evicted == 0 );
	for ( int frame = 12; frame < 200; frame++ ) {
		assert( R_ShadowMapCacheWorldEnter( set, &game, 0x1234u, 77, frame, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN );
		assert( R_ShadowMapCacheWorldEnter( set, &gui, 0u, 5, frame, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN );
		assert( evicted == 0 );
	}

	// another map in the same world object, by CRC and by name
	assert( R_ShadowMapCacheWorldEnter( set, &game, 0x9999u, 77, 200, evicted ) == SHADOWMAP_CACHE_WORLD_CHANGED && evicted == 0 );
	assert( R_ShadowMapCacheWorldEnter( set, &game, 0x9999u, 77, 201, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN );
	assert( R_ShadowMapCacheWorldEnter( set, &game, 0x9999u, 78, 202, evicted ) == SHADOWMAP_CACHE_WORLD_CHANGED );
	assert( R_ShadowMapCacheWorldEnter( set, &gui, 0u, 5, 202, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN );

	// a full table gives away the least recently used slot, and says whose
	int extra[ SHADOWMAP_CACHE_WORLDS ];
	R_ShadowMapCacheWorldsClear( set );
	for ( int i = 0; i < SHADOWMAP_CACHE_WORLDS; i++ ) {
		assert( R_ShadowMapCacheWorldEnter( set, &extra[ i ], 0u, i, 300 + i, evicted ) == SHADOWMAP_CACHE_WORLD_NEW && evicted == 0 );
	}
	// the oldest is extra[0]; touching it makes extra[1] the oldest
	assert( R_ShadowMapCacheWorldEnter( set, &extra[ 0 ], 0u, 0, 400, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN );
	assert( R_ShadowMapCacheWorldEnter( set, &editor, 0u, 99, 401, evicted ) == SHADOWMAP_CACHE_WORLD_NEW && evicted == &extra[ 1 ] );
	// the evicted world is new again when it returns, and takes the next oldest slot
	assert( R_ShadowMapCacheWorldEnter( set, &extra[ 1 ], 0u, 1, 402, evicted ) == SHADOWMAP_CACHE_WORLD_NEW && evicted == &extra[ 2 ] );
	assert( R_ShadowMapCacheWorldEnter( set, &extra[ 0 ], 0u, 0, 403, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN );
	assert( R_ShadowMapCacheWorldEnter( set, &editor, 0u, 99, 403, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN );

	// a frame counter that wrapped still names the least recently used
	R_ShadowMapCacheWorldsClear( set );
	const int nearWrap = 0x7ffffff0;
	for ( int i = 0; i < SHADOWMAP_CACHE_WORLDS; i++ ) {
		assert( R_ShadowMapCacheWorldEnter( set, &extra[ i ], 0u, i, nearWrap + i, evicted ) == SHADOWMAP_CACHE_WORLD_NEW );
	}
	const int wrapped = static_cast<int>( static_cast<unsigned int>( nearWrap ) + 40u );	// negative
	for ( int i = 1; i < SHADOWMAP_CACHE_WORLDS; i++ ) {
		assert( R_ShadowMapCacheWorldEnter( set, &extra[ i ], 0u, i, wrapped, evicted ) == SHADOWMAP_CACHE_WORLD_KNOWN );
	}
	assert( R_ShadowMapCacheWorldEnter( set, &editor, 0u, 99, wrapped, evicted ) == SHADOWMAP_CACHE_WORLD_NEW && evicted == &extra[ 0 ] );

	std::puts( "shadow cache worlds: known, changed, new, eviction and wrap passed" );
	return 0;
}
'''


def read(relative: str) -> str:
    return (ROOT / relative).read_bytes().decode("utf-8").replace("\r\n", "\n")


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"missing function: {signature}")
    brace = source.find("{", start)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace + 1 : index]
    raise AssertionError(f"unterminated body for: {signature}")


def native() -> None:
    compiler = next((p for name in ("clang++", "g++", "c++") if (p := shutil.which(name))), None)
    if not compiler:
        raise RuntimeError("a C++ compiler is required")
    (ROOT / ".tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="shadow-cache-worlds-", dir=ROOT / ".tmp") as directory:
        temp = Path(directory)
        cpp = temp / "worlds.cpp"
        cpp.write_text(CASES, encoding="utf-8")
        exe = temp / ("worlds.exe" if os.name == "nt" else "worlds")
        subprocess.run([compiler, "-std=c++17", "-I", str(ROOT), str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


def vulkan() -> None:
    shadow = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    assert "shadowMapCacheWorlds_t cacheWorlds;" in shadow
    assert "cacheRenderWorld" not in shadow, "Vulkan must not go back to remembering one world"
    forget = function_body(shadow, "static void VK_ShadowMap_ForgetCacheWorld(")
    for token in ("vkShadow.projectedCache[ i ].renderWorld == renderWorld",
                  "vkShadow.pointCache[ i ].renderWorld == renderWorld",
                  "vkShadow.lightHistory[ i ].renderWorld == renderWorld"):
        assert token in forget, token
    begin = function_body(shadow, "static void VK_ShadowMap_BeginCacheView(")
    assert "R_ShadowMapCacheWorldEnter( vkShadow.cacheWorlds, renderWorld," in begin
    assert "!= SHADOWMAP_CACHE_WORLD_KNOWN" in begin
    assert begin.count("VK_ShadowMap_ForgetCacheWorld(") == 2, "the entering world and the evicted one"
    # nothing in the per-view check empties every slot of every world any more
    assert "memset( vkShadow.lightHistory, 0" not in begin


def opengl() -> None:
    gl = read("src/renderer/draw_arb2.cpp")
    for struct in ("projectedShadowMapCacheEntry_t", "pointShadowMapCacheEntry_t", "shadowMapLightHistory_t"):
        end = gl.find("} " + struct + ";")
        body = gl[gl.rfind("typedef struct {", 0, end) : end]
        assert "const idRenderWorldLocal *\trenderWorld;" in body, f"{struct} must carry its world"
    forget = function_body(gl, "static void RB_ShadowMapForgetCacheWorld(")
    assert forget.count(".renderWorld == renderWorld") == 3
    prepare = function_body(gl, "bool RB_ShadowMapPrepareCacheView(")
    assert "R_ShadowMapCacheWorldEnter( g_shadowMapCacheWorlds, renderWorld," in prepare
    assert prepare.count("RB_ShadowMapForgetCacheWorld(") == 2
    assert "g_projectedShadowMapCache[i].valid = false;" not in prepare, "a view must not empty other worlds' entries"
    assert "memset( g_shadowMapLightHistory, 0" not in prepare
    # every lookup by light index is inside the view's world
    lookups = re.findall(r"&& entry->lightIndex == (?:lightIndex|preparedPass\.cacheLightIndex)\n", gl)
    scoped = re.findall(
        r"&& entry->renderWorld == g_shadowMapCacheRenderWorld\n\s*&& entry->lightIndex == (?:lightIndex|preparedPass\.cacheLightIndex)\n", gl)
    assert len(lookups) == len(scoped) == 8, (len(lookups), len(scoped))
    assert gl.count("history->renderWorld == g_shadowMapCacheRenderWorld") == 2
    assert "g_projectedShadowMapCache[i].renderWorld == g_shadowMapCacheRenderWorld" in gl
    assert "g_pointShadowMapCache[i].renderWorld == g_shadowMapCacheRenderWorld" in gl
    # every entry made valid is filed under the view's world
    filed = len(re.findall(r"->valid = true;\n\s*(?:entry|wholeLightEntry|oldest)->renderWorld = g_shadowMapCacheRenderWorld;", gl))
    assert filed == 6, filed
    made_valid = len(re.findall(r"(?:entry|wholeLightEntry|oldest)->valid = true;", gl))
    assert made_valid == filed, (made_valid, filed)
    cube = function_body(gl, "bool RB_ShadowMapPointCubeForLight(")
    assert "entry->renderWorld != viewDef->renderWorld" in cube


def main() -> int:
    native()
    vulkan()
    opengl()
    print("renderer shadow cache worlds: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
