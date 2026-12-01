#!/usr/bin/env python3
"""Contract for tools/assets/reconstruct_heightmaps.py.

Known height fields are baked into 8-bit normal maps the way renderbump and
renderbumpflat encode them, then integrated back: the recovered height must
match the original up to a constant.  Also checks the LWO, ASE and material
readers against the engine's conventions.  Needs numpy, scipy and Pillow and
skips without them.
"""

from __future__ import annotations

import importlib.util
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools" / "assets" / "reconstruct_heightmaps.py"

try:
    import numpy as np
    import scipy  # noqa: F401
    import PIL  # noqa: F401
    HAVE_DEPS = True
except ImportError:
    HAVE_DEPS = False


def load_tool():
    spec = importlib.util.spec_from_file_location("reconstruct_heightmaps", TOOL)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def encode(n):
    n = n / np.linalg.norm(n, axis=-1, keepdims=True)
    return np.clip(np.round(128 + 127 * n), 0, 255).astype(np.uint8)


def correlation(a, b):
    a = a - a.mean(); b = b - b.mean()
    return float((a * b).sum() / np.sqrt((a * a).sum() * (b * b).sum()))


@unittest.skipUnless(HAVE_DEPS, "numpy, scipy and Pillow are required")
class FlatReconstruction(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.t = load_tool()

    def bake_flat(self, h):
        hx = 0.5 * (np.roll(h, -1, 1) - np.roll(h, 1, 1))
        hy = 0.5 * (np.roll(h, -1, 0) - np.roll(h, 1, 0))
        return encode(np.stack([-hx, -hy, np.ones_like(h)], -1))

    def test_periodic_tile_round_trips(self):
        y, x = np.mgrid[0:128, 0:128] / 128.0
        h = 4 * np.sin(2 * np.pi * x) * np.cos(4 * np.pi * y) + 2 * np.sin(6 * np.pi * (x + y))
        r = self.t.reconstruct_flat(self.bake_flat(h))
        self.assertTrue(r["metrics"]["tiles"]["x"] and r["metrics"]["tiles"]["y"])
        self.assertGreater(correlation(r["height"], h), 0.995)
        self.assertLess(r["metrics"]["selfcheck_deg"]["median"], 1.5)

    def test_open_axis_is_not_wrapped(self):
        y, x = np.mgrid[0:96, 0:128] / 128.0
        h = 20 * x + 3 * np.cos(2 * np.pi * y * 128 / 96)       # ramps along x: does not tile in x
        img = self.bake_flat(h)
        img[:, 0] = img[:, 1]; img[:, -1] = img[:, -2]           # no central difference across the wrap
        r = self.t.reconstruct_flat(img)
        self.assertFalse(r["metrics"]["tiles"]["x"])
        self.assertTrue(r["metrics"]["tiles"]["y"])
        self.assertGreater(correlation(r["height"][:, 2:-2], h[:, 2:-2]), 0.995)

    def test_open_integrator_is_exact_on_a_gradient_field(self):
        y, x = np.mgrid[0:40, 0:50].astype(float)
        h = 0.01 * x * x - 0.3 * y + 0.002 * x * y
        gx = np.zeros_like(h); gy = np.zeros_like(h)
        # targets the integrator averages back into forward differences
        fx = h[:, 1:] - h[:, :-1]; fy = h[1:, :] - h[:-1, :]
        gx[:, :-1] = fx; gx[:, -1] = fx[:, -1]
        gy[:-1, :] = fy; gy[-1, :] = fy[-1, :]
        gx = np.concatenate([gx[:, :1], 0.5 * (gx[:, 1:] + gx[:, :-1])], 1)
        gy = np.concatenate([gy[:1, :], 0.5 * (gy[1:, :] + gy[:-1, :])], 0)
        rec = self.t.integrate_flat(gx, gy, False, False)
        self.assertGreater(correlation(rec, h), 0.999)


@unittest.skipUnless(HAVE_DEPS, "numpy, scipy and Pillow are required")
class MeshReconstruction(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.t = load_tool()

    def plane(self, size=64.0):
        # uv (s, t) -> world (size*s, -size*t, 0); Doom winding (c-a)x(b-a) gives +Z
        uv = np.array([[0, 0], [1, 0], [1, 1], [0, 1]], float)
        pos = np.stack([uv[:, 0] * size, -uv[:, 1] * size, np.zeros(4)], 1)
        tris = np.array([[0, 2, 1], [0, 3, 2]], np.int64)
        return pos, uv, tris

    def height(self, W, H):
        yi, xi = np.mgrid[0:H, 0:W]
        x, y = (xi + 0.5) / W, (yi + 0.5) / H
        return 1.5 * np.sin(2 * np.pi * 3 * x) * np.sin(2 * np.pi * 2 * y) + 0.8 * np.exp(-((x - 0.4) ** 2 + (y - 0.6) ** 2) / 0.01)

    def bake(self, h, size, W, H, mirror=False):
        # world-space derivative of h: x = size*s, y = -size*t
        dhdx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) / 2 * W / size
        dhdy = -(np.roll(h, -1, 0) - np.roll(h, 1, 0)) / 2 * H / size
        n = np.stack([-dhdx, -dhdy, np.ones_like(h)], -1)
        n /= np.linalg.norm(n, axis=-1, keepdims=True)
        # renderbump coefficients on T = +x (dP/ds), B = -y (dP/dt), N = +z
        l = np.stack([n[..., 0], -n[..., 1], n[..., 2]], -1)
        return encode(l)

    def test_plane_round_trips_in_world_units(self):
        W = H = 96
        size = 64.0
        h = self.height(W, H)
        pos, uv, tris = self.plane(size)
        r = self.t.reconstruct_mesh(pos, uv, tris, self.bake(h, size, W, H), unsmoothed=True)
        inner = (slice(3, -3), slice(3, -3))
        self.assertGreater(correlation(r["height"][inner], h[inner]), 0.99)
        span = np.ptp(r["height"][inner]) / np.ptp(h[inner])
        self.assertAlmostEqual(span, 1.0, delta=0.08)
        self.assertLess(r["metrics"]["selfcheck_deg"]["median"], 2.0)

    def test_mirrored_halves_become_separate_charts(self):
        W = H = 64
        size = 32.0
        h = self.height(W, H)
        pos, uv, tris = self.plane(size)
        # a mirrored copy beside it sharing the same texels, as Raven's characters do
        pos2 = pos.copy(); pos2[:, 0] = -pos2[:, 0]
        tris2 = tris[:, [0, 2, 1]] + 4
        P = np.concatenate([pos, pos2]); U = np.concatenate([uv, uv]); T = np.concatenate([tris, tris2])
        r = self.t.reconstruct_mesh(P, U, T, self.bake(h, size, W, H), unsmoothed=True)
        self.assertEqual(r["metrics"]["charts"], 2)
        self.assertGreater(r["metrics"]["overlapping_texels"], 0.9 * W * H)
        self.assertEqual(r["metrics"]["conflicting_texels"], 0)
        inner = (slice(3, -3), slice(3, -3))
        self.assertGreater(correlation(r["height"][inner], h[inner]), 0.99)

    def test_reused_texels_follow_the_last_triangle_drawn(self):
        # a larger piece reuses the same texels; renderbump kept the last triangles,
        # so the map holds the small piece's detail and the large one must not pull on it
        W = H = 64
        size = 32.0
        h = self.height(W, H)
        big_pos, uv, tris = self.plane(size * 2.0)
        big_pos[:, 2] += 50.0
        pos, _, _ = self.plane(size)
        P = np.concatenate([big_pos, pos]); U = np.concatenate([uv, uv]); T = np.concatenate([tris, tris + 4])
        r = self.t.reconstruct_mesh(P, U, T, self.bake(h, size, W, H), unsmoothed=True)
        self.assertGreater(r["metrics"]["conflicting_texels"], 0.9 * W * H)
        inner = (slice(3, -3), slice(3, -3))
        self.assertAlmostEqual(np.ptp(r["height"][inner]) / np.ptp(h[inner]), 1.0, delta=0.08)


@unittest.skipUnless(HAVE_DEPS, "numpy, scipy and Pillow are required")
class Readers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.t = load_tool()

    def test_lwo_follows_the_engine_axes_and_uv_flip(self):
        def chunk(cid, body):
            pad = b"\0" if len(body) % 2 else b""
            return cid + struct.pack(">I", len(body)) + body + pad

        def s0(text):
            b = text.encode() + b"\0"
            return b + (b"\0" if len(b) % 2 else b"")
        tags = chunk(b"TAGS", s0("textures/test/plate"))
        layr = chunk(b"LAYR", struct.pack(">HH", 0, 0) + struct.pack(">3f", 0, 0, 0) + s0(""))
        pnts = chunk(b"PNTS", struct.pack(">9f", 0, 0, 0, 1, 2, 3, 4, 5, 6))
        vmap = chunk(b"VMAP", b"TXUV" + struct.pack(">H", 2) + s0("uv") +
                     b"".join(struct.pack(">H2f", i, u, v) for i, (u, v) in enumerate([(0, 0), (1, 0.25), (0.5, 1)])))
        pols = chunk(b"POLS", b"FACE" + struct.pack(">HHHH", 3, 0, 1, 2))
        ptag = chunk(b"PTAG", b"SURF" + struct.pack(">HH", 0, 0))
        body = b"LWO2" + tags + layr + pnts + vmap + pols + ptag
        data = b"FORM" + struct.pack(">I", len(body)) + body
        self.assertEqual(self.t.lwo_materials(data), {"textures/test/plate"})
        pos, uv, tris = self.t.load_lwo(data, "textures/test/plate")
        np.testing.assert_allclose(pos[1], [1, 3, 2])           # (x, z, y)
        np.testing.assert_allclose(uv[1], [1, 0.75])            # t = 1 - v
        self.assertEqual(tris.tolist(), [[0, 1, 2]])

    def test_guides_expand_and_bump_programs_parse(self):
        guide = "guide generic_shader(TextureParm)\n{\n\tbumpmap addnormals ( textures/TextureParm_local, heightmap ( textures/TextureParm_h, 1 ) )\n}\n"
        defs = {name.lower(): payload for kind, name, payload in self.t.iter_decls(guide) if kind == "guidedef"}
        mtr = ('guide textures/base/wall generic_shader("base/wall")\n'
               "models/test/thing\n{\n\tunsmoothedTangents\n\trenderbump -size 256 256 models/test/thing_local.tga work/thing_hi.lwo\n"
               "\t{\n\t\tblend bumpmap\n\t\tmap downsize( models/test/thing_local.tga, 1 )\n\t}\n}\n")
        decls = list(self.t.iter_decls(mtr))
        kinds = {name: (kind, payload) for kind, name, payload in decls}
        g, args = kinds["textures/base/wall"][1]
        params, body = defs[g.lower()]
        info = self.t.material_info("textures/base/wall", "x.mtr", self.t.expand_guide(params, body, args))
        self.assertEqual(info.normal_image, "textures/base/wall_local")
        self.assertEqual(info.painted_height, "textures/base/wall_h")
        thing = self.t.material_info("models/test/thing", "x.mtr", kinds["models/test/thing"][1])
        self.assertEqual(thing.normal_image, "models/test/thing_local")
        self.assertTrue(thing.unsmoothed)
        self.assertIn("work/thing_hi.lwo", thing.renderbump)
        self.assertEqual(self.t.parse_bump_expression("heightmap(textures/x_h, 4)"), (None, "textures/x_h"))

    def test_ase_bitmap_paths_become_material_names(self):
        self.assertEqual(self.t.ase_material_name(r"C:\Games\Quake4\q4base\textures\base\wall.tga"), "textures/base/wall")
        self.assertEqual(self.t.ase_material_name("//server/art/models/props/crate_d.tga"), "models/props/crate_d")


if __name__ == "__main__":
    unittest.main()
