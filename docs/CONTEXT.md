# docs - reference shelf

One job: hold the stable reference for this driver. Open only the doc the task needs; never load the whole folder.

## Hardware and design
| Doc | Answers |
|---|---|
| [HARDWARE_TELEMETRY.md](HARDWARE_TELEMETRY.md) | measured facts about the SoC, GPU, display and kernel (Retroid G2, RG DDS) |
| [DRIVER_DESIGN.md](DRIVER_DESIGN.md) | how Mesa supports the A22 and why the driver is shaped as it is |
| [BUILD_INFO.md](BUILD_INFO.md) | provenance of the current release package |
| [artifacts/](artifacts/) | raw evidence linked from the docs (stock driver vkjson, screenshots) |

## Build and release
| Doc | Answers |
|---|---|
| [DEV_SETUP.md](DEV_SETUP.md) | one-time host setup (Windows Git Bash, Linux/WSL) |
| [BUILD.md](BUILD.md) | building the driver and its variants |
| [VALIDATION.md](VALIDATION.md) | the gate a package must pass: CTS, device tests |
| [RELEASING.md](RELEASING.md) | build -> gate -> tag -> publish |
| [REPO_STRUCTURE.md](REPO_STRUCTURE.md) | what belongs in git and what does not |

## Measurement
| Doc | Answers |
|---|---|
| [BENCHMARKS.md](BENCHMARKS.md) | the benchmark harness and how to compare render modes |
| [EMULATION_TUNING.md](EMULATION_TUNING.md) | turning a game session into evidence for a per-title override |
| [FIELD_TEST_NMS.md](FIELD_TEST_NMS.md) | No Man's Sky field test, release vs alternatives |
| [PGO.md](PGO.md) | profile-guided optimization (negative result) |
| [runbooks/](runbooks/CONTEXT.md) | step-by-step device procedures: driver and props, game benchmark, A/B, CTS |

## Bugs and upstream
| Doc | Status |
|---|---|
| [BUG-GMEM.md](BUG-GMEM.md) | forced GMEM corrupts rendering; workaround, root cause open |
| [BUG-CCU-CNTL.md](BUG-CCU-CNTL.md) | AHB errors from render-backend writes; fixed by patch 0004 |
| [UPSTREAM_V39.md](UPSTREAM_V39.md) | review of an upstream driver release |

## Release notes
[RELEASE_NOTES_a22.7.md](RELEASE_NOTES_a22.7.md) (current), [RELEASE_NOTES_a22.6.md](RELEASE_NOTES_a22.6.md), [RELEASE_NOTES_a22.5.md](RELEASE_NOTES_a22.5.md), [RELEASE_NOTES_a22.4.md](RELEASE_NOTES_a22.4.md).

## Check
Every link in this file resolves: `python -I _tools/links.py --skip src --skip build --skip reverse_turnip --skip winflexbison --skip py --skip glslang` exits 0 (the skips are local downloads and third-party trees). A new doc gets one row here in the same change.
