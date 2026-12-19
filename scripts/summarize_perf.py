#!/usr/bin/env python3
"""Prints per-operation counts from a scripts/perf.sh results directory.

Each cell is the median over runs, with half the min-max range in parentheses.
"""
import collections
import json
import pathlib
import statistics
import sys

COLUMNS = [  # heading, events to add up
    ("cycles", ["cycles"]),
    ("instr", ["instructions"]),
    ("br miss", ["ex_ret_brn_misp"]),
    ("L2 fills", ["ls_dmnd_fills_from_sys.lcl_l2"]),
    ("L3 fills", ["ls_dmnd_fills_from_sys.int_cache"]),
    ("mem fills", ["ls_dmnd_fills_from_sys.mem_io_local"]),
    ("mem fills +prefetch", ["ls_any_fills_from_sys.mem_io_local"]),
    ("L1 dTLB miss", ["ls_l1_d_tlb_miss.all"]),
    ("page walks", ["ls_l1_d_tlb_miss.tlb_reload_4k_l2_miss",
                    "ls_l1_d_tlb_miss.tlb_reload_coalesced_page_miss",
                    "ls_l1_d_tlb_miss.tlb_reload_2m_l2_miss"]),
]


def cell(values):
    middle = statistics.median(values)
    spread = (max(values) - min(values)) / 2
    digits = 0 if middle >= 100 else 1 if middle >= 10 else 2
    return f"{middle:.{digits}f} (±{spread:.{digits}f})"


# data[bench][size][event] = one per-operation value per run
data = collections.defaultdict(lambda: collections.defaultdict(lambda: collections.defaultdict(list)))
for path in sorted(pathlib.Path(sys.argv[1]).glob("*.json")):
    bench, size, group, run = path.stem.split(".")
    [result] = json.loads(path.read_text())["benchmarks"]
    if result.get("error_occurred"):
        sys.exit(f"{path}: {result.get('error_message')}")
    ops = result["ops"]
    counts = data[bench][int(size)]
    counts["ns"].append(1e9 / result["ops/s"])
    for line in path.with_suffix(".csv").read_text().splitlines():
        if not line or line.startswith("#"):
            continue
        value, _, event, _, percent = line.split(",")[:5]
        if not value.isdigit():
            sys.exit(f"{path}: {event} was not counted: {value}")
        if float(percent) < 99.9:
            sys.exit(f"{path}: {event} was counted only {percent}% of the time")
        counts[event.removesuffix(":u")].append(int(value) / ops)

for bench, sizes in data.items():
    print(f"\n{bench}, per operation\n")
    print("| live orders | ns | " + " | ".join(name for name, _ in COLUMNS) + " |")
    print("|---" * (len(COLUMNS) + 2) + "|")
    for size, counts in sorted(sizes.items()):
        cells = [cell(counts["ns"])]
        cells += [cell([sum(run) for run in zip(*(counts[e] for e in events), strict=True)]) for _, events in COLUMNS]
        print(f"| {size:,} | " + " | ".join(cells) + " |")
