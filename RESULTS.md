# Results

How fast the order book is, and why, measured one change at a time.

## Setup

| | |
|---|---|
| CPU | AMD Ryzen 7 7730U (Zen 3, 8 cores), boost on, `powersave` governor |
| Caches | 32 KB L1d and 512 KB L2 per core, 16 MB shared L3, 64-byte lines |
| Software | Linux 7.0.0-44, GCC 15.2.0, `-O3 -march=native` |
| Tools | Google Benchmark 1.10.0, `perf` 7.0.14 |

**Workload.** A seeded trace of 1M operations: 45% resting adds, 40% cancels of random live orders, 10% modifies and 5% orders that trade immediately. Prices cluster around a fixed mid. The book is filled and then churned before timing starts, and stays within about 1% of its target size. Each run must reproduce the expected trades exactly.

**Method.** Single-threaded, pinned to one core, on AC power. Cells show the median, with half the min-max range in parentheses. Counters cover user-space code in the timed region only. Latency percentiles include about 20 ns of timer overhead and have a resolution of about 10 ns.

**Limits.** The mid price does not move, and order IDs are sequential, which is favourable to `std::unordered_map`.

## Baseline

`std::map` of price levels, each a `std::list` of `shared_ptr<Order>`, plus a `std::unordered_map` from ID to order. It uses about 172 bytes per order.

| Live orders | Ops/s | Trades/s | p50 ns | p99 ns | p99.9 ns | Add p50 | Cancel p50 |
|---|---|---|---|---|---|---|---|
| 1,024 | 10.7M (±0.1M) | 1.05M | 90 | 301 | 461 | 90 | 90 |
| 4,096 | 9.5M (±0.1M) | 943K | 110 | 351 | 651 | 90 | 120 |
| 16,384 | 8.7M (±0.2M) | 865K | 120 | 351 | 631 | 90 | 130 |
| 65,536 | 6.3M (±0.2M) | 631K | 130 | 431 | 842 | 100 | 150 |
| 262,144 | 3.2M (±0.1M) | 318K | 321 | 1,072 | 1,703 | 110 | 451 |
| 1,048,576 | 2.6M (±0.1M) | 260K | 431 | 1,232 | 2,094 | 110 | 581 |
| 4,194,304 | 2.5M (±0.02M) | 249K | 491 | 1,272 | 2,184 | 120 | 611 |

At 65,536 orders the tail is noisy: p99 varied by ±205 ns and p99.9 by ±356 ns.

### Mixed workload, per operation

| Live orders | Cycles | Instructions | Branch misses | L3 fills | Memory fills | Page walks |
|---|---|---|---|---|---|---|
| 1,024 | 420 (±4) | 654 | 6.6 | 0.03 | 0.00 | 0.01 |
| 4,096 | 469 (±2) | 655 | 6.0 | 2.4 | 0.00 | 0.01 |
| 16,384 | 513 (±6) | 656 | 5.9 | 5.1 | 0.00 | 0.01 |
| 65,536 | 709 (±11) | 656 | 5.8 | 4.9 | 0.44 (±0.06) | 1.3 |
| 262,144 | 1,389 (±19) | 655 | 5.8 | 2.3 | 2.77 (±0.09) | 3.4 |
| 1,048,576 | 1,686 (±18) | 657 | 5.7 | 1.0 | 3.95 (±0.09) | 3.7 |
| 4,194,304 | 1,793 (±10) | 659 | 5.7 | 0.7 | 4.22 (±0.05) | 3.7 |

### Cancel only, per cancel

Smaller sizes are left out because they time too few cancels.

| Live orders | Cycles | Instructions | L3 fills | Memory fills | Memory fills with prefetch | Page walks |
|---|---|---|---|---|---|---|
| 65,536 | 1,003 (±154) | 795 | 8.1 | 0.94 (±0.67) | 1.6 | 1.9 |
| 262,144 | 2,248 (±102) | 795 | 3.8 | 5.33 (±0.27) | 8.8 | 5.8 |
| 1,048,576 | 2,832 (±12) | 799 | 1.4 | 7.75 (±0.01) | 12.5 | 7.0 |
| 4,194,304 | 2,949 (±7) | 793 | 0.8 | 7.88 (±0.01) | 12.9 | 6.9 |

"Fills" are demand fills: L1 misses the program waited on, by where the data was found.

### What limits it

- **Memory, not computation.** Instructions per operation are constant, yet cycles grow 4.3x from the smallest book to the largest.
- **The bend is where L3 runs out.** At 172 bytes per order, 65,536 orders take about 11 MB and fit in L3; 262,144 take about 43 MB and do not. Memory fills per operation rise from 0.44 to 2.77 between those sizes, and cycles double.
- **Cancels pay most.** They reach for a random old order whose pieces are scattered across memory. Adds mostly reuse recently touched memory.

## Step 2: preallocated order pool

**Change.** The order and its list node become one 32-byte node in a preallocated array, linked by 32-bit positions. The price map and ID table keep their types. The new book also matches before it stores, where the baseline stores first.

| Live orders | Baseline ns/op | Step 2 ns/op | Speedup | Memory fills per cancel | Page walks per cancel |
|---|---|---|---|---|---|
| 1,024 | 93.7 (±1.2) | 69.8 (±0.7) | 1.34x | - | - |
| 65,536 | 158 (±6) | 90.2 (±3.2) | 1.75x | 0.94 → 0.01 | 1.9 → 0.06 |
| 262,144 | 312 (±14) | 177 (±11) | 1.76x | 5.33 → 2.00 | 5.8 → 4.2 |
| 1,048,576 | 378 (±12) | 333 (±15) | 1.14x | 7.75 → 6.69 | 7.0 → 6.6 |

- **Instructions drop by about 40%** (657 to 399 per operation at 1M orders): no reference counting and fewer allocator calls.
- **The gain is largest near the L3 limit.** Less memory per order means 65,536 orders now fit comfortably and 262,144 partly fit.
- **At 1M orders most misses remain.** The nodes are still spread over 32 MB and reached in random order, and every cancel still goes through `std::unordered_map`, whose buckets and entries are separate pieces of memory. Step 4 tests how much of the rest belongs to the ID table.
