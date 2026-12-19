#include "perf_control.h"
#include "workload.h"

#include <benchmark/benchmark.h>

#include <x86intrin.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;
using workload::Op;
using workload::OpKind;

// Building a trace takes seconds for large books, so keep the latest one.
const workload::Trace &GetTrace(std::size_t liveOrders)
{
    static std::unique_ptr<workload::Trace> trace;
    static std::size_t current = 0;
    if (!trace || current != liveOrders)
    {
        trace.reset();
        workload::Config config;
        config.liveOrders = liveOrders;
        trace = std::make_unique<workload::Trace>(config);
        current = liveOrders;
    }
    return *trace;
}

struct Outcome
{
    std::size_t trades = 0;
    std::uint64_t checksum = 0;

    void Record(const Trades &result)
    {
        trades += result.size();
        checksum = workload::AddToChecksum(checksum, result);
    }
};

// A run that did different work from the generator's book must not report a time.
template <typename Book>
bool Validate(benchmark::State &state, const workload::Trace &trace, const Book &book, const Outcome &outcome)
{
    const workload::Summary &expected = trace.GetSummary();
    if (outcome.trades == expected.trades && outcome.checksum == expected.checksum && book.Size() == expected.finalLive)
        return true;
    state.SkipWithError("Replay does not match the generated trace");
    return false;
}

// One timer around the whole replay. Each iteration uses a new, warmed-up book.
template <typename Book>
void BM_Throughput(benchmark::State &state)
{
    const workload::Trace &trace = GetTrace(static_cast<std::size_t>(state.range(0)));

    for (auto _ : state)
    {
        Book book;
        for (const Op &op : trace.Warmup())
            Apply(book, op);

        Outcome outcome;
        PerfControl::Enable();
        const auto start = Clock::now();
        for (const Op &op : trace.Measured())
            outcome.Record(Apply(book, op));
        const auto stop = Clock::now();
        PerfControl::Disable();

        if (!Validate(state, trace, book, outcome))
            break;
        state.SetIterationTime(std::chrono::duration<double>(stop - start).count());
    }

    const double ops = static_cast<double>(trace.Measured().size());
    const double iterations = static_cast<double>(state.iterations());
    state.counters["ops"] = ops;
    state.counters["ops/s"] = benchmark::Counter(ops * iterations, benchmark::Counter::kIsRate);
    state.counters["trades/s"] = benchmark::Counter(static_cast<double>(trace.GetSummary().trades) * iterations,
                                                    benchmark::Counter::kIsRate);
}

// Cancels only: up to a quarter of the warmed-up book, in the trace's random order.
// Shows the cost of one cancel without other operations mixed in.
template <typename Book>
void BM_Cancel(benchmark::State &state)
{
    const auto liveOrders = static_cast<std::size_t>(state.range(0));
    const workload::Trace &trace = GetTrace(liveOrders);

    OrderId lastWarmupId = 0;
    for (const Op &op : trace.Warmup())
        lastWarmupId = std::max(lastWarmupId, op.id);

    // An order cancelled later that existed during warm-up is still live when warm-up ends.
    std::vector<Op> cancels;
    for (const Op &op : trace.Measured())
        if (op.kind == OpKind::Cancel && op.id <= lastWarmupId && cancels.size() < liveOrders / 4)
            cancels.push_back(op);

    for (auto _ : state)
    {
        Book book;
        for (const Op &op : trace.Warmup())
            Apply(book, op);
        const std::size_t before = book.Size();

        PerfControl::Enable();
        const auto start = Clock::now();
        for (const Op &op : cancels)
            Apply(book, op);
        const auto stop = Clock::now();
        PerfControl::Disable();

        if (before - book.Size() != cancels.size())
        {
            state.SkipWithError("Wrong number of orders cancelled");
            break;
        }
        state.SetIterationTime(std::chrono::duration<double>(stop - start).count());
    }

    const double ops = static_cast<double>(cancels.size());
    state.counters["ops"] = ops;
    state.counters["ops/s"] = benchmark::Counter(ops * static_cast<double>(state.iterations()), benchmark::Counter::kIsRate);
}

// Time-stamp counter. The fences stop the CPU from moving measured work across the reads.
std::uint64_t ReadTsc()
{
    _mm_lfence();
    const std::uint64_t tsc = __rdtsc();
    _mm_lfence();
    return tsc;
}

double NsPerTick()
{
    static const double value = []
    {
        const auto start = Clock::now();
        const std::uint64_t startTsc = ReadTsc();
        while (Clock::now() - start < std::chrono::milliseconds(200))
        {
        }
        const std::uint64_t stopTsc = ReadTsc();
        const std::chrono::duration<double, std::nano> elapsed = Clock::now() - start;
        return elapsed.count() / static_cast<double>(stopTsc - startTsc);
    }();
    return value;
}

// Sorts the samples in place.
double Percentile(std::vector<std::uint32_t> &samples, double fraction)
{
    if (samples.empty())
        return 0;
    const auto index = static_cast<std::size_t>(fraction * static_cast<double>(samples.size() - 1));
    std::nth_element(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(index), samples.end());
    return samples[index] * NsPerTick();
}

// One timer per operation. Percentiles include the cost of reading the timer,
// which is reported as timer_ns rather than subtracted. On Zen 3 the counter only
// advances about every 10 ns, so smaller differences between percentiles mean nothing.
template <typename Book>
void BM_Latency(benchmark::State &state)
{
    const workload::Trace &trace = GetTrace(static_cast<std::size_t>(state.range(0)));
    const auto ops = trace.Measured();
    std::vector<std::uint32_t> samples(ops.size()); // allocated and touched before timing

    for (auto _ : state)
    {
        Book book;
        for (const Op &op : trace.Warmup())
            Apply(book, op);

        Outcome outcome;
        std::uint64_t total = 0;
        for (std::size_t i = 0; i < ops.size(); ++i)
        {
            const std::uint64_t start = ReadTsc();
            const Trades result = Apply(book, ops[i]);
            const std::uint64_t elapsed = ReadTsc() - start;
            samples[i] = static_cast<std::uint32_t>(std::min<std::uint64_t>(elapsed, UINT32_MAX));
            total += elapsed;
            outcome.Record(result);
        }

        if (!Validate(state, trace, book, outcome))
            return;
        state.SetIterationTime(static_cast<double>(total) * NsPerTick() * 1e-9);
    }

    std::array<std::vector<std::uint32_t>, 4> byKind;
    for (std::size_t i = 0; i < ops.size(); ++i)
        byKind[static_cast<std::size_t>(ops[i].kind)].push_back(samples[i]);

    std::vector<std::uint32_t> empty(100'000);
    for (std::uint32_t &sample : empty)
    {
        const std::uint64_t start = ReadTsc();
        sample = static_cast<std::uint32_t>(ReadTsc() - start);
    }

    state.counters["p50_ns"] = Percentile(samples, 0.50);
    state.counters["p99_ns"] = Percentile(samples, 0.99);
    state.counters["p99.9_ns"] = Percentile(samples, 0.999);
    state.counters["add_p50"] = Percentile(byKind[static_cast<std::size_t>(OpKind::Add)], 0.50);
    state.counters["cancel_p50"] = Percentile(byKind[static_cast<std::size_t>(OpKind::Cancel)], 0.50);
    state.counters["modify_p50"] = Percentile(byKind[static_cast<std::size_t>(OpKind::Modify)], 0.50);
    state.counters["take_p50"] = Percentile(byKind[static_cast<std::size_t>(OpKind::Take)], 0.50);
    state.counters["timer_ns"] = Percentile(empty, 0.50);
}

// 1K to 4M live orders. One replay per repetition: every repetition is a full, fresh run.
void Sizes(benchmark::Benchmark *b)
{
    b->ArgName("live")->RangeMultiplier(4)->Range(1 << 10, 4 << 20);
    b->Iterations(1)->UseManualTime()->Unit(benchmark::kMillisecond);
}

BENCHMARK_TEMPLATE(BM_Throughput, Orderbook)->Apply(Sizes);
BENCHMARK_TEMPLATE(BM_Cancel, Orderbook)->Apply(Sizes);
BENCHMARK_TEMPLATE(BM_Latency, Orderbook)->Apply(Sizes);
} // namespace
