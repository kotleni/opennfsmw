# Build

## Prerequisites

Extraction needs only Python 3 (standard library alone —
no pip packages, no `sudo`).

Later work (the CMake/C++ scaffold) will additionally
need, on Arch Linux: `cmake`, `gcc` or `clang`, system **SDL3** and
Mesa OpenGL. Small libraries are vendored (see table below), not
installed. Ghidra (optional, for format research on `speed.exe`) is
used standalone; its project database stays outside the repo.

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

Not yet scaffolded. Intended setup: CMake presets, C++20, `Debug`/
`Release`, binaries `opennfsmw` (engine) and small tools linking the
same `code/fs` readers. This section gets real commands once the
scaffold lands.

## Vendored dependencies

Policy: system SDL3/Mesa only; everything small vendored into
`thirdparty/` at a pinned version with its upstream license, never
modified in place (see `AGENTS.md`). Entries appear here as they land:

| Library | Version | Source | License | Used by |
|---|---|---|---|---|
| — (none vendored yet) | | | | |
