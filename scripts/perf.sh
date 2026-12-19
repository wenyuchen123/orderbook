#!/usr/bin/env bash
# Counts cache, TLB and branch events for the timed part of the benchmark (AMD Zen 3).
#
#   scripts/perf.sh [live-orders ...]      default: all seven sizes
#   RUNS=5 CORE=2 BENCHES="BM_Throughput BM_Cancel BM_Sparse" BOOK=FastOrderbook scripts/perf.sh
#
# Needs: sudo sysctl kernel.perf_event_paranoid=2
set -euo pipefail
cd "$(dirname "$0")/.."

runs=${RUNS:-5}
core=${CORE:-2}
book=${BOOK:-Orderbook}
read -ra benches <<< "${BENCHES:-BM_Throughput BM_Cancel}"
sizes=("$@")
[[ ${#sizes[@]} -gt 0 ]] || sizes=(1024 4096 16384 65536 262144 1048576 4194304)

# Four events per group: Zen 3 has six counters, so each group is counted all the time.
fills=ls_dmnd_fills_from_sys
tlb=ls_l1_d_tlb_miss
declare -A groups=(
    [core]="cycles:u,instructions:u,branches:u,ex_ret_brn_misp:u"
    [cache]="$fills.lcl_l2:u,$fills.int_cache:u,$fills.mem_io_local:u,ls_any_fills_from_sys.mem_io_local:u"
    [tlb]="$tlb.all:u,$tlb.tlb_reload_4k_l2_miss:u,$tlb.tlb_reload_coalesced_page_miss:u,$tlb.tlb_reload_2m_l2_miss:u"
)

if (( $(cat /proc/sys/kernel/perf_event_paranoid) > 2 )); then
    echo "Counters are blocked. Run: sudo sysctl kernel.perf_event_paranoid=2" >&2
    exit 1
fi

out=results/perf_$(date +%Y%m%d_%H%M%S)
mkdir -p "$out"
fifos=$(mktemp -d)
trap 'rm -rf "$fifos"' EXIT
mkfifo "$fifos/ctl" "$fifos/ack"

{
    echo "date:     $(date -Is)"
    echo "commit:   $(git rev-parse --short HEAD)$(git diff --quiet HEAD || echo ' (modified)')"
    echo "book:     $book"
    echo "kernel:   $(uname -r)"
    echo "compiler: $(c++ --version | head -1)"
    echo "core:     $core, siblings $(cat "/sys/devices/system/cpu/cpu$core/topology/thread_siblings_list")"
    echo "governor: $(cat "/sys/devices/system/cpu/cpu$core/cpufreq/scaling_governor")"
    echo "epp:      $(cat "/sys/devices/system/cpu/cpu$core/cpufreq/energy_performance_preference" 2>/dev/null || echo n/a)"
    echo "boost:    $(cat /sys/devices/system/cpu/cpufreq/boost 2>/dev/null || echo n/a)"
    echo "on AC:    $(cat /sys/class/power_supply/AC*/online 2>/dev/null || echo n/a)"
    echo "THP:      $(cat /sys/kernel/mm/transparent_hugepage/enabled)"
    echo "load:     $(cut -d' ' -f1-3 /proc/loadavg)"
    lscpu
} > "$out/machine.txt"
head -12 "$out/machine.txt"

# Each run is a new process. Looping over runs on the outside spreads
# slow drifts, such as temperature, across every size.
for ((run = 1; run <= runs; ++run)); do
    for size in "${sizes[@]}"; do
        for bench in "${benches[@]}"; do
            for group in "${!groups[@]}"; do
                name=$out/$bench.$size.$group.$run
                PERF_CTL_FIFO=$fifos/ctl PERF_ACK_FIFO=$fifos/ack \
                    perf stat -x, -o "$name.csv" -e "${groups[$group]}" \
                    --delay=-1 --control="fifo:$fifos/ctl,$fifos/ack" -- \
                    taskset -c "$core" build/bench_book \
                    --benchmark_filter="^$bench<$book>/live:$size/" \
                    --benchmark_out="$name.json" --benchmark_out_format=json > "$name.log" 2>&1 ||
                    { cat "$name.log" "$name.csv" >&2; exit 1; }
            done
        done
    done
    echo "run $run/$runs done"
done

python3 scripts/summarize_perf.py "$out" | tee "$out/summary.md"
