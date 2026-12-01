# Height maps rebuilt from Raven's normal maps

`tools/assets/reconstruct_heightmaps.py` recovers the sculpted height behind
Quake 4's baked normal maps and writes one height image per normal map. The
result is a parallax height for a PBR material's `heightMap`
([parallax occlusion](parallax-occlusion.md)), a source for
ambient-occlusion and curvature bakes, or a way to re-bake normals for another
tangent convention or UV layout.

## Why it is possible

Raven baked most normal maps from high-poly sculpts that never shipped. Model
materials still carry the command that baked them, naming the lost source
(`renderbump -size 1024 1024 ... models/monsters/gladiator/glad_body_local.tga
models/monsters/gladiator/glad_shpads_hi.lwo`; 912 such lines name 562 sources,
none of them in the game data). World textures were baked flat with
`renderbumpflat`; those lines survive only commented out. A baked normal map is
the gradient of the sculpt's height over the surface it was baked onto, so the
height can be integrated back out of it, up to what the map recorded.

## How it works

**Mesh mode** (maps under `models/`, or with a `renderbump` line). The tool
finds the low-poly by material name in every md5mesh, LWO and ASE model, with
`.skin` remaps followed, and takes the model whose UVs cover most of the map.
It reads each format the way the engine does (`Model.cpp`, `Model_ase.cpp`):
LightWave's Y-up axes swapped and `t = 1 - v`, the first layer only, ASE faces
reordered and UV tiling, offset and angle applied. Each texel is decoded on
the frame `renderbump.cpp` baked against. The frame is the coefficients on the
interpolated, unnormalised tangent, bitangent and normal. For
`unsmoothedTangents` materials, which is most monsters and weapons, each
vertex's frame comes from its largest triangle (`R_BuildDominantTris`,
`DeriveUnsmoothedTangents`). The height is the offset along the smoothed
normal renderbump traced along, in world units. It is integrated by a masked
least-squares solve over the UV charts, with charts tied together at UV seams.
A chart is a UV island split by winding, so mirrored halves that share their
centre-line vertices stay apart.

Where charts share texels, renderbump kept the last triangle drawn. A chart at
the same texel scale as that owner, such as a mirrored half or a duplicate,
baked the same values and still contributes. A chart at another scale, where
different geometry reuses a region of the texture, did not bake those texels
and is left out of their equations. Averaging both had made reused regions
come out half as deep again.

Maps above 250,000 texels use conjugate gradients instead of a direct
factorisation, which needs several GB at that size.

**Flat mode** (world textures). The surface was a plane, so the height is the
least-squares integral of the map in texels, solved exactly: by FFT along an
axis the texture tiles on, and by DCT along one it does not. A tiling sculpt
cannot climb on average across one repeat, so a clear mean slope marks an axis
as open.

Both modes report a self-check. It rebuilds the surface from the recovered
height, takes its normals, and gives the angle to the decoded source map.

## Running it

```powershell
python tools/assets/reconstruct_heightmaps.py --game-path "E:/SteamLibrary/steamapps/common/Quake 4" --jobs 5
```

- `--game-path` reads `q4base/*.pk4` in name order; add `--game-dir q4base
  --game-dir q4xbase` to stack The Awakening. `--source` adds directories or
  `.pk4` files searched after it, later sources winning, like the engine. An
  extracted asset tree works as a single `--source`.
- `--filter` takes fnmatch patterns on material names or image paths;
  `--mode mesh|flat`, `--limit` and `--list` narrow or preview the plan.
- `--format png16` (default), `png8` or `tga`. `--obj` also writes the rebuilt
  surface.
- Runs resume: maps whose output is current are skipped unless `--force`.
- Needs numpy, scipy and Pillow. Images are read TGA first, then DDS (RXGB
  swizzle decoded).

Output goes to `.tmp/heightmaps/` by default, mirroring the image paths:
`models/monsters/gladiator/glad_body_local_height.png` (white is high, the full
range normalised) and a `.json` beside it. The sidecar records the height range
and its units, the source image, the model and material used, the tangent
frame, the self-check and integrability residual, and a suggested
`heightScale` (the range in texture repeats along `s`) with `heightReference
1`. `manifest.json` lists every map with its status, and the maps that could
not be planned and why. A run narrowed by `--filter`, `--limit` or `--mode`
writes `manifest-partial.json` instead, so it never replaces a full run's.

These images are derived from the game's proprietary assets. Keep them out of
the repository and distribute them only as the licence allows.

## Using a result as a parallax height

```
models/monsters/gladiator/glad_body_lo
{
    ...
    heightMap        models/monsters/gladiator/glad_body_local_height
    heightScale      0.05286
    heightReference  1
}
```

## Accuracy

Seven assets were checked independently. Each model's rebuilt surface was
re-baked to object-space normals in Blender Cycles, every UV chart against its
own piece, and compared with Raven's map on interior texels. The world textures
were compared through their re-derived normals.

| Asset | Median error | Within 10° | Tool self-check median |
| --- | --- | --- | --- |
| Grunt head (512², mirrored) | 6.2° | 70% | 6.3° |
| Gladiator body (1024², 19 charts) | 4.8° | 77% | 5.2° |
| Rocket launcher view model (1024², 41 charts) | 2.9° | 81% | 3.4° |
| `c_floor_1` tread plate | 2.2° | 81% | 2.1° |
| `c_ceiling_1` beams | 7.1° | 66% | 7.1° |
| `ba_wall1_1` vented panel | 1.3° | 82% | 1.3° |
| `ba_techtrim1_1` | 5.3° | 72% | 5.2° |

The self-check tracks the independent re-bake to within about half a degree,
so the batch uses it in place of a bake. Using smoothed frames instead of
Raven's `unsmoothedTangents` frame cost about 3.5° of median error on the grunt
head, and building one grid per texel instead of per chart lost every mirrored
half.

The full run over the stock Quake 4 and Awakening data (the extracted asset
tree, 4 workers) took 1 h 46 min:

| Result | Maps | Self-check median (typical map) | Typical share within 10° |
| --- | --- | --- | --- |
| Model maps rebuilt | 516 | 4.5° (worst tenth above 9.7°) | 75% |
| World textures rebuilt | 1,246 | 2.0° (worst tenth above 7.1°) | 85% |
| Skipped | 157 | | |
| Not planned | 183 | | |

Of the skips, 153 name an image the game does not ship, mostly
`textures/test/`; in the other 4 the model's UVs fall only on blank texels.
The 183 unplanned maps belong to models that never shipped.

## Limits

- The height holds no more detail than the normal map.
- Undercuts, and silhouette the low-poly lacks, are not recoverable.
- Sharp vertical walls are not integrable and come back as steep slopes; they
  account for most of the residual.
- An absolute offset is not recorded by a normal map: model heights are
  relative to the low-poly up to one constant per mesh, flat heights have zero
  mean.
- Re-baking a rebuilt height at a higher resolution adds no detail. A 4× bake
  of the grunt head, rocket launcher and gladiator body looked no better than
  a bicubic upscale of Raven's map, and worse at creases the rebuild cannot
  reproduce. Use it for heights, not for sharper normal maps.
- A map whose low-poly did not ship (dozens of `models/mapobjects/` and
  `models/test/` maps) is listed as unplanned.

## Tests

`tools/tests/heightmap_reconstruction.py` covers several cases:
- known height fields baked the way renderbump and renderbumpflat encode them,
  including periodic, open-axis and mirrored-chart layouts, and a texture
  region reused by a second mesh at another scale
- the LWO axis and UV conventions
- guide expansion and bump-program parsing
- ASE material naming

It skips without numpy, scipy and Pillow, so it is not part of the CI list.
