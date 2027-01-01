# Experimental patches

Not applied by the release build (`scripts/build_turnip_g2gen2.sh` only reads
`patches/*.patch`). Build them for testing with:

```bash
EXTRA_PATCHES=patches/experimental DIST=dist-var/lrz PKG_NAME="Turnip A22 LRZ test" \
    PKG_PREFIX=turnip-a22-lrz ./scripts/build_turnip_g2gen2.sh
```

Use a separate `MESA_SRC` (or a fresh tree) for such builds; the patches are
stacked (0012 applies on top of 0011). 0015 conflicts with the released 0016, so
copy the patches you want to their own folder and point `EXTRA_PATCHES` there.

| Patch | What | Status |
|---|---|---|
| `0011` | LRZ for depth `loadOp` DONT_CARE: the LRZ clear value (1.0 / 0.0) is chosen from the depth direction of the pass's recorded draws. Falls back for mixed direction, secondaries, suspend/resume. Switch: `debug.mesa.tu.lrz.dont.care`. | Builds. Inactive in Sleeping Dogs DE (passes use secondaries / suspend-resume). |
| `0012` | A full-image `vkCmdClearAttachments` of depth before the first draw is treated like `loadOp` CLEAR for LRZ. Switch: `debug.mesa.tu.lrz.clear.at.start`. | Builds. BOTW (Eden): ~57 % of the cases converted, GPU work per frame unchanged (those passes are ~1.5 % of GPU time). |
| `0015` | No UBWC for storage images and 3D images on A22. With `TP_UBWC_FLAG_HINT` set, shader loads, stores and atomics on compressed images return wrong data (3D, arrays, cubes, some 2D formats). Also turns off the storage-swapchain UBWC from `0013`. The bug is present in a22.6. | Superseded by the released `0016`, which fixes the cause. No longer applies. |

`0013` and `0014` were promoted to the release in a22.6 (see
`docs/RELEASE_NOTES_a22.6.md`), `0016` to `0019` in a22.7 (see
`docs/RELEASE_NOTES_a22.7.md`).
