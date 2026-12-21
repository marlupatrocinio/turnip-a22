# Turnip A22 - agent entry

Mesa Turnip (Vulkan) for the Snapdragon G2 Gen 2 / Adreno A22 (chip_id `0x43030b00`, Adreno 735 class), shipped as an AdrenoTools `.adpkg.zip`. This file routes; content lives in the folders below.

## Where things live

| Path | What it holds |
|---|---|
| [README.md](README.md) | user-facing: install, current release, validation summary |
| [patches/](patches/CONTEXT.md) | the delta from Mesa; the folder a patch sits in is its status |
| [docs/](docs/CONTEXT.md) | reference: hardware, design, build, validation, bugs, release notes |
| `scripts/` | build, package, CTS runner, frame capture, A/B tools |
| `tools/probe/`, `tools/swaptest/` | on-device test programs |
| `.github/workflows/` | CI build, hardware gate, manual release |
| `versions.env` | pinned Mesa / NDK / glslang versions |
| `src/`, `build/`, `dist*/`, `results/` | local only (git-ignored): sources, build trees, packages, captures |
| `private/` | local only; if present, read `private/AGENTS.md` first |

## Route by task

| If you need to | Go to |
|---|---|
| build the release driver | [docs/BUILD.md](docs/BUILD.md), then `scripts/build_turnip_g2gen2.sh` |
| build a test or diagnostic variant | [patches/CONTEXT.md](patches/CONTEXT.md) |
| set up a dev machine | [docs/DEV_SETUP.md](docs/DEV_SETUP.md) |
| run something on a device (driver, props, benchmark, A/B, CTS) | [docs/runbooks/](docs/runbooks/CONTEXT.md) |
| validate a package (CTS, device gate) | [docs/VALIDATION.md](docs/VALIDATION.md) |
| measure a game or compare drivers | [docs/BENCHMARKS.md](docs/BENCHMARKS.md) |
| look up a hardware fact | [docs/HARDWARE_TELEMETRY.md](docs/HARDWARE_TELEMETRY.md) |
| cut a release | [docs/RELEASING.md](docs/RELEASING.md) |

## Hard rules

1. Commit, push and release only when the owner asks. Stage explicit paths, never `git add -A`.
2. Nothing from `private/`, `results/` or any git-ignored path goes into a tracked file, commit or release.
3. Mesa patches: no generated code comments; the Mesa tree's own `AGENTS.md` applies to its code.
4. A patch does not reach `patches/` (release) without passing [docs/VALIDATION.md](docs/VALIDATION.md).
5. Before running anything on a connected device that changes its state (installs, props, killing apps), ask.

## Environment gotchas

- Git on this checkout: `git -c safe.directory='*' ...`; do not change the global config.
- Windows builds: `tools/py/Scripts/ninja.exe` is a broken stub. Export `NINJA` pointing at the real `ninja.exe` (winget) before `scripts/build_turnip_g2gen2.sh`.
- Shell setup for Windows: `source scripts/win_env.sh`.
