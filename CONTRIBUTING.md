# Contributing

Thanks for helping. Bug reports from real devices are the most useful
contribution; driver patches are welcome too.

## Reporting a bug

Use the [driver bug report form](.github/ISSUE_TEMPLATE/bug_report.yml) on
GitHub. One problem per issue, with the device, front-end, game, driver
version and a `logcat` from while it happens.

## Changing the driver

The project is a set of patches on a pinned Mesa release, not a fork.

1. Set up a build host: [docs/DEV_SETUP.md](docs/DEV_SETUP.md), then
   [docs/BUILD.md](docs/BUILD.md).
2. Write the change as a patch against the Mesa version in
   [versions.env](versions.env). Follow Mesa's own coding style and commit
   rules; keep each patch to one change.
3. Put it on the right shelf: [patches/CONTEXT.md](patches/CONTEXT.md) explains
   the folders (released, experimental, diagnostic, optional), the numbering
   and how to build a test package with extra patches.
4. A patch reaches a release only after it passes
   [docs/VALIDATION.md](docs/VALIDATION.md) on a device. Performance claims
   need an A/B measurement: [docs/runbooks/driver-ab.md](docs/runbooks/driver-ab.md).

## Pull requests

* Branch from `main`; one topic per branch.
* Say what the patch changes, why, and how it was tested (device, CTS groups,
  games, numbers).
* Never commit build output, Mesa sources or device captures: see
  [docs/REPO_STRUCTURE.md](docs/REPO_STRUCTURE.md).
