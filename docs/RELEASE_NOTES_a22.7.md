# Turnip A22 26.3.3 (a22.7) - release notes

Mesa update for devices with the Snapdragon G2 Gen 2 / Adreno A22. It moves
the driver from Mesa 26.3.1 to 26.3.3 and fixes a storage image bug. Expect
the same fps as a22.6 in games.

## What changed since a22.6

**Mesa 26.3.1 → 26.3.3.** Two upstream bug-fix releases
([26.3.2](https://docs.mesa3d.org/relnotes/26.3.2.html),
[26.3.3](https://docs.mesa3d.org/relnotes/26.3.3.html)). Fixes in the parts
this driver uses:

* Descriptor sets: a use-after-free and wrong alignment after a pool reset.
* Query results: copying them now waits for pending writes.
* Android kernel driver (KGSL): timestamp waits on a single queue.
* Shader compiler: several fixes, including shaders that failed to compile.
* Multisampled 16-bit colour (4444 and 1555 formats): correct resolves in
  tiled rendering.
* `VK_EXT_pipeline_robustness` is now reported to apps.

**Fix: wrong data in compressed storage images (patch 0016).** Shaders that
wrote and then read some UBWC-compressed images could get wrong data. a22.6
has this bug. A22 now uses the cache flush that Mesa already applies on the
Adreno 750. Found with the Vulkan CTS; no affected game is known.

**Occlusion query ordering (patch 0017).** Three later upstream Mesa changes,
backported: a query is marked ready only after its result is written. On the
RG DDS, waiting for a query could rarely return a wrong count (also in a22.6);
this no longer happens in 59 repeats of the CTS group.

**Less driver overhead (patches 0018, 0019).** Faster screen clears when
rendering without tiling, and about 9 % less driver CPU time per draw in a
synthetic test. 0018 adapts an upstream Mesa feature to A22; 0019 backports
three upstream changes. No fps gain was measured in games.

**Package metadata:** `packageVersion` 7.

## Validation of this exact package (26.3.3 + 0001-0004 + 0010 + 0013 + 0014 + 0016-0019)

Run on both test devices, the Retroid Pocket G2 (Android 15) and the Anbernic
RG DDS (Android 16). Both gave the same result in every row.

| Check | Result on each device |
|---|---|
| Functional gate (`scripts/device_test.sh`) | pass: compute 64/64, image clear + resolve 262144/262144 pixels |
| `dEQP-VK.renderpasses.*` (Vulkan CTS 1.4.7.1, 81,687 cases) | 53,450 Pass, 28,215 NotSupported, 22 Fail; same as a22.6 |
| Image, clear, draw, query, depth and synchronization groups, plus a random 30,000 pipeline, binding and robustness cases (151,587 cases) | 100,736 Pass, 50,851 NotSupported, 0 Fail |
| CTS with GMEM forced (58,935 cases) | 41,700 Pass, 17,229 NotSupported, 6 Fail (same known group as the 22) |
| Occlusion query group, 59 repeats | 0 Fail |
| Play check (test build of the same code) | Breath of the Wild and No Man's Sky render normally on the RG DDS; a couple of days of daily use without a crash |

## Install

Download `turnip-a22-26.3.3.adpkg.zip` and `SHA256SUMS.txt` from the release,
check the hash, and import the zip unextracted in the front-end's GPU driver
manager. Restart the front-end fully after switching drivers.

## Known issues (unchanged)

* BGRA_8888 window buffers that SurfaceFlinger has to draw itself can crash
  it on some firmware, with any driver (seen in a test app, not in a game).
* The 22 `fragment_density_map ... static_subsampled_4_4` CTS failures are
  the same as in every earlier build.
