# Architecture

Principle: **every subsystem behind an interface, concrete drivers at
the edges.** Game code talks to abstract services; backends (OpenGL
today, Vulkan tomorrow; SDL3; miniaudio; loose files vs archives) are
selected once in `code/app/`. This keeps the engine testable headless
(a null renderer + in-memory FS) and makes each future backend a
drop-in addition rather than a rewrite.

```
            ┌──────────── code/app ────────────┐
            │  main, config, loop, factories   │
            └──────┬───────────────┬───────────┘
                   │               │
        ┌──────────▼──────┐ ┌──────▼───────────────┐
        │  code/game      │ │  code/debugui (ImGui)│
        │ world, physics, │ └──────────┬───────────┘
        │ camera, states  │            │
        └──┬────┬────┬────┘            │
   ┌───────▼┐ ┌─▼────▼──┐ ┌─────────▼─────────────┐
   │ render │ │  audio  │ │ assets (parsers)      │
   │ IRenderer│ IAudio… │ │ big/bun/bin/mus/…     │
   └────┬───┘ └────┬────┘ └───────────┬───────────┘
   ┌────▼──────────▼──────────────────▼───────────┐
   │ fs: IFileSystem = loose + archive mounts     │
   │ platform: IWindow/IInput (SDL3 impl)         │
   │ core: log, math, time, events                │
   └──────────────────────────────────────────────┘
   drivers: render_gl (+render_vk later), audio_miniaudio,
            platform_sdl3, fs_loose, fs_big …
```

## Subsystems

| Module | Responsibility | Driver(s) |
|---|---|---|
| `code/app` | entry point, config (game dir autodetect: `./game`, `-game-dir`), fixed-timestep loop, backend factories | — |
| `code/core` | logging, own math (Vec3/Mat4/Quat), time, event queue | none (header-light, portable) |
| `code/platform` | window creation, input events, GL context | `platform_sdl3` (SDL3) |
| `code/render` | scene submission, meshes/textures, draw | `render_gl` (OpenGL via SDL proc-address loader, lambert shader), `render_null` (headless), Vulkan later behind same `IRenderer` |
| `code/audio` | music/SFX playback, streaming | `audio_miniaudio` |
| `code/fs` | virtual FS: mount loose dirs and archive files, list/read entries | loose; archives (chunk-stream `.bun/.bin`, `.big` SCHl segments, JDLZ/VPAK raw) behind `openArchive` + `ArchiveFileSystem` |
| `code/assets` | format parsers producing engine-side data (car geometry submeshes; texture inventory — pixels pending JDLZ) | pure parsers, no GL/SDL headers |
| `code/game` | world, arcade vehicle physics (original model, tuned by observation), camera, frontend state machine | — |
| `code/debugui` | ImGui panels: asset/archive browser, scene stats, cvars | ImGui + SDL3/OpenGL backends |
| `code/net` | multiplayer interface placeholder | none yet |

## Key design decisions

- **Filesystem first.** The milestone3 milestone is loaders + ImGui
  asset browser, so `IFileSystem` and archive readers land before any
  real rendering. Tools (`bigtool` etc.) reuse the same `code/fs` and
  `code/assets` code as the engine.
- **Parsers are backend-free.** Assets parse into plain structs;
  uploading to GPU/audio happens in the drivers. Parser unit
  verification uses synthetic buffers, never EA data.
- **Vendored small deps** (ImGui, stb_truetype, miniaudio.h, generated
  GLAD) in `thirdparty/`, pinned, unmodified; wrappers in `code/`.
  SDL3/Mesa stay system packages.
- **Linux first**, portable code: OS calls only in `platform/`.
- **Clean room:** formats/behaviour are documented in
  `docs/FORMATS.md` from observation (hexdump + Ghidra on
  `speed.exe`); no EA code or assets enter the repo.

Status: done — extraction, scaffold, archive readers +
browser, car geometry parser + viewer (textures pending the JDLZ
codec; pivot transforms pending). See `docs/ROADMAP.md`.
