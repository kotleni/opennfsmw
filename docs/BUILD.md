# Build

## Prerequisites

milestone extraction needs only Python 3 (standard library alone —
no pip packages, no `sudo`).

The C++ build needs, on Arch Linux: `cmake`, `gcc` or
`clang`, system **SDL3** and Mesa OpenGL — that's all. Small libraries
are vendored (see table below), not installed. Ghidra (optional, for
format research on `speed.exe`) is used standalone; its project
database stays outside the repo.

## Extracting the game data

You need the original the most wanted game (2005) installer ISO.
Default location searched by the tool:

```
/mnt/dump/Downloads/<game>
```

Override with `--iso`. Commands (from repo root):

```bash
python3 tools/extract_iso.py --dry-run   # list everything, write nothing
python3 tools/extract_iso.py             # full extraction into game/
python3 tools/inventory.py               # -> docs/ASSET_INVENTORY.md
```

Resulting layout inside the gitignored `game/`:

| Path | Contents |
|---|---|
| `game/_iso/` | Mirror of the disc (ISO9660/Joliet), incl. `Support/`, `DirectX/`, `AutoRun/`, small `*.TMP` files. The `<n>compressed.zip` payloads are *not* copied here by default. |
| `game/<PAYLOAD>/…` | Unpacked payload of both ZIP64 archives (`CARS/`, `TRACKS/`, `SOUND/`, `MOVIES/`, `GLOBAL/`, `FRONTEND/`, `NIS/`, `LANGUAGES/`, `CREDITS/`, `MEMCARD/`, `SUBTITLES/`) — 1,410 entries, 2,966,480,355 bytes. |
| `game/speed.exe`, `game/server.dll`, `game/server.cfg` | Loose disc-root runtime files placed next to the payload (per `common_filelist.txt` on the disc). |

Extractor options: `--iso PATH`, `--out DIR` (default `game/`),
`--dry-run`, `--iso-only`, `--zip-only`, `--keep-zips`.
Re-running is safe: files are overwritten.

Disk: ~3.1 GB written. The ZIP parts are read directly from their
offset inside the ISO (no multi-GB intermediates).

## C++ build

```bash
cmake --preset release            # or: debug
cmake --build --preset release
./build/release/opennfsmw --smoke-test   # headless check, then exit
./build/release/opennfsmw                # windowed (Esc closes)
```

Plain-cmake equivalent: `cmake -S . -B build/release
-DCMAKE_BUILD_TYPE=Release && cmake --build build/release`. The
executable lands at the build-dir root (`build/<preset>/opennfsmw`).

Run options (`--help`): `--game-dir PATH` (strict; otherwise
autodetected from `$OPENNFSMW_GAME_DIR`, `./game`, `<exe>/game`,
`<exe>/../game`), `--renderer null|gl|vulkan`, `--frames N` (auto-quit
after N frames), `--smoke-test` (null renderer + audio init attempt +
game-dir validation; exit 0 = payload found, 2 = no/invalid game dir;
no audio device is *not* a failure).

Headless GL check without a display:
`SDL_VIDEODRIVER=offscreen ./build/release/opennfsmw --frames 60`.

Archive tool:

```bash
./build/release/bigtool list game/CARS/911GT2/GEOMETRY.BIN
./build/release/bigtool extract game/GLOBAL/GLOBALA.BUN 0 out.bin
./build/release/bigtool extract-all game/GLOBAL/GLOBALA.BUN build/extracted/GLOBALA.BUN
```

The debug shell's **Archive browser** panel opens game-relative
archives, lists chunk entries, and extracts the selected entry to
`build/extracted/<archive>/<entry>`. `--smoke-test` also opens five
preset archives (.bun/.bin/.big/VPAK/.lzc) and verifies first-entry
reads; exit code 4 = archive check failed, 5 = car parse failed.

Car viewer:

The interactive default since milestone is the car viewer (drag to
orbit, wheel zoom, R reset); `--no-viewer` gives the empty debug shell:

```bash
./build/release/opennfsmw                                  # viewer + debug panel (Esc closes)
./build/release/opennfsmw --no-viewer                      # empty shell: archive browser only
SDL_VIDEODRIVER=offscreen ./build/release/opennfsmw --frames 30 --screenshot build/car.png
./build/release/opennfsmw --track --cam-target 0,-150 --dist 600 --screenshot build/map.png
./build/release/opennfsmw --smoke-test --track             # parse track + height-grid check
./build/release/opennfsmw --drive                          # drive the car on the track (WASD/Space/R)
```

Track mode renders `TRACKS/STREAML2RA.BUN` placed by scenery
instances (77,783 instances; textures not yet decoded — raw DXT
TOC pending, see FORMATS 3.8). `--dist`/`--cam-target`/`--pitch`
override the orbit camera (target height snapped to the grid).

Textures are decoded (JDLZ + DXT1/DXT3) and bound per part by
material hash (geometry `0x134012` → trailer hash). `--texture NAME`
forces one texture for all parts, `--texture NONE` gives clay
shading. Only the best LOD (`_A`) per part group is rendered and
`DAMAGE*` variants are hidden unless `--damage` is given.
Tire/brake parts render at the origin (pivot transforms pending,
FORMATS 3.6); template textures look dark without paint tinting.

## Vendored dependencies

Policy: system SDL3/Mesa only; everything small vendored into
`thirdparty/` at a pinned version with its upstream license, never
modified in place (see `AGENTS.md`). Entries appear here as they land:

| Library | Version | Source | License | Used by |
|---|---|---|---|---|
| Dear ImGui | 1.92.9b (`f1cc2ae`) | github.com/ocornut/imgui tag `v1.92.9b` | MIT (`thirdparty/imgui/LICENSE.txt`) | `code/debugui` (+ SDL3/OpenGL3 backends; examples/docs/misc excluded) |
| stb_truetype | `21866938` (nothings/stb HEAD at pin time) | github.com/nothings/stb | public domain / MIT (`thirdparty/stb/LICENSE`) | reserved: render text module |
| stb_image_write | `21866938` (same pin) | github.com/nothings/stb | public domain / MIT | `--screenshot` PNG writer (app) |
| miniaudio | 0.11.26 | github.com/mackron/miniaudio tag `0.11.26` | public domain / MIT-0 (in-file) | `code/audio` driver |

Update procedure: replace the vendored tree with the new pinned
snapshot, bump this table, rebuild. Never patch inside `thirdparty/`.
