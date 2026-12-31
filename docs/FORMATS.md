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
- `00000000.256` is a BMP (autorun backdrop). `00000001.TMP`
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

## 3. Container/codec observations (first bytes)

| Format | First bytes (hex/ascii) | Where | Status |
|---|---|---|---|
| `.big` | `53 43 48 6c` (`SCHl`), then `20 00 00 00` | `SOUND/SPEECH/copspeech.big`, `SOUND/STREAMS/NISAudio.big` | only 2 files, ~190 MB each. **Hypothesis:** EA BIG-family archive; header/entry layout TBD in milestone |
| `.mus` | `fa ce a5 8c` + zeros | `SOUND/PFDATA/MW_Music.mus` (sole file, 534 MB) | music stream container; internal track/chunk layout TBD. |
| `.vp6` | `4d 56 68 64` (`MVhd`) + `36 50 56` (`6PV` chunk?) | `MOVIES/*.vp6` | EA VP6 video; decode likely out of scope until frontend needs it. |
| `.abk` | `41 42 4b 43` (`ABKC`) `01 01 01 00` | `SOUND/**/*.abk` (301) | audio bank (engine/voice/FX). Entry layout TBD. |
| `.gin` | `47 6e 73 75` (`Gnsu`) | `SOUND/ENGINE/*.gin` (160) | per-car engine sound grains; layout TBD. |
| `.bun` | no magic; repeating `40 13 80 …` pattern early in file | `TRACKS/*.BUN`, `GLOBAL/*.BUN`, `FRONTEND/*.BUN` | bundle container; possibly compressed streams inside ("@\x13\x80" repeats suggest chunked data). Layout TBD milestone4. |
| `.bin` | no magic; per-car bundles show similar `40 13 80` patterns | `CARS/*/*.BIN`, `TRACKS/L2RA/…`, minimaps `MINI_MAP_*.BIN`, `VINYLS.BIN` (some 0-byte) | generic per-system packs (geometry/textures/vinyls/minimaps). Sub-format per directory TBD. |
| `.lzc` | (not yet probed) | `GLOBAL/GlobalB.lzc`, `InGameB.lzc`, `gameplay.lzc`, `FRONTEND/FrontB.lzc` | **Hypothesis:** compressed companions of same-stem `.BUN`/`.bin` — loader likely tries `<name>.bin` then `<name>.lzc` (decompress). TBD. |
| `.dyn`, `.mxb`, `.evt`, `.mpf`, `.hoo`, `.fx`, `.loc`, `.csi`, locale ext | unprobed | various | TBD as subsystems need them. |

Recurring `40 13 80` byte pattern at the head of `GEOMETRY.BIN` and
`STREAML2RA.BUN` hints at a shared chunk framing used by several
binary packs — first thing to check in the milestone4 format work.
EA titles of this era commonly use a dictionary-based compression for
such streams; treat as hypothesis only until bytes confirm it.

## 4. Known unknowns / next format targets

1. `.bun`/`.bin` chunk framing + possible compression (blocks the
   track/car viewer — milestone).
2. `.big` (`SCHl`) entry table (blocks speech/NIS audio browsing).
3. Texture encoding inside `TEXTURES.BIN` / `GLOBAL/*TEX*.BIN`
   (likely DXT variants; confirm by dimensions in headers).
4. `.mus` song/chunk index + codec; `.abk`/`.gin` sample formats
   (EA ADPCM-family hypotheses to verify).
5. `gameplay.bin` structure — car/track tuning data likely lives here
   and in `CARS/<model>/` packs; needed for milestone physics tuning.
6. `attributes.bin`, `FE_ATTRIB.bin`, `*.loc` — text/table formats,
   probably easiest early wins for the asset browser.
