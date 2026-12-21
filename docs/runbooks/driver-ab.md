# Driver A/B

Decide whether driver (or switch setting) B is faster or more efficient than A, without fooling ourselves with heat and run-to-run noise.

## Inputs
- Two packages, or one package and a switch, set up per [driver-and-props.md](driver-and-props.md)
- One measurement: [game-benchmark.md](game-benchmark.md) for games, `scripts/magic_ab.sh`-style probe rounds for synthetic tests, `scripts/tu_trace_summary.py` for per-pass GPU time

## Steps
1. Write down beforehand what would count as a win (metric and size), and the noise you already know for this measurement.
2. Alternate: A, B, A, B (at least two runs each). Never all A then all B: the device warms up over a session.
3. Same start temperature for every run (cool down between runs), same settings, same spot.
4. Prefer a switch in one package over two packages: the binary is identical, only the code path changes. Prefer GPU-side metrics (GPU timestamps, load x clock per frame) over fps when the game is capped or heat-limited.
5. Record every run, including the ones that look wrong, in the run's `NOTES.md`.

## Verdict
- A difference smaller than the spread between runs of the same driver is a tie.
- A win must hold in each pair (A1 vs B1, A2 vs B2), not only on average.
- Write the verdict in the idea's record (owner's private experiment shelf) and, for released changes, in the release notes.

## Check
The notes show alternating order, start temperatures, and the per-run numbers the verdict rests on.
