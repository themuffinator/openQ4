# Level-Load Cache Modernization

This document owns the implementation contract and promotion evidence for the
Milestone B loading/cache slice in the
[idTech 5-level modernization roadmap](archive/2026-10-18/idtech5-modernization-roadmap.md).
The implementation and local integration gate are complete, but final
committed-package runtime, platform, and performance evidence is **not
complete**. Nothing in this document should be read as a universal measured
speed-up or release-platform qualification: the measurements below are local
development evidence, and the explicitly open promotion gates still apply.

## Compatibility boundary

The installed Quake 4 and mod sources remain authoritative:

- Every replay source is resolved first through the normal VFS search order,
  addon and pure-PK4 rules. A learned manifest never authorizes a file.
- A ready preload may replace only the bytes behind an already authorized file
  handle, and only when generation, semantic type, normalized path,
  uncompressed size, loose-file timestamp, and containing-PK4 checksum still
  match exactly.
- The production worker stage reads complete source bytes and performs the
  `idFile_InZip` PK4 inflation reached by that read. It then validates supported
  RIFF/WAVE, Ogg, PNG, and JPEG framing and exact termination, walks the whole
  buffer for transport and SHA-256 integrity, and seals an immutable typed DTO.
  DDS and formats without a worker framing contract remain deliberately opaque.
- This worker decode is framing and integrity validation, not asset-specific
  model, world, collision, animation, declaration, image, or sound parsing. It
  does not resolve declarations, mutate live managers, or call renderer/audio
  APIs. Existing main-thread owners still perform those operations. If a
  result is absent, late, rejected, malformed, or cancelled, the owner
  continues with the ordinary VFS handle.
- Generated model, world, collision, and animation files are private derived
  data under `fs_savepath` and are always disposable. Their owners open them by
  OS path, outside VFS search, so pure mode's directory gate never sees them.
  The filesystem refuses them itself while a pure lock or `fs_restrict` holds
  (see [Pure servers](#pure-servers)).

This keeps source parsing as the correctness path and makes the entire feature
reversible without converting or modifying retail assets.

### Pure servers

openQ4's derived caches are never trusted on a pure server: an entry names its
source by public pak metadata, and nothing binds its payload to that source
([decision](mp-network-qualification.md#level-load-caches-on-pure-servers-9-november-2026)).
For the level-load caches that means:

- While a pure lock (the server's pak list) or `fs_restrict` holds,
  `idFileSystem::GeneratedCacheReadsEnabled` answers false for every kind and
  `OpenGeneratedCacheRead` returns nothing. The game's animation reader asks
  the same gate, as `GENERATED_CACHE_ANIMATION`, before it opens a file.
- Model, world and collision entries are not written under a pure lock. Their
  content key carries the lock, and nothing is read while it holds, so no
  session could read them back. The animation cache is keyed by its source
  alone, so the game still writes it from the pure paks.
- A resident decoded from a cache before the lock is derived again from its
  source at the next level load, which always follows the lock. The model
  manager purges every cache-sourced model in `BeginLevelLoad` (including
  MD5R models converted from one, and whatever reloadable flag the payload
  carried), `InitFromMap` reloads a cache-sourced world instead of retaining
  it, `LoadMap` frees cache-sourced collision models, and the game reloads
  cache-sourced animations in place before the map spawns anything. The lock
  is only taken when every pak the session has read from is in the server's
  list, so each source can be read again.
- Learned manifests stay readable. They only schedule reads: each entry is
  opened again through the pure search paths and must match its recorded
  identity before any of its bytes are used.

`pure_level_load_cache_contract.py` compiles the gates against doubles, runs
them through a truth table and pins every eviction link, with mutation
controls.

## Learned manifest identity

The first successful load learns the source files that were actually opened,
their semantic type and priority, first-use order, use count, options, and
source identity. Successful post-publication source opens continue to be
learned until the generation is closed, so demand-loaded media can be included
on the next visit. The canonical manifest merges duplicate observations and
orders replay deterministically by priority, first use, and stable identity.

A manifest is accepted only when every campaign key matches:

The current `.oqpm` manifest is format/producer version 2; earlier records are
not widened or guessed and therefore miss cleanly.

| Key | Exact input |
|---|---|
| Producer and format | Manifest producer version, format magic/version, end marker, canonical ordering, bounds, and SHA-256 integrity |
| Map | Normalized lowercase slash-separated map key, such as `maps/game/airdefense1` |
| Runtime role | Full 32-byte SHA-256 of exactly `singleplayer`, `multiplayer`, or `dedicated` |
| Entity selection | Full 32-byte SHA-256 of the active `si_entityFilter` value |
| Content/search state | `fs_game`, `fs_game_base`, the exact ordered active search list, and the active pure-PK4 checksum list |
| Load-affecting settings | SHA-256 of the versioned settings string listed below |

For each PK4 search entry, the content key includes its lowercase filename,
checksum, archive length, file count, addon-search flag, and search-order
position. Directory entries include the lowercase game directory and position;
absolute installation roots are intentionally excluded. Loose files are then
validated individually by normalized path, size, and timestamp. The manifest
intentionally does not hash every loose source byte; same-size,
timestamp-preserving edits can therefore evade this preload identity check.
Generated-cache owners that need stronger loose-source identity add a content
CRC/signature to their own key. PK4 members are validated by normalized path,
uncompressed size, and containing-PK4 checksum.

The learned-manifest settings contract is `level-load-settings-v2` followed, in
this exact order, by:

```text
com_binaryRead
r_renderer
r_actualRenderer
r_mergeModelSurfaces
r_slopVertex
r_slopTexCoord
r_slopNormal
r_useNewSkinning
r_useFastSkinning
r_forceConvertMD5R
r_convertMD5toMD5R
r_convertStaticToMD5R
r_convertProcToMD5R
r_pbrMaterials
image_downSize
image_downSizeLimit
image_downSizeSpecular
image_downSizeSpecularLimit
image_downSizeBump
image_downSizeBumpLimit
image_ignoreHighQuality
image_picmip
image_picmipFilter
image_picmipMinSize
image_usePrecompressedTextures
s_useCompression
sys_lang
```

Display-only settings are not part of this key. Generated-cache owners add
their own parser/settings signatures for representation-specific choices such
as surface merging, silhouette remapping, slop values, MD5R source/conversion
mode, deferred tangents, and collision source/geometry identity.

## Bounded replay pipeline

Replay is generation-scoped and follows this ownership sequence:

1. The main thread validates a matching manifest, applies entry/file/aggregate
   budgets, resolves each candidate through the ordinary VFS, and checks its
   current source identity before admitting it.
2. High-priority job-list items read independently opened handles in bounded
   chunks. For PK4 members, the handle inflates the member during this worker
   read. Jobs poll cooperative cancellation between chunks.
3. A complete read enters the worker framing/integrity stage. Supported
   container formats must consume their exact framed extent; every result must
   report the whole decoded byte count, match the independent read transport
   checksum, and produce nonzero SHA-256 integrity. Only then is a sealed,
   immutable DTO published with generation, type, normalized path,
   authoritative source identity, frame kind/count, payload extent, and shared
   backing bytes. Partial reads, malformed/trailing frames, allocation failures,
   cancellation, and identity mismatches never publish.
4. A later ordinary source open performs VFS and pure authorization again. If
   the exact immutable result is already ready, the filesystem closes the
   physical/PK4 handle and returns a read-only view carrying the authoritative
   name, full path, timestamp, and container checksum. It never waits for an
   unfinished item at this point.
5. The normal owner performs its format-specific parse/decode, validation,
   adoption, and renderer/audio upload work on its established main-owner path.
   Replay results remain alive through renderer, sound, declaration, BSE, and UI
   `EndLevelLoad` processing, then the session releases the generation.
6. Map failure, unload, filesystem restart, module reload, and shutdown cancel
   and join the generation before dependent state is released.

If the job service is disabled, deterministic, saturated, or unavailable, the
admitted bounded batch executes synchronously. Sources outside the budget and
all unsuccessful results continue through ordinary VFS reads.

Default replay budgets are:

| Control | Default | Allowed range | Meaning |
|---|---:|---:|---|
| `com_levelLoadPreloadMaxEntries` | `64` | 1-64 | Independently opened source files admitted per map generation; the hard cap prevents PK4 stream-handle exhaustion |
| `com_levelLoadPreloadMaxFileMB` | `128` | 1-512 MiB | Maximum uncompressed size of one source |
| `com_levelLoadPreloadMaxStagingMB` | `384` | 8-2048 MiB | Aggregate admitted staging memory |
| `com_levelLoadPreloadMaxDecodeMB` | `384` | 8-2048 MiB | Aggregate admitted immutable decoded-result residency |
| `com_levelLoadPreloadReadChunkKB` | `256` | 16-4096 KiB | Cancellation and read-accounting chunk; implementation additionally caps it at 4 MiB |
| `com_levelLoadPreloadDecodeChunkKB` | `256` | 16-4096 KiB | Cancellation and integrity-walk chunk; implementation additionally caps it at 4 MiB |

The framing stage does not transcode or duplicate the complete source buffer:
on success the DTO takes shared ownership of the staging allocation and that
allocation moves from staging accounting to decoded-result accounting. Normal
owner parsing can allocate its established live representation in addition to
the retained source buffer; those owner allocations are outside these two
pipeline budgets. The per-file and aggregate caps bound replay work, but they
are not a claim that total level-load memory is limited to 384 MiB.

The portable scheduler's independent list/job/dependency and queue caps remain
in force; see the [portable job-system contract](parallel-job-system.md).

Replay priority is learned and deterministically bounded at generation start.
There is no portal-visibility-driven live reprioritization, arbitrary background
asset streaming, or worker-side owner parsing/upload in this milestone.

## Generated-cache contract

Framework-owned `.oqgc` files use a versioned, bounded, little-endian envelope
with kind, parser version, authoritative source identity, content and settings
signatures, decoded length, payload SHA-256, whole-record integrity, end marker,
and trailing-data rejection. The runtime currently writes and accepts the
uncompressed envelope codec; the enum reservation for deflate is not a claim
that generated payload compression is enabled.

The framework opens and identifies the authoritative source before deriving or
opening a cache filename. An envelope or payload failure removes that exact
private file, records a miss/corruption when reporting is enabled, and lets the
owner parse the source. Writes use a unique staging file, flush it, then
atomically promote it over the final path.

Owners ask `idFileSystem::GeneratedCacheReadsEnabled( kind )` or
`GeneratedCacheWritesEnabled( kind )` (render API 23) before they decode or
encode a payload, and `OpenGeneratedCacheRead`/`WriteGeneratedCache` apply the
same gates before deriving the content key from the search paths. With
`com_levelLoadModernization 0`, the default, a render-model, render-world or
collision load therefore never builds a payload or a content key that would be
thrown away. Render models still record their level-load resource before the
read gate, so learned manifests are unchanged.

An uncompressed envelope costs two SHA-256 passes over its payload on each read
and write: the whole-record integrity hash and the payload digest, both computed
by `DecodeEnvelope`/`EncodeEnvelope`. The runtime does not call
`ValidateDecodedPayload` for the uncompressed codec, because that would hash the
copy of bytes `DecodeEnvelope` just verified; a compressed codec needs it after
decompression.

### Render models

The model cache supports the exact static, MD5, and MD5R owner payloads selected
by their loaders. Each decoder validates bounded counts, indices, strings,
finite numeric data, surfaces, geometry, joints/weights, and type-specific
state into a detached model, rejects trailing bytes, and swaps state only after
the complete payload is valid. Unsupported model states remain on their source
loader and are not silently flattened.

The codecs move arrays through single `idFile` calls: the static codec's
vertex, index, plane and topology arrays, and the MD5R codec's vertex lists,
index buffers, silhouette edges and joint matrices. The bulk readers keep the
per-element finite-float and index-range checks. The MD5R codec wrote the same
bytes one element at a time before, so its parser version did not change.

### Render worlds

The world cache covers the finalized classic `.proc` CPU representation:
inline static and shadow model payloads, per-area model identity and `procSky`
state, inter-area portal windings and fade/cull data, area BSP nodes, map name,
source timestamp, and map CRC. The reader applies strict per-field and aggregate
caps, finite-coordinate and graph/index/area validation, and builds all models,
portals, and nodes off to the side before publishing and running the normal
world finalization path.

Packed MD5RProc worlds can share buffers across models. The world writer refuses
that representation rather than losing the sharing contract. A selected
MD5RProc companion, or classic proc converted through `r_convertProcToMD5R`,
therefore uses the authoritative source path with no world-cache write.

Static and world payloads store each surface's id, and every static surface's
id is its index in its model. `ParseModel` and the back sides `FinishSurfaces`
adds number their surfaces the way the ASE, LWO and MA converters do, because
`idRenderModelStatic::GetSurfaceMask` sets `suppressSurfaceMask` bits by index
and the ambient pass tests them against the id. Shadow models have one surface,
id 0. Before world parser version 3 and static parser version `0x00010003`,
proc-model and back-side ids were uninitialised stack values, so two cold loads
of Air Defense 1 wrote world caches that differed in every surface id, five
static-model caches differed in one back-side id each, and a cached load did not
match a parsed one. The bumped versions make those payloads miss.
`level_load_cache.py` fails any `modelSurface_t` in `src/renderer` or `src/bse`
that starts uninitialised.

Both payloads also store each surface's silhouette edges. Before world parser
version 4 and static parser version `0x00010004`, the renderer kept at most
65,536 per surface and dropped the rest, so a cache written then holds an
incomplete edge list for any larger surface
([#181](https://github.com/themuffinator/openQ4/issues/181)). No stock map
surface or model reaches that limit, so stock payloads rebuild with the same
edges.

### Collision models

The collision payload stores pointer-free model vertices, edges, polygons,
brushes, BSP nodes, references, material names, source slots, and geometry CRC.
It bounds all counts and aggregate allocations, validates contents, finite
planes/bounds, indices, graph topology, reference coverage, proc-clip ordering,
and current material declarations, then constructs a detached model set. The
live collision table changes only after every staged model is adoptable.

Authored `.cmc`/`.cm` sources are preferred by the normal binary/text selection.
Map-derived collision caches retain the `.map` source identity and include the
exact `.proc` path, length, timestamp/container checksum, and loose-file CRC in
their owner settings. Any failure returns to the existing authored or
map/`.proc` build path.

### MD5 animations

SP and MP share the separate version-3 `.banim` contract owned by
`openQ4-game`. Its source identity follows the parser's exact selection: with
`com_binaryRead 1`, the compiled `<requested-name>c` source wins when present;
otherwise the requested `.md5anim` source is used. The record stores that
selected normalized path, length, timestamp, containing-PK4 checksum, and a
content CRC for loose sources. A PK4 member relies on its containing archive
checksum rather than rereading the member for an additional source CRC.

Before parsing any record field, the reader bounds the whole file and checks a
stored record length plus CRC-32 trailer. It then validates the selected source
identity, bounded frame/joint/component counts, frame-rate and duration
arithmetic, hierarchy and component ranges, finite floats, ordered bounds,
near-unit base-frame quaternions, end marker, and exact stream consumption into
private lists. Only then does it replace the live animation. Logical cache paths
are slash/lowercase normalized and reject rooted/drive, dot, empty, control,
unsafe, trailing-dot/space, and Windows device-name segments. Invalid files are
removed and the selected parser source is used. Writes use a `.tmp` file,
`Sync()`, and atomic promotion.

The writer applies the reader's checks before it queues anything, builds the
record and its trailer in memory byte for byte as the idFile writes did, and
opens the `.tmp` file on the load thread. A background thread writes, syncs
and closes it while the load goes on. At most 16 staging files are queued open,
because the C runtime limits open streams per process and a full queue made
the next PK4 open fail in openPR06, and at most 64 MiB of record data. The main
thread promotes each written file over its final name when it next queues or
reads a cache and at game shutdown, which first waits for the queue: promotion
clears the filesystem's directory cache, which the main thread reads. A cache
not yet promoted is a plain miss. Ported from openPR06 (#54), where it cut a
first visit's load time by 28%.

The v3 reader first holds the bounded on-disk record so it can verify the whole
record CRC before trusting lengths, then copies the verified record into a
read-only memory file for field parsing. Its 528 MiB record cap therefore makes
the temporary copy finite but potentially material; it is separate from the
framework preload staging/decode budgets.

## Private paths

All paths are below the active game directory under `fs_savepath` (normally
`<fs_savepath>/baseoq4/`):

| Data | Private path |
|---|---|
| Learned manifests | `generated/manifests/<sha256>.oqpm` |
| Render-model payloads | `generated/models/<sha256>.oqgc` |
| Render-world payloads | `generated/worlds/<sha256>.oqgc` |
| Collision-model payloads | `generated/collision/<sha256>.oqgc` |
| Animation payloads | `generated/animations/<normalized-source>.banim` |

The opaque names are derived from validated keys, not asset names. Do not ship
these files in PK4s or treat them as authored content.

## Controls and rollback

The experiment is now protected by a default-off archived master control. The
individual controls retain their prior values so an explicit opt-in needs only
one additional switch:

| Control | Default | Effect |
|---|---:|---|
| `com_levelLoadModernization` | `0` | Master admission gate for every framework and SP/MP animation cache/preload path |
| `com_levelLoadCache` | `1` | Enables learned manifests and generated model/world/collision cache reads |
| `com_levelLoadCacheWrite` | `1` | Enables atomic manifest and generated-cache writes |
| `com_levelLoadPreload` | `1` | Replays a matching manifest through the bounded read/framing pipeline |
| `com_levelLoadCacheReport` | `0` | Prints per-generation replay, read/decode, cancellation, memory, and generated-cache counters |

The six replay-budget controls are listed above. Animation cache reads and
writes additionally require `g_useGeneratedAnimCache 1` and
`g_writeGeneratedAnimCache 1` in both game modules. Scheduler behavior is
controlled by the startup settings documented in
[parallel-job-system.md](parallel-job-system.md).

This default was corrected on 2026-08-20 after stock MP evidence showed the
experimental path dominating a 32.3-second map load (16.5 seconds in game init
and 15.2 seconds in media finish), with repeated generated-cache publication.
The retained Milestone B cold/warm campaign proved boundedness and reuse, but
did not justify changing the player baseline: 69.3 seconds cold and 53.3 seconds
warm remained materially slower than the expected classic experience.

A controlled 2026-08-20 Vulkan `mp/q4dm9` pair used the same staged runtime,
retail base path, bordered 1280x720 mode, and isolated save roots. The new
default-off run completed the client map load in 9,449 ms (`gameInit=3,107`,
`mediaFinish=6,000`) with no generated-cache writes. Explicitly setting
`com_levelLoadModernization 1` took 21,935 ms (`gameInit=5,093`,
`mediaFinish=16,224`) and published 35 framework cache records on the client;
the paired server published 103. The opt-in cold path was therefore 132% slower
than the classic default in this case. Artifacts are retained under
`.tmp/regression-q4dm9-fixed/` and `.tmp/regression-q4dm9-cache-on/`.

The master rollback is immediate and takes precedence over older archived
individual settings:

- Keep `com_levelLoadModernization 0` for ordinary play and baseline or
  benchmark runs. No framework or animation cache is read or written.
- Set `com_levelLoadModernization 1` only for focused cache evaluation; the
  individual rollback choices below then apply.

- Set `com_levelLoadPreload 0` before loading a map to disable learned source
  preparation while retaining validated generated model/world/collision
  payloads.
- Set `com_levelLoadCacheWrite 0` to keep valid existing framework caches
  read-only and stop new framework derived data from being published.
- Set `com_levelLoadCache 0` before loading a map to use ordinary source paths
  for manifests and framework model/world/collision caches.
- Set both animation controls to `0` to force `.md5anim` source parsing without
  reading or writing `.banim` files.
- With openQ4 closed, delete any or all of the `generated/` subdirectories above
  for a clean rebuild. Never delete the original retail/mod source files.

## Search-path lookups

Two lookup shortcuts are independent of the experiment above and are on for
every load:

- A length or timestamp query (`ReadFile` with a null buffer) for a pk4 member
  is answered from the pak's central-directory index. The member is not
  opened, and the query is not recorded in the learned manifest, because no
  payload is read. The pak is still marked referenced and the asset log still
  records the path.
- Between `BeginLevelLoadCache` and the end of the load, every loose search
  directory on the way to a file is checked once, top-down from its search
  root, and a lookup under a directory known to be missing skips the `fopen`.
  `CreateOSPath`, which every engine directory creation goes through, forgets
  all negative answers, so generated files written during the load are found.
  A directory created by another program mid-load is seen from the next load.
  `fs_cacheLooseDirectories 0` restores the classic open in every directory;
  the memo is always off with `fs_caseSensitiveOS 1` (the non-Windows default),
  where case is resolved through directory listings.

`com_showLevelLoadTimes 1` prints `Loose search directories: N opens skipped,
M directory checks` at the end of each load. The measurements are in the
[Air Defense 1 evidence](airdefense1-optimization-evidence.md#2026-10-06-search-path-lookup-cost).

## Generated image source identity

The binary image cache (`generated/images/**/*.bimage` under the save path,
written by `idBinaryImage::WriteGeneratedFile`) keeps the identity of the
source it was derived from in its header (`sourceFileTime`). A load reuses the
entry only while the current source reports the same value. Every pk4 member's
`idFile::Timestamp()` is 0, so before 15 October 2026 a texture changed inside a
pak under the same name kept loading the old cached image until
`generated/images` was deleted. That covered every openQ4 pak0/pak1 texture update and any
mod pak.

The image pipeline now reads **content stamps** instead
(`FS_PakMemberContentStamp` and its helpers in `framework/FileSystem.h`):

- A loose file's content stamp is its modification time, as before.
- A pk4 member's content stamp folds its zip CRC-32 and uncompressed length,
  both from the pak's central directory, into a value below
  `FILE_NOT_FOUND_TIMESTAMP`. The pak index keeps each member's CRC, so the
  length-only probe (`ReadFileContentStamp` with a null buffer, about 1,700 per
  level load) still opens nothing, and `idFile_InZip::ContentStamp()` reports
  the same value after a full open.
- Image programs and cube maps combine their inputs with
  `FS_CombineContentStamps`. Loose-only inputs keep the newest time. Once a
  member is involved, the result hashes every part.
- A content stamp identifies a source; compare it only for equality. The two
  ordered checks map a member back to the 0 it always reported:
  `R_IsPreferredDDSStale` uses `FS_ContentStampOrderTime`, and `idImage::Reload`
  goes through `R_ImageSourceStampCurrent`, which reloads on any change to a
  member's stamp.

`idFile::Timestamp()` and `ReadFile`'s timestamp are unchanged (0 for pak
members). Declaration and model reloads, addon extraction and the md5r/proc
compiled-file checks order those values against loose times. The `.oqgc`
caches identify a pk4 source by its pak checksum, which already changes with
any member.

There is no format bump. A cache entry written before this change carries 0
for a pak source, misses once, and is rewritten. On Air Defense 1 that is 91
entries, about 1.5 s on the first load after the upgrade. Loads after that hit.
Warm Air Defense 1 loads on a quiet machine, against a build of the parent
commit (three alternating runs each): both made 1,831 source probes in 100 to
108 ms and 89 generated reads, with every pak image a hit and media finish at
930 to 960 ms. The old build, given a pak whose texture had changed, kept
showing the cached copy. The new build on the same save path missed on the
legacy `0` header and showed the new texture.
`generated_image_pak_content_stamp.py` pins the helpers (for 64-bit and 32-bit
`ID_TIME_T`), the two ordered checks and every place a source stamp enters the
image pipeline. `filesystem_length_probe_contract.py` checks that the probe
and a full open agree.

A content stamp is a staleness key, not an integrity check. It says which
source an entry claims to come from, and anyone can copy it into an entry with
edited pixels. That is why the image cache is never read on a pure server, and
why a client reloads its cached images when it takes a pure lock, instead of
restarting the engine
([decision](mp-network-qualification.md#generated-image-cache-on-pure-servers-9-november-2026)).
The level-load caches follow the same rule ([Pure servers](#pure-servers)).

## Evidence status

The implementation contract above is source-backed. Focused native format and
pipeline tests, Windows SP/MP and engine integration builds, workflow-contract
checks, static macOS/ARM64 policy checks, and the local Windows runtime campaigns
below pass within their stated scope. Those checks close the local
implementation gate, not the release gate. The openQ4 tree was not committed
when the evidence was captured; the companion content matches local commit
`c32a3858b30139ddb850c3cec4f1274cd93bb98c`, which was not yet published. The
staged development package is not a clean release candidate, and there has
been no Linux/macOS runtime qualification. Only the measurements explicitly
recorded below may be inferred.

### Current-build measurement and promotion decision (6 November 2026)

CORE-02 re-measured the experiment on the Windows x64 debugoptimized build of
this date: the dedicated server toured `mp/q4dm1` through `q4dm8` three times
from a fresh save path, so the first lap is cold and the others warm.

| Laps of eight loads (ms) | Lap 1 | Lap 2 | Lap 3 | Peak private MiB (laps) |
|---|---:|---:|---:|---|
| `com_levelLoadModernization 0` | 6,059 | 7,187 | 6,954 | 391 / 425 / 427 |
| `com_levelLoadModernization 1` | 8,507 | 7,677 | 7,940 | 392 / 432 / 432 |

Replay behaved as designed: every warm load matched its manifest and replayed
64 entries with no rejection, failure or cancellation, staging stayed below
1 MiB, and the generated tree held 60 MiB. It was still slower than the classic
path both cold (40%) and warm (7-14%). Corrupting the warm tree, by truncating
all 8 collision payloads, flipping bytes in all 7 world payloads and appending
bytes to 30 model payloads, gave one further clean lap: all 45 were counted
corrupt and rewritten from source, no `.tmp` file remained, and the server exited
normally. Map changes inside each tour are the disconnect/restart case: every
generation closed and the process shut down in 0.2-0.4 s.

Decision: the experiment is **not promoted**. `com_levelLoadModernization`
stays `0`, and it remains an opt-in evaluation tool. The investigation found a
loading cost elsewhere instead: dedicated servers read and discarded every
level image prefetch (see
[Air Defense 1 evidence](airdefense1-optimization-evidence.md)).

### Required run identity

Record these fields for every retained campaign:

| Field | Value |
|---|---|
| openQ4 commit | _Pending_: evidence was captured from the uncommitted final-development tree |
| `openQ4-game` commit | Local `c32a3858b30139ddb850c3cec4f1274cd93bb98c`; remote publication pending |
| Build/package identity and hashes | Windows x64 staged development package; client, dedicated, OpenGL/Vulkan modules, and SP/MP GameLibs built and staged successfully. Release-candidate hashes remain pending. |
| OS, architecture, compiler, and storage | Windows x64 production build with MSVC; native format/pipeline tests also pass strict Clang C++20. Storage-device identity was not retained. |
| Renderer/backend, SP/MP/dedicated role, and map sequence | Direct windowed OpenGL 1280x720 SP `game/storage1` campaigns; two dedicated `q4dm1` loads separated by disconnect; staged stock SP load/save/reload/demo and pure auto-joined MP server/client campaign. Vulkan was built, not runtime-qualified here. |
| Retail/mod PK4 and overlay identity | Stock campaign recorded 40 retail PK4s and zero loose retail files beneath the staged openQ4 overlays. Exact package/hash binding remains part of clean-candidate promotion. |
| Cache, preload, job, binary-read, conversion, and renderer settings | Cache/preload defaults for cold/warm/corruption runs; `jobs_enable 0` for synchronous fallback; framework cache/preload and animation reads/writes disabled for rollback. Remaining exact settings are retained in the logs/reports. |
| Log/report/artifact paths | `.tmp/milestone-b-final-evidence-v2/savepaths/sp/baseoq4/logs/`; `.tmp/milestone-b-dedicated-final/baseoq4/logs/milestone_b_dedicated.log`; `.tmp/milestone-b-stock-20260820-final4/` |

### Functional and failure evidence

| Gate | Required retained evidence | Status |
|---|---|---|
| Cold learn then exact warm replay | First load writes a canonical manifest; next identical load reports a manifest match and successful source acquisitions | **Local development pass:** cold learned 5,425 entries; exact warm matched, replayed/decoded 64 entries, and recorded 68 acquisitions with no decode failure/cancellation |
| Search/PK4/source invalidation | Ordered search, pure list, PK4 checksum, loose timestamp/size, map, mode, entity filter, and settings changes each prevent stale reuse | **Partial:** exact-match replay passed, and the second dedicated load correctly missed after the exact state was deliberately changed. A retained runtime matrix for every key remains pending. |
| Corruption fallback | Truncated, bit-flipped, oversized, wrong-kind/version, wrong-owner, and trailing-byte manifest/model/world/collision/animation cases are removed or ignored and load from source | **Local focused pass:** a corrupt world cache fell back and rewrote cleanly; a corrupt animation-v3 record was rejected and atomically rebuilt; focused malformed-input tests pass. Broader owner/runtime corruption coverage remains pending. |
| Transactional publication | Failed model/world/collision/animation payloads leave no partial live owner state | **Local focused pass:** the world and animation corruption runs reached clean map completion; the rebuilt animation matched its pre-corruption SHA-256 and left no `.tmp`. Model/collision runtime fault injection remains pending. |
| Job parity | Jobs threaded, deterministic, and disabled produce matching gameplay state and engine-rendered evidence | **Partial:** the jobs-disabled warm run completed the same map through `syncFallback=1` with 64 replayed/decoded entries, 68 acquisitions, 188 generated hits, and no failure. Final jobs-on/off engine-image parity from a clean candidate remains pending. |
| Cancellation and teardown | Repeated map changes, load failure, module/filesystem restart, and shutdown cancel/join without stale publication or leaked handles | **Partial:** native read/decode cancellation tests pass, and both dedicated generations closed and joined across disconnect. Broader runtime load-failure, module/filesystem-restart, and in-flight cancellation campaigns remain pending. |
| Role/backend coverage | Required SP, pure auto-joined MP, dedicated, OpenGL, and Vulkan campaigns complete from the final package | **Partial:** Windows OpenGL SP, pure auto-joined MP, and dedicated lifecycles passed functionally; Vulkan and all roles built. No Vulkan runtime or Linux/macOS runtime qualification is claimed. |
| Retail asset coverage | Representative loose and PK4 sources plus classic proc, MD5RProc fallback, model, collision, image, sound, GUI, decl, effect, and animation opens are exercised | **Local PK4 pass; broader matrix pending:** the staged stock campaign used 40 retail PK4s and zero loose retail files and completed its SP/MP functional artifacts. Explicit loose-source and full representation coverage remains pending. |

### Performance and resource evidence

The direct comparison used windowed OpenGL at 1280x720 on `game/storage1` with
the same stock retail-PK4 set. Milliseconds are engine-reported map-phase times;
process peaks are observed working-set peaks, not pipeline allocation totals.

| Measurement | Cold learn/write | Exact warm cache/replay | Artifact |
|---|---:|---:|---|
| Total map-load time | 69,285 ms | 53,299 ms (23.1% lower in this local comparison) | Local SP log root below |
| Render-world phase | 7,882 ms | 3,014 ms | Local SP log root below |
| Game initialization phase | 25,736 ms | 15,538 ms | Local SP log root below |
| Player-spawn phase | 1,395 ms | 636 ms | Local SP log root below |
| Cache join | 111 ms | 115 ms | Local SP log root below |
| Media finish | 34,034 ms | 33,857 ms | Local SP log root below |
| Settle | 126 ms | 130 ms | Local SP log root below |
| Process peak | 2,075,062,272 B | 2,147,344,384 B | Observed Windows process peak |
| Manifest/replay/acquisition | learned 5,425; match 0; replay 0 | match 1; replay 64; acquired 68 | `com_levelLoadCacheReport 1` |
| Read/inflate and framing/integrity | no replay | 77,318,587 B; decoded 64; failed 0; cancelled 0 | `com_levelLoadCacheReport 1` |
| Peak pipeline residency | no replay | staging 76,932,512 B; decoded 77,318,587 B (both below 384 MiB defaults) | `com_levelLoadCacheReport 1` |
| Generated-cache counters | hits 0; misses 188; writes 188; corrupt 0 | hits 188; misses 0; writes 0; corrupt 0 | `com_levelLoadCacheReport 1` |

The local SP artifacts are under
`.tmp/milestone-b-final-evidence-v2/savepaths/sp/baseoq4/logs/`.
These timings describe this one development machine and map. In particular, the
warm process peak was higher than the cold peak even though both pipeline peaks
were inside their configured bounds; the 23.1% total-time difference is not a
cross-platform or release-candidate guarantee.

### Focused fallback and rollback runs

| Run | Result | Observed process peak |
|---|---|---:|
| Jobs disabled | 55,183 ms total; manifest match 1, replay/decoded 64, acquired 68, generated hits 188, no read/decode failures, `syncFallback=1`, clean completion | 2,149,097,472 B |
| Corrupt world cache | 55,144 ms total; generated hits 187, miss 1, write 1, corrupt 1; source fallback/rewrite and clean map marker | 2,148,675,584 B |
| Corrupt animation v3 | The marine-idle `.banim` was opened, rejected, reparsed from source, and atomically rewritten. Its recorded SHA-256 (prefix `CE5F99E0`) exactly matched the backup, and no `.tmp` remained. | Not separately recorded |
| Full rollback | Framework cache/preload plus animation cache read/write disabled; join 0; no generated model/world/collision/animation reference; clean completion in 29,969 ms | 2,062,823,424 B |

The animation corruption record is
`.tmp/milestone-b-final-evidence-v2/savepaths/sp/baseoq4/logs/milestone_b_final_v2_anim_corrupt.log`.
The rollback time is recorded as a correctness result, not compared as a speed
claim, because the run intentionally changed cache/write behavior.

The resulting private `generated/` tree contained 987 files and 180,618,336 B:

| Kind | Files | Bytes |
|---|---:|---:|
| Animations | 707 | 12,859,371 |
| Collision | 1 | 25,914,726 |
| Images | 91 | 76,535,744 |
| Manifests | 1 | 923,296 |
| Models | 186 | 22,846,157 |
| Worlds | 1 | 41,539,042 |

### Generated-cache cost on Air Defense 1

Measured 2026-10-04 on a debug Windows build loading `game/airdefense1` with
`r_convertStaticToMD5R 1` (127 static models converted to MD5R, 69 MD5
models), OpenGL, hidden window, under cdb. Timers were temporary and are not
in the tree; phase times come from `com_showLevelLoadTimes 1`. Ranges span two
loads and other cells are one load on a shared, busy machine, so compare
components, not whole-load totals.

| Default `com_levelLoadModernization 0` | Before | After |
|---|---:|---:|
| Model payloads serialized and discarded | 133.7 ms (static 10.2, MD5 96.8, MD5R 26.7) | none |
| Content keys built for cache calls that could not run | 650 calls, 55.3 ms | none |
| `msec to load collision data` (collision payload no longer serialized) | 662 ms | 345 ms |

| `com_levelLoadModernization 1` | Before | After |
|---|---:|---:|
| Warm: cache hits / rejected payloads | 325 / 0 | 325 / 0 |
| Warm: envelope SHA-256 (integrity and payload digest) | 2,667-2,740 ms | 2,810 ms |
| Warm: payload re-validation (third SHA-256 pass) | 1,338-1,357 ms | none |
| Warm: reading the 82.6 MB of cache files | 1,095-1,191 ms | 1,177 ms |
| Warm: MD5R stream decode, 127 payloads, 6.2 MB | 29.8-32.1 ms | 16.7 ms |
| Warm: render-model precache phase | 3,123-3,151 ms | 2,904 ms |
| Cold: envelope encoding of 325 payloads | 4,133 ms | 3,087 ms |
| Cold: atomic staged writes with `Sync()` | 2,630 ms | 2,593 ms |
| Cold: MD5R payload serialization | 28.3 ms | 12.4 ms |

All 127 MD5R and 69 MD5 cache files the two builds wrote were byte-identical,
so existing caches stay valid. Alternating warm loads of two renderer builds
that differ only in the MD5R codec gave a median MD5R stream decode of 35.2 ms
per element and 17.7 ms in bulk, over three loads each. That decode was never
the slow part of a warm read: an earlier estimate of 1.8 s for those payloads
also counted the envelope. Reading the files is mostly loading-screen redraws, because
`AddToReadCount` updates the pacifier every MiB. On a warm load the remaining
cost is the two SHA-256 passes over every payload.

Five static-model files and the world file also differed between these runs.
The differences were uninitialised surface ids, which this change did not
touch: the back sides `FinishSurfaces` added, and every surface
`idRenderWorldLocal::ParseModel` parsed. World parser version 3 and static
parser version `0x00010003` number those ids (see Render worlds), so both
caches are now reproducible across cold loads.

### Dedicated-server development run

`.tmp/milestone-b-dedicated-final/baseoq4/logs/milestone_b_dedicated.log`
records exit code 0 after 20.6 seconds with a 720,044,032 B observed process
peak. The actual `game_mp` module was selected, and two complete `q4dm1` loads
separated by `disconnect` both reached ready state. Generations 1 and 2 closed
and joined; the first load recorded 93 generated misses/writes and the second a
generated hit. No renderer or OpenGL markers appeared. The second in-process
manifest deliberately missed under changed exact state, so this run is not
dedicated manifest-replay evidence.

### Staged stock compatibility campaign

The final-development staged campaign at
`.tmp/milestone-b-stock-20260820-final4/` completed all functional SP
load/save/reload/demo and pure MP server/client lifecycle checks with
`si_pure 1`, `net_serverAllowServerMod 0`, and `ui_autoJoin 1`. It retained the
expected artifacts and engine screenshots against 40 retail PK4s and zero loose
retail files. Local visual review found coherent SP world/save views, active
`q4dm1` MP HUD/player views, and no cache or rendering corruption.

The report's overall status is nevertheless **FAIL**, solely because sustained
MP CPU timing exceeded the unchanged fixed budget: server p95/p99 were
22.548/29.739 ms and client p95/p99 were 24.406/28.778 ms. GPU budgets passed,
as did SP CPU/GPU budgets. The harness now waits up to 120 seconds for the cold
server and samples the settled client for 10 seconds, without changing the
budget. The earlier `.tmp/milestone-b-stock-20260820-2/` campaign passed every
role and budget, but its hashes predate final fixes and it is historical only,
not final-package promotion evidence.

### Build and platform qualification

- Windows x64 client, dedicated, OpenGL, Vulkan, SP, and MP build/link/stage
  checks pass.
- Native manifest-format and pipeline suites pass with MSVC and strict Clang
  C++20; the broad no-build/no-runtime validation set passes 132/132.
- The provenance audit remains 595 Doom 3 and 37 Doom 3 BFG header-family files.
- Linux ARM64 and macOS source/static/policy checks pass only. WSL runtime was
  unavailable with `E_ACCESSDENIED`, Docker was unavailable, and no Apple
  hardware runtime was available; none of those platforms is runtime-qualified
  by this evidence.

Do not mark Milestone B release promotion complete until the source pair is
committed, the package and hashes are bound to those commits, the fixed MP CPU
budget passes (or is changed through a separately reviewed contract update),
and the required release-platform and broader cancellation/failure campaigns
are retained and reviewed. The roadmap's implemented/local-integration status
does not waive this evidence gate.

## CORE-09 and CORE-10 fast map parsing, PK4 reads and generated-cache v2 (10 December 2026)

CORE-09 and CORE-10 landed the Windows x64 I/O and cache-pipeline changes targeted by CORE-02's promotion findings:

- **Fast entity-only `.map` parse and streaming CRC (`CORE-09`, `8c12551ce`).**
  `idMapFile::Parse` (`src/idlib/MapFile.cpp`, `src/game/Game_local.cpp`) skips allocating transient `idMapBrush` and `idMapPatch` primitives when matching precompiled `.cm` and `.aas` files exist, streaming the identical geometry CRC directly from the lexer and falling back transparently to full primitive parsing whenever `.cm`/`.aas` are missing, stale, or edited. Across all 64 accessible retail maps, `verifyFastMapParse` passed with 100% CRC parity (`fullMs=50274`, `fastMs=750`, **67× faster**).
- **Lock-free memory-mapped PK4 reads (`CORE-09`, `8c12551ce`).**
  `src/framework/Unzip.cpp` and `src/framework/FileSystem.cpp` map read-only PK4 archives (`MapViewOfFile` on Windows, `mmap` on 64-bit POSIX) so concurrent job workers inflate archive members without `unzReOpen` handle-pool contention or per-handle 64 KiB read buffers. `zip64_container_contract.py` and `core09_fast_map_contract.py` pass under ASan+UBSan, and a 2-lap dedicated server stock map tour dropped wall time by **32.3%**.
- **Generated-cache v2 and single-pass DDS identity (`CORE-10`, `6c90db3c3`).**
  Replaced double SHA-256 passes on local disposable `.oqgc` envelopes with a single-pass hardware `CRC32C` v2 envelope (keeping pure-server integrity enforced by refusing generated-cache reads under pure locks), moved `.oqgc` writes onto a bounded async post-load writer eliminating cold per-file `Sync()` stalls, scaled `.oqpm` manifest preloads to 512 lazy worker-opened handles with zero-copy cache reads, and eliminated redundant double SHA-256 hashing over loaded DDS/image payloads via a single-pass worker-offloaded content identity path.
- **Verification, cold-load fixes and promotion decision (`9fb223253`, 10 December 2026).**
  - **CORE-09 closed (Windows x64, Linux x64, Linux ARM64, Android):** `verifyFastMapParse` passed across all 64 accessible Steam 1.4.2 retail maps with 100% CRC parity on Windows (`fullMs=50274`, `fastMs=750`, **67×**) and Linux x64 `mmap` (`fullMs=63299`, `fastMs=9851`, **6.4×**), plus an editor-rebuilt `dmap mp/core09_rebuilt` check (`fullMs=1005`, `fastMs=7`, **143×**; deleting `.cm` transparently fell back to full primitive parse + runtime collision with `0` errors). `zip64_container_contract.py` and `core09_fast_map_contract.py` pass under ASan+UBSan on both Windows and Linux, and Android logs `loaded .map file (entity-only fast)` on `game/hangar1`. **`zlib-ng` vs `libdeflate` verdict:** retail `q4base/*.pk4` holds 32,681 DEFLATED members (`2,700.1 -> 7,716.5 MiB`), yet with `zlib-ng 2.3.3` SIMD + lock-free `MapViewOfFile`/`mmap` + parallel prefetch, full `airdefense1` texture decode is already `357.9 ms` off the main thread (< 1% potential gain), so adding a second decompression dependency (`libdeflate`) is declined.
  - **CORE-10 cold-load fixes (`9fb223253`):** `FileSystem.cpp` (`CreateOSPath`) now invalidates only negative `looseDirectoryExists` entries that are prefixes of a newly created directory (cutting cold `com_levelLoadModernization 1` loose directory checks from `9,901` to `171`, **58× fewer**), and `Anim.cpp` (`idGeneratedAnimWriter`) gates per-`.banim` `stagedCache->Sync()` behind `com_levelLoadCacheSync` (default `0`) while raising `MAX_OPEN_FILES` from `16` to `32`, cutting cold SP VK `game/airdefense1` `12,206 -> 10,526 ms`.
  - **Cross-platform tour results & promotion decision:** `level_load_cache.py`, `pure_level_load_cache_contract.py`, `generated_animation_cache.py`, `renderer_image_content.py --mutations`, `renderer_image_recovery_*`, and `renderer_image_policy_restart.py` pass on Windows x64 and Linux x64; real corrupt `.oqgc` + `.banim` recovery (`5` corrupted files each) and `si_pure 1` refusal pass on Linux with `0` errors and `jobsShutdown PASS`. Across 24-load (3-lap × 8-map) dedicated tours, warm `com_levelLoadModernization 1` ran **-42.3%** faster on Windows (`12,968 -> 7,483 ms`, cold `+2.0%`), **-20.2%** faster on Linux (`30,035 -> 23,972 ms`, cold `+6.3%`), and **-59.3%** faster on Linux ARM64 `qemu-aarch64` (`5,408 -> 2,199 ms`); on quiet Windows SP VK `game/airdefense1`, warm mode cut `renderWorld` **-33.0%** and `collision` **-41.4%** (`-3.2%` total), while cold first-visit NTFS creation of ~1,018 loose `.banim` + `.oqgc` files still added **+38.2%** (`7,593 -> 10,526 ms`). **Recorded promotion decision:** keep `com_levelLoadModernization` default **`0` (opt-in)** so first-visit SP loads stay free of cold NTFS file-creation overhead, while recommending `com_levelLoadModernization 1` for repeat-rotation dedicated servers; revisit default promotion only if per-map cache storage is consolidated into a single container meeting the `≤ 5%` cold overhead bar.

## Source locations

- [Cache/manifest format](https://github.com/themuffinator/openQ4/blob/master/src/framework/LevelLoadCacheFormat.h)
- [Cache manager](https://github.com/themuffinator/openQ4/blob/master/src/framework/LevelLoadCacheManager.cpp)
- [Bounded read/framing pipeline](https://github.com/themuffinator/openQ4/blob/master/src/framework/LevelLoadPipeline.cpp)
- [Filesystem authorization/substitution](https://github.com/themuffinator/openQ4/blob/master/src/framework/FileSystem.cpp)
- [Session campaign key](https://github.com/themuffinator/openQ4/blob/master/src/framework/Session.cpp)
- [Render-model payloads](https://github.com/themuffinator/openQ4/blob/master/src/renderer/Model.cpp)
- [Render-world payload](https://github.com/themuffinator/openQ4/blob/master/src/renderer/RenderWorld_load.cpp)
- [Collision-model payload](https://github.com/themuffinator/openQ4/blob/master/src/cm/CollisionModel_files.cpp)
- [Player controls and cleanup](../user/level-load-cache.md)
- [Source provenance](source-provenance.md)
