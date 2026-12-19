#!/usr/bin/env python3
"""Draws docs/throughput.svg from the result directories of two scripts/perf.sh runs.

    scripts/plot_throughput.py BASELINE_DIR FAST_DIR > docs/throughput.svg
"""
import json
import math
import pathlib
import statistics
import sys

SIZES = [1024 * 4**i for i in range(7)]
NAMES = ["1K", "4K", "16K", "64K", "256K", "1M", "4M"]
WIDTH, HEIGHT, LEFT, RIGHT, TOP, BOTTOM = 820, 440, 56, 190, 84, 56
INK, MUTED, GRID, AXIS, SURFACE = "#191919", "#666666", "#e7e7e7", "#c2c2c2", "#ffffff"


def medians(directory, bench):
    """Median millions of operations per second at each size."""
    result = []
    for size in SIZES:
        files = pathlib.Path(directory).glob(f"{bench}.{size}.*.json")
        result.append(statistics.median(json.loads(f.read_text())["benchmarks"][0]["ops/s"] for f in files) / 1e6)
    return result


baseline, fast = sys.argv[1:]
series = [
    ("Fast book", "#257de0", medians(fast, "BM_Throughput")),
    ("Fast book, batched", "#f47230", medians(fast, "BM_Batched")),
    ("Baseline (std::map, std::list)", "#00b894", medians(baseline, "BM_Throughput")),
]

top = 10 * math.ceil(max(max(values) for _, _, values in series) / 10)
x = lambda i: LEFT + 12 + i * (WIDTH - LEFT - RIGHT - 24) / (len(SIZES) - 1)
y = lambda v: HEIGHT - BOTTOM - v / top * (HEIGHT - TOP - BOTTOM)

out = [
    f'<svg xmlns="http://www.w3.org/2000/svg" width="{WIDTH}" height="{HEIGHT}" viewBox="0 0 {WIDTH} {HEIGHT}" '
    'font-family="system-ui, sans-serif" font-size="13" role="img" '
    'aria-label="Operations per second against the number of live orders; the numbers are in RESULTS.md">',
    f'<rect width="{WIDTH}" height="{HEIGHT}" fill="{SURFACE}"/>',
    f'<text x="{LEFT - 36}" y="28" font-size="16" font-weight="600" fill="{INK}">Throughput against book size</text>',
    f'<text x="{LEFT - 36}" y="50" fill="{MUTED}">Millions of operations per second, one thread. Higher is better.</text>',
]
for tick in range(0, top + 1, 10):
    out.append(f'<line x1="{LEFT}" x2="{WIDTH - RIGHT}" y1="{y(tick):.1f}" y2="{y(tick):.1f}" stroke="{AXIS if tick == 0 else GRID}"/>')
    out.append(f'<text x="{LEFT - 10}" y="{y(tick) + 4:.1f}" text-anchor="end" fill="{MUTED}">{tick}</text>')
for i, name in enumerate(NAMES):
    out.append(f'<text x="{x(i):.1f}" y="{HEIGHT - BOTTOM + 22}" text-anchor="middle" fill="{MUTED}">{name}</text>')
out.append(f'<text x="{(x(0) + x(6)) / 2:.1f}" y="{HEIGHT - 12}" text-anchor="middle" fill="{MUTED}">Live orders in the book</text>')

for name, color, values in series:
    points = " ".join(f"{x(i):.1f},{y(v):.1f}" for i, v in enumerate(values))
    out.append(f'<polyline points="{points}" fill="none" stroke="{color}" stroke-width="2" stroke-linejoin="round" stroke-linecap="round"/>')
    for i, v in enumerate(values):
        out.append(f'<circle cx="{x(i):.1f}" cy="{y(v):.1f}" r="4" fill="{color}" stroke="{SURFACE}" stroke-width="2"/>')
    end = y(values[-1])
    first, _, rest = name.partition(" (")
    out.append(f'<text x="{x(6) + 14:.1f}" y="{end + 4:.1f}" fill="{INK}">{first} <tspan font-weight="600">{values[-1]:.1f}</tspan></text>')
    if rest:
        out.append(f'<text x="{x(6) + 14:.1f}" y="{end + 20:.1f}" fill="{MUTED}" font-size="11">{rest.rstrip(")")}</text>')
out.append("</svg>")
print("\n".join(out))
