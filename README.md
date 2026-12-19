# Limit order book in C++20

A price-time priority matching engine, built twice: once with standard containers, and once with a memory layout designed around the CPU cache. The two are tested against each other, and every speedup is explained with hardware counters.

![Throughput against book size](docs/throughput.svg)

With 1M live orders, on one core of a Ryzen 7 7730U laptop:

| | Baseline | Fast book |
|---|---|---|
| Operations per second | 2.6M | 8.0M (16.7M with prefetch hints) |
| Trades per second | 258K | 788K |
| Latency, p50 / p99 | 451 / 1,423 ns | 150 / 681 ns |
| Heap allocations after construction | several per order | none |

[RESULTS.md](RESULTS.md) has the method, every measurement and what did not help.

## Features

- **Order types:** good-till-cancel, good-for-day, immediate-or-cancel, fill-or-kill and market. Good-for-day orders rest like good-till-cancel ones; the caller ends the day.
- **Operations:** add, cancel and modify. A modified order goes to the back of the queue.
- **Nasdaq ITCH 5.0:** decodes full-day files and rebuilds a stock's book, at 33M to 37M messages per second from memory.
- **Matching pipeline:** gateway, matcher and publisher threads joined by a lock-free SPSC queue that moves 103M items per second between cores ([SpscQueue.h](SpscQueue.h), [MatchingPipeline.h](MatchingPipeline.h)).

## Design of the fast book

| Part | Baseline | Fast book |
|---|---|---|
| Orders | `shared_ptr` in a `std::list` | 32-byte nodes in a preallocated pool, linked by 32-bit positions ([OrderPool.h](OrderPool.h)) |
| Prices | `std::map` | Array indexed by price, with a bitmap to find the next level ([PriceLevels.h](PriceLevels.h)) |
| Order IDs | `std::unordered_map` | Open addressing with linear probing ([OrderIdTable.h](OrderIdTable.h)) |
| Memory pages | 4 KB | 2 MB where the kernel allows it ([PageAllocator.h](PageAllocator.h)) |

In exchange, the number of orders and the price range are fixed at construction. Anything outside them is rejected with a status.

## Build and test

Needs Linux on x86-64, CMake 3.20 and GCC 13 or newer. GoogleTest and Google Benchmark are downloaded during configuration.

```
cmake -B build && cmake --build build -j
ctest --test-dir build
```

Add `-DORDERBOOK_SANITIZE=ON` in a separate build directory to test with ASan and UBSan, or `-DORDERBOOK_TSAN=ON` to check the threaded code for data races. The tests include a differential test that runs millions of random operations through both books and requires identical trades.

## Benchmark

```
taskset -c 2 build/bench_book --benchmark_filter='BM_Throughput.*/live:1048576/'

# one thread against the pipeline; uses logical CPUs 2, 4 and 6
build/bench_pipeline

# cache, TLB and branch counters; AMD Zen 3 event names
sudo sysctl kernel.perf_event_paranoid=2
BOOK=FastOrderbook scripts/perf.sh 65536 1048576
```

## Replay Nasdaq data

Sample days are published at <https://emi.nasdaq.com/ITCH/>. They are several gigabytes each and are not included here.

```
mkdir -p data
gunzip -c DAY.NASDAQ_ITCH50.gz | build/itch_tool extract data AAPL SPY
taskset -c 2 build/bench_itch data/AAPL.itch data/SPY.itch
```
