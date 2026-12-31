# Roadmap

Decisions locked in planning: first milestone = **asset loaders +
ImGui browser**; dependencies = system SDL3/Mesa + **vendored**
ImGui/stb_truetype (miniaudio, generated GLAD, stb_image on need);
extraction = pure-Python stdlib tools; **Linux first**, portable code.

| Area | Goal | Status |
|---|---|---|
| 0 | Repo base: git, GPL-2.0 `LICENSE`, `.gitignore`, `AGENTS.md` | ✅ (with milestone) |
| 1 | Unpack installer ISO into `game/`, inventory, docs base | ✅ done |
| 2 | C++20/CMake scaffold: `code/` layout, SDL3 platform driver, ImGui debug shell, miniaudio driver stub, null renderer | ✅ done |
| 3 | `IFileSystem` + BIG/bun/bin container readers; ImGui archive browser; `bigtool` list/extract for inspection | |
| 4 | Texture + mesh parsers; static car/track viewer behind `IRenderer` (OpenGL driver; Vulkan later) | |
| 5 | Gameplay: car data parsing, original arcade physics, chase camera, engine/music audio, frontend state machine | |
| 6+ | Polish, subtitles/movies (.vp6) as needed, network interface implementation if scoped | |

## milestone results (detail)

- `tools/extract_iso.py` (stdlib only): hand-written ISO9660/Joliet
  reader → disc mirror in `game/_iso/` (1,661 files, 85 MiB; the two
  payload zips are skipped there and unpacked directly from their ISO
  offsets). Both ZIP64 archives verified byte-exact against their
  central directories: 300 + 1,110 entries, 2,966,480,355 bytes.
- Installed layout assembled in `game/`: 1,413 payload files
  (2,974,115,949 bytes) + `speed.exe`, `server.dll`, `server.cfg`.
- `tools/inventory.py` → `docs/ASSET_INVENTORY.md` (paths, sizes,
  SHA-256; >200 MiB archives unhashed).
- Format census and first-bytes observations: `docs/FORMATS.md`.

## milestone results

- CMake presets (`debug`/`release`), C++20, binary at build root.
  Modules: `core` (log, math), `platform` (SDL3 window/input + GL 3.3
  core context), `render` (`IRenderer`; null + minimal GL
  clear/viewport drivers, Vulkan = fallback stub), `audio`
  (miniaudio driver: real device init, semantic-event counting),
  `fs` (loose-file `IFileSystem`), `net` (interface only), `game`
  (payload validation shell), `debugui` (ImGui panel: fps, renderer,
  audio, payload count, clear-colour picker, demo toggle), `app`
  (loop, fixed-step game ticks, `--smoke-test`).
- Vendored: ImGui 1.92.9b, miniaudio 0.11.26, stb_truetype `@21866938`
  (see `docs/BUILD.md`).
- Verified: Release + Debug builds warning-clean; `--smoke-test` finds
  the payload (1413 files) via autodetect, bad `--game-dir` exits 2;
  offscreen headless run of the GL+ImGui path (`--frames 60`) on Mesa
  GL 4.6 core. Gotcha found & fixed: SDL3 `SDL_Init` returns `bool`.

## Risks / open questions

- `.bun`/`.bin` internal framing and compression unknown — milestone
  starts with hexdump/Ghidra format work; viewer milestone depends on
  it. Mitigation: browser milestone only needs container
  listing, not full decode.
- Textures inside `TEXTURES.BIN` may need a custom decoder; budget a
  discovery spike in milestone
- Patch 1.3 (`nfsmwpatch1.3.zip` next to the ISO) not applied — base
  disc data is the reference. Revisit if format work shows versioned
  differences.
- Disk: `game/` ≈ 3.1 GB local-only; keep the ISO outside the repo.
