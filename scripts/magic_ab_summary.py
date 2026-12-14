"""Summarise scripts/magic_ab.sh output: median per configuration and test,
with the change relative to the base configuration."""
import collections
import re
import statistics
import sys
from pathlib import Path

out = Path(sys.argv[1])
rows = collections.defaultdict(list)

for line in (out / "passes.txt").read_text().splitlines():
    m = re.match(r"(\S+) r\d+ (\S+)\s+(\d+)x(\d+)\s+n=\d+\s+total_us=\s*[\d.]+\s+per_\w+_us=\s*([\d.]+)", line)
    if m:
        cfg, mode, w, h, us = m.groups()
        rows[(f"passes {mode} {w}x{h}", "us/pass")].append((cfg, float(us)))

for line in (out / "bench.txt").read_text().splitlines():
    m = re.match(r"(\S+) r\d+ \S+\s+(\d+)x(\d+) draws=\s*\d+\s+([\d.]+) ms/frame", line)
    if m:
        cfg, w, h, ms = m.groups()
        rows[(f"bench render {w}x{h}", "ms/frame")].append((cfg, float(ms)))
    m = re.match(r"(\S+) r\d+ \S+\s+(\d+) MiB copy\s+([\d.]+) ms", line)
    if m:
        cfg, mib, ms = m.groups()
        rows[(f"bench copy {mib} MiB", "ms")].append((cfg, float(ms)))

for (test, unit), vals in sorted(rows.items()):
    by = collections.defaultdict(list)
    for cfg, v in vals:
        by[cfg].append(v)
    base = statistics.median(by["base"]) if by.get("base") else None
    cells = []
    for cfg in sorted(by, key=lambda c: (c != "base", c)):
        med = statistics.median(by[cfg])
        rel = f" ({100 * (med / base - 1):+.1f}%)" if base and cfg != "base" else ""
        cells.append(f"{cfg} {med:.2f}{rel} [n={len(by[cfg])}]")
    print(f"{test:28s} {unit:9s} " + "   ".join(cells))
