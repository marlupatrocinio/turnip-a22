# Experimental patches

Not applied by the release build (`scripts/build_turnip_g2gen2.sh` only reads
`patches/*.patch`). Build them for testing with:

```bash
EXTRA_PATCHES=patches/experimental DIST=dist-var/lrz PKG_NAME="Turnip A22 LRZ test" \
    PKG_PREFIX=turnip-a22-lrz ./scripts/build_turnip_g2gen2.sh
```

Use a separate `MESA_SRC` (or a fresh tree) for such builds; the patches are
stacked (0012 applies on top of 0011).

| Patch | What | Status |
|---|---|---|
| `0011` | LRZ for depth `loadOp` DONT_CARE: the LRZ clear value (1.0 / 0.0) is chosen from the depth direction of the pass's recorded draws. Falls back for mixed direction, secondaries, suspend/resume. Switch: `debug.mesa.tu.lrz.dont.care`. | Builds. Inactive in Sleeping Dogs DE (passes use secondaries / suspend-resume). |
| `0012` | A full-image `vkCmdClearAttachments` of depth before the first draw is treated like `loadOp` CLEAR for LRZ. Switch: `debug.mesa.tu.lrz.clear.at.start`. | Builds. BOTW (Eden): ~57 % of the cases converted, GPU work per frame unchanged (those passes are ~1.5 % of GPU time). |

| `0013` | Swapchain images with `STORAGE` usage may be UBWC when the GPU supports UBWC storage images (`supports_uav_ubwc`, true on A22). Applies on top of `0010`; AHB allocations keep the old rule. No switch. | RG DDS, `tools/swaptest`: rotated compute-written frames go from SurfaceFlinger GPU composition to the display's inline rotator (RenderEngine 1.55 → 1.00 ms per frame), 0 bad pixels, correct on screen. Candidate build: RGBA8, RGBA16F, A2B10G10R10 all UBWC + inline rotator, 0 bad px; RGB565 has no storage support; BGRA8 window buffers crash SurfaceFlinger on the RG DDS even linear (a22.5), unrelated to the patch. |

| `0014` | When a fragment shader writes depth (or has side effects) in a primary command buffer whose pass cleared LRZ itself (not reused, not resuming), LRZ is skipped for those draws instead of invalidated for the rest of the pass. Diag 0104 without the switch. | a22lrz 0 bad px; dEQP fragdepth/depth/fragment_operations/pipeline.monolithic.depth*: 6794 pass, 0 fail (with the 0104 switch on). Hogwarts: −1.3 % GPU time per frame at one view. |

`0013` and `0014` are independent of `0011`/`0012` and of each other; the
a22.6 candidate build uses `0013` + `0014`. Full render-pass dEQP has not been
run on them yet.
