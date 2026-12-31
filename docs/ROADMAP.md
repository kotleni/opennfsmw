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
| 3 | `IFileSystem` + BIG/bun/bin container readers; ImGui archive browser; `bigtool` list/extract for inspection | ✅ done |
| 4 | Texture + mesh parsers; static car viewer behind `IRenderer` (OpenGL driver; Vulkan later) | ✅ done |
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

## milestone results

- `.bun`/`.bin` = recursive `[u32 type][u32 size]` chunk stream
  (container flag `0x80000000`); reader in `code/fs/archive/`,
  validated byte-exact on all 669 non-empty payload files
  (STREAML2RA.BUN alone: 204,948 leaf entries). Leaf sub-formats
  (geometry/textures) are milestone
- `.big` = `SCHl…SCEl` sample-segment stream (80 segments decoded in
  copspeech + raw trailing region); `.lzc` = JDLZ (raw for now);
  VPAK = raw entry (TOC later). Details in `docs/FORMATS.md`.
- `ArchiveFileSystem` adapts any archive to `IFileSystem`.
  `bigtool list|extract|extract-all` built and verified against real
  files; ImGui archive browser (open/list/extract to
  `build/extracted/`) in the debug shell; smoke test checks 5 preset
  archives (exit 4 on failure).
- Bug found & fixed: loose-FS root containment broke on trailing
  separators (`absolute(".")`); now component-wise.

## milestone results

- Car geometry fully parsed: 36-byte vertices (pos/normal/color/uv)
  at the end of `0x134b01`, u16 indices in `0x134b03`; self-validating
  parser (0x11 prefixes + unit normals) — 911GT2: 95 parts, 30,459
  verts, 24,623 tris, zero skipped. See FORMATS 3.6.
- `IRenderer` gained meshes/textures/matrices/wireframe/capture;
  OpenGL driver (SDL proc-address loader, lambert shader) renders
  the merged car; `--viewer --car NAME` orbit camera (drag/wheel/R);
  `--screenshot` writes PNG (verified visually offscreen).
- Textures: JDLZ codec implemented (dual flag-stream algorithm;
  byte-identical on `.lzc`↔`.bin` pairs) and car textures decoded
  (911GT2: 10 DXT1/DXT3 streams with 156-byte trailers — FORMATS
  3.3/3.7). Viewer binds one texture (--texture); per-material
  binding is milestone
- Local-space parts (tires/brakes) render at the origin pending
  pivot-hierarchy decoding (FORMATS 3.6).

## milestone5c results (viewer finish + track loading)

- Pivot probe: `0x13401a` records and header matrices identified, but
  part→pivot linkage unresolved; front tires/brakes are placed by
  measured arch geometry instead (see FORMATS 3.6). Paint tint added.
- Track: STREAML2RA.BUN structure decoded (3305 zones, 20,377 solids,
  477 texture bundles). Parser rewritten around shading groups
  (per-effect strides 36/44/60, per-run vertex buffers, fill-by-offset
  alignment): 46,351 group parts, 19 solids skipped. Placement via
  scenery instances (77,783 parsed/resolved) — the full city renders
  coherently in `--track` mode (screenshot-verified: skyscrapers,
  highways, interchanges). Height grid built from placed parts.
  Track textures (raw DXT + TOC leaves) still pending.
- Next: VPAK decode, then drive mode on the track mesh.

## milestone results (drive mode + track textures)

- Track textures decoded (raw DXT bundles, 3,644 textures) and bound
  per part by hash; the city renders textured (screenshot-verified).
- Drive mode (`--drive`): arcade vehicle (engine/brake/drag,
  speed-tapered steering, grip/handbrake drift, ground following via
  sampleHeightBelow), chase camera, spawn search on the height grid,
  HUD speed readout. Verified by physics smoke simulation and an
  offscreen chase-camera screenshot (spawned in the stadium).
- VPAK decoded (`code/assets/src/vpak.cpp`): vault/chunk walk,
  PtrN fix-ups and VLT32 hashing; per-car tuning (mass, torque curve,
  gears, wheelbase, rim sizes) read from `attributes.bin` and applied
  to drive-mode vehicle params. Smoke-verified for 911gt2.
- World collision packs (`0x3B801`) parsed and used for driving
  ground/wall queries; grouped barriers excluded in free drive.
  Vehicle model rebuilt on the tuning data: torque curve, clutch,
  automatic gearbox, per-wheel tire forces, surface grip,
  speed-sensitive steering, aero drag/downforce. Synthetic tests
  verify launch, shifting, braking/reverse, and wall impacts.
- Suspension spring/damper/anti-roll wheel loads with body
  pitch/roll attitude, and per-corner wheel steer/spin visuals in
  drive mode. Synthetic checks: rest loads = static shares, dive
  ≈ −2° at 0.8g braking, roll ≈ 4° at 0.7g, handling metrics
  preserved.
- Remaining: full 6-DOF body dynamics, prop/vehicle collisions,
  audio.

## Risks / open questions

- Per-material texture binding needs the geometry↔texture hash/name
  linking.
- Textures inside `TEXTURES.BIN` may need a custom decoder; budget a
  discovery spike in milestone
- Patch 1.3 (`nfsmwpatch1.3.zip` next to the ISO) not applied — base
  disc data is the reference. Revisit if format work shows versioned
  differences.
- Disk: `game/` ≈ 3.1 GB local-only; keep the ISO outside the repo.
