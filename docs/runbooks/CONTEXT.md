# runbooks - step-by-step procedures on a connected device

One job: the exact steps for work that runs on a test device, so a run can be repeated and compared. Each runbook is one procedure: what it needs, the steps, what it writes, how to tell it worked.

| Runbook | Use it to |
|---|---|
| [driver-and-props.md](driver-and-props.md) | install a driver package, set or clear `debug.mesa.*` switches |
| [game-benchmark.md](game-benchmark.md) | measure a game with its built-in benchmark or a fixed spot |
| [driver-ab.md](driver-ab.md) | compare two drivers or two switch settings fairly |
| [cts.md](cts.md) | run dEQP-VK groups against a package |

## Rules
- Runbooks do not name devices. A device-specific detail (which sensors are readable, screen layout) is stated as a condition: "if KGSL clock is not readable, ...".
- Anything that changes the device (installs, props, killing apps) is the owner's call: ask before each run.
- Raw output goes to `results/` (git-ignored); only conclusions reach tracked docs.

## Check
Each runbook lists its inputs as exact paths, and every script it names exists in `../../scripts/` or `../../tools/`.
