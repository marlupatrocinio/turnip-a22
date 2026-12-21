# Game benchmark

Measure one game on one driver so the run can be compared with others. Pair it with [driver-ab.md](driver-ab.md) when comparing.

## Inputs
- Driver and switches set up per [driver-and-props.md](driver-and-props.md)
- `scripts/frametimes.py` (frame pacing from SurfaceFlinger, plus KGSL clock/load/temp where readable)
- `scripts/thermal_log.sh` (thermal zones, where KGSL sysfs is not readable)
- Fixed game settings recorded in the run's `NOTES.md` (front-end, wrapper, translation layer, resolution, V-Sync)

## Steps
1. Cool down: wait until the hottest GPU zone is near idle temperature (`adb shell cat /sys/class/thermal/thermal_zone*/temp`), screen on, charger state the same as other runs.
2. Owner starts the game and stops at the benchmark menu (or at the fixed spot).
3. Find the game's layer: `adb shell dumpsys SurfaceFlinger --list`. Use the layer the game draws on, not its SurfaceView parent; front-ends that render into a child layer (e.g. GameNative's `gndrm-scanout#N`) create it only after the game starts.
4. Start the captures, then tell the owner to start:
   - `python scripts/frametimes.py --pkg <package> --layer '<layer>' --seconds <run length + 10> --label <driver>-run<N> --out results/games/<game> --stop-file results/games/<game>/STOP`
   - if KGSL clock is not readable: `./scripts/thermal_log.sh start`
5. When the owner reports the end: `touch results/games/<game>/STOP`; `./scripts/thermal_log.sh stop results/games/<game>/<driver>-run<N>-temp.txt`.
6. Record in `results/games/<game>/NOTES.md`: date, driver, switches, settings, the game's own result (avg / max / min), capture summary (fps, share of slow frames), temperatures (start / avg / max).

## Reading the result
- Fps follows GPU clock. If the clock is readable, compare GPU work per frame (load x clock / fps), not fps.
- If only temperature is readable, compare runs with similar start temperatures; heat state can move the average by ~10 %.
- One run is not a result: see [driver-ab.md](driver-ab.md) for how many.

## Check
`NOTES.md` has every field in step 6, and the capture CSV and temperature log sit next to it.
