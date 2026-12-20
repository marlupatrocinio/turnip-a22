# Turnip A22 26.3.1 (a22.5) - release notes

Performance release for devices with the Snapdragon G2 Gen 2 / Adreno A22
(tested on the Retroid Pocket G2). Same Mesa base as a22.4 (26.3.1).

## What changed since a22.4

**New patch 0010: UBWC compression for GPU-only Android buffers.** Buffers
that only the GPU touches (no CPU access, no storage use, not protected,
common colour formats) are now allocated with Qualcomm's UBWC compression,
which cuts memory traffic when they are rendered and displayed. This covers:

* swapchain images: Android 15's Vulkan loader takes their usage from the
  AHardwareBuffer format query, not from the older gralloc usage calls, so
  the patch adds UBWC there (only if a test allocation with UBWC succeeds);
* AHardwareBuffer-backed images the driver allocates itself, with one retry
  without UBWC if the compressed allocation fails;
* the legacy gralloc0/gralloc1 swapchain usage queries.

Switch it off with `adb shell setprop debug.mesa.tu.ubwc.gpu.only false`
(or the `TU_UBWC_GPU_ONLY=false` environment variable), then restart the app.

| Measured on the G2 (a22.4 vs a22.4 + 0010) | Off | On |
|---|---|---|
| BOTW (Eden), 2 × 2 alternating 60 s runs: GPU work per frame | 21.75 Mcycles | 20.40 Mcycles (−6.2 %) |
| BOTW (Eden): FPS / GPU busy / GPU temperature | 26.80 / 64.8 % / 78.3 °C | 27.16 / 61.6 % / 77.0 °C |
| Sleeping Dogs DE benchmark (GameNative) | no change: the display buffers are allocated by the app, not the driver | |

GPU work per frame = mean(GPU clock × busy) / FPS. It is the
measurement used here because BOTW in Eden sits at its 30 FPS cap, where
FPS barely moves.

**Package metadata:** `minApi` is now 35 (Android 15), the only version the
library is built for and tested on; `packageVersion` 5.

**Not in this release:** two LRZ (early depth rejection) patches were built
and tested but showed no measurable gain; they are kept in
`patches/experimental/` and are not applied to the release build.

## Validation of this exact package (26.3.1 + 0001-0004 + 0010)

Package `turnip-a22-26.3.1.adpkg.zip`, sha256
`5f049533a23301ead4b0f0b98ca27c20bd48b3031a1bff43e550892d0f654612`, on the
Retroid Pocket G2 (Android 15, kernel 6.1.115), 2026-12-06:

| Check | Result |
|---|---|
| Build: Mesa checksum, patches 0001-0004 + 0010 apply | clean |
| Device gate (`scripts/device_test.sh`) | PASS - compute 64/64, clear+resolve 262144/262144 |
| `dEQP-VK.renderpasses.*` (81,687 cases) | 53,450 Pass, 22 Fail, 28,215 NotSupported - **0 new failures** vs a22.4 |
| dEQP glsl/ubo/ssbo/texture/memory subset (86,057 cases), patch 0010 on a22.4 | identical to a22.4 on every shared case, 0 Fail |
| dEQP AHardwareBuffer cases (166), patch 0010 on a22.4 | identical to a22.4 |
| Play check: BOTW (Eden), Sleeping Dogs DE (GameNative) | renders and runs normally |

## New benchmark title: Hogwarts Legacy (Peanuts Native)

Hogwarts Legacy running on Peanuts Native 0.1.11 (a Switch recompiler that
loads custom drivers) is added as a heavy GPU test title. Initial session,
a22.4 + 0010 with driver warning logging on (8.7 min including loading):
the game is playable, with short freezes that are probably caused by the
logging (about 140,000 warnings per minute). The most frequent driver
warnings, kept as a reference for future patches:

| Warning (TU_DEBUG=perf) | Count |
|---|---|
| LRZ skipped for a draw: fragment shader writes depth / has side effects | 386,314 |
| LRZ disabled for the pass: same cause, depth direction not yet known | 87,821 |
| LRZ disabled for the pass: depth write with ALWAYS / NOT_EQUAL | 44,130 |
| LRZ write disabled: stencil may kill fragments | 24,682 |
| GMEM disabled: `VK_EXT_attachment_feedback_loop_layout` | 13,136 |

A capture without logging is the baseline for comparing future releases.

## Known issue found after release: mutable-format swapchains (fixed in patch 0010)

With a22.5, apps that create their swapchain with mutable formats (flags
`MUTABLE_FORMAT | EXTENDED_USAGE`, `0x108`) show block-pattern garbage on
screen. Found with Metroid Dread in Eden Duo 1.4.2 on the RG DDS (both
screens). Cause: for a mutable image without a usable format list, Turnip
forces a linear layout, while 0010 had already asked gralloc for a UBWC
buffer. The driver then marked the image compressed but laid it out linear,
with no space for the compression metadata.

Fix (now part of `patches/0010`): when an imported buffer is UBWC
(`DRM_FORMAT_MOD_QCOM_COMPRESSED`), the driver always uses the tiled UBWC
layout the buffer was allocated with. Verified on the RG DDS: Metroid Dread
renders correctly on both screens with 0010 on, and the buffers stay
`RGBA_8888_UBWC` on the display hardware path. Workaround for a22.5:
`adb shell setprop debug.mesa.tu.ubwc.gpu.only 0`, then restart the app.

## Install

Import `turnip-a22-26.3.1.adpkg.zip` in the front-end's driver manager
(Eden: Settings → GPU → Install driver; GameNative: container driver
settings) and select it; it reports `Turnip Adreno (TM) 22`, driver version
26.3.1. Restart the front-end fully after switching drivers.

## Known issues (unchanged)

* Forcing GMEM (`TU_DEBUG=gmem`, `TU_AUTOTUNE_ALGO=prefer_gmem`) corrupts BOTW;
  the default autotuner renders correctly. See `docs/BUG-GMEM.md`.
* 22 `fragment_density_map ... static_subsampled_4_4` dEQP failures (rarely
  used feature).
