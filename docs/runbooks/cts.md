# CTS run

Run Vulkan CTS (dEQP-VK) groups on a device against a package. The release gate and the baseline are in [../VALIDATION.md](../VALIDATION.md); this is how to run it.

## Inputs
- A package (`.adpkg.zip`) or a bare `libvulkan_freedreno.so`
- deqp-vk built by `scripts/build_deqp.sh` (output in `$DEQP_OUT`)
- `scripts/run_deqp.py`

## Steps
1. Close games and front-ends (they compete for the GPU and memory); keep the screen on.
2. Run one group per call:
   `python scripts/run_deqp.py --driver <pkg> --filter 'dEQP-VK.<group>.*' --out results/cts/<tag>/<group>`
   - switches: `--env NAME=value` (repeatable), e.g. `--env TU_DEBUG=gmem` to force GMEM
   - compare with an earlier run: `--baseline results/cts/<old>/<group>/results.csv`
3. For a change with a switch, run each group three ways: switch on, switch off, switch on with `TU_DEBUG=gmem`.
4. Large groups (render passes, ~60k cases) take hours: run them unattended and in the background.

The runner survives crashes: the case that was running is recorded as `Crash` and the run resumes after it.

## Reading the result
`summary.txt` per group. A new `Fail` or `Crash` compared with the baseline blocks promotion; `NotSupported` changes need a reason.

## Check
Every group in the plan has a `summary.txt`, and the diff against the baseline has no new Fail or Crash.
