# OpenNFSMW

Planned stack: SDL3 (windowing/input), OpenGL now / Vulkan later
(behind a renderer interface), ImGui for the dev/debug UI, miniaudio.
Everything sits behind driver interfaces (`code/render`, `code/audio`,
`code/fs`, `code/platform`, …) so backends can be swapped.

## Status: milestone — car geometry viewer

The installer ISO parses as ISO9660/Joliet with two numbered ZIP64
payload archives (`0compressed.zip`, `1compressed.zip`). Both are
unpacked into the gitignored `game/` directory:

```bash
python3 tools/extract_iso.py     # disc mirror -> game/_iso/, payload -> game/
python3 tools/inventory.py       # regenerate docs/ASSET_INVENTORY.md
```

1,413 payload files (~2.8 GiB): `CARS/`, `TRACKS/`, `SOUND/`,
`MOVIES/`, `GLOBAL/`, `FRONTEND/`, … plus the original `speed.exe`
from the disc root. See `docs/ASSET_INVENTORY.md` for the full list
with SHA-256 hashes, and `docs/FORMATS.md` for what is known about
each format so far.

The milestone C++ scaffold (SDL3 platform, OpenGL/null renderer
drivers, miniaudio driver, loose-file FS, ImGui debug shell) builds
and runs against that payload:

```bash
cmake --preset release && cmake --build --preset release
./build/release/opennfsmw --smoke-test   # headless check incl. archive presets
./build/release/opennfsmw                # windowed debug shell (Esc closes)
./build/release/bigtool list game/CARS/911GT2/GEOMETRY.BIN
```

milestone decoded the `.bun`/`.bin` recursive chunk-stream format
(669 files validated) and `.big` SCHl sample segments; milestone adds
the car geometry parser (36-byte vertices, 911GT2: 95 parts /
24,623 tris), the JDLZ codec, DXT texture decoding, and an orbit
viewer (`--viewer --car 911GT2`), verified with offscreen
screenshots. See `docs/FORMATS.md`.

## Docs

- `docs/BUILD.md` — prerequisites and commands
- `docs/ARCHITECTURE.md` — subsystem/driver design
- `docs/FORMATS.md` — reverse-engineered file format notes
- `docs/ROADMAP.md` — development history
- `AGENTS.md` — contribution/code rules (read before coding)

## License

Code: GPL-2.0-only (see `LICENSE`). Game data remains © Electronic
Arts; it is never distributed with this project.
