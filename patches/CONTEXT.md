# patches - the delta from Mesa, shelved by status

One job: hold every change we make to Mesa. Where a patch sits is its status; no other file keeps a patch list.

## Shelves

| Folder | Status | Applied by the release build |
|---|---|---|
| `patches/*.patch` (top level) | released | yes, in number order (`scripts/build_turnip_g2gen2.sh` globs this level only) |
| `experimental/` | candidate: builds, under test | no; results per patch in [experimental/README.md](experimental/README.md) |
| `diag/` | diagnostic: switches and logging for investigations, never shipped | no |
| `optional/` | user-facing alternative build (e.g. force sysmem) | no |

Numbers: `0001`-`0099` driver changes (released or experimental), `0100`+ diagnostics; a number is not reused across those. `optional/` keeps its own numbering (its `0003` is unrelated to the released `0003`).

## Inputs
- Reference (every run): `../versions.env` (the Mesa version every patch targets)
- Reference (every run): `../docs/BUILD.md` (build script options)
- Working (this run): the patch being written or promoted

Do NOT load: `../src/` trees, other shelves' patches unless they stack under yours.

## Process
1. Write the patch against a fresh Mesa tree from `build/mesa.tar.xz` with the released patches applied.
2. No generated code comments in the patch (Mesa policy); a Mesa commit made from it needs the `Generated-by: LLM` trailer.
3. Test build: `MESA_SRC=<fresh tree> EXTRA_PATCHES=patches/<shelf> WORK=build/<name> DIST=dist-<name> PKG_NAME="..." PKG_PREFIX=... ./scripts/build_turnip_g2gen2.sh`. Use a separate `MESA_SRC` per variant. Diagnostic patches may stack: check the ones below yours apply first.
4. Promote by moving the file: `diag/` or new -> `experimental/` (add a row to its README) -> top level (released) only after the check below.

## Outputs
- the `.patch` file on its shelf; a test package in `dist-<name>/` (git-ignored)

## Check
Every top-level patch applies, in order, to a fresh tree from `build/mesa.tar.xz`, and each experimental patch still applies on top of them. A patch is promoted to the top level only after the package passes [docs/VALIDATION.md](../docs/VALIDATION.md).
