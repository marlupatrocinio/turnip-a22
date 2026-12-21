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

`0013` and `0014` were promoted to the release in a22.6 (see
`docs/RELEASE_NOTES_a22.6.md`).
