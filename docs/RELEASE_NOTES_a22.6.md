# Turnip A22 26.3.1 (a22.6) - release notes

Fix and performance release for devices with the Snapdragon G2 Gen 2 /
Adreno A22. Same Mesa base as a22.5 (26.3.1).

## What changed since a22.5

**Fix: garbage on screen with mutable-format swapchains (patch 0010).**
Games whose swapchain allows format changes (for example Metroid Dread in
Eden) showed block-shaped garbage with a22.5: gralloc allocated a UBWC buffer,
but Turnip laid it out as linear. A swapchain buffer imported with Qualcomm's
compressed modifier now always uses the tiled UBWC layout. The workaround
from the a22.5 notes (`debug.mesa.tu.ubwc.gpu.only false`) is no longer
needed.

**New patch 0013: UBWC for compute-written swapchains.** Swapchain images
with `STORAGE` usage were always linear. A22 supports UBWC storage images, so
they are now compressed too (AHardwareBuffer allocations keep the old rule).
On a rotated portrait panel this lets the display hardware turn the frame
instead of SurfaceFlinger redrawing it on the GPU:

| Compute-written 1200×720 swapchain, `tools/swaptest`, 60 fps | Before | 0013 |
|---|---|---|
| Composition of the game layer | GPU (SurfaceFlinger) | display hardware, inline rotator |
| SurfaceFlinger GPU time per frame | 1.549 ms | 1.004 ms |
| Pixel check | 0 bad | 0 bad |

Tested formats: RGBA8, RGBA16F, A2B10G10R10 (compressed, 0 bad pixels).
RGB565 has no storage support, so it is unaffected.

**New patch 0014: LRZ kept for depth-writing shaders in fresh passes.** When
a fragment shader writes depth in a pass that cleared its own LRZ buffer,
LRZ (early depth rejection) is now skipped for just those draws instead of
being turned off for the rest of the pass. No speed gain is established: the
one measurement (Hogwarts Legacy, same view, 15.79 → 15.59 ms GPU time per
frame) is within run-to-run noise. *(Corrected after release: these notes
first listed it as a 1.3 % gain.)*

**Package metadata:** `packageVersion` 6.

## Validation of this exact package (26.3.1 + 0001-0004 + 0010 + 0013 + 0014)

Run on the Anbernic RG DDS (Android 16), the project's second test device
from this release on.

| Check | Result |
|---|---|
| Functional gate (`scripts/device_test.sh`) | pass: compute 64/64, image clear + resolve 262144/262144 pixels |
| `dEQP-VK.renderpasses.*` (Vulkan CTS 1.4.7.1, 81,687 cases) | 53,450 Pass, 28,215 NotSupported, 22 Fail, 0 GPU resets; no new failure compared with a22.5 |
| Depth / LRZ CTS groups (fragdepth, depth, fragment_operations, pipeline.monolithic.depth*) | 6,794 Pass, 0 Fail |
| Play check | Hogwarts Legacy (Peanuts Native) and BOTW render and run normally; the 0010 fix was checked in Metroid Dread (Eden) with the same patch |

## Install

Download `turnip-a22-26.3.1.adpkg.zip` and `SHA256SUMS.txt` from the release,
check the hash, and import the zip unextracted in the front-end's GPU driver
manager. Restart the front-end fully after switching drivers.

## Known issues (unchanged)

* BGRA_8888 window buffers that SurfaceFlinger has to draw itself can crash
  it on some firmware, with any driver (seen in a test app, not in a game).
* With GMEM forced (`TU_DEBUG=gmem`, a debug mode), a few dozen
  `pipeline.monolithic.depth*` cases fail at random on one test device, a
  different set in each run; a22.5 does the same, and each case passes when
  run on its own. Normal rendering does not use this mode.
* The 22 `fragment_density_map ... static_subsampled_4_4` CTS failures are
  the same as in every earlier build.
