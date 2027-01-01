# File formats — reverse-engineering notes

Clean-room notes: everything here comes from observing the files in
`game/` (hex dumps, sizes, layouts) and is phrased semantically.
Internal structures are **hypotheses** until a parser or the original
binary's observable behaviour confirms them. When a format chunk is
understood, update this file in the same commit (see `AGENTS.md`).

Method: `xxd`/`strings`-level inspection first; Ghidra on
`game/speed.exe` (7,253,204 bytes, PE32) only for format/behaviour
questions (which reader consumes which container, offsets, codec).

## 1. Installer ISO (confirmed)

- ISO9660 with a **Joliet** supplementary descriptor (`%/@` escape
  sequence, sector 17). PVD and Joliet trees carry identical names here;
  Joliet preserves case/diacritics (`Support/sv/läsmig.txt`).
  `bsdtar` lists 0 entries on this disc — hence the hand-written
  parser in `tools/extract_iso.py`.
- Volume label `NFSMW`, premastered with GEAR.
- Disc root payload lives in two numbered archives, each a
  **standalone ZIP64** (verified: central directories parse, byte
  counts match after unpacking):

  | File | Entries | Uncompressed |
  |---|---|---|
  | `0compressed.zip` | 300 | 2,903,301,792 |
  | `1compressed.zip` | 1,110 | 63,178,563 |

  Zip entry paths use `\` separators (`SOUND\PFDATA\MW_Music.mus`).
- Loose root files are the installer's own: `AutoRun.exe`,
  `shell_inst.exe`, `safemode_inst.exe`, `server.dll`/`server.cfg`
  (LAN lobby server), `eauninstall.exe`, `DIAG.EXE`, `DirectX/*.cab`
  redist, `Support/…` manuals. `common_filelist.txt` enumerates the
  root files an install copies; `bin.dat` holds one 128-hex-digit
  token (installer bookkeeping — not needed by the engine).
- `00000000.256` is a BMP (autorun background). `00000001.TMP`
  (20,482,048 B) and `00000002.TMP` (317,440 B, zero-filled head)
  sit next to the payload zips; purpose unknown, likely installer
  scratch/licence data. Not part of `game/` payload.
- `game/speed.exe` on the disc root is the shipped game executable —
  the RE reference binary (gitignored, never committed).

## 2. Installed payload layout (confirmed census)

Full file list with SHA-256: `docs/ASSET_INVENTORY.md`.
1,413 payload files, 2,974,115,949 bytes.

| Tree | Files | Size | Contents (observed names) |
|---|---|---|---|
| `SOUND/` | 530 | 950 MB | `PFDATA/MW_Music.mus`, `SPEECH/copspeech.big`, `STREAMS/NISAudio.big`, `ENGINE/*.abk`, `*.gin` |
| `MOVIES/` | 37 | 844 MB | `*.vp6` story/attract movies |
| `TRACKS/` | 273 | 622 MB | `STREAML2RA.BUN`, `L2RA.BUN`, `L2RA/` per-zone data |
| `CARS/` | 344 | 390 MB | per-car dirs: `GEOMETRY.BIN`, `TEXTURES.BIN`, `VINYLS.BIN`, `PREVINYL.BIN` |
| `FRONTEND/` | 9 | 63 MB | `FRONTA.BUN`, `FrontB.lzc`, shop/lot screens data |
| `GLOBAL/` | 38 | 53 MB | `GLOBALA/B.BUN` + `.lzc` companions, `gameplay.bin` + `.lzc`, HUD texture bins |
| `NIS/` | 87 | 40 MB | non-interactive scene data (.bin/.bun/.abk…) |
| `LANGUAGES/` | 26 | 3.6 MB | per-locale files (`.chi/.dut/.fre/.ger/.ita/.kor/.spa/.swe/.eng/.usa`) |
| `CREDITS/`, `MEMCARD/`, `SUBTITLES/` | 66 | small | credits text, memory-card icons (`.csi`), subtitle files (no extension) |

By extension (payload): `.bin` ×690, `.abk` ×301, `.gin` ×160,
`.bun` ×100, `.vp6` ×37, `.big` ×2, `.lzc` ×4, `.dyn` ×4, `.mxb` ×4,
`.evt/.idx/.chi/.fx/.loc/.csi` smalls. Largest single files:
`SOUND/PFDATA/MW_Music.mus` (534 MB), `TRACKS/STREAML2RA.BUN`
(533 MB).

## 3. Container/codec observations

### 3.1 `.bun` / most `.bin`: recursive chunk stream (confirmed)

A `.bun`/`.bin` file is a sequence of chunks tiling the file exactly:

```
u32 type (LE) | u32 payloadSize (LE) | payload[payloadSize]
```

- `type & 0x80000000` set ⇒ **container**: payload is itself a chunk
  stream (recursion depth in practice ≤ ~4). Clear ⇒ **leaf** data.
- `type == 0` chunks are short spacing/padding records.
- Leaf types seen (masked): `0x134000…` scenery/car packs (`STREAM*.BUN`,
  `CARS/*/*.BIN`: containers `0x134000`/`0x134001`, leaves `0x134002…`),
  `0x33300000…` global/frontend bundles, `0x3b901`, `0x30201`… others.
- Our reader (`code/fs/archive/chunk_archive.cpp`) flattens leaves to
  entries named by chunk path, e.g.
  `t134000_0/t134001_1/t134002_0`. **Validated byte-exact tiling on all
  669 non-empty `.bun`/`.bin` payload files** (≈205k leaf entries in
  `TRACKS/STREAML2RA.BUN` alone). Ghidra loader hunt was inconclusive
  (path strings are reached indirectly); tiling proof is stronger.
- Inside leaf payloads live the real sub-formats: geometry, textures,
  names (`GEOMETRY.BIN`/`DEFAULT` name chunks), paths
  (`Global\GlobalMessageTextures.tpk` inside a `0x33310001` leaf).
  Decoding those is separate work. 86 `.bin` files are empty (0 bytes —
  placeholder entries, e.g. `CARS/*/VINYLS.BIN` for some cars).

### 3.2 `.big` (×2): SCHl sample-segment stream (framing confirmed)

`SOUND/SPEECH/copspeech.big` (193 MB) and `SOUND/STREAMS/NISAudio.big`
(184 MB) are streams of 4-char chunks `[id4][u32 totalSize]` (size
includes the 8-byte header):

```
SCHl(32|36) SCCl(12) SCDl(...) xN SCEl(8)  [zero padding]  SCHl ...
```

- Each `SCHl…SCEl` run is one sample segment (first segment of
  copspeech = 108,404 bytes, 296 `SCDl` blocks). Our reader lists
  segments `sample_00000…`; sample/codec semantics are not yet decoded.
- After 80 segments in copspeech (34 in NISAudio) the stream changes
  character (index-like tables: `HrIn…` patterns, `0xff` runs) — that
  region and beyond is exposed as one raw `trailing_00080` entry.
  Segment framing is proven only up to that point (hypothesis: an
  index section follows the samples; TBD when audio is tackled).

### 3.3 `.lzc`: JDLZ (algorithm confirmed)

16-byte header: `JDLZ`, version byte `0x02`, `u16 0x10`, `u16 0`,
`u32 decompressedSize`, `u32 totalCompressedSize` (incl. header).
The bitstream interleaves **two flag streams** (each flag byte loaded
with a `0x100` sentinel bit, consumed LSB-first):

- `flags1` bit 0 → literal byte follows; bit 1 → match (2 bytes).
- `flags2` bit (consumed only on matches) selects the match kind:
  - bit 1 (short): len = `(b1 | ((b0 & 0xF0) << 4)) + 3` (≤4098),
    dist = `(b0 & 0x0F) + 1` (1..16);
  - bit 0 (long): dist = `(b1 | ((b0 & 0xE0) << 3)) + 17` (17..2064),
    len = `(b0 & 0x1F) + 3` (≤34).

Our decoder (`code/fs/jdlz/`) verified byte-identical against the
same-stem plain files (`gameplay.lzc`→`gameplay.bin`,
`GlobalB.lzc`→`GLOBALB.BUN`). (`speed.exe` itself is packed, so no
loader recovery from the binary was possible; the semantics above are
what the local files themselves verify.)

### 3.4 `VPAK` files (vaults) — confirmed for tuning data

`GLOBAL/gameplay.bin`, `attributes.bin`, `FE_ATTRIB.bin` start `VPAK`
(+4 vault count, +8 string-block offset, +12 string-block size), then
20-byte vault metadata at +16: name offset, bin size, vlt size, bin
offset, vlt offset (file-absolute; rely on these, padding varies).
The `.vlt` blob is chunks `{u32 id, u32 size incl. header}` in order
DepN `NpeD`, StrN `NrtS`, DatN `NtaD`, ExpN `NpxE`, PtrN `NrtP`
(ids reversed on disk). ExpN: count at payload, then 20-byte entries
`{id, type, 0, size, offset}` where offset is **vlt-blob-relative**
(first attributes record at 72 = DatN payload start). PtrN: 12-byte
`{slot, kind u16, dep u16, dest}` fix-ups (kind 1 null, 2 set-dep,
3 dep-relative → `.bin` destination; `.vlt` slots hold `0xEFFECADD`
before patching). Records in DatN: DatabaseLoadData (type names/size
table referenced from `.bin`), ClassLoadData (16-byte field
definitions in `.bin`: key, type hash, u16 offset/size/max, flags),
CollectionLoadData (`mKey`, class, parent, layout pointer, then
12-byte entries; in-layout fields at layout+offset, others by-value
or via `.bin` pointers / `Attrib::Array` headers). Name hash is a
Jenkins lookup2 variant (init `0xABCDEF00`). Our reader extracts
per-car tuning: `pvehicle` collection by lowercase name → RefSpec
siblings (engine TORQUE/IDLE/RED_LINE/MAX_RPM/FLYWHEEL_MASS/
ENGINE_BRAKING, transmission GEAR_RATIO/GEAR_EFFICIENCY/FINAL_GEAR/
DIFFERENTIAL/TORQUE_SPLIT/TORQUE_CONVERTER/CLUTCH_SLIP/SHIFT_SPEED,
chassis WHEEL_BASE/FRONT_AXLE/FRONT_WEIGHT_BIAS/TRACK_WIDTH/drag and
aero coefficients, tires grip and size fields, brakes BRAKES/EBRAKE/
BRAKE_LOCK, rigid-body gravity/friction fields) plus in-layout MASS
and the `ecar` collection's TireOffsets. Verified: 911gt2 mass
1440 kg, peak torque 435 ft·lb, wheelbase 2.355 m. `simsurface`
collections (LATERAL_GRIP/DRIVE_GRIP/ROLLING_RESISTANCE/GROUND_FRICTION
keyed by collection hash) load the same way. `gameplay.bin` is a
272-vault multipack; vault entries are 20 bytes at +16 within the
header, and collections in later vaults use the `gameplay` class
schema from `attributes.bin`. The first career garage is the
`menu_gate_safehouse/zone_safehouse_1/respawn` marker collection
(Position Vec3 (1762.762, 2508.818, 147.284), Rotation -115.416 deg);
free drive spawns there. Verified values:
asphalt 1.0/1.0/1.0, grass 0.6/0.7/6.0, golf_rough 0.5/0.6/6.0,
golf_green 0.25/0.5/0.1, sand 1.0/0.25/30.0 (LAT/DRV/RR; GF=1.0 on
every drivable surface). The Vector4 field is particle colour.
Binary tire structure (confirmed by decompilation): the per-axle
coefficient tables are car-side tuning —
ellipse cap = STATIC_GRIP[axle] x GRIP_SCALE, slide force =
DYNAMIC_GRIP[axle] (both x traction boost x pilot), lateral curve
= table x GRIP_SCALE x boost x 2500 with no surface factor, brake
torques from the car's brakes class (service x4, handbrake x10).
Surface fields enter only as post-cap multipliers (Fx by
DRIVE_GRIP, Fy by LATERAL_GRIP, before the longitudinal coupling
whose divisor is GRIP_SCALE) and as wheel-spin damping while
traction is broken (AV x 2.0 x ROLLING_RESISTANCE). There is no
rolling-resistance drag term and no surface brake coefficient.
GROUND_FRICTION is the rigid-body ground-contact coefficient;
WORLD_FRICTION scales wall friction; STICK is unused by tires;
the pair field is camera noise. Total yaw torque is rescaled by
YAW_SPEED, and CG height equals the roll-center height — both
required for stable limit cornering at the car's ~2g capability.
Measured (Punto, 5 s full throttle): asphalt 142 km/h, grass 102,
sand 45, golf_green 102 (straight-line; lateral grip differs).

### 3.5 Not containers (browser shows raw)

- `GLOBAL/*MemoryFile.bin` — raw memory images (word `0x53219999`).
- `SOUND/NISREVDATA/*.bin` — raw tables (small counts, `0x3e8` strides).
- `.mus` (`fa ce a5 8c` + zeros; `SOUND/PFDATA/MW_Music.mus`, 534 MB) —
  music stream, layout TBD.
- `.vp6` (`MVhd` …) EA VP6 video — decode only if frontend needs it.
- `.abk` (`ABKC`) — sample banks (confirmed): header u32 at +0x20 is the
  `BNKl` offset; BNKl v5 has u16 sound count at +6 (incl. dummy entry 0)
  and per-sound u32 relative offsets from +0x14 (each relative to its own
  slot; 0 = dummy). Each sound header is a bare PT tag stream (below);
  per-channel data offsets (tags 0x88..) are relative to the BNKl start.
- `.gin` (`Gnsu`) — granular engine loops (layout confirmed, synth not
  implemented): f32 min/max frequency at +8/+12, segment/cycle/sample
  counts and rate at +0x10..0x1C, then freq/cycle position tables;
  sample data is EA-XAS (below).
- PT tag stream (inside SCHl payloads and bare in ABK sounds):
  `PT` + u16le platform (0 = PC), then tags until 0xFF: 0xFC..0xFE are
  bare bytes; others are u8 length + big-endian unsigned value (len
  0xFF = u32be length, then skip). Key tags: 0x82 channels (default 1),
  0x84 sample rate (PC default 22050), 0x85 samples/channel, 0x86/0x87
  loop start/end (stored end + 1 = exclusive), 0x88.. channel data
  offsets, 0xA0 codec (0x0A EA-XA, 0x04/0x16 MicroTalk).
- EA-XA samples (confirmed, decoded in `code/assets/src/audio_decode.cpp`):
  28 samples/frame per channel. Info byte 0xEE = PCM frame (61 bytes:
  two BE history words, then 28 BE s16). Otherwise a 15-byte ADPCM
  frame: coefficients by info high nibble from
  T = [0,240,460,392,0,0,-208,-220,0,1,3,4,7,8,10,11,0,-1,-3,-4]
  (c1=T[i], c2=T[i+4]), shift = (info&0xF)+8, high nibble first,
  s = clamp((sign4(nibble)<<(28-shift) + c1*h1 + c2*h2) >> 8).
  History persists across frames/blocks. SCHl segments carry the same
  frames inside SCDl blocks (u32 samples + per-channel offsets after
  the 8-byte chunk header). Engine banks hold 8 full-loop sounds
  (off/on-throttle layers + redline), skid banks 5; runtime crossfade
  graphs live in the banks' AEMS modules (not reproduced yet).
- `.dyn`, `.mxb`, `.evt`, `.mpf`, `.hoo`, `.fx`, `.loc`, `.csi`, locales — TBD.

### 3.6 Car geometry (`CARS/*/GEOMETRY.BIN`) — confirmed

Chunk tree: one `0x134000` container holding ~95 part groups
(`0x134010`), each with:

| Type | Meaning (observed) |
|---|---|
| `0x134011` | part header: counts/hashes, local bounds (vec4 min at +32, vec4 max at +48), transform block at +64 (identity-ish for body parts), part name string at the end (e.g. `C911GT2_BASE_A`) |
| `0x134012`/`0x134013` | u64 hash pairs (material/parent references) |
| `0x13401a` (some parts) | pivot/node records (80-byte: node hash + row-major 4×4 matrix at +16; last row = translation). Parsed into `GeometryPart::pivots`; matrices are in the containing solid's local frame — car-space when read from a car-space (BASE/BODY) solid |
| `0x134100` (container) | one submesh: `0x134900` header, `0x134b02`, `0x134b03`, `0x134b01`, `0x134c02` material-name leaves (e.g. `WINDOW_FRONT`) |

Submesh vertex/index data:

- `0x134b03` = u16 indices, optionally preceded by an 8-byte `0x11`
  prefix. `0x134900` stride field (word 2) is consistently `0x12`
  (= 18 u16 = 36 bytes).
- `0x134b01` = vertices at the **end** of the payload (36-byte stride)
  behind a variable-length `0x11`-filled prefix:
  `pos f32×3 | normal f32×3 | color u32 | uv f32×2`.
  Vertex count = maxIndex+1. Parser validates candidates
  (index prefix + `0x11` vertex prefix + unit normals) — parses
  95/95 parts of 911GT2 (30,459 verts / 24,623 tris), bounds
  x −2.37…2.16 (length), y ±0.97 (width), z −0.32…1.15 (height);
  car forward is +X.
- **LODs/damage:** part names carry LOD suffixes (`_A` highest …
  `_E` proxy; e.g. BODY_A…E = 7323…232 verts) and damage states
  (`DAMAGE0_…`). The game shows one LOD and one damage state at a
  time (plus long-triangle underbody panels at z≈0 in BODY_A-D);
  the viewer keeps the best LOD per group and hides `DAMAGE*`
  unless `--damage`.
- **Transforms:** most parts (body, glass, decals) are already in car
  space. Tires/brakes (and per-wheel details) are in local space
  around the origin. Placement should come from the pivot hierarchy
  (`0x13401a` 80-byte records: hash + row-major 4×4; replicated in
  many parts; `0x134003` = node-hash list, `0x134004` = node TOC
  hash→offset/size) — linkage from tire node hash (`0x134011` +16)
  to a specific pivot record not yet resolved (pivot translations
  do not match wheel centers — tire-local pivots sit near the hub).
  Fallback: viewer places front tire/brake copies at measured arch
  centroids from body geometry. Rear tires are merged into body
  parts (no separate parts exist). Exhaustive census (92 car
  archives): no body pivot matches a tire pivot hash and none
  sits at a wheel centre (nearest 0.59 m away) — there is no
  pivot linkage for wheels; brakes carry no pivots. The car-side
  wheel centres instead live in the `ecar` physics collection as
  a 16-byte x4 field (key `0x5e39d209`, true name unknown; stored
  FL, FR, RR, RL) whose X/Z agree with measured arches to ~4 cm
  (Y is a suspension-arm point, outboard of the visual centre).
  The viewer uses physics X for axle placement, measured Y/Z. Generic add-on parts mount on
  template pivot slots in the BASE solid: the Punto hatch spoiler
  (`SPOILER_STYLE01_HATCH_A` from `CARS/SPOILER_HATCH`, authored at
  the origin with feet at local origin) uses rear-deck node
  `0xc93b73fd` (t=(-1.485, 0, 1.160), ~3.6 deg pitch), which seats
  its feet 25-61 mm into the hatch under the BASE surface. The
  `0x134011` +64 matrix is NOT placement (exporter scene-grid
  data; varies by LOD), and `0x134900` is a submesh header with
  no transform fields.
- Same `0x134100` submesh structure appears in track bundles
  (`TRACKS/STREAML2RA.BUN` has ~20k such submeshes) — the parser is
  generic over the chunk tree; track streaming/culling is later.

### 3.7 Car textures (`CARS/*/TEXTURES.BIN`) — decoded

Top container `0x33300000` → `0x33310000` (name leaves: internal name
`CARTEXTURES`, source path `Global\Pipeline\CarTemplateTextures_<car>.tpk`)
and `0x33320000` → `0x33320002` pixel blob holding JDLZ streams
(10 for 911GT2), separated by `0x11` padding. Each stream decompresses
to **DXT blocks + a 156-byte trailer**:

| Trailer offset | Field |
|---|---|
| +12 | name, 24 bytes NUL-padded (e.g. `911GT2_INTERIOR`) |
| +36/+40 | u32 hashes (material/texture ids; category hash repeats) |
| +48/+52 | u32 data offsets (range length == pixel size) |
| +56/+64 | u32 pixel byte size (repeated) |
| +68/+70 | u16 width / u16 height |
| +72 | u8 log2(height), u8 log2(width), u8 flags (`0x22` DXT1-like, `0x24` DXT3-like) |
| +144 | format magic `DXT1` / `DXT3` / `DXT5` |

~92 cars × ~10 textures. **Material linkage confirmed:** geometry
`0x134012` holds u64 pairs whose low u32s include texture trailer
hashes (e.g. tire parts → TIRE, body/brake parts → MISC); the viewer
binds per part by first matching hash (paint tinting still pending —
templates look dark without it).

**Shared car textures (confirmed):** many `0x134012` hashes are not in
the per-car bundles. They live in global archives loaded alongside:
`CARS/TEXTURES.BIN` (465 decal textures, incl. `DUMMY_DECAL1` /
`DUMMY_NUMBER_*` placeholders shown when no decal is applied) and the
raw `0x33310004/05` bundles inside `GLOBAL/GlobalB.lzc`,
`GLOBAL/InGameA.bun`, `GLOBAL/InGameB.lzc` (`WINDOW_FRONT`,
`WINDOW_MASK`, `CARBONFIBRE`, `LICENSEPLATE`, `RADIATOR`, `GRILL_01/02`,
`DAMAGE0`, `DRIVER_PLAYER`, ...). Raw-bundle records with FourCC 41
(`0x29`, texComp `0x08`/`0x81`) are 1-byte mask/grey textures (`TREAD`,
`DOORLINE`, `CARBOTTOM`, `ROTOR1..4`): no palette is stored, so the
stored byte is the grey level. Sixteen hashes shared by all cars
(paint `0x7be6e55a`, rear/side window panes, headlight/brakelight lens
materials) exist in **no** bundle — verified by full record/trailer
sweep of `GLOBAL/`, `CARS/`, `FRONTEND/`, `TRACKS/` — they are
runtime-generated materials (paint composite, tinted glass, lenses);
per-car lens textures (`<CAR>_KIT00_HEADLIGHT_*`, `*_BRAKELIGHT_*`) are
bound for those parts instead. Body paint itself is procedural: hood /
body groups reference the generated paint hash, so the renderer tints
vertex colours as paint where no texture record exists.

### 3.8 Track bundle (`TRACKS/STREAML2RA.BUN`) — structure confirmed

Top level alternates small `0x0` records with containers:
3305× `0x134000` zone part-files (same internal layout as car
GEOMETRY.BIN: `0x134002` name like `eLabScenery_L2RA_Library_Walls_PART1.bin`,
`0x134003` node-hash list, `0x134004` node TOC, then `0x134010` groups),
477× `0x33300000` texture bundles, plus other zone data types
(`0x34100`, `0x36000`, `0x3b801`… — collision/extra data TBD, ×~400-900).

- Solids are **shading-group based** (offsets verified against the
  local files): `0x134B02` holds
  104-byte group records (bounds, texture slots, EffectId +0x30,
  NumVerts +0x3C, NumTris +0x40, NumIndices +0x5C); `0x134900` counts
  groups/buffers/indices. Vertex buffers are **per run of consecutive
  groups with equal EffectId**, stride by effect (0/4/5/6→36,
  1/3→60 tangent, 2→60 bone, 19→44 skyshader). Payloads are
  `0x11`-left-padded to alignment (SolidInfo/indices/groups 0x10,
  vertex buffers 0x80) — fill length derives from the entry's file
  offset. The earlier "+64/+72 matrix variants" were the 8-byte fill
  shift of this alignment (SolidInfo transform is at +0x40 after fill).
- **Placement is via scenery instances**, not the solid header:
  `0x34100` ScenerySections (947 in STREAM) hold `0x34102` infos
  (name + 4 LOD solid hashes) and `0x34103` instances (64 B: world
  bbox, position, i16 rotation ÷8192 row-major, info index).
  World = x·row0 + y·row1 + z·row2 + Position. World-space
  instances (flag `0x200`, terrain/roads/`_DEINST`, sky domes) carry
  identity transforms with geometry already in world coords.
  Parsed: 77,783 instances (docs: 77,776 in map tiles), resolved
  against solids by `SolidInfo` hash. The full city renders
  coherently (viewer screenshot) — earlier "explosions" were tile
  solids rendered without their instance transforms, piled at origin.
  Parser result: 46,351 group parts, 19 solids skipped.
- Textures: bundles mirror the car layout (`0x33310001` header,
  `0x33310002` keys, `0x33310004` 124-byte texture records,
  `0x33310005` 32-byte platform records, `0x33320001` data header,
  `0x33320002` pixels) but pixels are **raw DXT blocks** after a
  120-byte `0x11` head — no JDLZ, no per-stream trailers. Record:
  hash +0x24, placement +0x30, image size +0x38, base size +0x40,
  u16 dims +0x44/+0x46; format from platform FourCC at comps +0x14
  (`DXT1`/`DXT3`/`DXT5`) or info byte +0x4A. All 3,644 textures
  decode (mip0 uploaded; placements 128-aligned in the pixel array).
- Map extent is genuinely ~±10 km (ocean planes, island interchanges
  at (±7100,−1800)); heights vary −1300…+5500 in raw bounds incl.
  sky-dome parts. `assets::HeightGrid` (spatial hash over triangles)
  provides ground sampling for viewers/spawn search.

### 3.9 World collision packs (`0x3B801`) and driving — confirmed

Driving queries use the dedicated collision data, not the render
mesh. Each `0x3B801` chunk payload is 16-aligned in the file (skip
the alignment fill derived from the entry offset), then a 16-byte
header `{i32 blobSize, i32 section, i32 flags, ptr}` and a tagged
group tree (16-byte group/record headers; record size in flags
bits 8+, data offset relative to the record header). Root group
holds one `Arti` group with: `Name` (unused), `ca<N>` article
records, `ci0` instance records (64 B each), and no collision-object
record in this install. Counts in the local file: 390 packs,
7,544 instances/articles, ~243k triangles, ~46k barriers before
filtering.

- **Instances** store the world-to-local rotation rows, half
  extents, group number and article index, plus translation `t`;
  the instance centre is `-(t·rowX, t·rowY, t·rowZ)`. Every instance
  in the local file is axis-aligned (translation only). Coordinates
  are physics space (x right, y up, z forward); conversion to render
  space is `(x, y, z) → (z, -x, y)`.
- **Articles**: 16-byte header (strip/barrier counts and sizes,
  surface count), then a sphere table (centre + radius + offset,
  16 B each), packed strip vertices (i16×3 at 1/128 m relative to
  the sphere centre; byte 6 = surface index, byte 7 = flags — of
  vertex 0 they hold the vertex count, of vertex 1 the strip flags;
  triangle *i* uses the surface/flags of vertex *i+2*), then
  barriers, then u32 surface hashes (`simsurface` keys).
- **Barriers** (32 B): two points (f32×3 local), surface index and
  flags; the wall spans the endpoints' height range over the
  horizontal segment. Flag `0x10` makes it two-sided; otherwise it
  blocks only from its normal side. Barriers of grouped instances
  (race/pursuit gates) are excluded from free driving.
- **Ground queries** take the highest surface below the probe whose
  flags do not ignore ground queries (`0x08`); steep faces are not
  ground. **Wall queries** take the nearest barrier or steep face
  crossing the swept segment. Vehicle wall response
  (`assets::resolveWallSlide`) slides along first contact and
  depenetrates every footprint point that straddled a wall plane
  during the step, pushing it back to the drivable side plus a small
  margin — a point left past a one-sided barrier plane would be
  invisible to later sweeps (the barrier side check skips it), which
  is how slow-speed drives used to clip through walls.

Our parser (`code/assets/src/collision.cpp`) converts all packs to
render space with an XY spatial hash. The vehicle model
(`code/game`) is driven by the tuning-database parameters above:
torque curve over IDLE..RED_LINE sampled IDLE..MAX_RPM, clutch
states, automatic shift points derived from the curve, per-wheel
tire forces with a friction-ellipse limit and surface grip
multipliers, speed-sensitive steering with Ackermann geometry and
pedal-coupled lock range, asymmetric steer smoothing for binary
input, and aero drag (doubled off-throttle) plus quadratic
downforce. Wheel loads come from a spring/damper/anti-roll
suspension model over per-wheel compression measured against a
lagged ground plane, with body pitch/roll derived from compression
differences (lagged); wheel steer/spin visuals use per-corner
angles and speeds. Further binary-confirmed semantics now
implemented: damper blow-out zeroes the damper term only (past
mass*g*tuning); tire load scales by clamp(4*align-3, 0.3, inf)
with align = dot(bodyUp, groundNormal); longitudinal coupling
Fx -= sin(alpha)*Fy*k/surfLat with k in [0.85, 1.7] by drift state,
applied before surface multipliers; no rolling-resistance drag
term exists in the tire functions (cruise drag is the aero helper;
per-surface coefficients x4/x10 are brake torques); counter-steer
assist blends the steer target toward steerIn*60deg by the drift
factor; yaw damping is conditional (yaw*slip state machine with
timer ramps +8/s/-2/s), not constant. Also implemented since: left/right torque-split slip feedback
(smoothed target split + grip-scale factors), clutch as
approach-rate limiter toward the wheel-implied engine speed,
the yaw-assist state machine (0x6a9760 gates/timer, rear-grip
factor table index, counter-yaw impulse), handbrake rear-grip
factor (0x68ef10 approximated), airborne attitude stabiliser
(pitch/roll damping scaled by 1-upAlignment), and aero pitch
moment from the drag application offset. The vehicle core is now
a 6-DOF rigid body (quaternion orientation, box-formula inertia,
pose-derived suspension compression, patch-force torques, landing
pitch/roll halving, bottoming lift); the ellipse cap uses a
per-surface mu_total (GROUND_FRICTION, see 3.4) x GRIP_SCALE, which
also removed the steady-state rollover the planar model exhibited
at full lock.

Binary analysis (patched image, semantic findings only): the
original per-step suspension behavior probes each wheel along its
axis, derives compression from suspension length along the tilted
axis (deepest over-extension lifts the body), applies progressive
spring + asymmetric damper with flat-saturating digression and
damper-only blow-out at mass*g*tuning past the threshold, scales
tire load by clamp(4*align-3, 0.3, inf), and sums forces/torques about the body origin with
the up-axis torque component scaled by a tuning field. Lock is set
upstream by a speed-sensitive limiter (tables over 0..160 mph) and
tires saturate naturally; there is no kinematic steering cap and
no yaw/slip assist in the suspension step. Rigid-body inertia is
a box formula from body bounds (pairwise squared extents x mass,
per-axis scale). Known gaps vs. the original behaviour: the
6-DOF rigid-body integrator itself (vtable targets identified,
not yet extracted), landing velocity damping, prop/vehicle body
collisions, full input-shaping histories, and the full
drift/burnout assist state machines.

### 3.10 Frontend screens (`FRONTEND/FrontB.lzc`) — structure confirmed

`FrontB.lzc` decompresses to a chunk stream: one geometry pack
(`0x134000`, FE stage meshes), two texture bundles (`0x33300000`,
track-style raw DXT records), two font packages (`0x30201`, `FNTF`
glyph tables with atlas bitmaps), and 150 screen leaves (`0x30210`).
Each screen payload is a 4-byte prefix + JDLZ blob decompressing to
one `0xE76E4546` chunk whose payload is a tagged tree
(`[u32 tag][u32 size]`, container bit in the stored tag's top byte):
`PkHd` (name + source path), `TypS`, `Res{RsNm, RsRq}`, `Obj{Butn,
FOb{ObjD, Scrp, MsgR}}`, `PkgR`, `Targ`. Widget (`FOb`) descriptors
(`ObjD`) are `[u16 tag][u16 size]` substreams: `Ot` type (1 image
quad, 2 text, 5 container), `Oh`/`OP` script hashes/ids, `PA` parent
id, `SA` transform/colour record (RGBA bytes, position, quaternion,
size or scale, UV repeat). Geometry is centred-origin design units
(~854x480), +y down, larger z farther; absolute transforms compose
down the PA chain. `Scrp` entries are per-state animation scripts
(`Sh` state hash + duration, `FI`/`To`/`Kd` property tracks);
`MsgR`/`PkgR` route messages to states/targets, `Targ.Mt` groups
message targets. Element/message names use a djb2-style script hash
(seed -1, `h*33+upper(c)`). Text objects resolve their string key
hash through the token-aligned `LANGUAGES/Labels.bin` /
`English.bin` tables (blob at offset 42331). `FE_ATTRIB.bin` is a
single-vault pack whose classes live in `attributes.bin`; its
collections hold screen/camera links, vehicle lists and car-part
data. Global screens live in `THINSCREEN_GLOBAL.BUN` /
`WIDESCREEN_GLOBAL.BUN`. Our runner (`code/app/src/frontend.*`)
renders screens data-driven with focus navigation; scripted state
animations and the 3D platform backdrops are not yet reproduced.
The `vehicles` collection tree (regions → manufacturers → 40 cars
with `region`/`manufacturer`/`Cost` layout fields) loads through the
multi-pack reader and backs the garage/car-select inventory list;
selecting a car launches drive mode with that car. The global
thin/wide bundles also carry the boot screens (`Loading.fng`,
`WS_Loading.fng`) as raw (`0x30203`) or JDLZ (`0x30210`) screen
leaves, merged by name under the FrontB screens. Boot flow in our
runner: Loading (auto-advances after ~1.5 s) → PressStart → if no
local profile exists, `MC_ProfileManager.fng` with a name-entry
overlay → MainMenu. Profiles use our own save format
(`save/profile.txt`, key=value) until the original save layout is
reversed; a new profile owns the starter `PUNTO`. The profile name
fills the `SH` text slot with hash `0x0013fdfa`. New-profile entry
uses `MC_Bootup.fng` itself: its name-entry group (`Enter Name:`
label + input box, field `SH` `0xd035e237`) is shown while the
generic-message sibling group is hidden. Screen building notes
(confirmed by dump): texture lookup is `Oh` == bundle record hash
(== script hash of the record name); unresolved `Ot1` images are
skipped, solid fills (`If>=1` or translucent SA) still draw with
SA alpha as mesh opacity. The body font (`FONT_MW_BODY`) lives in
`GLOBAL/GLOBALA.BUN` (`0x30201` + texture bundle); `Sj` 5/6 texts
use the title font, others the body font. Initial visibility comes
from the `INIT` scrp colour track (`To`/`Kd` records; `Kd` packs
little-endian as `0x644b`) multiplied up the `PA` chain, with an
`INIT` `Sc` follow-on to an alpha-0 state also starting hidden.
Some texture streams are uncompressed D3DFMT_A8R8G8B8/X8R8G8B8
(format word 21/20 at trailer+144, BGRA byte order) instead of DXT,
and car vinyls (`CARS/*/VINYLS.BIN`) are paletted D3DFMT_P8
(format word 41: 8-bit indices followed by a 1024-byte palette,
then the 156-byte trailer). Car body paint is procedural: body
shading groups' `diffuseHash` values are material ids with no
texture record (vertex colours are greyscale AO masks), so body
panels render tinted by a paint colour instead of an atlas texture;
the same enum appears in raw-bundle FourCC fields (e.g.
`GLOBALA.BUN`'s bundle holds `MW_LOGO`, `FONT_MW_BODY` atlas,
`BASEPOLY`). `GLOBAL/DYNTEX.BIN` carries the FE backdrop textures
(`CAREER_XNEG` etc.) as JDLZ streams. MainMenu's centre slot
(`Oh 0xb04669e3`, 64x64 at (136,157)) is a runtime-swapped selected
option icon: the focused `OPTION_n` shows its `MAIN_ICON_*` texture
there with the matching `MAIN_*` string as the option title
(`OPTION_1..5` mapped; the `OPTION_*` pool itself is parked at
y=323 in INIT and only displayed via the centre slot). The 3D
backdrop behind screens with a fullscreen alpha-0 viewport quad
(e.g. MainMenu `[48]`) is rendered live: stage geometry comes from
`FRONTEND/PLATFORMS/*.BIN` chunk packs (solids named `BACKDROP_*`,
same `0x134` record family as car geometry; `PlatformCrib.BIN` is
the main-menu stage, hardcode-confirmed by the exe's `BACKDROP`
model registration), textures from the packs' raw bundles, hero
car `BMWM3GTR` posed at the stage origin. Camera follows the
FE_ATTRIB `angle3` values for `mainmenu` (field hashes confirmed:
`cam_fov`=55, `cam_lookat_*`=(1.2,-0.3,0.3), `cam_roll_angle`=7.3deg,
`cam_orbit_radius`=5.5; remaining layout floats 7.0/0.55/97.7/-3.0
interpreted as orbit azimuth 97.7deg and elevation -3deg, still
env-tunable). The exe registers the stage as the `BACKDROP`
geometry model (GarageMainScreen ctor). The viewport renders at
the quad's painter z, so FE decor behind it stays behind the 3D
scene. Steering rates/range are exe .data tables (signed m/s
domain, moving-average filtered input derivative), not tuning
data. Exact stage spot/azimuth and the M3 livery textures
(`VINYLS.BIN` raw 0x33310002/03 records, not yet decoded) remain
approximations.

### 3.11 Race data and save format — structure confirmed

Race checkpoints for L2RA live in `TRACKS/L2RA.BUN` chunk `0x34250`:
61 named 164-byte records (`BLOOM_CP_01..37`, `_CT_`, `_TC_`), Vec3
world position at +88 (checkpoint markers float just above the road).
The 27 `CP` records in numeric order form a 24.1 km circuit loop
(start rotated to CP06, the only start with clear roadside space).
Rejected as route sources: `0x3414a` (unordered zone discs),
STREAML2RA checkpoint scenery (none exist; checkpoint geometry is
FrontB-only), FE_ATTRIB (no race collections among its 411).

Original PC save: one extensionless file per profile under
`%USERPROFILE%\<save folder>\` (slot name generated as
`MW-%d-%.4sXXX`, max 16 chars). The career memcard block carries
tag `0x10d`, size `(count+0x825)*0x13 + 0x59f9` (~62.6 KB), with a
load-time verify step (algorithm not recovered). Career offsets:
car slots at +0x2c (0x18 stride), flags +0xac, milestone-group byte
+0xb0, cash int32 at +0xb4, current-car hash at +0xa8 (new career
starts as hash of `M3GTRCAREERSTART`). Full read/write compatibility
needs the memcard block (de)serializer and checksum, so we keep
our own profile format (v2: defeated rivals in blacklist order
15 Ho Seun .. 1 Clarence Callahan, wins/entries, milestone bits).

### 3.12 Original rendering: effects, lights, materials (confirmed)

The PC build embeds 31 compiled `fx_2_0` effect resources in
`speed.exe` (`.rsrc`, `IDI_*_FX`, D3DX9 9.04). Geometry selects a
family by shading-group effect id (u32 at group +0x30): 0
WorldShader, 1 WorldReflectShader, 2 WorldBoneShader, 3
WorldNormalMap, 4 CarShader, 5 GlossyWindow, 6 billboardshader
(trees), 7 WorldMinShader, 8 WorldNoFogShader, 17
WorldPrelitShader, 19 skyshader; depth variants exist for
shadow casting. Our renderer implements these families in
GLSL behind the same ids (legacy frontend quads keep the old
path). Family 3 uses tangent-space normal/specular sampling
(slots 0/1/3, exponent 11); family 1 adds the planar
screen-projected reflection (320x240 mirrored capture,
specular-mask term, dry by default via road dampness);
family 19 is the base sky layer (atmospheric background at
the fixed 15000 distance, two shifted cloud samples,
camera-relative dome placement; cloud layers 2/3 are zero
at clear). Post: scene target + present pass with the
visual-treatment grade (desaturation coefficient, colour/
black bloom from authored visuallook presets), radial
speed blur, and the gainmap vignette (blue channel).

**Lights.** Car path: three directional lights, no ambient.
Gameplay rig is sun-relative (theta/phi/RGB/intensity of the
first three rig entries; directions derived from the sun
azimuth/polar each frame); frontend rig is world-space.
Vertex stage: `light = sum(clamp(dot(N,L)+0.1,0,1)*C)`,
fresnel `f = max(dot(N,V),0.01)`, intensity `s = clamp(2*R)`
from vertex colour; diffuse/specular/env ramps evaluated
per-vertex and saturated before interpolation. Unshadowed
pixel highlight `2*clamp(dot(N,H),0,1)^8`; shadowed family
uses reflected-light `^16`, half env, shadow applied twice
to specular. World family: `2*T*(A*V*E + D*L) + S` with
per-vertex terms clamped to [0,1] first (we evaluate
per-fragment; same result on our tessellation). Prelit/NoFog:
`2*T*V` (alpha differs x2 for Prelit). Tree: alpha ignores
vertex alpha. World cutout rejects combined alpha <= 0.375.

**Materials.** Ramp records live in chunk `0x00135200`
(168 B each, in `GLOBAL/GlobalB.lzc`): name hash at +0x0C,
name at +0x14, 30 floats at +0x30 in order DiffuseMinScale,
DiffuseMinRGB, DiffuseMaxScale, DiffuseMaxRGB, DiffuseMinA,
DiffuseMaxA, SpecularPower, SpecularMinScale, SpecularMinRGB,
SpecMaxScale, SpecMaxRGB, EnvPower, EnvMinScale, EnvMinRGB,
EnvMaxScale, EnvMaxRGB, MetallicScale, SpecularHotSpot.
Groups reference authored records via chunk `0x00134013`
(u64 hash list) indexed by group byte +0x1D (0xFF = none);
derived: min = MinScale*MinRGB, range = MaxScale*MaxRGB -
min; alpha range = (MaxA-MinA)*0.25; env reads only the
first RGB channel. Paint groups resolve through the paint
part's light-material attribute instead of an authored
record. Vertex colours are D3DCOLOR (bytes B,G,R,A).

**Atmosphere.** `timeofdaylighting` AttribSys presets carry
Ambient/Diffuse/Specular/FogHaze/FogSky colours and scales;
selection blends high/low sun pairs by cloud then dusk
factor. The runtime forces ambient alpha to 4.0 (scales the
ambient term). Fog: `dist = clamp(len*FogValue, 0, 2500)`,
extinction `exp(-(Br+Bm)*dist)` per channel, in-scatter
added after. `FogValue` is the raw `FogDistanceScale` (4 dry /
10 cloudy); the `s*0.01*0.0099 + 1e-4` transform applies to the
fog colour scales instead (Rayleigh = FogSky*f(FogSkyScale),
Mie = FogHaze*f(FogHazeScale)), and in-scatter is the
phase-weighted Rayleigh+Mie sum over `(Br+Bm)` times
`(1-E)` times `FogInLightScatter`. Sun follows a cyclic curve:
phase p clamped to [0.05, 0.95], theta = (p-0.5)*pi,
V = cos(theta)*(sin a sin b, cos a sin b, cos b) +
sin(theta)*(cos a, sin a, 0) with a=3.28, b=0.5 (never sets —
night is preset blending only). Midday is p=0.5, sunset p=1.0
(sun just south of west, ~7.7 deg elevation); the dusk blend
factor is `1 - 4*(clamp(sunZ, 0.25, 0.5) - 0.25)`. Diffuse
passes through at unit scale (capped at 1.0).

**Environment/shadows.** Cars sample a world-aligned cube
env map (capture near 0.5/far 100, face-clamped sampling);
we capture the streamed scene at the player anchor and
refresh it periodically in drive mode. One 1024 shadow map
with PCF; strength
`0.1 + 0.8*(1-cloud)*clamp((sunZ-0.14)/0.537,0,1)`. The
shadow camera derives from the original fit algorithm's
inputs (view-frustum corners at the 0.01/50 fit defaults
plus caster OBB corners, sun-basis bounds) executed as a
tight orthographic box in the fitted light frame; the
original perspective fit itself is a documented deviation
(same coverage, different texel distribution).

## 4. Known unknowns / next format targets

1. Pivot hierarchy transforms (`0x13401a` records + hash links) for
   wheels/brakes/driver placement; then track scenery streaming.
2. Per-material texture binding (geometry material hashes/names →
   trailer hashes/names).
3. `.big` index region after the sample segments; `SCDl` sample codec.
4. General VPAK reader beyond attributes tuning (multi-vault
   `gameplay.bin` collections, `FE_ATTRIB.bin` frontend data);
   vehicle suspension/body-roll dynamics and body-vs-body collision
   response for driving parity.
5. `.mus` song/chunk index + codec; `.abk`/`.gin` sample formats.
6. `*.loc`, subtitle files, attributes tables — text/table formats,
   probably easy early wins when frontend work starts.
