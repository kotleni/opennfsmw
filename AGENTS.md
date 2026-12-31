# AGENTS.md — working rules for OpenNFSMW

Open-source compatible engine for the most wanted game
engine. Original code only, written from observed file formats and
behaviour. The original game's data files are required at runtime,
exactly like OpenMW requires Morrowind files; they are never part of
this repository.

## Hard rules

- **Never commit game data.** `game/` is gitignored. No EA assets,
  binaries, text excerpts, or decompiled code in the repo — not even
  "small samples". Synthetic fixtures only.
- **Clean room.** Ghidra may be used on `game/speed.exe` to learn file
  formats and behaviour; record findings semantically in
  `docs/FORMATS.md`. Never copy decompiled EA code, strings beyond
  short format identifiers, or UI/layout resources.
- **Game assets are EA copyright.** Our code is GPL-2.0 (`LICENSE`).
  `game/` content stays local to each developer's machine.

## Code rules

- C++20, CMake. Target Linux first; keep code portable — platform
  specifics only inside `code/platform/`.
- **Files ≤ 500 lines** (aim ~300). Split by responsibility.
- **Comments only where needed**: non-obvious invariants, format
  offsets, maths. No narration comments. One SPDX line per file:
 `// SPDX-License-Identifier: GPL-2.0-only`.
- **Abstraction/drivers for everything.** Subsystems sit behind
  interfaces in `code/<subsystem>/`; concrete drivers are the only
  files including third-party headers:
 - render: `IRenderer` → OpenGL now, Vulkan later (same interface)
 - audio: `IAudioEngine` → miniaudio backend
 - fs: `IFileSystem` → loose files + archive mounts (BIG etc.)
 - platform: window/input → SDL3 backend
 - network: interface only until multiplayer is scoped
  Game/assets code must not include SDL/GL/miniaudio headers directly.
- Selection happens once, in `code/app/` config/factories — e.g.
  `createRenderer(RenderAPI::OpenGL)`.

## Dependencies: vendored on need

- System: SDL3, Mesa/OpenGL. Everything small is **vendored** into
  `thirdparty/` at a pinned version with its upstream `LICENSE`:
  ImGui, stb_truetype, and later miniaudio (`miniaudio.h`), generated
  GLAD loader, stb_image, … on need.
- Never modify files inside `thirdparty/`; wrappers/patches live in
  `code/`. Record every vendored lib in the table in `docs/BUILD.md`.
- ImGui bundles its own `imstb_truetype.h`: our vendored
  `stb_truetype.h` implementation goes in exactly one TU inside the
  render text module, never included alongside ImGui headers.
- Python tools (`tools/`) use the **standard library only**.

## Layout

```
code/        engine (app, core, platform, render, audio, fs, assets,
             game, debugui, net)
tools/       extract_iso.py, inventory.py (+ later C++ asset tools)
docs/        BUILD, ARCHITECTURE, FORMATS, ROADMAP, ASSET_INVENTORY
thirdparty/  vendored libs (pinned, with LICENSEs) — added from milestone
game/        extracted original data — gitignored, never commit
build/       CMake build dir — gitignored
```

`code/` CMake scaffold landed in milestone (`code/assets` follows in
milestone); driver implementations live next to their subsystem, e.g.
`code/render/gl/`, `code/audio/miniaudio/`, `code/platform/src/` (SDL).

## Workflow

- Formats: when you reverse a chunk of a format, update
  `docs/FORMATS.md` in the same change — observed magic, offsets,
  confidence level ("confirmed" vs "hypothesis").
- After changing extraction or `game/` contents, regenerate
  `docs/ASSET_INVENTORY.md` with `tools/inventory.py`.
- Verify extractor changes with `--dry-run` first, then a full run;
  both ZIP payloads must match their central-directory byte counts.
- **Branches/commits:** no remote. Develop on `dev`; `master` stays at
  the last completed milestone baseline. Agents commit their own changes,
  one focused commit per logical change, in Conventional Commits style:
  `type(scope): summary` — e.g. `feat(resources): unpack installer ISO`,
  `feat(render): add GL mesh submission`, `docs(formats): note .big header`,
  `chore(build): bump vendored ImGui`. Types: `feat`, `fix`, `docs`,
  `refactor`, `test`, `chore`.
