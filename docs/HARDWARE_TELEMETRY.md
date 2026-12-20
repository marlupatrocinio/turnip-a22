# Hardware telemetry — Snapdragon G2 Gen 2 (Adreno A22)

All values below were read live from serial `MC94528AQF092401436`
(Retroid Pocket G2, Moorechip) over ADB on 2026-11-10, with read-only sysfs,
`getprop`, `/proc` and KGSL ioctls. Nothing was written to the device except
files under `/data/local/tmp`.

Raw probe: [`tools/probe/a22probe.c`](../tools/probe/a22probe.c) (KGSL ioctls +
Vulkan HAL enumeration).

## 1. Platform identity

| Property | Value |
|---|---|
| `ro.product.model` / `ro.product.device` | Retroid Pocket G2 / `pineapple` |
| `ro.soc.model` | `SG6275P` |
| `ro.board.platform` | `pineapple` |
| `/sys/devices/soc0/chip_id` | `SGP_LAMMA` |
| `/sys/devices/soc0/machine` | `SG_CLIFFS7P` |
| `/sys/devices/soc0/sku` | `SG_CLIFFS7P-1-AB` |
| `/sys/devices/soc0/soc_id` | `700` |
| `/sys/devices/soc0/chip_family` | `0x94` |
| `/sys/devices/soc0/platform_version` | `65536` |
| `/sys/devices/soc0/revision` | `1.0` |
| `ro.build.fingerprint` | `qti/pineapple/pineapple:15/AQ3A.250226.002/eng.RPG2.20260123.180002:user/dev-keys` |
| Android | 15 (SDK 35), security patch 2025-03-05, vendor image 14 |
| Kernel | `6.1.115-android14-11-maybe-dirty` (built with clang 17.0.2) |
| Boot state | `ro.boot.verifiedbootstate=orange`, `flash.locked=0` (unlocked, dev-keys image) |

## 2. GPU identity (KGSL)

Device-tree node: `/sys/class/kgsl/kgsl-3d0/device/of_node/compatible`

```
qcom,adreno-gpu-gen7-11-0   qcom,kgsl-3d0
```

`/sys/class/kgsl/kgsl-3d0/gpu_model` = **`Adreno22`**

`KGSL_PROP_DEVICE_INFO` ioctl (`struct kgsl_devinfo`):

| Field | Value | Meaning |
|---|---|---|
| `chip_id` | **`0x43030b00`** | the ID Mesa's device table matches against |
| `device_id` | `0x00000001` | |
| `gpu_id` | `0` | |
| `mmu_enabled` | `1` | |
| `gmem_sizebytes` | **`1572864`** (1.5 MiB) | on-chip tile memory |
| `gmem_gpubaseaddr` | `0x0` | |

Other KGSL properties:

| Property | Value |
|---|---|
| `KGSL_PROP_UBWC_MODE` | `0x4` (UBWC 4.0) |
| `KGSL_PROP_HIGHEST_BANK_BIT` | `16` |
| `KGSL_PROP_UCHE_GMEM_VADDR` | `0x1000000` |
| `KGSL_PROP_GPU_VA64_SIZE` | `0x4000000000` (256 GiB) |

Misc sysfs: `bus_split=1`, `hwcg=1`, `ifpc=1`, `acd=1`, `lm=0`, `lpac=0`,
`popp=0`, `preemption=1`, `ft_policy=0xC2`, `reset_count=43`, `temp≈29.2 °C`,
`throttling=0`, `gpu_busy_percentage≈3 %`.

### GPU clocks

`gpu_available_frequencies` (Hz): `255 353 500 633 684 736 835 900 950` MHz,
9 power levels; `default_pwrlevel=8`, `max_gpuclk=950 MHz`; idle clock 736 MHz
at the time of capture; governor `msm-adreno-tz`.

### GPU firmware

`/vendor/firmware` contains:

```
gen71100_sqe.fw      <- 7.11.0 SQE microcode (also used by Adreno 735)
gen71100_gmu.bin
gen71100_zap.mbn
gen70900_sqe.fw / gen70900_aqe.fw / gmu_gen70900.bin   (sibling generation)
```

The `gen71100` firmware name and the DT compatible string both confirm that this
is the **7.11.0 GPU generation**, i.e. the Adreno 735 microarchitecture, not a
new/different GPU family.

## 3. CPU

| Cluster | Cores | Part | Max clock |
|---|---|---|---|
| Efficiency | 4 | `0xd80` = Cortex-A520 | 1.90 GHz |
| Performance | 3 | `0xd81` = Cortex-A720 | 2.61 GHz |
| Prime | 1 | `0xd82` = Cortex-X4 | 2.80 GHz |

`/proc/cpuinfo` features (arm64): `fp asimd aes pmull sha1 sha2 crc32 atomics
fphp asimdhp cpuid asimdrdm jscvt fcma lrcpc dcpop sha3 sm3 sm4 asimddp sha512
asimdfhm dit uscat ilrcpc flagm sb paca pacg dcpodp flagm2 frint i8mm bf16 dgh
bti ecv afp`

→ ARMv8.6-class ISA with dotprod/fp16/i8mm/bf16/crypto/LSE, **no SVE/SVE2**.
`dalvik.vm.isa.arm64.variant = kryo300`.

## 4. System

| Item | Value |
|---|---|
| RAM | 7,492,216 kB total (~7.5 GiB) |
| Display | 1080×1920, density 360 |
| GPU thermal zones | `gpuss-0..3`, ~29 °C idle |
| EGL | `Qualcomm, Adreno (TM) 22, OpenGL ES 3.2 V@0762.31` |

## 5. Stock Qualcomm Vulkan driver (`cmd gpu vkjson` / `dumpsys gpu`)

| Field | Value |
|---|---|
| `deviceName` | `Adreno (TM) 22` |
| `vendorID` / `deviceID` | `0x5143` / `0x43030B00` |
| `apiVersion` | 1.3.0 (4206592) |
| Driver build | `ae801e1e7c`, `I15873b352d`, 2025-01-03, compiler E031.45.02.23 |
| `subgroupSize` | 64 |
| `maxComputeWorkGroupInvocations` | 1024 |
| `maxStorageBufferRange` | 128 MiB |
| `timestampPeriod` | 52.083 ns |
| `maxImageDimension2D` | 16384 |

## 6. Turnip (this project) on the same device

| Field | Value |
|---|---|
| `deviceName` | `Turnip Adreno (TM) 22` |
| `apiVersion` | 1.4.363 |
| `driverVersion` | `0x06803000` |
| `vendorID` / `deviceID` | `0x5143` / `0x43030b00` |
| `subgroupSize` | 128 |
| `maxComputeWorkGroupInvocations` | 2048 |
| `maxStorageBufferRange` | 128 MiB |
| Memory heap | 1 heap, 5487 MiB (`DEVICE_LOCAL`) |
| Device extensions | 170 |

Differences worth knowing versus the stock blob: Turnip exposes Vulkan 1.4.363
vs 1.3.0, twice the compute invocations per workgroup, and 128-wide subgroups
instead of 64.

## 7. Second device: RG DDS (2026-12-19)

A second G2 Gen 2 handheld (`ro.product.model` = `RG DDS`) was read the same
way (getprop, `/proc`, readable sysfs, KGSL ioctls via `a22probe`, and a
register-write capture with `liba22cap`). Raw data: `results/info/rgdds-*.txt`
and `results/cap/cap_{stock,tu}_dds.txt` (not committed).

### Identical to the Retroid Pocket G2

| Item | Value |
|---|---|
| SoC | `SG6275P`, `soc_id` 700, `chip_id` `SGP_LAMMA`, `sku` `SG_CLIFFS7P-1-AB`, `chip_family` `0x94`, revision 1.0 |
| GPU | `Adreno22`, KGSL `chip_id` `0x43030b00`, GMEM 1536 KiB, UBWC mode `0x4`, highest bank bit 16 |
| Timestamps | 52.083 ns period |
| CPU clocks | A520 1.90 GHz, A720 2.61 GHz, X4 2.80 GHz; same feature flags as section 3 |
| Register programming | static and "magic" registers written by the stock driver and by Turnip are identical on both devices; only size- and address-dependent registers differ |
| Turnip a22.5 | loads and enumerates unchanged (`Turnip Adreno (TM) 22`, Vulkan 1.4.363, 171 device extensions) |

### Different

| Item | RG DDS | Retroid Pocket G2 |
|---|---|---|
| CPU cores | 3 × A520, 4 × A720, 1 × X4 | 4 × A520, 3 × A720, 1 × X4 |
| RAM | 11,594,028 kB (~11.6 GB); Turnip heap 8491 MiB | ~7.5 GB; Turnip heap 5487 MiB |
| Display | 720×1200, density 240, 60 Hz | 1080×1920, density 360 |
| Android | 16 (SDK 36), security patch 2026-04-05, vendor image 14 | 15 (SDK 35), patch 2025-03-05, vendor image 14 |
| Kernel | `6.1.162-android14-11` | `6.1.115-android14-11` |
| Stock driver | `V@0762.47`, compiler E031.45.02.29, built 2026-02-19, Vulkan `driverVersion` `0x802fa02f`; exposes a second 4095 MiB heap | `V@0762.31`, compiler E031.45.02.23, built 2025-01-03, `driverVersion` `0x802fa01f` |
| Updatable driver | `com.qualcomm.qti.gpudrivers.pineapple.api34` (versionName 0.1.0) registered as pre-release game driver; the system driver is in use | not recorded |
| KGSL sysfs | `gpuclk`, `gpu_busy_percentage`, `temp`, frequency lists and devfreq are permission-denied to the shell; `gpuss-0..3` thermal zones are readable | readable |

### Consequences

* Driver work measured on one device applies to the other: same GPU, same
  firmware-visible properties, same register programming.
* The newer stock driver programs the same tuning registers as the 2025 one,
  so it offers no new register values to test.
* On the RG DDS, clock-normalised benchmarks (fps per MHz) are not possible
  from the shell; use GPU timestamps (`a22passes`) and the `gpuss` thermal
  zones instead.
* GPU results from the two devices are not directly comparable in games: the
  RG DDS screen has about 42 % of the Retroid's pixels (864,000 vs 2,073,600).

## 8. RG DDS display pipeline and dual screens (2026-12-20)

Read from `dumpsys display` / `dumpsys SurfaceFlinger` (HWC3 + SDM sections),
idle and with a dual-screen 3DS game running in the bundled Azahar-RF.
Manufacturer per `ro.product.*.manufacturer`: Anbernic.

### Screens

| | Display 0 "Built-in Screen" (HWC 0, port 131) | Display 2 "HDMI Screen" (HWC 5, port 132) |
|---|---|---|
| Panel | 720×1200 portrait, used rotated (1200×720), 320.8 dpi | 720×960 portrait, used rotated (960×720) |
| Mode | video mode, 60 Hz only (`DynFPS:false`, no QSync/VRR, no partial update) | same |
| Timing | v_total 1263, pixel clock 61.5 MHz; vsync **pacesetter** | v_total 1150, pixel clock 52.0 MHz; vsync **follower** (separate timing, not phase-locked) |
| Android role | default display, hosts tasks | `FLAG_PRESENTATION` + `FLAG_OWN_CONTENT_ONLY`, `canHostTasks=false`: an app on display 0 draws here through a second surface |
| Colour | mode 9 (Display P3), `persist.sys.sf.color_saturation=1.5` applied as a DPU colour matrix (no GPU cost) | same |

### Composition

* Game frames go straight to display hardware planes (`DEVICE`/`SDE`) as
  `RGBA_8888_UBWC` on both screens. The DPU has an inline rotator
  (`Rot-inl`), so an unrotated 1200×720 frame is turned 90° during scanout
  at no GPU cost; Azahar-RF instead pre-rotates (buffer 720×1200, transform 0).
* Display 0 always has a GPU-composited client target for the rounded-corner
  overlay (`ScreenDecorHwcOverlay`, `DISPLAY_DECORATION` rejected by the RC
  hardware → `CLIENT`). SurfaceFlinger's RenderEngine (stock GLES driver) draws
  it when the screen content changes; it accounts for most of display 0's
  ~3,100 missed frames since boot (display 2: ~100). Firmware behaviour, not
  fixable from the Vulkan driver.
* SF settings: `latch_unsignaled=1`, `auto_latch_unsignaled=1`, GL backpressure
  on, app/SF durations 13.67/10.5 ms, 3 framebuffer buffers.

### Dual-screen game measurement (Azahar-RF, its bundled Turnip)

* Both windows 300 frames / 5 s (60 fps each), host GPU busy 16–21 %,
  2.7–3.5 ms GPU per vblank at 3× internal resolution; presenting costs
  0.13 ms (top) and 0.08 ms (bottom) a frame.
* Two swapchains presented from two threads. The log shows ~50/s
  `dequeueBuffer timed out` warnings, mostly from the second-window thread:
  the app polls `vkAcquireNextImageKHR` with a short timeout and the Android
  loader logs every miss. App pacing design, harmless; no frames dropped.

### Other device facts

* Firmware sets `ro.anbernic.feature.turnip=true`; Azahar-RF ships its own
  Turnip (`/vendor/priv-app/Azahar-RF/lib/arm64/libvulkan_freedreno.so`).
* ~30 emulators preinstalled under `/vendor/priv-app`; dual-screen launcher
  `com.anbernic.ddslauncher`.
* CPU governor `walt` with raised floors: A520 ≥ 1.23 GHz, A720 ≥ 1.50 GHz,
  X4 ≥ 1.65 GHz.
* Thermal: separate `ddr`, `gpuss-0..3`, `cpuss`, `nsphvx`/`nsphmx`, `video`
  zones; cooling devices include `devfreq-3d00000.qcom,kgsl-3d0` (8 steps),
  `ddr-cdev` (9), and `display-fps` (16), so the firmware can lower the
  refresh rate when hot.
* Apps are also denied GPU clock files (`vendor_sysfs_kgsl_gpuclk`), not only
  the shell.

### Driver consequences

* Nothing in the display path needs a device-specific Turnip change: both
  screens accept Turnip's compressed swapchain buffers directly.
* One general rule matters more on portrait-panel devices (this one and the
  Retroid, 1080×1920 portrait): Mesa's Android code requests a UBWC
  swapchain only when the image has no `STORAGE` usage
  (`vk_android_ubwc_allowed`). A22 supports UBWC storage images
  (`supports_uav_ubwc`). An app that writes its swapchain with compute gets
  linear buffers: more memory bandwidth at scanout, and the inline rotator
  may not take them, which would push rotation onto the GPU through
  SurfaceFlinger. Candidate change: allow UBWC for storage swapchain images
  when the device has `supports_uav_ubwc` (tested below).

### Storage-swapchain test (2026-12-20)

`tools/swaptest` is a no-Java test app: it loads a Turnip HAL from its own
APK, drives the window through `VK_ANDROID_native_buffer` by hand, writes
each 1200×720 frame with a compute shader (swapchain usage
`STORAGE | TRANSFER_SRC`), does not pre-rotate, and checks frame 120
pixel by pixel. Diag patch 0106 adds the switch
`debug.mesa.vk.android.ubwc.storage`.

| | Current rule (storage → linear) | Storage allowed UBWC |
|---|---|---|
| Gralloc usage from the driver | `0x100` | `0x10000100` (UBWC bit) |
| Buffer format seen by HWC | `RGBA_8888` | `RGBA_8888_UBWC` |
| Game layer composition | `DEVICE/CLIENT`: rejected, GPU-composited by SurfaceFlinger every frame | `DEVICE/DEVICE` on `Rot-inl-1` (inline rotator) |
| SurfaceFlinger RenderEngine time per frame (timestats, 15 s, 60 fps) | 1.549 ms | 1.004 ms |
| SurfaceFlinger frame duration | 3.433 ms | 3.073 ms |
| Compute write of the frame (app) | 0.286 ms | 0.279 ms |
| Pixel check | 0 bad | 0 bad |
| On screen (seen on the device) | | correct: landscape, red square top left, checkerboard over the gradient, white bar moving left to right |

Per-format run with the a22.6 candidate (release patches + `0013` + `0014`),
`tools/swaptest` with `debug.swaptest.format`:

| Format (HAL) | Storage image support | UBWC | Pixels | Composition |
|---|---|---|---|---|
| RGBA8 (1) | yes | yes | 0 bad | `DEVICE/DEVICE`, inline rotator |
| RGBA16F (22) | yes | yes | 0 bad | `DEVICE/DEVICE` `RGBA16161616F_UBWC`, inline rotator |
| A2B10G10R10 (43) | yes | yes | 0 bad | `DEVICE/DEVICE` `RGBA_1010102_UBWC`, inline rotator |
| RGB565 (4) | no | — | — | not reachable with storage usage |
| BGRA8 (5) | yes | yes | — | **SurfaceFlinger aborts** |

BGRA8: SurfaceFlinger's RenderEngine aborts with "Unable to generate SkImage"
(SIGABRT, display stack restarts) when it has to draw the layer. A control
run with a22.5, where the same storage swapchain is linear (`ubwc_bit=0`),
crashes the same way, so the cause is a BGRA_8888 window buffer reaching
GPU composition on this firmware, not UBWC or the patch. The test app sets
the HAL format itself; whether Android's Vulkan loader ever hands apps a
BGRA_8888 window buffer on this build was not checked.

So on this panel the current rule costs about 0.55 ms of GPU time per frame
(≈3 % of a 60 fps frame) plus a full extra read and write of every frame,
for any app that creates its swapchain with storage usage and leaves the
rotation to the system. The remaining ~1.0 ms per frame is the rounded-corner
overlay that display 0 composites on the GPU in every case.

* Light dual-screen workloads leave the GPU mostly idle (≈20 % busy), so
  CPU and power behaviour matter more than GPU speed for 3DS/DS emulation.
