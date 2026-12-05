# Content pack distribution

> **Status:** adopted 1 November 2026 as roadmap items PKG-01 to PKG-06 under
> [desktop platforms and packaging](roadmap.md#desktop-platforms-and-packaging). The
> roadmap holds their priorities and exit conditions; this page keeps the
> measurements, constraints and design behind them. Measurements are from main at
> `f62e521ea` and the published 0.12.0 to 0.13.2 packages. What was built on
> 6 November 2026, and the decisions taken then, are under
> [implementation status](#implementation-status-6-november-2026).

Every openQ4 release is a full download, and almost all of it is `baseoq4/pak1.pk4`, a
pack that changes in fewer than half of the releases. This page records the
measurements, the constraints in the current engine and packaging, and a strategy that
brings a typical update down from hundreds of megabytes to a few tens.

## The problem in numbers

The 0.13.2 Windows x64 zip is 721.8 MB. Read from its central directory:

| Member | Size in the zip | Share |
| --- | ---: | ---: |
| `baseoq4/pak1.pk4` | 636.6 MB | 88% |
| PDBs (client, dedicated, both game modules) | 49.5 MB | 7% |
| Executables, modules, docs and the rest | 29.9 MB | 4% |
| `baseoq4/pak0.pk4` | 5.8 MB | 1% |

The other platform packages are the same size (640 to 690 MB) because each carries
its own copy of the same pak1. The 0.13.2 packages were downloaded about 2,150 times,
roughly 1.4 TB in all.

On current main pak1 is 797.8 MB and pak0 13.4 MB, so the next full Windows package
will be about 890 MB. pak1 grew by 154 MB in 0.14 when 275 loadscreen tiles were
recaptured; the new tiles compress less well.

How often each pack's sources changed between published tags:

| Interval | pak0 files | pak1 files |
| --- | ---: | ---: |
| 0.6.5 to 0.6.7 | 7 | 0 |
| 0.6.7 to 0.6.8 | 5 | 404 (SP light grids, loadscreens) |
| 0.6.8 to 0.6.9 | 7 | 0 |
| 0.6.9 to 0.6.91, 0.6.92, 0.6.95 | 0 | 0 |
| 0.6.95 to 0.8.0 | 15 | 11 |
| 0.8.0 to 0.9.0 | 2 | 158 (SP light grids removed) |
| 0.9.0 to 0.10.0 | 81 | 0 |
| 0.10.0 to 0.11.0 | 7 | 264 (loadscreens) |
| 0.11.0 to 0.12.0 | 14 | 0 |
| 0.12.0 to 0.13.0 | 22 | 3 (`liquid_lab` map) |
| 0.13.0 to 0.13.1 | 0 | 0 |
| 0.13.1 to 0.13.2 | 9 | 0 |
| 0.13.2 to 0.14.000 (withdrawn) | 137 | 275 (loadscreens) |

pak1 changed in 6 of these 15 intervals; pak0 in 11. 0.13.0, 0.13.1 and 0.13.2 shipped
within seven days with a byte-identical pak1 (CRC `ac5db2ea`, 643,853,621 bytes, the
same in the x64 and arm64 Windows zips). A player who updated from 0.13.0 to 0.13.1
and then to 0.13.2 downloaded 1.4 GB for two updates whose changed files fit in about
80 MB each.

### What pak1 holds

| Content | Files | Packed |
| --- | ---: | ---: |
| Loadscreen tiles, `.tga` (70 sets of five tiles) | 350 | 455.4 MB |
| Loadscreen tiles, DXT1 `.dds` beside each `.tga` | 350 | 74.7 MB |
| Light-grid atlas `.tga` (`env/maps/...`) | 5,870 | 174.2 MB |
| `.lightgridpack` (49 MP maps, `airdefense2`) | 50 | 86.8 MB |
| `.lightgrid` metadata | 52 | 5.7 MB |
| `liquid_lab` map, two `convoy2b` script overrides | 5 | 0.2 MB |

Two of these rows are mostly duplicates:

- **Light-grid atlases.** 170.4 MB of the atlas TGAs belong to the 50 maps that also
  ship a `.lightgridpack`. A valid pack wins at load time and the loose files are
  documented as inspection and fallback material ([light grids](../user/light-grids.md)).
  Only `waste` (3.8 MB) has atlases and no pack.
- **Loadscreens.** Every tile is stored twice, as an uncompressed 32-bit TGA (4 MB raw;
  in a sample of six tiles the alpha byte was constant) and as a DXT1 DDS. The renderer
  prefers a DDS beside its source image when its staleness check allows
  (`R_ResolvePreferredDDSImageSource`, `src/renderer/Image_load.cpp`). Re-encoding the
  TGAs losslessly saves little: dropping the padding byte gave 6% and a horizontal
  prediction filter about 25% on the same sample.

## Constraints in the current tree

- **Digests are compiled in.** `generate_pak_header.py` writes `OPENQ4_PAK0_MD5` and
  `OPENQ4_PAK1_MD5`, and `ValidateOpenQ4Paks` (`src/framework/FileSystem.cpp`) refuses
  to start without both packs matching ([runtime pack verification](runtime-pack-verification.md)).
  The table has exactly two names, as does `IsOpenQ4PurePack`, which keeps both packs
  `PURE_ALWAYS` on pure servers. The dedicated server runs the same check, so a server
  package needs the 530 MB of loadscreens it never draws.
- **Packing is deterministic today.** `openq4_pak.py` sorts entries, stamps them
  1980-01-01 and deflates at level 9, and the identical 0.13.x pak1 shows it held across
  releases and Windows architectures. The Linux and macOS packages were not checked
  (their archives cannot be read by range). Deflate output depends on the zlib build
  behind the packing Python, so a runner-image or Python upgrade can change a pack's
  bytes with no source change. Each platform job also repacks the full 2.8 GB of loose
  pak1 sources.
- **Load order.** `FS_ComparePk4LoadOrder` loads numbered packs by number, and the
  later-loaded pack wins. Wider numerals load first, so `pak10.pk4` loads before
  `pak9.pk4` and loses to it. Every `*.pk4` in `baseoq4/` is mounted, so a retired pack
  left behind by an update is still read.
- **Packaging.** `package_nightly.py` copies `OPENQ4_PACK_NAMES` into every archive;
  the macOS app keeps both packs inside `Contents/Resources/baseoq4/`, so a signed
  bundle could not take a new pack without being replaced; `android_package.py`
  requires `pak0.pk4` and `pak1.pk4`. The Inno installer uses one solid LZMA2 stream
  over a single `[Files]` glob and has no `[InstallDelete]` section. The AppImage is
  built with `appimagetool` and no update information.
- **No updater.** The engine has no HTTP client (`ID_ENABLE_CURL` is 0 and there is no
  curl dependency). The legacy version check consumes the master server's reply but
  only ever opens the compile-time `PROJECT_RELEASES_URL`; network-supplied URLs are
  inert by design. Any update path must keep that rule: what to download, and the
  digest it must have, comes from the binary or a signed manifest, never from a
  datagram. (As measured on 1 November; the updater now exists, see
  [PKG-06](#implementation-16-november-2026).)

## Strategy

Six rules, roughly in order of payoff for effort.

1. **Separate packs by how often they change.** Code-coupled content (GUIs, GLSL,
   strings, configs, gameplay scripts) changes with nearly every release and is small;
   it stays in pak0 and ships with the binaries. Baked bulk content (light grids,
   loadscreens) changes when someone deliberately rebakes it; it moves to packs with
   their own lifetimes, split again by audience so one rebake does not invalidate the
   other.
2. **A content pack is immutable and identified by its digest.** Unchanged sources must
   produce the same bytes, and a release that does not touch a pack reuses the
   published file rather than rebuilding it. A player who already has that digest
   never downloads it again, by any channel.
3. **Build each content pack once and ship the same file everywhere.** One job builds
   or fetches it; every platform package, installer and update channel carries those
   exact bytes, and release verification proves it.
4. **Ship what the runtime reads.** Release packs drop fallback copies the engine never
   loads in a correct install; development trees and tools keep them.
5. **Small content fixes go in an overlay, not a rebuild.** Between rebakes, a few
   changed files ship as a small higher-numbered pack that overrides its base. Overlays
   fold into the base at the next deliberate content generation.
6. **Let delivery channels do the diffing.** Once the bytes are stable, zsync,
   installer hash checks and patching storefronts turn stability into small downloads
   with no engine work.

### Target layout

| Pack | Contents | Changes when | Size (est.) | Carried by |
| --- | --- | --- | ---: | --- |
| `pak0.pk4` | Today's core runtime plus the `liquid_lab` map and the two script overrides now in pak1 | Most releases | 14 MB | Every package and update archive |
| `pak1.pk4` | Light grids: `.lightgridpack`, `.lightgrid`, atlases only for maps without a pack | A light-grid rebake | 96 MB | Client packages; standalone content asset |
| `pak2.pk4` | Loadscreens | A levelshot recapture or format change | 75 to 530 MB (see below) | Client packages; standalone content asset |
| `pak3.pk4` to `pak9.pk4` | Overlays of pak1 or pak2 between generations | Content fixes | A few MB | Update archives |

Single-digit numbers keep the overlays above their bases in load order. pak1 and pak2
are presentation data only, so the dedicated server can treat them as optional. That
needs a pure-server rule as well as a validation rule: a client must keep using its
loadscreens and light grids on a server that does not carry them, so client-only packs
should stay out of the server's pure list instead of being `PURE_ALWAYS`.

The engine side is a generalisation of what exists: `generate_pak_header.py` emits a
table of `{name, digest, size, client-only}`, and `ValidateOpenQ4Paks`,
`IsOpenQ4PurePack`, the packager, the archive verifiers and Android packaging read
that table instead of two hard-coded names. The compiled-in digest stays; because an
unchanged pack keeps its digest, consecutive executables accept the same file.

### Loadscreen format decision

The single largest lever, and a quality decision rather than an engineering one:

- **DDS only:** pak2 is 75 MB and the TGAs are dropped (-455 MB). Needs proof that
  every path that shows a loadscreen, at every texture-quality setting and on GL,
  Vulkan and GLES, reads the DDS, and that DXT1 at 1024x1024 is acceptable on large and
  high-DPI displays.
- **Keep a lossless source, re-encoded:** about 25% off the TGAs (roughly 415 MB pak2).
  Little gain for the work.
- **Lossy high-quality source** (for example JPEG at high quality, if the image loader
  supports it on every renderer) beside or instead of the DDS: likely 100 to 150 MB.
  Needs the same reader audit and a visual comparison.

Whichever is chosen, recapturing at higher quality later is a pak2 generation of its
own, announced and shipped once, never folded silently into a code release.

## Expected effect

Estimates for the Windows x64 package; other platforms differ by a few megabytes.

| Download | Next release, unchanged policy | With the update archive | With split, trim and overlays |
| --- | ---: | ---: | ---: |
| First install | 890 MB | 840 MB (PDBs moved to a symbols asset) | 215 MB (DDS-only loadscreens) to 560 MB |
| Update, no content change (9 of the last 15) | 890 MB | 45 MB | 45 MB |
| Update with a content fix | 890 MB | 45 MB plus the whole 798 MB pak1 | 45 MB plus an overlay of a few MB |
| Update after a deliberate rebake | 890 MB | 45 MB plus pak1 | 45 MB plus only the rebaked pack |
| Dedicated server | 890 MB | 840 MB | about 45 MB |

## Work items

The strategy is tracked in the [roadmap](roadmap.md#desktop-platforms-and-packaging),
which states each item's scope and exit condition:

| Item | Priority | Rule it delivers |
| --- | --- | --- |
| PKG-01: update archives and content-pack status | P1 | 2, 3 (no engine change) |
| PKG-02: split pak1 by change rate and audience | P1 | 1, 2, 3 |
| PKG-03: ship only what the runtime reads | P1 | 4, and the loadscreen format decision |
| PKG-04: overlay packs | P2 | 5 |
| PKG-05: delta-aware channels | P2 | 6 |
| PKG-06: in-game updater and content storage | P3 decision | Keeps the "No updater" constraint's download rule |

## Implementation status, 6 November 2026

PKG-01 to PKG-05 are implemented on main. What remains needs a decision or a
published release; see the roadmap's PKG checkpoints.

### Pack layout (PKG-02, PKG-03)

`tools/build/content_packs.json` lists the packs; Meson, the generated engine
table (`openq4_paks_generated.h`), the packagers, the installer, the archive
verifiers and Android packaging all read it.

| Pack | Contents | Audience | Built size |
| --- | --- | --- | ---: |
| `pak0.pk4` | Core runtime, the `liquid_lab` map, the `convoy2b`/`storage1` script overrides | Clients and servers | 13.7 MB |
| `pak1.pk4` | 51 `.lightgridpack` files and their `.lightgrid` metadata | Clients | 96.4 MB (was 267.5 MB with atlases) |
| `pak2.pk4` | Loadscreens, TGA and DXT1 DDS | Clients | 530.2 MB (format kept; see below) |
| `pak3.pk4` | openQ4's Awakening content (since 28 November 2026; see below) | Clients | 5.3 MB |
| `zpak_english_awakening.pk4` | The Awakening in English: openQ4's Awakening voices (since 29 November 2026; see below) | Clients | 38.5 MB |

- **Cross-platform bytes.** With `core.autocrlf true`, a Windows checkout packed
  CRLF text into pak0 and pak1 while Linux packed LF, so the packs could never
  match across platforms. Pack sources are now `-text` in `.gitattributes`.
  pak0 built under WSL (Python 3.12, zlib 1.3) and on Windows (Python 3.11,
  zlib 1.2.13) from the same checkout is byte-identical
  (`09916921da985c711968ddcbd7b2f838`). Releases do not rely on that: the
  `content_packs` job builds each pack once and every platform build compiles
  against those files (`-Dprebuilt_content_packs`), which are copied only after
  their SHA-256 and source digest match.
- **Reuse.** `content_packs.py` digests pack sources by git blob id, in a working
  tree or at any revision. `content_pack_release.py build` reuses the previous
  release's published pack when the digest is unchanged, and records each
  pack's MD5, SHA-256, source digest and first release in `content-packs.json`.
- **Servers and pure play.** A dedicated server treats client-only packs as
  optional; `content_pack_split_smoke.py` hosts `mp/q4dm1` on a server with only
  pak0 and joins it with a full client, which keeps pak1 and pak2 off the pure
  list (`PURE_NEVER`), lists its loadscreens and lights the map from its packed
  light grid.
- **Retired packs.** The engine skips any `pak0`-`pak9.pk4` in `baseoq4` that its
  table does not list and names it; the installer deletes them.
- **Light grids.** A renderer without S3TC decodes a pack's DXT1 atlases on the
  CPU, so no renderer falls back to the loose TGAs. `lightgrid_pack_load_test.py`
  accepts all 51 packs, with every area resident, on OpenGL, OpenGL with
  `r_lightGridSoftwareDecode 1` and Vulkan, the community map pack included.
  `waste` was re-baked with the shipped settings (3 bounces); its version-4 loose
  grid had irradiance atlases only and lit nothing visible (a capture with it
  matched one with `r_useLightGrid 0`). `core2.lightgrid` had no atlases at all
  and is no longer packed.

### The Awakening in English, 29 November 2026

**Decided by the maintainer:** openQ4's Awakening voices follow retail Quake 4's
packaging for voice. Retail's `zpak_english.pk4` carries the English recordings
under `sound/vo_english/`, while the sound declarations in the base packs name
`sound/vo/...`; the engine finds a voice sample from the player's language, then
English (`SoundSample_AppendLocalizedVOVariants`). openQ4 now does the same in
its own language pack, `zpak_english_awakening.pk4`, "The Awakening in English"
(`#str_231712`, in all twelve languages).

- **What it holds (995 files):** every re-voiced character's Ogg Vorbis takes,
  under `sound/vo_english/awakening/<character>/`, and their lip sync
  (`lipsync/openq4_<character>.lipsync`), which is English: captions and English
  mouth shapes.
- **What stays in pak3:** the sound declarations (`sound/openq4_<character>.sndshd`),
  which are language-neutral and name `sound/vo/awakening/<character>/<line>.ogg`,
  and the Valkaryne's wordless creature sounds (`sound/openq4/valkaryne/`). A
  language pack for another language would carry only takes and lip sync.
- **The name.** `zpak_<language>_<name>.pk4`, retail's form: the engine reads it
  as an English pack, `zpak_` loads after every `pak`, and it cannot be mistaken
  for retail's own `q4base/zpak_english.pk4` in name-keyed checks. The pack
  tools accept it (`CONTENT_PACK_NAME_PATTERN`: `pak0`-`pak9` or
  `zpak_<language>_<name>`), as do the update manifest, the release asset check,
  Android packaging and the release workflow; Android's `PackageStorage` now
  requires it, and pak3, which it had been missing since 28 November.
- **The update manifest lists it apart.** 0.15.0's updater refuses the whole
  `openq4-update.json` over any name in `packs` but `pak0`-`pak9`, and every
  release's manifest is the one 0.15.0 reads. So `tools/build/update_manifest.py`
  puts language packs under `language_packs`, which 0.15.0 ignores and the
  updater reads from 0.16.0 on, and refuses a bulk language pack (0.15.0 would
  never fetch it). `tools/tests/update_manifest_tool.py` checks the generated
  manifest against 0.15.0's rule.
- **Client-only, not bulk:** like pak3 it changes with the code that reads it, so
  it rides in every update archive. A dedicated server does not need it.
- **Sizes.** pak3 drops from 43.4 to 5.3 MB; the language pack is 38.5 MB.

### The Awakening's pack, 28 November 2026

**Decided by the maintainer:** everything openQ4 adds for The Awakening
moves out of pak0 into `pak3.pk4`, which ships in both the update and the full
archives. It is a client-only pack and not bulk: like pak0 it changes with the
code that reads it, so it rides in every update archive. The Awakening's
thirteen loadscreen sets stay in pak2, which players download once, by the same
decision.

- **What moved (280 files):** the re-voiced characters' Ogg Vorbis takes,
  declarations and lip-sync (`sound/vo_openq4/`, `sound/openq4/valkaryne/`,
  `openq4_valkaryne`/`openq4_darnell`), the m01 dropship and feedback media, the
  chaingun turret's skin, effects and definitions, the freeze gun's material,
  `scripts/openq4/awakening/`, the legacy vehicle HUDs and their saved
  revisions, and every retained Awakening document: the `*_awakening.rui`
  menus and HUDs and the space cannon, MCC cannon, chaingun turret, speeder and
  GEV HUDs. Game paths are unchanged; only the pack that carries them is new.
- **What stays in pak0:** the string tables, which hold every language's text
  for both campaigns, and the shared interface atlas.
- **Sizes.** pak0 drops from 24.0 to 12.3 MB; pak3 is 11.7 MB.
- **Generators write there.** The retained-UI, HUD, weapon-wheel, legacy-HUD,
  nameplate, turret-skin and voice tools emit their Awakening files into
  `content/baseoq4/pak3/`.
- **Overlays** now start at `pak4.pk4`: `next_free_overlay_name` skips pak3.
- **Without pak3** a client stops with the localized report (`#str_231711`,
  "The Awakening content"), as for pak1 and pak2; a dedicated server treats it
  as optional and never lists it as pure.

### Loadscreen format decision (PKG-03)

**Decided 6 November 2026 by the maintainer: keep TGA beside DXT1 DDS.**
pak2 stays 530 MB; it is generation-pinned, so a player downloads it once and
update archives skip it.

The evidence behind the choice (`tools/tests/loadscreen_format_audit.py`,
`airdefense1` on OpenGL and Vulkan, each also with `image_downSize 1`,
`image_downSizeLimit 256` and `image_picmip 2`):

- GUI materials already sample the DXT1 DDS today: the renderer prefers a DDS
  beside its TGA, and the image list shows the levelshot as `DXT1`. Only the
  expanded background a wide window gets, composed on the CPU from the tiles,
  reads the TGAs. Every profile showed both paths, from the packs alone.
- A DDS-only pak2 (74.7 MB) would compose that background from decoded DXT1:
  35 to 39 dB PSNR against the TGA on three sampled sets, with block artefacts
  visible in dark gradients and glows at 2x zoom.
- It would also need an engine change first. The retail paks ship TGAs under
  69 of the 70 openQ4 loadscreen names (`pak001.pk4`, `pak019.pk4` and others),
  and the compositor resolves `.tga` before `.dds` across every search path, so
  without the openQ4 TGA it would compose the old retail image instead of
  openQ4's recapture. The audit's DDS-only run did read `e3_load.tga` from the
  retail paks.

OpenGL ES was not exercised here; the kept format changes nothing for it.

### Update archives and status (PKG-01)

- Windows and Linux packages gain a rootless `-update` archive without the bulk
  packs; Windows PDBs move to `-symbols.zip`. Local Windows x64 candidates:

  | Candidate | Full | Update | Symbols |
  | --- | ---: | ---: | ---: |
  | A (old pak1 with atlases) | 841.8 MB | 54.0 MB | 88.3 MB |
  | C (trimmed pak1, overlay demo) | 672.3 MB | 54.2 MB | 88.3 MB |

- `verify-update` proved B's 394 files from A plus B's update archive, and C's
  395 files from A plus C's update archive plus the changed standalone
  `pak1.pk4`; pak2 is byte-identical in A and C (CRC `6a8e9cc2`).
  `verify-identity` proved five archives carry the manifest's pack bytes.
- A patch release refuses a changed bulk pack (`--forbid-bulk-changes`).
- Missing or mismatched client-only packs are reported in the player's
  language after the string tables load; `content_pack_status_smoke.py` checks
  German and French reports, the English core-pack report and a leftover
  `pak7.pk4`.

### Overlays (PKG-04)

pak1 records content generation 1 (`3677866d6`). pak2 started generation 2 at
`5ead3e6dd` (17 November 2026), when The Awakening's thirteen campaign
levelshot sets added 143 files (307 MB), far over the overlay budget; its
generation 1 was `849a65032`. In a
demonstration on the real tree, one loadscreen (`generic.tga`) was edited:
`overlay-plan --apply` declared `pak3.pk4`, the build rebuilt pak2 from the
generation's blobs with its published MD5 (`4494b435…`) and packed the fix
alone into a 153 KB `pak3.pk4`; the client verified pak3 at startup and read
`generic.tga` from it (`fs_debug 1`). The edit was then reverted and
`overlay-plan --apply` removed the overlay.

### Channels (PKG-05)

- The Windows installer leaves pak1 and pak2 out and, per pack, keeps a current
  copy, uses one saved beside `setup.exe`, or downloads it from
  `https://github.com/<repo>/releases/download/<tag>/<pack>` with the SHA-256
  compiled in (Inno Setup verifies it). It is compiled only in the release
  workflow; no local Inno Setup run has exercised the download path yet.
- AppImages embed `gh-releases-zsync|<owner>|<repo>|latest|openq4-*-<arch>.AppImage.zsync`
  and publish the `.zsync`; the packager checks the embedded string and that the
  `.zsync` describes the image.
- Measured update traffic per channel needs a published release built this way;
  the maintainer chose to measure it on the next real release (6 November
  2026). The optional itch.io channel was declined.

## In-game updater and content storage (PKG-06)

> **Decided 6 November 2026 by the maintainer: plan an in-game updater;
> implemented 16 November 2026** (see [implementation](#implementation-16-november-2026)).
> It was built under the constraints below.
> The recommendation put to the maintainer was to defer it, since the update
> archives, the installer's selective pack download and the AppImage's zsync
> information already reduce a typical update to the binaries and any changed
> pack without an HTTPS client in the engine.

The updater must meet these constraints:

| Question | Constraint |
| --- | --- |
| What may be downloaded | Only files named by a release manifest signed with a key whose public half is compiled into the executable, from the compiled release URL. Nothing from a master-server or game-server reply chooses a URL or a digest; the current version check stays a link to `PROJECT_RELEASES_URL`. |
| HTTPS client | The engine has none (`ID_ENABLE_CURL` is 0). Use the platform's (WinHTTP, NSURLSession, libcurl from the system on Linux) behind one small interface, rather than vendoring a TLS stack, and review it as security-sensitive code. |
| Replacing files | Windows cannot replace a running executable or loaded DLL: stage the update beside the install and swap it from a helper process after the game exits, keeping the old files until the new ones verify. Packs are replaced by rename after their SHA-256 matches. |
| Elevation | The installer defaults to a per-user install (`PrivilegesRequired=lowest`), which needs none. A system-wide install under Program Files would need an elevated helper; leave those to the installer instead. |
| macOS | The packs live inside the signed app, so any change replaces the bundle. Sparkle with binary deltas is the native route once Developer ID signing and notarization are routine; moving the packs out of the bundle would break the self-contained app and need a first-run download. |
| Android | The APK carries every pack and updates as a whole through whatever store or sideload delivers it; Play Asset Delivery applies only to Play distribution, which openQ4 does not use. |

### Implementation, 16 November 2026

Built for issue #227, whose report showed the old check could never find an
openQ4 release: it asked id Software's UDP master server and read two seconds
of silence as "up to date". Every constraint above holds; how each is met:

| Constraint | How it is met |
| --- | --- |
| What may be downloaded | Each release publishes `openq4-update.json` (schema 1: version, tag, each platform's update archive with size and SHA-256, and the content packs: `packs` for `pak0`-`pak9`, `language_packs` for `zpak_*`) and `openq4-update.json.sig`, an Ed25519 signature over its exact bytes. The game fetches the manifest from `PROJECT_REPO/releases/latest/download/` and the signature from the manifest's own tag, so a release published between the two requests cannot pair mismatched files. The public key is compiled from `src/updater/UpdateSigningKey.h`; verification is `idCrypto::Ed25519Verify` (`src/idlib/Ed25519.cpp`, TweetNaCl arithmetic, verify only, rejects non-canonical `S`). Download URLs are the compiled repository, the manifest's tag and an asset name matching `[A-Za-z0-9][A-Za-z0-9._+-]*` with no `..`; every downloaded byte is hashed as it arrives and compared with the signed SHA-256. The master-server query is gone; a stray legacy reply is still read and ignored. |
| HTTPS client | `src/sys/sys_update.h`: WinHTTP on Windows (`win_update.cpp`); on Linux and macOS the system libcurl, opened with `dlopen` on first use (`posix_update.cpp`), so nothing new is linked or shipped and a system without libcurl just cannot check. GET only, HTTPS only including redirects, TLS 1.2 or later, certificate and host checks on, a size cap per request. Client builds only; the dedicated server has none of it. |
| Replacing files | The game stages the release in `<install>/.update/stage/`, writes `.update/plan.txt` last (a plan without its `end` line is never applied), starts a copy of the new release's `openQ4-updater_<arch>` from `.update/` and quits. The helper (`src/updater/UpdateHelper.cpp`; no network, no engine code) waits for the game's process, moves each replaced file to `.update/backup/` before its new copy moves in, undoes every step in reverse if one fails, retries moves an antivirus scanner holds, writes `.update/result.txt` and starts the game with its original arguments and working directory. The game reports the result in the player's language and removes `.update/`. Bulk packs are downloaded only when the release's MD5 differs from the one this build was made with or the file is missing; numbered packs the release no longer lists are retired. |
| Elevation | None. Before offering to install, the game writes a probe file in `.update/`; a folder it cannot write to gets the release page instead. |
| macOS, Android, AppImage, Flatpak, Snap | `Sys_UpdateManagedBy` names the packaging that owns the files, and the game offers the release page. The macOS and Android packages carry no helper. |
| Development builds | Only a `version_track=stable`, non-dirty build installs in place, so a `.install/` tree is never replaced by a release. Other builds report whether a newer release exists, and never check at startup. |

Player flow: release builds check once when the title screen is first idle
(`com_updateCheck`, default 1) and say nothing unless a newer release exists;
declining that prompt sets `com_updateSkipVersion` so the startup check stays
quiet about that version. The **Updates** button and the `updateCheck`
command always answer, including "up to date" and "could not check".
Downloads run on a worker behind the stock download progress box, whose
Cancel stops them and leaves the install untouched. Messages are
`#str_232501` to `#str_232512` in all twelve languages.

Release side: `tools/build/update_manifest.py build` writes the manifest
from the verified release artifacts and refuses a published bulk pack whose
bytes differ from `content-packs.json`. `sign` runs only when the
`OPENQ4_UPDATE_SIGNING_KEY` secret is set, and first checks that the key's
public half is the one compiled into the release; without the secret the
manifest ships unsigned, and games report the release and open its page
instead of installing. `keygen` creates a key outside the repository and
writes its public half to `UpdateSigningKey.h`.

Tests: `openq4-update-core` (native: versions, manifest validation and
signature, names, plan and result files, streaming SHA-256, zip extraction
into a non-ASCII path, traversal, absolute, reserved and damaged members),
`openq4-updater-helper-apply` (`updater_helper_apply.py`: complete swap,
rollback leaving the install byte-identical, unfinished and foreign plans,
relaunch), `update_manifest_tool.py` (build, keygen, sign, verify and their
refusals) and `openq4_pure_pack.py` (the master-server query stays gone).

**Bulk sources: no change with this decision.** `content/baseoq4/pak1` (1.4 GB of loose
sources, of which the packs ship about a tenth) and `pak2` (1.5 GB) live in the
repository, whose packed history is 1.6 GiB. Content generations (PKG-04) mean
a release only rebuilds a bulk pack when its generation changes, and reuses the
published bytes otherwise, so the sources are needed to rebake, not to release.
Moving them to Git LFS would put clones and CI behind LFS bandwidth quotas;
moving them to digest-pinned release artifacts would add a fetch step to every
rebake. Revisit if clone size becomes a contributor problem.
