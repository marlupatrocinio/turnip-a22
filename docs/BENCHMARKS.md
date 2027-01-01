# Benchmarks

A small harness for tracking driver performance across releases and for
comparing render modes on this specific GPU. Source:
[`tools/probe/a22bench.c`](../tools/probe/a22bench.c).

## What it measures

| Test | What it stresses |
|---|---|
| 1920×1080 render, 32 full-screen draws, 120 frames | fill rate, tiled vs direct rendering, resolve cost |
| 1280×720 render, same draw count | same, at a resolution that fits fewer tiles |
| 64 MiB device-local buffer copy | memory bandwidth (read + write) |

The render path uses one RGBA8 attachment with `LOAD_OP_CLEAR`/`STORE_OP_STORE`
and no depth, so it measures the colour path and tiling/resolve behaviour, not
LRZ or early-Z.

## Method (important)

The GPU's `msm-adreno-tz` governor ramps clocks quickly and the first run after
idle is always slower. An early version of this harness showed a 13 % swing
between identical runs. The harness now:

1. warms up with continuous submissions for **2 seconds** before measuring;
2. records `clock_mhz` from KGSL for every measurement;
3. runs both resolutions and the copy test in the same process.

Run each mode twice, interleaved, and only compare samples taken at the **same
clock** (835 MHz on this device unless it throttles to 736 MHz).

```bash
bash scripts/build_probes.sh
adb push build/probe-tools/a22bench /data/local/tmp/
adb push dist/stage-A/libvulkan_freedreno.so /data/local/tmp/libvulkan_bench.so
adb shell "LD_LIBRARY_PATH=/data/local/tmp /data/local/tmp/a22bench /data/local/tmp/libvulkan_bench.so"
adb shell "TU_DEBUG=sysmem LD_LIBRARY_PATH=/data/local/tmp /data/local/tmp/a22bench /data/local/tmp/libvulkan_bench.so"
adb shell "TU_DEBUG=gmem LD_LIBRARY_PATH=/data/local/tmp /data/local/tmp/a22bench /data/local/tmp/libvulkan_bench.so"
adb shell "TU_AUTOTUNE_ALGO=prefer_sysmem LD_LIBRARY_PATH=/data/local/tmp /data/local/tmp/a22bench /data/local/tmp/libvulkan_bench.so"
```

Env knobs: `BENCH_FRAMES`, `BENCH_DRAWS`, `BENCH_WIDTH`, `BENCH_HEIGHT`.

## Baseline — 2026-11-11 (Mesa 26.3.0)

Measured at 835 MHz (governor settled). Values are ms/frame; lower is better.

| Mode | 1080p, 32 draws | 720p, 32 draws | 64 MiB copy |
|---|---|---|---|
| autotune (default) | 3.88 – 3.93 | 1.87 – 1.92 | 41.1 – 43.1 GB/s |
| `TU_AUTOTUNE_ALGO=prefer_sysmem` | 3.93 | 1.91 | 41.1 GB/s |
| `TU_DEBUG=sysmem` | 3.86 – 3.89 | 1.91 – 1.92 | 40.4 – 41.4 GB/s |
| `TU_DEBUG=gmem` | 3.91 – 4.32* | 2.13 – 2.18* | 36.6 – 38.7 GB/s* |

\* samples that landed at 736 MHz (DVFS) — not comparable with the 835 MHz rows.

## Pipeline creation (shader compile) cost

`a22bench` times `vkCreateGraphicsPipelines` for its two render passes
(1080p and 720p, same trivial shaders). Samples:

| Scenario | 1st pipeline | 2nd pipeline |
|---|---|---|
| fresh process, no cache env | 1.55 ms | 0.15 ms |
| fresh process again (same env) | 1.47 ms | 0.11 ms |
| `MESA_SHADER_CACHE_DIR=/data/local/tmp/sc`, 1st process | 1.58 ms | 0.12 ms |
| same, 2nd process | 1.64 ms | 0.12 ms |

Interpretation:

* Mesa's **in-process** cache works: the second pipeline for the same shader
  costs ~0.1 ms instead of ~1.5 ms.
* **Mesa's on-disk cache is off by default on Android**, so the next process
  pays the full cost again. `MESA_SHADER_CACHE_DIR` alone does not turn it on
  (rows above); `MESA_SHADER_CACHE_DISABLE=false` does.
* With it on, `a22cache` (200 distinct compute pipelines, 26.3.3 test build,
  3 rounds) gives:

  | Case | 200 pipelines |
  |---|---|
  | disk cache off | 652-653 ms |
  | on, first process | 708-711 ms |
  | on, second process | 5-7 ms |

  This is a shell test. It has not been tried inside a game, where the app needs
  a directory it can write to and may already keep its own `VkPipelineCache`.

### What would reduce stutter further

* A shader corpus (hundreds of distinct SPIR-V modules) to profile and optimize
  IR3 compile time — this is the only way to make a PGO or micro-optimization
  case for shader compilation. The two-shader benchmark here is too small for
  that.
* Front-end-side: pre-warm pipeline caches per title, as some Winlator builds
  already do.

## Driver CPU overhead (`a22cpu`, 2026-11-26)

[`tools/probe/a22cpu.c`](../tools/probe/a22cpu.c) measures only driver CPU
work, pinned to the Cortex-X4 (cpu7, 2.80 GHz), median of 9 runs after a
warm-up: per-draw recording (pipeline switch every 8 draws, descriptor set
with dynamic offset, push constants, viewport/scissor every 4 draws, vertex
buffer, draw), render pass begin+end with one draw, template descriptor
update, and the CPU side of `vkQueueSubmit`.

Two interleaved rounds per build (the spread between rounds of the same
build is 2-4 %, so smaller differences are noise):

| Build | record ns/draw | rp ns/pass | update ns | submit µs |
|---|---|---|---|---|
| a22.3 release | 168.9 / 165.5 | 1348 / 1250 | 12.4 / 12.4 | 4.1 / 5.7 |
| + patch 0004 | 168.2 / 168.8 | 1399 / 1296 | 12.4 / 12.4 | 4.2 / 5.6 |
| + 0004 + `-mtune=cortex-x4` | 166.0 / 164.7 | 1263 / 1294 | 12.3 / 12.2 | 5.7 / 5.7 |

* `-mtune=cortex-x4` (tuning only, ISA unchanged - never `-mcpu=cortex-x4`,
  which implies SVE) is ~1-2 % faster at recording: inside the noise.
* Patch 0004 has no CPU effect.
* Scale: ~165 ns per draw and ~1.3 µs per render pass. BOTW's trace window
  had ~9,000 draws and ~1,400 passes per second, i.e. roughly 3-4 ms of
  driver recording CPU per second - a small share of a frame. Most of
  BOTW's frame time is Eden's own emulation, not Turnip.

`a22cpu` is the benchmark for any further driver-CPU change (flags, LTO,
PGO, code changes).

## GPU micro-benchmark (`a22perf`, 2026-12-25)

[`tools/probe/a22perf.c`](../tools/probe/a22perf.c) times clears, image writes
and shader cases with GPU timestamps and prints a checksum of the output, so
two builds are compared for speed and correctness together. Results are
thousands of GPU cycles (time x clock), median of 3 alternating rounds, Retroid
Pocket G2. "Before" is the a22.7 test 3 build, "after" adds
patches 0016-0019. The output checksum is the same in every row.

| Case (1280x720 unless noted) | Before | After | Change |
|---|---|---|---|
| 24 passes with colour + depth `loadOp` CLEAR | 2887 | 538 | -81 % |
| same, 256x256 render area | 292 | 79 | -73 % |
| 24 x `vkCmdClearColorImage` | 967 | 496 | -49 % |
| 200 x `vkCmdClearAttachments`, 16x16 | 246 | 134 | -46 % |
| compute write, then read by blit (x4) | 1273 | 1112 | -13 % |
| four or twelve full-screen draws, five shaders | | | -1 to -9 % |
| compute writes without a read | | | within 1 % |
| 12 LOAD passes that touch one corner | 196 | 195 | same |

* The clear gain is for passes rendered in sysmem. With `TU_DEBUG=gmem` the
  pass clears are unchanged (they were already fast); only
  `vkCmdClearColorImage` gains.
* The draw and `vkCmdClearAttachments` cases gain only because each starts with
  a cleared pass.
* Scale: about 0.1 ms per cleared full-size 720p pass at 800-950 MHz.
* Upstream's version of the fast clear also turns off skipping of load/store
  for empty tiles. On A22 with `TU_DEBUG=gmem` that made the LOAD-pass case
  2.4x slower (458 to 1082), so 0018 keeps the skip.

Driver CPU cost on the same two builds (`a22cpu`, 3 alternating rounds):

| Build | record ns/draw | rp ns/pass | update ns |
|---|---|---|---|
| before | 164.3 / 167.0 / 166.5 | 1334 / 1313 / 1361 | 12.5 / 12.5 / 12.5 |
| after | 150.1 / 153.4 / 150.5 | 1132 / 1114 / 1184 | 12.4 / 12.4 / 12.4 |

These are synthetic cases. No fps gain was measured in games.

## What this says (and does not)

* Render-mode choice is **within noise** for this fill-bound workload on a
  1.5 MiB-GMEM part: sySMEM, GMEM and the autotuner land within ~1 % of each
  other at equal clock. The autotuner is not hurting anything here.
* The dominant variable is **GPU clock** (835 vs 736 MHz ≈ 10 % frame time),
  which is why the harness reports it and why earlier single-run comparisons
  were misleading.
* This is a synthetic workload. It says nothing about real titles, which have
  depth, LRZ, UBWC-compressed textures and many small draws; use it for
  release-over-release regression tracking, not for tuning drirc heuristics.
* A similar harness with depth attachments and many small draws would be needed
  to justify per-app `tu_autotune_algorithm` overrides. Until then, upstream's
  DXVK/VKD3D `prefer_sysmem` default stands.
