#!/usr/bin/env python3
"""Rebuild the sculpted height behind Quake 4's baked normal maps.

Raven baked most Quake 4 normal maps from high-poly sculpts that never shipped:
model maps with ``renderbump`` (the material still names each ``*_hi.lwo``),
world textures with ``renderbumpflat``.  A baked normal map is the gradient of
that sculpt's height over the surface it was baked onto, so the height can be
integrated back out of it.  This tool does that for every material that names a
normal map and writes one height image per normal map, with a JSON sidecar
holding the scale, the method and a self-check against the source map.

* Model maps (mesh mode): the low-poly is found by the material name in the
  md5mesh, LWO and ASE models, rasterised into texture space, and each texel is
  decoded on the frame renderbump baked against
  (``src/tools/compilers/renderbump/renderbump.cpp``): coefficients on the
  interpolated, unnormalised tangent, bitangent and normal, where
  ``unsmoothedTangents`` materials take every vertex's frame from its largest
  triangle (``R_BuildDominantTris``).  Height is the offset along the smoothed
  normal renderbump traced along, in world units, integrated by a masked
  least-squares solve over the UV charts with the charts tied together at UV
  seams.  Mirrored halves become separate charts.
* World textures (flat mode): the surface was a plane, so the height is the
  periodic least-squares integral of the map, in texels; an axis along which
  the texture does not tile is solved without wrapping.

The height is only as detailed as the normal map.  It cannot recover undercuts
or silhouette the low-poly lacks, and sharp vertical walls come back as steep
slopes.  It is useful as a parallax ``heightMap``, for ambient-occlusion or
curvature bakes, and for re-baking normals in another tangent convention.

Derived images are made from the game's proprietary assets: keep them out of
the repository (``.tmp/`` by default) and ship them only as the licence allows.

Requires numpy, scipy and Pillow.
"""

from __future__ import annotations

import argparse
import fnmatch
import io
import json
import math
import os
import re
import struct
import sys
import time
import traceback
import zipfile
from dataclasses import dataclass, field
from pathlib import Path

TOOL_VERSION = 2
DIRECT_SOLVE_LIMIT = int(os.environ.get("OPENQ4_HEIGHTMAP_DIRECT_LIMIT", "250000"))
IMAGE_EXTENSIONS = (".tga", ".png", ".jpg")

# --------------------------------------------------------------------------- files


class AssetFS:
    """Directories and .pk4 files searched like the engine: later sources win."""

    def __init__(self, sources):
        self.index: dict[str, tuple[str, str]] = {}
        self.sources = [str(Path(s)) for s in sources]
        for src in self.sources:
            p = Path(src)
            if p.is_dir():
                for root, _dirs, files in os.walk(p):
                    for name in files:
                        full = Path(root) / name
                        rel = full.relative_to(p).as_posix()
                        self.index[rel.lower()] = ("", str(full))
            elif p.is_file() and p.suffix.lower() in (".pk4", ".zip"):
                with zipfile.ZipFile(p) as z:
                    for info in z.infolist():
                        if not info.is_dir():
                            self.index[info.filename.replace("\\", "/").lower()] = (str(p), info.filename)
            else:
                raise FileNotFoundError(f"source is neither a directory nor a .pk4: {src}")
        self._zips: dict[str, zipfile.ZipFile] = {}

    def __getstate__(self):
        state = self.__dict__.copy()
        state["_zips"] = {}
        return state

    def exists(self, path: str) -> bool:
        return path.replace("\\", "/").lower() in self.index

    def read(self, path: str) -> bytes:
        container, member = self.index[path.replace("\\", "/").lower()]
        if not container:
            return Path(member).read_bytes()
        z = self._zips.get(container)
        if z is None:
            z = self._zips[container] = zipfile.ZipFile(container)
        return z.read(member)

    def files(self, prefix: str, suffix: str):
        prefix, suffix = prefix.lower(), suffix.lower()
        return sorted(k for k in self.index if k.startswith(prefix) and k.endswith(suffix))


def game_sources(game_path: Path, game_dirs) -> list[Path]:
    out = []
    for gd in game_dirs:
        d = game_path / gd
        if not d.is_dir():
            raise FileNotFoundError(f"no {gd} directory under {game_path}")
        out += sorted(d.glob("*.pk4"), key=lambda p: p.name.lower())
    return out


def strip_ext(path: str) -> str:
    path = path.replace("\\", "/")
    base, ext = os.path.splitext(path)
    return base if ext.lower() in (".tga", ".dds", ".png", ".jpg", ".jpeg") else path


def load_rgb(fs: AssetFS, name: str):
    """The image as an HxWx3 uint8 array, preferring TGA over DDS like the stock data."""
    import numpy as np
    from PIL import Image

    base = strip_ext(name)
    for cand in [base + e for e in IMAGE_EXTENSIONS] + ["dds/" + base + ".dds", base + ".dds"]:
        if not fs.exists(cand):
            continue
        data = fs.read(cand)
        rxgb = False
        if cand.lower().endswith(".dds") and data[84:88] == b"RXGB":
            data = data[:84] + b"DXT5" + data[88:]
            rxgb = True
        img = Image.open(io.BytesIO(data))
        if rxgb:
            a = np.asarray(img.convert("RGBA"))
            return np.stack([a[..., 3], a[..., 1], a[..., 2]], -1).copy(), cand
        return np.asarray(img.convert("RGB")).copy(), cand
    return None, None

# --------------------------------------------------------------------------- decls


def strip_comments(text: str) -> str:
    out, i, n, in_str = [], 0, len(text), False
    while i < n:
        c = text[i]
        if in_str:
            out.append(c)
            if c == '"':
                in_str = False
            i += 1
        elif c == '"':
            in_str = True
            out.append(c)
            i += 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def _match_brace(text: str, i: int) -> int:
    """Index just past the brace block that opens at text[i] == '{'."""
    depth = 0
    for j in range(i, len(text)):
        if text[j] == "{":
            depth += 1
        elif text[j] == "}":
            depth -= 1
            if depth == 0:
                return j + 1
    return len(text)


_TOKEN = re.compile(r'\s*("[^"]*"|[^\s{}()]+|[{}()])')


def iter_decls(text: str):
    """Yield (kind, name, payload) for the top-level declarations of a decl file.

    kind is 'material' (payload: body text), 'guide' (payload: (guide name, args)),
    'guidedef'/'inlineguidedef' (payload: (params, body)) or 'other'.
    """
    text = strip_comments(text)
    i, n = 0, len(text)
    while i < n:
        m = _TOKEN.match(text, i)
        if not m:
            break
        tok = m.group(1)
        i = m.end()
        low = tok.lower()
        if low in ("guide", "inlineguide"):
            m2 = re.compile(r'\s*([^\s(]+)\s*').match(text, i)
            if not m2:
                break
            name = m2.group(1)
            j = m2.end()
            # definition: guide NAME(params) { body }   instance: guide MATNAME GUIDE(args)
            if j < n and text[j] == "(":
                k = text.find(")", j)
                params = [p.strip() for p in text[j + 1:k].split(",") if p.strip()]
                b = text.find("{", k)
                e = _match_brace(text, b)
                yield ("inlineguidedef" if low == "inlineguide" else "guidedef", name, (params, text[b + 1:e - 1]))
                i = e
            else:
                m3 = re.compile(r'\s*([^\s(]+)\s*\(').match(text, j)
                if not m3:
                    i = j
                    continue
                k = text.find(")", m3.end())
                args = [a.strip().strip('"') for a in _split_args(text[m3.end():k])]
                yield ("guide", name, (m3.group(1), args))
                i = k + 1
            continue
        if tok in ("{", "}", "(", ")"):
            if tok == "{":
                i = _match_brace(text, m.start(1))
            continue
        if low in ("table", "material", "skin", "particle", "sound", "fx", "entitydef"):
            if low == "material":
                m2 = _TOKEN.match(text, i)
                if not m2:
                    break
                tok, i = m2.group(1), m2.end()
            else:
                b = text.find("{", i)
                if b < 0:
                    break
                i = _match_brace(text, b)
                continue
        m2 = _TOKEN.match(text, i)
        if m2 and m2.group(1) == "{":
            b = m2.start(1)
            e = _match_brace(text, b)
            yield ("material", tok.strip('"'), text[b + 1:e - 1])
            i = e


def _split_args(s: str):
    out, cur, depth, in_str = [], [], 0, False
    for c in s:
        if c == '"':
            in_str = not in_str
        if c == "," and depth == 0 and not in_str:
            out.append("".join(cur))
            cur = []
            continue
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
        cur.append(c)
    if cur or out:
        out.append("".join(cur))
    return out


def expand_guide(params, body, args) -> str:
    pairs = sorted(zip(params, args), key=lambda p: -len(p[0]))
    for p, a in pairs:
        body = body.replace(p, a)
    return body


def body_levels(body: str):
    """Depth-0 text of a material body, and the text of each depth-1 stage."""
    top, stages, depth, cur, start = [], [], 0, [], 0
    for idx, c in enumerate(body):
        if c == "{":
            if depth == 0:
                start = idx + 1
            depth += 1
            continue
        if c == "}":
            depth -= 1
            if depth == 0:
                stages.append(body[start:idx])
            continue
        if depth == 0:
            cur.append(c)
    return "".join(cur), stages


_EXPR_TOK = re.compile(r'\s*("[^"]*"|[A-Za-z0-9_./\\:\-+]+|[(),])')


def parse_bump_expression(expr: str):
    """(normal image or None, painted height image or None) of a bumpmap image program."""
    toks = [t.strip('"') for t in _EXPR_TOK.findall(expr)]
    pos = [0]
    painted = []

    def term():
        if pos[0] >= len(toks):
            return None
        t = toks[pos[0]]
        pos[0] += 1
        if pos[0] < len(toks) and toks[pos[0]] == "(":
            pos[0] += 1
            args = []
            while pos[0] < len(toks) and toks[pos[0]] != ")":
                if toks[pos[0]] == ",":
                    pos[0] += 1
                    continue
                args.append(term())
            pos[0] += 1
            f = t.lower()
            if f == "heightmap":
                if args and args[0]:
                    painted.append(args[0])
                return None
            if f in ("addnormals", "smoothnormals", "downsize", "makeintensity", "makealpha", "invertalpha", "invertcolor", "scale"):
                return next((a for a in args if a), None)
            return next((a for a in args if a), None)
        if re.fullmatch(r"[-+]?[0-9.]+", t):
            return None
        return t

    image = term()
    return image, (painted[0] if painted else None)


@dataclass
class MaterialInfo:
    name: str
    source: str
    normal_image: str | None = None
    painted_height: str | None = None
    renderbump: str | None = None
    unsmoothed: bool = False
    guide: str | None = None


def material_info(name: str, source: str, body: str, guide: str | None = None) -> MaterialInfo:
    info = MaterialInfo(name=name, source=source, guide=guide)
    top, stages = body_levels(body)
    low = body.lower()
    info.unsmoothed = "unsmoothedtangents" in low
    for line in top.splitlines():
        s = line.strip()
        sl = s.lower()
        if sl.startswith("renderbump ") or sl.startswith("renderbump\t"):
            info.renderbump = s
        elif re.match(r"bumpmap\s", sl):
            info.normal_image, info.painted_height = parse_bump_expression(s[len("bumpmap"):])
    if info.normal_image is None:
        for st in stages:
            if re.search(r"^\s*blend\s+bumpmap\b", st, re.I | re.M):
                m = re.search(r"^\s*map\s+(.+)$", st, re.I | re.M)
                if m:
                    info.normal_image, info.painted_height = parse_bump_expression(m.group(1))
                    break
    if info.normal_image:
        info.normal_image = strip_ext(info.normal_image)
    return info


def load_materials(fs: AssetFS) -> list[MaterialInfo]:
    guides: dict[str, tuple[list[str], str]] = {}
    for path in fs.files("guides/", ".guide") + fs.files("materials/", ".guide"):
        for kind, name, payload in iter_decls(fs.read(path).decode("latin-1")):
            if kind in ("guidedef", "inlineguidedef"):
                guides[name.lower()] = payload
    mats: dict[str, MaterialInfo] = {}
    for path in fs.files("materials/", ".mtr"):
        for kind, name, payload in iter_decls(fs.read(path).decode("latin-1")):
            if kind == "material":
                mats[name.lower()] = material_info(name, path, payload)
            elif kind == "guide":
                gname, args = payload
                g = guides.get(gname.lower())
                if g is None:
                    continue
                params, body = g
                mats[name.lower()] = material_info(name, path, expand_guide(params, body, args), guide=gname)
    return list(mats.values())

# --------------------------------------------------------------------------- meshes


def _quat_rotate(q3, v):
    import numpy as np
    x, y, z = q3
    t = 1.0 - x * x - y * y - z * z
    w = -math.sqrt(t) if t > 0 else 0.0
    q = np.asarray(q3, float)
    uv = np.cross(q, v)
    return v + 2.0 * (w * uv + np.cross(q, uv))


def md5mesh_materials(text: str):
    return {m.lower() for m in re.findall(r'^\s*shader\s+"([^"]*)"', text, re.M)}


def load_md5mesh(text: str, material: str):
    import numpy as np
    lines = [l.split("//")[0].strip() for l in text.splitlines()]
    joints, meshes, i = [], [], 0
    while i < len(lines):
        l = lines[i]
        if l.startswith("joints"):
            i += 1
            while not lines[i].startswith("}"):
                p = lines[i].replace("(", " ").replace(")", " ").split()
                if p:
                    v = [float(x) for x in p[2:8]]
                    joints.append((np.array(v[:3]), np.array(v[3:6])))
                i += 1
        elif l.startswith("mesh"):
            m = {"verts": [], "tris": [], "weights": [], "shader": ""}
            i += 1
            while not lines[i].startswith("}"):
                p = lines[i].replace("(", " ").replace(")", " ").split()
                if p:
                    if p[0] == "shader":
                        m["shader"] = lines[i].split('"')[1]
                    elif p[0] == "vert":
                        m["verts"].append((float(p[2]), float(p[3]), int(p[4]), int(p[5])))
                    elif p[0] == "tri":
                        m["tris"].append((int(p[2]), int(p[3]), int(p[4])))
                    elif p[0] == "weight":
                        m["weights"].append((int(p[2]), float(p[3]), np.array([float(x) for x in p[4:7]])))
                i += 1
            meshes.append(m)
        i += 1
    P, UV, T, base = [], [], [], 0
    for m in meshes:
        if m["shader"].lower() != material:
            continue
        pos = np.zeros((len(m["verts"]), 3))
        uv = np.zeros((len(m["verts"]), 2))
        for k, (s, t, ws, wc) in enumerate(m["verts"]):
            uv[k] = (s, t)
            for j in range(ws, ws + wc):
                ji, bias, off = m["weights"][j]
                jp, jq = joints[ji]
                pos[k] += bias * (jp + _quat_rotate(jq, off))
        P.append(pos); UV.append(uv); T.append(np.array(m["tris"], np.int64).reshape(-1, 3) + base)
        base += len(pos)
    if not P:
        return None
    return np.concatenate(P), np.concatenate(UV), np.concatenate(T)


def _lwo_vx(b, o):
    if b[o] == 0xFF:
        return struct.unpack_from(">I", b, o)[0] & 0x00FFFFFF, o + 4
    return struct.unpack_from(">H", b, o)[0], o + 2


def _lwo_str(b, o):
    e = b.index(b"\0", o)
    s = b[o:e].decode("latin-1")
    e += 1
    return s, e + (e - o) % 2


def parse_lwo(data: bytes, tags_only: bool = False):
    """The first layer of an LWO2 file: points, polygons, surface tags and UVs."""
    import numpy as np
    if data[0:4] != b"FORM" or data[8:12] != b"LWO2":
        raise ValueError("not an LWO2 file")
    end = min(len(data), 8 + struct.unpack_from(">I", data, 4)[0])
    o, tags, layer, nlayers = 12, [], None, 0
    while o + 8 <= end:
        cid = data[o:o + 4]
        size = struct.unpack_from(">I", data, o + 4)[0]
        b = data[o + 8:o + 8 + size]
        o += 8 + size + (size & 1)
        if cid == b"TAGS":
            p = 0
            while p < len(b):
                s, p = _lwo_str(b, p)
                tags.append(s)
            continue
        if cid == b"LAYR":
            nlayers += 1
            if nlayers > 1:
                break  # the engine reads the first layer only
            layer = {"points": None, "pols": [], "surf": {}, "vmap": {}, "vmad": {}, "pol_offset": 0}
            continue
        if layer is None:
            layer = {"points": None, "pols": [], "surf": {}, "vmap": {}, "vmad": {}, "pol_offset": 0}
        if cid == b"PTAG" and b[0:4] == b"SURF":
            p, off = 4, layer["pol_offset"]
            while p < len(b):
                poly, p = _lwo_vx(b, p)
                tag = struct.unpack_from(">H", b, p)[0]
                p += 2
                layer["surf"][poly + off] = tag
            continue
        if tags_only:
            continue
        if cid == b"PNTS":
            layer["points"] = np.frombuffer(b, ">f4").reshape(-1, 3).astype(np.float64)
        elif cid == b"POLS":
            kind, p = b[0:4], 4
            layer["pol_offset"] = len(layer["pols"])
            while p < len(b):
                nv = struct.unpack_from(">H", b, p)[0] & 0x03FF
                p += 2
                vs = []
                for _ in range(nv):
                    v, p = _lwo_vx(b, p)
                    vs.append(v)
                layer["pols"].append(vs if kind == b"FACE" else None)
        elif cid in (b"VMAP", b"VMAD") and b[0:4] == b"TXUV":
            dim = struct.unpack_from(">H", b, 4)[0]
            name, p = _lwo_str(b, 6)
            vals = {}
            while p + 4 <= len(b):
                v, p = _lwo_vx(b, p)
                if cid == b"VMAD":
                    poly, p = _lwo_vx(b, p)
                    key = (v, poly + layer["pol_offset"])
                else:
                    key = v
                vals[key] = struct.unpack_from(f">{dim}f", b, p)[:2]
                p += 4 * dim
            (layer["vmap"] if cid == b"VMAP" else layer["vmad"]).setdefault(name, {}).update(vals)
    return tags, layer


def lwo_materials(data: bytes):
    tags, layer = parse_lwo(data, tags_only=True)
    if layer is None:
        return set()
    return {tags[t].lower() for t in set(layer["surf"].values()) if t < len(tags)}


def load_lwo(data: bytes, material: str):
    import numpy as np
    tags, layer = parse_lwo(data)
    if layer is None or layer["points"] is None:
        return None
    pts = layer["points"]
    uvname = next(iter(layer["vmap"]), None) or next(iter(layer["vmad"]), None)
    vmap = layer["vmap"].get(uvname, {})
    vmad = layer["vmad"].get(uvname, {})
    verts, pos, uv, tris = {}, [], [], []
    for pi, vs in enumerate(layer["pols"]):
        if vs is None or len(vs) != 3:
            continue
        t = layer["surf"].get(pi)
        if t is None or t >= len(tags) or tags[t].lower() != material:
            continue
        tri = []
        for v in vs:
            st = vmad.get((v, pi), vmap.get(v, (0.0, 0.0)))
            key = (v, round(st[0], 6), round(st[1], 6))
            idx = verts.get(key)
            if idx is None:
                idx = verts[key] = len(pos)
                x, y, z = pts[v]
                pos.append((x, z, y))           # LightWave is Y-up
                uv.append((st[0], 1.0 - st[1]))
            tri.append(idx)
        tris.append(tri)
    if not tris:
        return None
    return np.array(pos), np.array(uv), np.array(tris, np.int64)


def ase_material_name(bitmap: str) -> str:
    p = bitmap.replace("\\", "/").lower()
    for marker in ("/q4base/", "/q4xbase/", "/baseoq4/", "/base/"):
        k = p.rfind(marker)
        if k >= 0:
            return strip_ext(p[k + len(marker):])
    for marker in ("textures/", "models/"):
        k = p.find(marker)
        if k >= 0:
            return strip_ext(p[k:])
    return strip_ext(p)


def _ase_materials(text: str):
    mats = {}
    for m in re.finditer(r"\*MATERIAL\s+(\d+)\s*\{", text):
        b = m.end() - 1
        e = _match_brace(text, b)
        block = text[b:e]
        bm = re.search(r'\*BITMAP\s+"([^"]*)"', block)
        get = lambda key, d: float(re.search(rf"\*{key}\s+(\S+)", block).group(1)) if re.search(rf"\*{key}\s+(\S+)", block) else d
        mats[int(m.group(1))] = {
            "name": ase_material_name(bm.group(1)) if bm else "",
            "uoff": get("UVW_U_OFFSET", 0.0), "voff": get("UVW_V_OFFSET", 0.0),
            "utile": get("UVW_U_TILING", 1.0), "vtile": get("UVW_V_TILING", 1.0), "angle": get("UVW_ANGLE", 0.0)}
    return mats


def ase_materials(text: str):
    return {m["name"] for m in _ase_materials(text).values() if m["name"]}


def load_ase(text: str, material: str):
    import numpy as np
    mats = _ase_materials(text)
    P, UV, T, base = [], [], [], 0
    for m in re.finditer(r"\*GEOMOBJECT\s*\{", text):
        b = m.end() - 1
        block = text[b:_match_brace(text, b)]
        ref = re.search(r"\*MATERIAL_REF\s+(\d+)", block)
        mat = mats.get(int(ref.group(1))) if ref else None
        if not mat or mat["name"] != material:
            continue
        V = {int(a): (float(x), float(y), float(z)) for a, x, y, z in re.findall(r"\*MESH_VERTEX\s+(\d+)\s+(\S+)\s+(\S+)\s+(\S+)", block)}
        F = {int(i): (int(a), int(c), int(bb)) for i, a, bb, c in re.findall(r"\*MESH_FACE\s+(\d+):\s*A:\s*(\d+)\s+B:\s*(\d+)\s+C:\s*(\d+)", block)}
        TV = {int(i): (float(u), float(v)) for i, u, v in re.findall(r"\*MESH_TVERT\s+(\d+)\s+(\S+)\s+(\S+)", block)}
        TF = {int(i): (int(a), int(c), int(bb)) for i, a, bb, c in re.findall(r"\*MESH_TFACE\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)", block)}
        if not F or len(TF) != len(F):
            continue
        ca, sa = math.cos(mat["angle"]), math.sin(mat["angle"])
        verts, pos, uv, tris = {}, [], [], []
        for fi, f in sorted(F.items()):
            tri = []
            for v, tv in zip(f, TF[fi]):
                key = (v, tv)
                idx = verts.get(key)
                if idx is None:
                    idx = verts[key] = len(pos)
                    pos.append(V[v])
                    u0, v0 = TV.get(tv, (0.0, 0.0))
                    u = u0 * mat["utile"] - mat["uoff"]
                    vv = (1.0 - v0) * mat["vtile"] + mat["voff"]
                    uv.append((u * ca + vv * sa, -u * sa + vv * ca))
                tri.append(idx)
            tris.append(tri)
        P.append(np.array(pos)); UV.append(np.array(uv)); T.append(np.array(tris, np.int64) + base)
        base += len(pos)
    if not P:
        return None
    return np.concatenate(P), np.concatenate(UV), np.concatenate(T)


def skin_remaps(text: str):
    """(mesh material, skinned material) pairs of every skin in a .skin file."""
    pairs = []
    text = strip_comments(text)
    for m in re.finditer(r"\bskin\s+\S+\s*\{", text):
        b = m.end() - 1
        toks = [t.strip('"') for t in re.findall(r'"[^"]*"|[^\s{}]+', text[b + 1:_match_brace(text, b) - 1])]
        for old, new in zip(toks[0::2], toks[1::2]):
            if old.lower() not in ("model", "*"):
                pairs.append((old.lower(), new.lower()))
    return pairs


def build_mesh_index(fs: AssetFS) -> dict[str, list[tuple[str, str]]]:
    """Material name -> [(model path, material name inside that model)], skins included."""
    index: dict[str, list[tuple[str, str]]] = {}
    for path in fs.files("models/", ""):
        ext = path.rsplit(".", 1)[-1]
        try:
            if ext == "md5mesh":
                names = md5mesh_materials(fs.read(path).decode("latin-1"))
            elif ext == "lwo":
                names = lwo_materials(fs.read(path))
            elif ext == "ase":
                names = ase_materials(fs.read(path).decode("latin-1"))
            else:
                continue
        except Exception:
            continue
        for n in names:
            index.setdefault(n, []).append((path, n))
    for path in fs.files("skins/", ".skin"):
        for old, new in skin_remaps(fs.read(path).decode("latin-1")):
            for entry in list(index.get(old, [])):
                if entry not in index.setdefault(new, []):
                    index[new].append(entry)
    return index


def load_mesh(fs: AssetFS, path: str, material: str):
    material = material.lower()
    ext = path.rsplit(".", 1)[-1].lower()
    if ext == "md5mesh":
        return load_md5mesh(fs.read(path).decode("latin-1"), material)
    if ext == "lwo":
        return load_lwo(fs.read(path), material)
    if ext == "ase":
        return load_ase(fs.read(path).decode("latin-1"), material)
    return None

# --------------------------------------------------------------------------- mesh mode


class NothingBaked(ValueError):
    """The map holds no baked texels where the model's UVs fall."""


def _rasterize(uv, tris, W, H, x0, y0, x1, y1):
    """Triangle id and barycentrics per texel centre inside [x0,x1)x[y0,y1)."""
    import numpy as np
    w, h = x1 - x0, y1 - y0
    tid = np.full((h, w), -1, np.int64)
    bary = np.zeros((h, w, 3))
    px = uv[:, 0] * W - 0.5
    py = uv[:, 1] * H - 0.5
    for f, (a, b, c) in enumerate(tris):
        xs = np.array([px[a], px[b], px[c]]); ys = np.array([py[a], py[b], py[c]])
        bx0, bx1 = max(int(math.floor(xs.min())), x0), min(int(math.ceil(xs.max())), x1 - 1)
        by0, by1 = max(int(math.floor(ys.min())), y0), min(int(math.ceil(ys.max())), y1 - 1)
        if bx1 < bx0 or by1 < by0:
            continue
        d = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2])
        if abs(d) < 1e-12:
            continue
        gx, gy = np.meshgrid(np.arange(bx0, bx1 + 1), np.arange(by0, by1 + 1))
        l0 = ((ys[1] - ys[2]) * (gx - xs[2]) + (xs[2] - xs[1]) * (gy - ys[2])) / d
        l1 = ((ys[2] - ys[0]) * (gx - xs[2]) + (xs[0] - xs[2]) * (gy - ys[2])) / d
        l2 = 1 - l0 - l1
        inside = (l0 >= -1e-4) & (l1 >= -1e-4) & (l2 >= -1e-4)
        yy, xx = gy[inside] - y0, gx[inside] - x0
        tid[yy, xx] = f
        bary[yy, xx] = np.stack([l0[inside], l1[inside], l2[inside]], -1)
    return tid, bary


def _weld(pos, eps=1e-3):
    import numpy as np
    key = np.round(pos / eps).astype(np.int64)
    return np.unique(key, axis=0, return_inverse=True)[1].ravel()


def _charts(tris, nverts, uv):
    """UV islands by shared vertices, split by UV winding so mirrored halves separate."""
    import numpy as np
    d1 = uv[tris[:, 1]] - uv[tris[:, 0]]
    d2 = uv[tris[:, 2]] - uv[tris[:, 0]]
    side = (d1[:, 0] * d2[:, 1] - d1[:, 1] * d2[:, 0] > 0).astype(np.int64)
    t2 = tris * 2 + side[:, None]
    parent = np.arange(nverts * 2)

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    for a, b, c in t2:
        ra = find(a)
        parent[find(b)] = ra
        parent[find(c)] = ra
    roots = np.array([find(t[0]) for t in t2])
    return np.unique(roots, return_inverse=True)[1].ravel()


def _solve(eqs, seams, mask, lam):
    import numpy as np
    import scipy.sparse as sp
    import scipy.sparse.linalg as spla
    H, W = mask.shape
    idx = -np.ones(H * W, np.int64)
    n = int(mask.sum())
    idx[mask.ravel()] = np.arange(n)
    rows, cols, vals, rhs, r = [], [], [], [], 0
    for ia, ib, g in eqs:
        a, b = idx[ia], idx[ib]
        ok = (a >= 0) & (b >= 0)
        a, b, g = a[ok], b[ok], g[ok]
        m = len(a)
        rr = np.arange(r, r + m)
        rows += [rr, rr]; cols += [b, a]; vals += [np.ones(m), -np.ones(m)]; rhs.append(g)
        r += m
    if len(seams):
        sa = idx[seams[:, 0] * W + seams[:, 1]]
        sb = idx[seams[:, 2] * W + seams[:, 3]]
        ok = (sa >= 0) & (sb >= 0) & (sa != sb)
        sa, sb = sa[ok], sb[ok]
        m = len(sa)
        rr = np.arange(r, r + m)
        rows += [rr, rr]; cols += [sa, sb]; vals += [np.full(m, 2.0), np.full(m, -2.0)]; rhs.append(np.zeros(m))
        r += m
    neq = r
    rr = np.arange(r, r + n)
    rows.append(rr); cols.append(np.arange(n)); vals.append(np.full(n, math.sqrt(lam))); rhs.append(np.zeros(n))
    r += n
    A = sp.csr_matrix((np.concatenate(vals), (np.concatenate(rows), np.concatenate(cols))), shape=(r, n))
    b = np.concatenate(rhs)
    AtA, Atb = (A.T @ A).tocsr(), A.T @ b
    if n <= DIRECT_SOLVE_LIMIT:
        h = spla.spsolve(AtA.tocsc(), Atb, permc_spec="MMD_AT_PLUS_A")
    else:
        # a direct factorisation of a million-texel map takes several GB; CG takes a few MB
        M = sp.diags(1.0 / AtA.diagonal())
        h, _info = spla.cg(AtA, Atb, M=M, rtol=1e-7, maxiter=20000)
    res = (A @ h - b)[:neq]
    out = np.zeros(H * W)
    out[mask.ravel()] = h
    return out.reshape(H, W), res


def reconstruct_mesh(pos, uv, tris, img, unsmoothed: bool, green: float = 1.0, lam: float = 1e-4):
    """Height (world units along the traced normal) per texel, and a self-check.

    img is the HxWx3 uint8 renderbump map.  Returns a dict with 'height',
    'mask' and metrics; 'grids' holds per-chart displaced points for --obj.
    """
    import numpy as np
    H, W = img.shape[:2]
    l = (img.astype(np.float64) - 128.0) / 127.0
    baked = np.abs(img.astype(np.int32) - 128).sum(-1) > 3
    welded = _weld(pos)
    # Doom winding: (c - a) x (b - a)
    fn = np.cross(pos[tris[:, 2]] - pos[tris[:, 0]], pos[tris[:, 1]] - pos[tris[:, 0]])
    acc = np.zeros((welded.max() + 1, 3))
    for c in range(3):
        np.add.at(acc, welded[tris[:, c]], fn)
    vn = acc[welded]
    vn /= np.maximum(np.linalg.norm(vn, axis=1, keepdims=True), 1e-12)
    # dP/ds, dP/dt per triangle
    p0, p1, p2 = pos[tris[:, 0]], pos[tris[:, 1]], pos[tris[:, 2]]
    t0, t1, t2 = uv[tris[:, 0]], uv[tris[:, 1]], uv[tris[:, 2]]
    e1, e2, d1, d2 = p1 - p0, p2 - p0, t1 - t0, t2 - t0
    det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    det = np.where(np.abs(det) < 1e-12, 1e-12, det)
    Ps = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) / det[:, None]
    Pt = (e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) / det[:, None]
    unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-12)
    if unsmoothed:
        area = np.linalg.norm(fn, axis=1)
        best = np.full(len(pos), -1.0)
        dom = np.zeros(len(pos), np.int64)
        for f in range(len(tris)):
            for v in tris[f]:
                if area[f] >= best[v]:
                    best[v] = area[f]
                    dom[v] = f
        vN, vT, vB = unit(fn[dom]), unit(Ps[dom]), unit(Pt[dom])
    else:
        vT = np.zeros_like(pos); vB = np.zeros_like(pos)
        for c in range(3):
            np.add.at(vT, tris[:, c], unit(Ps))
            np.add.at(vB, tris[:, c], unit(Pt))
        vN = vn
        vT = unit(vT - np.sum(vT * vN, 1, keepdims=True) * vN)
        vB = unit(vB - np.sum(vB * vN, 1, keepdims=True) * vN)

    chart_of_tri = _charts(tris, len(pos), uv)
    charts = []
    union = np.zeros((H, W), bool)
    cover = np.zeros((H, W), np.int32)
    px, py = uv[:, 0] * W - 0.5, uv[:, 1] * H - 0.5
    for c in range(int(chart_of_tri.max()) + 1):
        ft = np.nonzero(chart_of_tri == c)[0]
        vs = tris[ft].ravel()
        x0, x1 = max(int(math.floor(px[vs].min())), 0), min(int(math.ceil(px[vs].max())) + 1, W)
        y0, y1 = max(int(math.floor(py[vs].min())), 0), min(int(math.ceil(py[vs].max())) + 1, H)
        if x1 <= x0 or y1 <= y0:
            continue
        tid, bary = _rasterize(uv, tris[ft], W, H, x0, y0, x1, y1)
        ly, lx = np.nonzero(tid >= 0)
        if len(ly) == 0:
            continue
        yy, xx = ly + y0, lx + x0
        keep = baked[yy, xx]
        ly, lx, yy, xx = ly[keep], lx[keep], yy[keep], xx[keep]
        if len(yy) == 0:
            continue
        f = ft[tid[ly, lx]]
        bc = bary[ly, lx]
        vi = tris[f]
        interp = lambda a: np.einsum("nk,nkc->nc", bc, a[vi])
        S = unit(interp(vn))
        charts.append({"id": c, "f": f, "yy": yy, "xx": xx, "P": interp(pos), "S": S,
                       "T": interp(vT), "B": interp(vB), "N": interp(vN), "Ts": Ps[f], "Tt": Pt[f]})
        union[yy, xx] = True
        cover[yy, xx] += 1
    if not charts:
        raise NothingBaked("the model's UVs cover only blank texels of this map")

    # Where charts share texels, renderbump kept the last triangle drawn.  A chart
    # whose texel scale matches that owner's (a mirrored half, a duplicate) baked
    # the same values and may help; one at another scale (a texture region reused
    # by different geometry) did not bake these texels and must not pull on them.
    owner = np.full((H, W), -1, np.int64)
    for ch in charts:
        np.maximum.at(owner, (ch["yy"], ch["xx"]), ch["f"])
    owner_scale = np.zeros((H, W))
    ok_owner = owner >= 0
    owner_scale[ok_owner] = np.sqrt(np.linalg.norm(Ps[owner[ok_owner]], axis=1) * np.linalg.norm(Pt[owner[ok_owner]], axis=1))
    conflicting = np.zeros((H, W), bool)
    for ch in charts:
        sc = np.sqrt(np.linalg.norm(ch["Ts"], axis=1) * np.linalg.norm(ch["Tt"], axis=1))
        ratio = sc / np.maximum(owner_scale[ch["yy"], ch["xx"]], 1e-12)
        ch["own"] = (owner[ch["yy"], ch["xx"]] == ch["f"]) | (np.abs(ratio - 1) < 0.15)
        conflicting[ch["yy"][~ch["own"]], ch["xx"][~ch["own"]]] = True

    # seam ties between charts at shared geometric edges
    edges: dict[tuple[int, int], list] = {}
    for f, t in enumerate(tris):
        for a, b in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0])):
            k = (min(welded[a], welded[b]), max(welded[a], welded[b]))
            edges.setdefault(k, []).append((a, b))
    seams = []
    for lst in edges.values():
        if len(lst) != 2:
            continue
        (a1, b1), (a2, b2) = lst
        if welded[a1] != welded[a2]:
            a2, b2 = b2, a2
        if np.allclose(uv[a1], uv[a2]) and np.allclose(uv[b1], uv[b2]):
            continue
        L = max(np.abs((uv[b1] - uv[a1]) * [W, H]).max(), np.abs((uv[b2] - uv[a2]) * [W, H]).max())
        for s in np.linspace(0.05, 0.95, max(2, int(L) + 1)):
            u1 = uv[a1] + s * (uv[b1] - uv[a1]); u2 = uv[a2] + s * (uv[b2] - uv[a2])
            x1, y1 = int(u1[0] * W), int(u1[1] * H); x2, y2 = int(u2[0] * W), int(u2[1] * H)
            if 0 <= x1 < W and 0 <= y1 < H and 0 <= x2 < W and 0 <= y2 < H:
                seams.append((y1, x1, y2, x2))
    seams = np.array(seams, np.int64).reshape(-1, 4)

    # height gradients per chart, as equations between neighbouring texels
    eqs, gsq = [], []
    for ch in charts:
        yy, xx = ch["yy"], ch["xx"]
        lv = l[yy, xx]
        n = lv[:, 0:1] * ch["T"] + (green * lv[:, 1:2]) * ch["B"] + lv[:, 2:3] * ch["N"]
        n = unit(n)
        ch["n"] = n
        nd = np.clip(np.sum(n * ch["S"], 1), 0.25, None)
        gx = -np.sum(n * ch["Ts"] / W, 1) / nd
        gy = -np.sum(n * ch["Tt"] / H, 1) / nd
        y0, x0 = yy.min(), xx.min()
        h_, w_ = yy.max() - y0 + 2, xx.max() - x0 + 2
        m = np.zeros((h_, w_), bool); m[yy[ch["own"]] - y0, xx[ch["own"]] - x0] = True
        GX = np.zeros((h_, w_)); GY = np.zeros((h_, w_))
        GX[yy - y0, xx - x0] = gx; GY[yy - y0, xx - x0] = gy
        for dy, dx, G in ((0, 1, GX), (1, 0, GY)):
            a = m[:h_ - dy, :w_ - dx] & m[dy:, dx:]
            ay, ax = np.nonzero(a)
            g = 0.5 * (G[ay, ax] + G[ay + dy, ax + dx])
            eqs.append(((ay + y0) * W + ax + x0, (ay + dy + y0) * W + ax + dx + x0, g))
            gsq.append(g * g)
    h, res = _solve(eqs, seams, union, lam)
    gsq = np.concatenate(gsq)

    # self-check: normals of the rebuilt surface against the decoded map
    errs, base = [], []
    for ch in charts:
        yy, xx = ch["yy"], ch["xx"]
        y0, x0 = yy.min(), xx.min()
        h_, w_ = yy.max() - y0 + 2, xx.max() - x0 + 2
        m = np.zeros((h_, w_), bool); m[yy[ch["own"]] - y0, xx[ch["own"]] - x0] = True
        ok = ch["own"] & m[yy - y0, xx - x0 + 1] & m[yy - y0 + 1, xx - x0]
        ok &= (xx + 1 < W) & (yy + 1 < H)
        if not ok.any():
            continue
        y, x = yy[ok], xx[ok]
        hx = h[y, x + 1] - h[y, x]
        hy = h[y + 1, x] - h[y, x]
        S = ch["S"][ok]
        tx = ch["Ts"][ok] / W + hx[:, None] * S
        ty = ch["Tt"][ok] / H + hy[:, None] * S
        nr = np.cross(tx, ty)
        nr *= np.sign(np.sum(nr * S, 1, keepdims=True) + 1e-30)
        nr = unit(nr)
        errs.append(np.degrees(np.arccos(np.clip(np.sum(nr * ch["n"][ok], 1), -1, 1))))
        base.append(np.degrees(np.arccos(np.clip(np.sum(S * ch["n"][ok], 1), -1, 1))))
    err, base = np.concatenate(errs), np.concatenate(base)
    texel_size = np.concatenate([np.sqrt(np.linalg.norm(ch["Ts"], axis=1) * np.linalg.norm(ch["Tt"], axis=1)) for ch in charts])
    hv = h[union]
    return {
        "height": h, "mask": union, "charts": charts,
        "metrics": {
            "units": "world", "charts": len(charts), "baked_texels": int(union.sum()),
            "overlapping_texels": int((cover > 1).sum()), "conflicting_texels": int(conflicting.sum()),
            "seam_ties": int(len(seams)),
            "height_range": [float(hv.min()), float(hv.max())],
            "integrability_residual": float(np.sqrt(np.mean(res ** 2) / max(np.mean(gsq), 1e-30))),
            "selfcheck_deg": _stats(err), "flat_deg": _stats(base),
            "world_units_per_uv": float(np.median(texel_size)),
        },
    }


def _stats(err):
    import numpy as np
    return {"median": float(np.median(err)), "p90": float(np.percentile(err, 90)),
            "within_10": float((err < 10).mean())}

# --------------------------------------------------------------------------- flat mode


def _tiles(g):
    """Whether the texture tiles along an axis.

    A tiling sculpt cannot climb on average across one repeat, so a clear mean
    slope marks an open axis.  (Normal continuity across the wrap is no test:
    tiles often put a panel seam on their border, and a ramp's normals match.)
    """
    import numpy as np
    mean_slope = abs(float(g.mean()))
    rms_slope = float(np.sqrt(np.mean(g * g)))
    return bool(mean_slope <= max(0.15 * rms_slope, 0.005))


def integrate_flat(gx, gy, periodic_x: bool = True, periodic_y: bool = True):
    """Least-squares height from texel gradients (+x right, +y down).

    Minimises |Dx h - ex|^2 + |Dy h - ey|^2 with forward differences D and edge
    targets e averaged from the two texels.  A periodic axis wraps; an open axis
    has no equation across its ends.  The normal equations L h = D^T e are
    diagonalised exactly: FFT along a periodic axis, DCT-II along an open one.
    """
    import numpy as np
    import scipy.fft as F
    H, W = gx.shape
    ex = 0.5 * (gx + np.roll(gx, -1, 1))
    ey = 0.5 * (gy + np.roll(gy, -1, 0))

    def dt(e, axis, periodic):
        if periodic:
            return np.roll(e, 1, axis) - e
        e = np.moveaxis(e, axis, 0)
        out = np.zeros_like(e)
        out[1:] += e[:-1]
        out[:-1] -= e[:-1]
        return np.moveaxis(out, 0, axis)

    b = dt(ex, 1, periodic_x) + dt(ey, 0, periodic_y)

    def tr(a, axis, periodic, inverse):
        if periodic:
            return (F.ifft if inverse else F.fft)(a, axis=axis)
        f = F.idct if inverse else F.dct
        if np.iscomplexobj(a):
            return f(a.real, type=2, axis=axis, norm="ortho") + 1j * f(a.imag, type=2, axis=axis, norm="ortho")
        return f(a, type=2, axis=axis, norm="ortho")

    lx = 2 - 2 * np.cos((2 if periodic_x else 1) * np.pi * np.arange(W) / W)
    ly = 2 - 2 * np.cos((2 if periodic_y else 1) * np.pi * np.arange(H) / H)
    den = ly[:, None] + lx[None, :]
    den[0, 0] = 1.0
    Bf = tr(tr(b, 1, periodic_x, False), 0, periodic_y, False)
    Hf = Bf / den
    Hf[0, 0] = 0
    h = np.real(tr(tr(Hf, 0, periodic_y, True), 1, periodic_x, True))
    return h - h.mean()


def reconstruct_flat(img, green: float = 1.0):
    import numpy as np
    H, W = img.shape[:2]
    l = (img.astype(np.float64) - 128.0) / 127.0
    l /= np.maximum(np.linalg.norm(l, axis=-1, keepdims=True), 1e-9)
    nz = np.clip(l[..., 2], 0.2, None)
    gx = -l[..., 0] / nz
    gy = -green * l[..., 1] / nz
    px, py = _tiles(gx), _tiles(gy)
    h = integrate_flat(gx, gy, px, py)
    # residual and self-check
    rx = (np.roll(h, -1, 1) - h) - 0.5 * (gx + np.roll(gx, -1, 1))
    ry = (np.roll(h, -1, 0) - h) - 0.5 * (gy + np.roll(gy, -1, 0))
    if not px:
        rx = rx[:, :-1]
    if not py:
        ry = ry[:-1, :]
    gsq = np.mean(gx ** 2 + gy ** 2)
    res = math.sqrt((np.mean(rx ** 2) + np.mean(ry ** 2)) / max(gsq, 1e-30))
    hx = 0.5 * (np.roll(h, -1, 1) - np.roll(h, 1, 1))
    hy = 0.5 * (np.roll(h, -1, 0) - np.roll(h, 1, 0))
    nr = np.stack([-hx, -green * hy, np.ones_like(h)], -1)
    nr /= np.linalg.norm(nr, axis=-1, keepdims=True)
    inner = np.ones((H, W), bool)
    if not px:
        inner[:, [0, -1]] = False
    if not py:
        inner[[0, -1], :] = False
    ang = lambda a, b: np.degrees(np.arccos(np.clip(np.sum(a * b, -1), -1, 1)))
    err = ang(nr, l)[inner]
    base = ang(np.array([0, 0, 1.0]), l)[inner]
    return {
        "height": h, "mask": np.ones((H, W), bool),
        "metrics": {
            "units": "texels", "tiles": {"x": px, "y": py},
            "height_range": [float(h.min()), float(h.max())],
            "integrability_residual": float(res),
            "selfcheck_deg": _stats(err), "flat_deg": _stats(base),
        },
    }

# --------------------------------------------------------------------------- outputs


def write_height(path_base: Path, h, mask, fmt: str):
    import numpy as np
    from PIL import Image
    from scipy.ndimage import distance_transform_edt
    if not mask.all():
        # edge-pad uncovered texels from the nearest covered one so filtering never bleeds
        _, (iy, ix) = distance_transform_edt(~mask, return_indices=True)
        h = h[iy, ix]
    lo, hi = float(h.min()), float(h.max())
    norm = (h - lo) / max(hi - lo, 1e-12)
    path_base.parent.mkdir(parents=True, exist_ok=True)
    if fmt == "png16":
        out = path_base.with_suffix(".png")
        Image.fromarray(np.round(norm * 65535).astype(np.uint16)).save(out)
    elif fmt == "png8":
        out = path_base.with_suffix(".png")
        Image.fromarray(np.round(norm * 255).astype(np.uint8)).save(out)
    else:
        out = path_base.with_suffix(".tga")
        Image.fromarray(np.round(norm * 255).astype(np.uint8)).save(out)
    return out, lo, hi


def write_obj(path: Path, result, W, H, mode):
    import numpy as np
    h = result["height"]
    with open(path, "w") as f:
        if mode == "flat":
            ys, xs = np.mgrid[0:H, 0:W]
            for y in range(H):
                f.write("".join(f"v {x} {H - y} {h[y, x]:.4f}\n" for x in range(W)))
            for y in range(H - 1):
                for x in range(W - 1):
                    a = y * W + x + 1
                    f.write(f"f {a} {a + W} {a + W + 1}\nf {a} {a + W + 1} {a + 1}\n")
            return
        nv = 0
        for ch in result["charts"]:
            yy, xx = ch["yy"], ch["xx"]
            V = ch["P"] + h[yy, xx][:, None] * ch["S"]
            y0, x0 = yy.min(), xx.min()
            vid = -np.ones((yy.max() - y0 + 2, xx.max() - x0 + 2), np.int64)
            vid[yy - y0, xx - x0] = np.arange(len(yy)) + nv + 1
            q = (vid[:-1, :-1] > 0) & (vid[1:, :-1] > 0) & (vid[:-1, 1:] > 0) & (vid[1:, 1:] > 0)
            a, b, c, d = vid[:-1, :-1][q], vid[:-1, 1:][q], vid[1:, 1:][q], vid[1:, :-1][q]
            F = np.concatenate([np.stack([a, b, c], 1), np.stack([a, c, d], 1)])
            fn = np.cross(V[F[:, 1] - nv - 1] - V[F[:, 0] - nv - 1], V[F[:, 2] - nv - 1] - V[F[:, 0] - nv - 1])
            flip = np.sum(fn * ch["S"][F[:, 0] - nv - 1], 1) < 0
            F[flip] = F[flip][:, [0, 2, 1]]
            f.write("".join(f"v {p[0]:.5f} {p[1]:.5f} {p[2]:.5f}\n" for p in V))
            f.write("".join(f"f {x} {y} {z}\n" for x, y, z in F))
            nv += len(V)

# --------------------------------------------------------------------------- planning


@dataclass
class Job:
    image: str
    mode: str                       # 'mesh' or 'flat'
    materials: list[str]
    mesh: str | None = None
    mesh_material: str | None = None
    unsmoothed: bool = False
    renderbump: str | None = None
    painted_height: str | None = None
    candidates: list[str] = field(default_factory=list)


def _uv_area(mesh) -> float:
    import numpy as np
    pos, uv, tris = mesh
    d1 = uv[tris[:, 1]] - uv[tris[:, 0]]
    d2 = uv[tris[:, 2]] - uv[tris[:, 0]]
    return float(np.abs(d1[:, 0] * d2[:, 1] - d1[:, 1] * d2[:, 0]).sum() / 2)


def plan(fs: AssetFS, materials: list[MaterialInfo], mesh_index, skipped: list):
    by_image: dict[str, list[MaterialInfo]] = {}
    for m in materials:
        if not m.normal_image or m.normal_image.startswith("_"):
            continue                    # no map, or an engine image such as _flat
        by_image.setdefault(m.normal_image.lower(), []).append(m)
    jobs = []
    for image, mats in sorted(by_image.items()):
        names = sorted({m.name for m in mats})
        rb = next((m.renderbump for m in mats if m.renderbump), None)
        model_side = image.startswith("models/") or rb is not None
        if not model_side:
            jobs.append(Job(image=image, mode="flat", materials=names,
                            painted_height=next((m.painted_height for m in mats if m.painted_height), None)))
            continue
        cands = []
        for m in mats:
            for path, mesh_mat in mesh_index.get(m.name.lower(), []):
                cands.append((path, mesh_mat, m))
        if not cands:
            if rb and "renderbumpflat" in rb.lower():
                jobs.append(Job(image=image, mode="flat", materials=names))
            else:
                skipped.append({"image": image, "materials": names, "reason": "no shipped model uses these materials"})
            continue
        # several models can share a map (variants, gibs): take the one covering most of it
        best, best_area = None, -1.0
        for path, mesh_mat, m in cands:
            try:
                mesh = load_mesh(fs, path, mesh_mat)
            except Exception:
                mesh = None
            if mesh is None:
                continue
            a = _uv_area(mesh)
            if a > best_area:
                best, best_area = (path, mesh_mat, m), a
        if best is None:
            skipped.append({"image": image, "materials": names, "reason": "no readable model uses these materials",
                            "candidates": sorted({c[0] for c in cands})})
            continue
        path, mesh_mat, m = best
        jobs.append(Job(image=image, mode="mesh", materials=names, mesh=path, mesh_material=mesh_mat,
                        unsmoothed=m.unsmoothed, renderbump=rb, painted_height=m.painted_height,
                        candidates=sorted({c[0] for c in cands})))
    return jobs

# --------------------------------------------------------------------------- run


_FS: AssetFS | None = None
_OPTS: dict = {}


def _init_worker(fs, opts):
    global _FS, _OPTS
    _FS, _OPTS = fs, opts


def run_job(job: Job) -> dict:
    out_dir = Path(_OPTS["out"])
    base = out_dir / (job.image + "_height")
    meta_path = base.with_suffix(".json")
    entry = {"image": job.image, "mode": job.mode, "materials": job.materials}
    if not _OPTS["force"] and meta_path.exists():
        try:
            old = json.loads(meta_path.read_text())
            if old.get("tool_version") == TOOL_VERSION and old.get("status") == "ok":
                return {**old, "resumed": True}
        except Exception:
            pass
    t0 = time.time()
    try:
        img, src = load_rgb(_FS, job.image)
        if img is None:
            return {**entry, "status": "skipped", "reason": "normal map image not found"}
        H, W = img.shape[:2]
        if job.mode == "mesh":
            mesh = load_mesh(_FS, job.mesh, job.mesh_material)
            result = reconstruct_mesh(*mesh, img, job.unsmoothed)
        else:
            result = reconstruct_flat(img)
        out_img, lo, hi = write_height(base, result["height"], result["mask"], _OPTS["format"])
        m = result["metrics"]
        span = hi - lo
        if job.mode == "mesh":
            uv_span = span / max(m["world_units_per_uv"], 1e-9)
        else:
            uv_span = span / W
        meta = {
            **entry, "status": "ok", "tool_version": TOOL_VERSION, "source_image": src, "size": [W, H],
            "output": out_img.relative_to(out_dir).as_posix(),
            "height_min": lo, "height_max": hi, "height_units": m["units"],
            "suggested": {"heightScale": round(min(uv_span, 0.25), 5), "heightReference": 1,
                          "note": "white is high; heightScale is the full range in texture repeats along s"},
            "mesh": job.mesh, "mesh_material": job.mesh_material,
            "tangents": ("unsmoothed" if job.unsmoothed else "smoothed") if job.mode == "mesh" else None,
            "renderbump": job.renderbump, "painted_height": job.painted_height,
            "metrics": m, "seconds": round(time.time() - t0, 2),
        }
        if _OPTS.get("obj"):
            write_obj(base.with_suffix(".obj"), result, W, H, job.mode)
        meta_path.write_text(json.dumps(meta, indent=1))
        return meta
    except NothingBaked as exc:
        return {**entry, "status": "skipped", "reason": str(exc)}
    except Exception as exc:
        return {**entry, "status": "error", "reason": f"{type(exc).__name__}: {exc}",
                "traceback": traceback.format_exc(limit=4)}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog="Example: reconstruct_heightmaps.py --game-path \"C:/Games/Quake 4\" --jobs 6")
    ap.add_argument("--game-path", type=Path, help="Quake 4 install; reads <game-dir>/*.pk4 in name order")
    ap.add_argument("--game-dir", action="append", help="game directories under --game-path (default q4base); repeat to stack q4xbase")
    ap.add_argument("--source", action="append", type=Path, default=[],
                    help="extra directory or .pk4, searched after --game-path; later sources win")
    ap.add_argument("--out", type=Path, default=Path(".tmp/heightmaps"), help="output directory (default .tmp/heightmaps)")
    ap.add_argument("--filter", action="append", default=[], help="fnmatch pattern on material name or image path")
    ap.add_argument("--mode", choices=["all", "mesh", "flat"], default="all")
    ap.add_argument("--limit", type=int, default=0, help="process at most N normal maps")
    ap.add_argument("--jobs", type=int, default=max(1, min(6, (os.cpu_count() or 2) // 3)))
    ap.add_argument("--format", choices=["png16", "png8", "tga"], default="png16")
    ap.add_argument("--obj", action="store_true", help="also write the rebuilt surface as .obj")
    ap.add_argument("--force", action="store_true", help="redo maps whose output is already current")
    ap.add_argument("--list", action="store_true", help="print the plan and stop")
    args = ap.parse_args(argv)

    sources = []
    if args.game_path:
        sources += game_sources(args.game_path, args.game_dir or ["q4base"])
    sources += args.source
    if not sources:
        ap.error("give --game-path and/or --source")
    t0 = time.time()
    fs = AssetFS(sources)
    materials = load_materials(fs)
    with_bump = [m for m in materials if m.normal_image]
    print(f"{len(fs.index)} files, {len(materials)} materials, {len(with_bump)} with a normal map", flush=True)
    if args.filter:
        pats = [p.lower() for p in args.filter]
        with_bump = [m for m in with_bump if any(fnmatch.fnmatch(m.name.lower(), p) or fnmatch.fnmatch(m.normal_image.lower(), p) for p in pats)]
    mesh_index = build_mesh_index(fs) if args.mode != "flat" else {}
    skipped: list = []
    jobs = plan(fs, with_bump, mesh_index, skipped)
    if args.mode != "all":
        jobs = [j for j in jobs if j.mode == args.mode]
    if args.limit:
        jobs = jobs[: args.limit]
    print(f"plan: {sum(j.mode == 'mesh' for j in jobs)} mesh, {sum(j.mode == 'flat' for j in jobs)} flat, "
          f"{len(skipped)} unplanned ({time.time() - t0:.0f}s)", flush=True)
    if args.list:
        for j in jobs:
            print(f"{j.mode:4} {j.image}" + (f"  <- {j.mesh}" if j.mesh else ""))
        for s in skipped:
            print(f"skip {s['image']}: {s['reason']}")
        return 0

    args.out.mkdir(parents=True, exist_ok=True)
    opts = {"out": str(args.out.resolve()), "format": args.format, "obj": args.obj, "force": args.force}
    results = []
    # mesh jobs are the slow ones: start them first
    order = sorted(jobs, key=lambda j: j.mode != "mesh")
    if args.jobs > 1 and len(order) > 1:
        import multiprocessing as mp
        with mp.get_context("spawn").Pool(args.jobs, initializer=_init_worker, initargs=(fs, opts), maxtasksperchild=8) as pool:
            for k, r in enumerate(pool.imap_unordered(run_job, order), 1):
                results.append(r)
                _progress(k, len(order), r)
    else:
        _init_worker(fs, opts)
        for k, j in enumerate(order, 1):
            r = run_job(j)
            results.append(r)
            _progress(k, len(order), r)
    status = {}
    for r in results:
        status[r["status"]] = status.get(r["status"], 0) + 1
    manifest = {"tool_version": TOOL_VERSION, "sources": fs.sources, "counts": status,
                "unplanned": skipped, "results": sorted(results, key=lambda r: r["image"]),
                "seconds": round(time.time() - t0, 1)}
    # a narrowed run must not replace the manifest of a full one
    partial = bool(args.filter or args.limit or args.mode != "all")
    manifest_path = args.out / ("manifest-partial.json" if partial else "manifest.json")
    manifest_path.write_text(json.dumps(manifest, indent=1))
    print(f"done in {time.time() - t0:.0f}s: {status}, {len(skipped)} unplanned; manifest {manifest_path}")
    return 0 if not status.get("error") else 1


def _progress(k, n, r):
    m = r.get("metrics", {}).get("selfcheck_deg", {})
    tail = f"self-check median {m['median']:.1f} deg" if m else r.get("reason", "")
    print(f"[{k}/{n}] {r['status']:7} {r.get('mode', ''):4} {r['image']}  {tail}", flush=True)


if __name__ == "__main__":
    sys.exit(main())
