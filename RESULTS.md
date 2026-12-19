# Results

How fast the order book is, and why, measured one change at a time.

## Summary

Final comparison: both books measured in one session.

| Live orders | Baseline ops/s | Fast ops/s | Speedup | Fast, batched ops/s | Speedup | p50 ns, baseline → fast | p99 ns, baseline → fast |
|---|---|---|---|---|---|---|---|
| 1,024 | 10.5M | 36.6M | 3.5x | 26.3M | 2.5x | 100 → 40 | 311 → 100 |
| 4,096 | 9.4M | 35.1M | 3.7x | 27.2M | 2.9x | 110 → 40 | 351 → 110 |
| 16,384 | 8.6M | 29.5M | 3.4x | 27.0M | 3.1x | 120 → 50 | 361 → 120 |
| 65,536 | 6.0M (±0.6M) | 29.2M | 4.9x | 27.0M | 4.5x | 130 → 50 | 431 → 120 |
| 262,144 | 3.2M | 16.5M (±1.9M) | 5.2x | 26.1M | 8.2x | 321 → 60 | 1,212 → 481 |
| 1,048,576 | 2.6M | 8.0M | 3.1x | 16.7M (±1.0M) | 6.4x | 451 → 150 | 1,423 → 681 |
| 4,194,304 | 2.5M | 7.2M | 2.9x | 15.9M (±1.2M) | 6.4x | 491 → 180 | 1,292 → 721 |

![Throughput against book size](docs/throughput.svg)

- With 1,048,576 live orders the fast book completes 788K trades/s, against 258K for the baseline.
- On real Nasdaq data it is 2.2x to 2.8x faster; see [Step 6](#step-6-real-nasdaq-data).
- "Batched" means the caller knows the next 12 operations and passes prefetch hints. Percentiles are for the unbatched book.
- Spreads not shown are at most 5%, except the baseline at 4,194,304 orders (8%). The baseline's p99 was noisy from 4,096 to 1,048,576 orders, by up to ±336 ns. The fast book's p99 varied by at most ±60 ns.

## Setup

| | |
|---|---|
| CPU | AMD Ryzen 7 7730U (Zen 3, 8 cores), boost on, `powersave` governor |
| Caches | 32 KB L1d and 512 KB L2 per core, 16 MB shared L3, 64-byte lines |
| Software | Linux 7.0.0-44, GCC 15.2.0, `-O3 -march=native` |
| Tools | Google Benchmark 1.10.0, `perf` 7.0.14 |

**Workload.** A seeded trace of 1M operations: 45% resting adds, 40% cancels of random live orders, 10% modifies and 5% orders that trade immediately. Prices cluster around a fixed mid. The book is filled and then churned before timing starts, and stays within about 1% of its target size. Each run must reproduce the expected trades exactly.

**Method.** Single-threaded, pinned to one core, on AC power. Cells show the median, with half the min-max range in parentheses. Counters cover user-space code in the timed region only. Latency percentiles include about 20 ns of timer overhead and have a resolution of about 10 ns.

**Limits.** The mid price does not move, and order IDs are sequential, which spreads them evenly in both books' hash tables. Each step was measured in its own session, so compare steps through the tables below, and use the final comparison for overall speedups.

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

## Step 3: price array and bitmap

**Change.** An array with one 16-byte entry per price replaces `std::map`. A three-layer bitmap finds the next occupied price when the best level empties.

| Live orders | Dense prices, Step 2 → 3, ns/op | Sparse prices, Step 2 → 3, ns/op | Branch misses per op, dense |
|---|---|---|---|
| 1,024 | 69.8 → 38.0 (±1.1) | 116 → 37.6 (±2.0) | 6.6 → 2.2 |
| 65,536 | 90.2 → 63.4 (±8.0) | 164 → 65.8 (±1.2) | 5.4 → 1.7 |
| 262,144 | 177 → 156 (±13) | not measurable: spread of ±94 ns | 5.3 → 1.7 |
| 1,048,576 | 333 → 316 (±8) | 397 → 326 (±28) | 5.2 → 1.6 |

- **Small books gain most.** Their data is already in cache, so the cost was walking the tree and mispredicting its branches.
- **It wins when prices are sparse too**, by more than when they are dense. Sparse orders make a deep tree, while the array costs the same.
- **At 1M orders the time saving is close to the noise.** Cycles show it more clearly: 1,577 (±22) to 1,428 (±17). Memory fills barely move, because the array was never the bottleneck.

## Step 4: flat ID table

**Change.** One open-addressing table with linear probing replaces `std::unordered_map`. Deleting closes the gap instead of leaving a marker.

| Live orders | Step 3 → 4, ns/op | Speedup |
|---|---|---|
| 1,024 | 38.0 → 27.2 (±4.2) | 1.4x |
| 65,536 | 63.4 → 47.8 (±7.9) | 1.3x |
| 262,144 | 156 → 68.1 (±9.5) | 2.3x |
| 1,048,576 | 316 → 127 (±10) | 2.5x |

- **This was the missing half of Step 2.** Memory fills per cancel at 1M orders fall from 6.60 to 3.05. The old table had to follow a bucket to a chain of separately allocated entries.
- **Nothing allocates any more.** `tests/test_no_allocation.cpp` counts calls to `operator new` across add, cancel, modify and match, and finds zero after construction. The caller supplies the trades vector and must reserve room in it.

How full can the table get? Time to erase one ID and insert another, with 1M entries:

| Slots in use | Memory | Sequential IDs, ns | Random IDs, ns |
|---|---|---|---|
| 25% | 67 MB | 40 | 48 |
| **50% (used)** | 34 MB | 55 | 98 |
| 60% | 28 MB | 79 | 129 |
| 70% | 24 MB | 111 | 150 |
| 80% | 21 MB | 148 | 182 |
| 90% | 19 MB | 229 | 320 |
| 95% | 18 MB | 476 | 758 |

## Step 5: huge pages and prefetching

**Change.** The pool and the ID table ask for 2 MB pages. Separately, a caller that knows the next few operations can pass hints, which load the ID slot, then the order, then its neighbours, at 12, 8 and 4 operations ahead.

| Live orders | 4 KB pages, ns/op | 2 MB pages, ns/op | 2 MB pages and prefetch, ns/op |
|---|---|---|---|
| 1,024 | 27.1 (±0.9) | 27.5 (±0.6) | 37.6 (±0.4) |
| 16,384 | 32.9 (±0.9) | 33.0 (±0.8) | 36.6 (±0.4) |
| 65,536 | 35.9 (±1.0) | 33.6 (±1.0) | 36.1 (±0.5) |
| 262,144 | 69.8 (±8.2) | 59.2 (±11.2) | 37.7 (±5.6) |
| 1,048,576 | 131 (±4) | 120 (±4) | 59.9 (±15.4) |
| 4,194,304 | 146 (±4) | 132 (±3) | 62.4 (±2.3) |

- **Huge pages help from about 65,536 orders, by 6-10%.** They remove nearly every page walk (2.41 to 0.01 per operation at 1M orders), so those walks must have been cheap. Smaller books see no change.
- **Prefetching helps from about 262,144 orders and halves the time at 1M.** The same data still comes from memory, but several loads overlap instead of queueing: demand fills drop from 2.32 to 0.38 per operation, while fills including prefetches hardly change.
- **Prefetching makes small books slower**, by about a third at 1,024 orders, because the hints cost instructions and the data was already in cache. It is therefore opt-in.

## Step 6: real Nasdaq data

The decoder read every message of one full trading day, 30 December 2019, in Nasdaq's TotalView-ITCH 5.0 format: 268,744,780 messages, none malformed. The books of four busy stocks were then rebuilt from 7.2M messages.

ITCH reports orders that Nasdaq has already matched, so this tests adding, reducing, replacing and cancelling under real order flow. It does not test matching.

| Stock | Messages | Most live orders | Baseline messages/s | Fast messages/s | Speedup | p50 ns | p99 ns |
|---|---|---|---|---|---|---|---|
| AAPL | 1,512,179 | 27,110 | 11.8M | 32.7M (±2.0M) | 2.8x | 90 → 50 | 230 → 110 |
| MSFT | 1,215,912 | 23,005 | 12.8M | 34.2M | 2.7x | 90 → 50 | 220 → 110 |
| QQQ | 2,373,946 | 8,847 | 15.0M | 36.9M | 2.5x | 80 → 40 | 200 → 100 |
| SPY | 2,132,141 | 1,949 | 16.2M | 35.3M | 2.2x | 80 → 40 | 190 → 100 |

Messages were loaded into memory first. Times cover decoding and updating the book, not network or disk.

**Is the rebuilt book right?**

- No message referred to an unknown order or reduced one by more than it had, and every book was empty at the end of the day.
- Both books ended with identical results.
- All 157,215 executions at the displayed price hit an order at the best price. For 98.8% it was also first in the queue (100% for SPY).
- The other 1,880 come in short bursts in which earlier orders at the same price are passed over, most of them trading later. The cause is unknown.
- 116 orders were kept out of the book because their price was far from the market or not a whole cent.

**Real books are small.** The busiest held 27,110 orders, so the large-book gains from Steps 4 and 5 matter less for one stock than the synthetic sweep suggests.

## Step 7: matching pipeline

Matching on one thread is compared with three threads joined by lock-free single-producer, single-consumer (SPSC) queues: a simulated gateway, the matcher and a publisher. One thread still owns the book. Each thread is pinned to its own core, and every run must produce exactly the expected trades and acknowledgements. Figures are medians of 7 runs.

```
gateway → [orders] → matcher → [events] → publisher
```

### The queue

32-byte items, 4,096 slots:

| | Items/s | Round trip p50 | Round trip p99 |
|---|---|---|---|
| First version, classic layout (3 runs) | 35.9M | 150 ns | 170 ns |
| **Final version** | **103M** (±0.7M) | 90 ns | 160 ns |
| rigtorp::SPSCQueue 2.0.1 | 96M (±1.4M) | 90 ns | 150 ns |

The first version stored each side's position only in the shared variable. Whenever the other side read it, the cache line moved to the other core, and the owner had to fetch it back to learn its own position. Keeping a private copy, and spacing the fields 128 bytes apart instead of 64, made it 2.9x faster. Both ideas come from rigtorp's version 2.

### Full speed

Millions of operations per second, with orders sent as fast as the queue accepts them:

| Live orders | One thread | Pipeline | Pipeline with prefetch |
|---|---|---|---|
| 1,024 | **35.5** (±0.3) | 23.5 (±0.1) | 20.4 (±0.3) |
| 65,536 | **29.2** (±1.0) | 21.8 (±0.4) | 21.0 (±0.3) |
| 1,048,576 | 7.8 (±0.2) | 6.2 (±0.2) | **13.9** (±0.7) |

- **The pipeline alone is slower at every size.** Receiving and publishing are trivial here, so there is little work to move to other cores, and the queues add their own cost.
- **With prefetching it is 1.8x faster at 1M orders.** Waiting orders are visible in the queue, so the matcher can load their data early. Step 5 needed to know the future; a queue with a backlog supplies it.

### Delay at a fixed arrival rate

Median time from when an order was due to when its acknowledgement was handled, at 1M orders/s:

| Live orders | Arrivals | One thread | Pipeline | Pipeline with prefetch |
|---|---|---|---|---|
| 65,536 | Evenly spaced | **51 ns** | 212 ns | 215 ns |
| 1,048,576 | Evenly spaced | **156 ns** | 353 ns | 352 ns |
| 65,536 | Bursts of 32 | 1,099 ns (±92) | 1,105 ns (±89) | 1,184 ns (±63) |
| 1,048,576 | Bursts of 32 | 3,920 ns | 3,780 ns | **2,536 ns** |

- **Two handoffs cost 160-200 ns** when orders arrive one at a time, and there is never a backlog to prefetch from.
- **In bursts the cost disappears**, because most of the delay is waiting behind earlier orders. With 1M orders, prefetching cuts the median by 35%.
- **The 99.9th percentile is not useful on this machine.** Most runs had pauses of about half a millisecond in every mode, including one thread. They were not traced.

**Conclusion.** One thread is the better design for low delay or small books. The pipeline pays off for very large books under bursts or heavy load. It would also pay off if receiving or publishing were slow, which was not measured.
