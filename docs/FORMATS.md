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

### 3.1 `.bun` / most `.bin`: recursive chunk stream (confirmed, milestone)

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
  Decoding those is milestone 86 `.bin` files are empty (0 bytes —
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
  segments `sample_00000…`; sample/codec semantics are milestone
- After 80 segments in copspeech (34 in NISAudio) the stream changes
  character (index-like tables: `HrIn…` patterns, `0xff` runs) — that
  region and beyond is exposed as one raw `trailing_00080` entry.
  Segment framing is proven only up to that point (hypothesis: an
  index section follows the samples; TBD when audio is tackled).

### 3.3 `.lzc`: JDLZ-compressed companions (header confirmed)

Magic `JDLZ`, then `u32 0x1002`, `u32 decompressedSize` (equals the
same-stem `.bun`/`.bin` size exactly, e.g. `gameplay.lzc` →
2,103,680), `u32` compressed size, then compressed blocks.
Our package ships both plain and compressed companions, so milestone
exposes `.lzc` as one raw entry (format `JDLZ (.lzc)`); decompressor
is future work.

### 3.4 `VPAK` files (header words only)

`GLOBAL/gameplay.bin`, `attributes.bin`, `FE_ATTRIB.bin` start `VPAK`
then u32s, e.g. attributes: `[1, 0x40, 3, 0, 0x55b7f, 0x52a10, 0x80,
0x55c00…]`, gameplay: `[0x110, 0x1580, 0x1332, …]`. TOC entry layout
not yet decoded — milestone exposes one raw entry. Needed for gameplay
data in milestone; revisit with targeted hexdump work then.

### 3.5 Not containers (browser shows raw)

- `GLOBAL/*MemoryFile.bin` — raw memory images (word `0x53219999`).
- `SOUND/NISREVDATA/*.bin` — raw tables (small counts, `0x3e8` strides).
- `.mus` (`fa ce a5 8c` + zeros; `SOUND/PFDATA/MW_Music.mus`, 534 MB) —
  music stream, layout TBD.
- `.vp6` (`MVhd` …) EA VP6 video — decode only if frontend needs it.
- `.abk` (`ABKC`), `.gin` (`Gnsu`) — audio banks/grains, layout TBD.
- `.dyn`, `.mxb`, `.evt`, `.mpf`, `.hoo`, `.fx`, `.loc`, `.csi`, locales — TBD.

## 4. Known unknowns / next format targets

1. Leaf-payload sub-formats inside chunks: geometry vertex/index
   layout (`CARS/*/GEOMETRY.BIN` leaves), texture encoding (`TEXTURES.BIN`
   leaves, likely DXT variants — milestone, blocks the viewer).
2. `.big` index region after the sample segments; `SCDl` sample codec.
3. JDLZ block decompression; VPAK TOC.
4. `.mus` song/chunk index + codec; `.abk`/`.gin` sample formats.
5. `*.loc`, subtitle files, attributes tables — text/table formats,
   probably easy early wins when frontend work starts.
