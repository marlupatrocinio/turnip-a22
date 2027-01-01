<div align="center">

# Turnip A22

**Mesa Turnip (Vulkan) for devices with the Qualcomm Snapdragon G2 Gen 2 / Adreno (TM) 22 GPU**
**(KGSL `chip_id 0x43030b00`, `gen7-11-0`).**

[![Build](https://github.com/marlupatrocinio/turnip-a22/actions/workflows/build.yml/badge.svg)](https://github.com/marlupatrocinio/turnip-a22/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/marlupatrocinio/turnip-a22)](https://github.com/marlupatrocinio/turnip-a22/releases/latest)
[![Mesa](https://img.shields.io/badge/Mesa-26.3.3-2b6cb0)](https://mesa3d.org)
[![Android](https://img.shields.io/badge/built%20for-API%2035-3ddc84)](https://developer.android.com)
[![Vulkan](https://img.shields.io/badge/Vulkan-1.4.363-e53e3e)](#validation)
[![License](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

</div>

---

A build of Mesa's open-source Turnip Vulkan driver, packaged as an Android
Vulkan HAL for [AdrenoTools](https://github.com/bylaws/libadrenotools)-based
front-ends (emulators and compatibility layers that load a custom GPU driver
per app). It does not replace the system driver and needs no root.

## Why use it

* **Made for this GPU.** Mesa only knows the Adreno 22 as a generic Adreno 735.
  This build identifies it exactly and fixes problems that show up only on it.
* **Fewer GPU errors.** Patch 0004 removes the `CP: AHB bus error` interrupts
  (about 255 per second in one game) that upstream Turnip causes on this GPU.
* **Less GPU work per frame.** Display buffers are compressed (UBWC): about
  6 % less GPU work per frame in BOTW (Eden).
* **Tested on real hardware.** Every release passes a device check before it
  is published, and releases since a22.5 also passed the Vulkan CTS render-pass group
  ([Validation](#validation)).
* **Reproducible.** Pinned inputs and deterministic packages: the published
  SHA-256 identifies the exact bytes you download.

## Quick start

1. Download `turnip-a22-<version>.adpkg.zip` from the
   [latest release](https://github.com/marlupatrocinio/turnip-a22/releases/latest).
2. Copy it to the device and import it, still zipped, in your front-end's GPU
   driver manager (see [Install](#install)).
3. Select it for the game and restart the front-end fully.

To check the download: `sha256sum -c SHA256SUMS.txt` (the file is attached to
the release).

## Supported hardware

The driver targets a GPU, not a specific device. It applies to any Android
device whose GPU reports:

| Field | Value |
|---|---|
| SoC | Qualcomm Snapdragon G2 Gen 2 (`SG6275P`) |
| GPU | Adreno (TM) 22, KGSL `chip_id 0x43030b00`, DT `qcom,adreno-gpu-gen7-11-0` |
| GMEM / UBWC | 1.5 MiB, UBWC 4.0, `highest_bank_bit` 16 |
| CPU ISA | ARMv8.6-A class (dotprod, fp16, i8mm, bf16), no SVE |

Mesa matches this GPU to its Adreno 735 profile; patch 0001 adds an
exact-match entry so it identifies as `Adreno (TM) 22` with the same
hardware profile.

**Test devices:**

| Device | Android | Kernel |
|---|---|---|
| Retroid Pocket G2 | 15 (SDK 35) | 6.1.115 |
| Anbernic RG DDS (dual screen) | 16 (SDK 36) | 6.1.162 |

Both run the same GPU, GPU firmware properties and register programming
([`docs/HARDWARE_TELEMETRY.md`](docs/HARDWARE_TELEMETRY.md), sections 7-8).
Other devices with the same SoC should use the same code path, but they are untested:
differences in kernel (KGSL) version, GPU firmware or Android version can
change behaviour. To check a device: `adb shell cat /sys/class/kgsl/kgsl-3d0/gpu_model`
should print `Adreno22`; `a22probe` (built by
[`scripts/build_probes.sh`](scripts/build_probes.sh)) prints the KGSL `chip_id`, and
[`scripts/device_test.sh`](scripts/device_test.sh) runs a functional check of a package.

**Android version:** the library is built against API 35 (Android 15) and is
tested on Android 15 and 16. The package declares `minApi` 35, so front-ends
refuse it on older Android versions.

## Current release: 26.3.3 (a22.7)

Mesa 26.3.3 plus eleven local patches:

| Patch | Purpose |
|---|---|
| `0001` | Exact device entry for `chip_id 0x43030b00` (name only; Adreno 735 profile unchanged) |
| `0002` | Build fix: POSIX flex/bison when cross-compiling for Android from Windows |
| `0003` | Build fix: path separators in freedreno's XML-include check on Windows |
| `0004` | On A7XX, write render-backend static registers on the BR thread only. Removes the `CP: AHB bus error` interrupts (about 255/s in a measured game) caused by BV-thread writes the hardware rejects. |
| `0010` | Requests Qualcomm UBWC compression for GPU-only Android buffers, including swapchain images allocated by the Android 15 loader. BOTW (Eden): about 6 % less GPU work per frame. a22.6 fixes garbage on mutable-format swapchains (e.g. Metroid Dread in Eden). Switch off with `debug.mesa.tu.ubwc.gpu.only=false`. |
| `0013` | UBWC also for swapchains written by compute shaders, so the display hardware can rotate them instead of SurfaceFlinger redrawing them on the GPU (about 0.55 ms less GPU time per frame where it applies). |
| `0014` | Keeps LRZ (early depth rejection) on for the rest of a pass when a fragment shader writes depth in a pass that cleared LRZ itself. Checked for correctness; no speed gain established (the one game measurement was within noise). |
| `0016` | Turns on Mesa's existing `ubwc_coherency_quirk` (used for the Adreno 750) for A22. Fixes wrong data when a shader reads back a compressed storage image. |
| `0017` | Backport of upstream Mesa ce116a01, 62c89fff and 98d11362: occlusion query results are written before the query is marked ready. |
| `0018` | Fast clear for `loadOp` CLEAR and `vkCmdClearColorImage`, adapted from upstream Mesa 7a43431e. Less GPU work for clears without tiling; no fps gain measured in games. |
| `0019` | Backport of upstream Mesa 88b01a7c, a1715ff7 and 2cf3bd78: cheaper pipeline and descriptor binds (about 9 % less driver CPU time per recorded draw with 0018, synthetic test). |

Release notes: [`docs/RELEASE_NOTES_a22.7.md`](docs/RELEASE_NOTES_a22.7.md).

### Artifacts

| File | Contents |
|---|---|
| `turnip-a22-26.3.3.adpkg.zip` | `meta.json` + stripped `libvulkan_freedreno.so` |
| `turnip-a22-26.3.3.debug.zip` | `libvulkan_freedreno.so.debug` (build-id matched) |
| `SHA256SUMS.txt` | hashes of both (archives are deterministic) |

## Install

Copy the `.adpkg.zip` to the device and import it, unextracted, in the
front-end's GPU driver manager, then select it:

* **Eden** (tested): *Settings → GPU → Install driver*
* **GameNative** (tested): container driver settings
* **Peanuts Native** (tested with Hogwarts Legacy): its custom GPU driver setting

Other AdrenoTools front-ends (e.g. Winlator) use the same package format but
have not been tested. Restart the front-end fully after switching drivers. The
driver reports device name `Adreno (TM) 22` and driver version 26.3.3. Removing
it is done in the same driver manager; nothing outside the app's private
storage is modified.

## Validation

Results for the a22.7 package, the same on both test devices:

| Check | Result |
|---|---|
| Functional gate ([`scripts/device_test.sh`](scripts/device_test.sh)) | pass - compute 64/64, image clear + resolve 262144/262144 pixels |
| `dEQP-VK.renderpasses.*` (Vulkan CTS 1.4.7.1, 81,687 cases) | 53,450 Pass, 28,215 NotSupported, 22 Fail; same as a22.6 |
| Image, clear, draw, query, depth and synchronization groups, plus a random sample of pipeline, binding and robustness cases (151,587 cases) | 100,736 Pass, 50,851 NotSupported, 0 Fail |
| AHB error interrupts under load | 0 (measured on a22.4; a22.3: about 2,000 per benchmark run) |
| Play check | Breath of the Wild (Eden Duo) and No Man's Sky (GameNative) render and run normally |

Only part of the Vulkan CTS is run (the full suite has 3.2 M cases). The 22 failures are `fragment_density_map ...
static_subsampled_4_4` cases and are the same in every build tested.

In-game measurements (45-150 s captures with
[`scripts/frametimes.py`](scripts/frametimes.py); details in
[`docs/FIELD_TEST_NMS.md`](docs/FIELD_TEST_NMS.md)):

| Title (front-end) | Observation |
|---|---|
| No Man's Sky (GameNative), 720p low | GPU-bound (95-98 % busy). 19-22 FPS after warm-up; repeated runs of the same driver varied by up to ±20 %, so single runs do not separate drivers. An earlier single-run comparison against the stock Qualcomm driver (31.8 vs 29.1 FPS, under different conditions) is in the same document. |
| Zelda: BOTW (Eden) | CPU-bound in Eden (~62-69 % GPU busy), 28-29 FPS at the game's 30 FPS cap, 7-8 % slow frames; driver changes tested so far stayed within run-to-run noise. |
| Hogwarts Legacy (Peanuts Native 0.1.11) | New benchmark title. First session (8.7 min, a22.4 + 0010, driver warning logging on): playable, with short freezes that are probably caused by the logging. A clean capture without logging will be the baseline for future comparisons. |
| Sleeping Dogs: Definitive Edition benchmark (GameNative) | 52-56 FPS, GPU clock limited by temperature (~910 MHz at 77-87 °C). Mesa renders DXVK/vkd3d games in sysmem mode by default; allowing GMEM (`TU_AUTOTUNE_ALGO=bandwidth`) cost about 35 % more GPU work per frame here. |

## Build from source

Linux (CI, WSL) or Windows (Git Bash):

```bash
./scripts/build_turnip_g2gen2.sh
# -> dist/turnip-a22-26.3.3.adpkg.zip, dist/turnip-a22-26.3.3.debug.zip, dist/SHA256SUMS.txt
```

Inputs are pinned in [`versions.env`](versions.env) (Mesa 26.3.3, NDK r28c,
API 35, glslang 16.6.0; the Mesa tarball's SHA-256 is verified); patches are in
[`patches/`](patches). Host setup: [`docs/DEV_SETUP.md`](docs/DEV_SETUP.md);
toolchain and cross file: [`docs/BUILD.md`](docs/BUILD.md). Test builds with
extra patches: [`patches/CONTEXT.md`](patches/CONTEXT.md).

Release gate before publishing (device connected over adb):

```bash
bash scripts/build_probes.sh
bash scripts/device_test.sh dist/turnip-a22-26.3.3.adpkg.zip
python scripts/run_deqp.py --driver dist/turnip-a22-26.3.3.adpkg.zip \
    --filter 'dEQP-VK.renderpasses.*' --out results/renderpasses
```

## Documentation

| Topic | Where |
|---|---|
| Build, dev setup, releasing | [`docs/BUILD.md`](docs/BUILD.md), [`docs/DEV_SETUP.md`](docs/DEV_SETUP.md), [`docs/RELEASING.md`](docs/RELEASING.md) |
| Validation and the CTS baseline | [`docs/VALIDATION.md`](docs/VALIDATION.md) |
| Measuring games and comparing drivers | [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md), [`docs/runbooks/`](docs/runbooks/CONTEXT.md) |
| Hardware facts | [`docs/HARDWARE_TELEMETRY.md`](docs/HARDWARE_TELEMETRY.md) |
| All reference docs | [`docs/CONTEXT.md`](docs/CONTEXT.md) |
| Repository map | [`AGENTS.md`](AGENTS.md) |

## Getting help

* **Bug or crash:** open an issue with the
  [driver bug report form](https://github.com/marlupatrocinio/turnip-a22/issues/new?template=bug_report.yml).
  Include the device, front-end and game, driver version, and a `logcat` taken
  while the problem happens.
* **Visual glitch:** say whether it also happens with
  `debug.mesa.tu.ubwc.gpu.only=false`; that tells compression bugs apart
  from others.
* **Questions:** [GitHub issues](https://github.com/marlupatrocinio/turnip-a22/issues).

## Contributing and maintainers

Maintained by [marlupatrocinio](https://github.com/marlupatrocinio). Bug reports
from other G2 Gen 2 devices are especially useful. Patch rules, test builds and
the validation every change needs are in [CONTRIBUTING.md](CONTRIBUTING.md).

## License

Project code: MIT ([`LICENSE`](LICENSE), [`NOTICE`](NOTICE)). Driver binaries are
Mesa builds (MIT). Qualcomm, Snapdragon and Adreno are trademarks of Qualcomm
Incorporated; this project is not affiliated with or endorsed by Qualcomm, Mesa
or any device manufacturer.
