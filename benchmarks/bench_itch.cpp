// Replays a day of real Nasdaq messages for one stock.
//
//   bench_itch [--benchmark_... flags] AAPL.itch SPY.itch
//
// The files come from itch_tool extract. They are loaded into memory first, so the
// measurements cover decoding a message and updating the book, not disk or network.

#include "itch/BookBuilder.h"
#include "timing.h"

#include <benchmark/benchmark.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

struct Day
{
    std::vector<std::byte> data;
    itch::Survey survey;
    itch::Counts counts; // from the original book
    std::size_t finalOrders = 0;
};

template <typename Book, bool Check>
itch::BookBuilder<Book> Build(const Day &day)
{
    itch::BookBuilder<Book> builder(day.survey.limits);
    itch::MessageReader reader(day.data);
    for (auto raw = reader.Next(); !raw.empty(); raw = reader.Next())
        builder.template Apply<Check>(itch::Decode(raw));
    return builder;
}

bool SameLevels(const std::vector<LevelInfo> &a, const std::vector<LevelInfo> &b)
{
    return std::ranges::equal(a, b, [](const LevelInfo &x, const LevelInfo &y)
                              { return x.price == y.price && x.totalQuantity == y.totalQuantity; });
}

// Loads a file, and checks that both books agree on it before anything is timed.
Day Load(const std::string &path)
{
    Day day;
    std::ifstream file(path, std::ios::binary);
    day.data.resize(std::filesystem::file_size(path));
    if (!file.read(reinterpret_cast<char *>(day.data.data()), static_cast<std::streamsize>(day.data.size())))
        throw std::runtime_error("Cannot read " + path);
    day.survey = itch::SurveyMessages(day.data);

    const auto original = Build<Orderbook, true>(day);
    const auto fast = Build<FastOrderbook, true>(day);
    const auto a = original.GetBook().GetOrderInfos(), b = fast.GetBook().GetOrderInfos();
    if (original.GetCounts() != fast.GetCounts() || !SameLevels(a.getBids(), b.getBids()) ||
        !SameLevels(a.getAsks(), b.getAsks()))
        throw std::runtime_error("The two books disagree on " + path);

    const itch::Counts &c = day.counts = original.GetCounts();
    day.finalOrders = original.GetBook().Size();
    std::printf("%s: %zu messages, at most %zu live orders, prices up to $%d\n"
                "  %zu adds, %zu executions, %zu executions with price, %zu reductions, %zu deletions, %zu replacements\n"
                "  %zu errors, %zu orders set aside for their price, %zu executions out of turn, %zu orders left at the end\n",
                path.c_str(), day.survey.messages, day.survey.peakOrders, day.survey.limits.maxCents / 100, c.adds,
                c.executions, c.executionsWithPrice, c.reductions, c.deletions, c.replacements, c.errors, c.setAside,
                c.executionsOutOfTurn, day.finalOrders);
    return day;
}

template <typename Book>
bool Validate(benchmark::State &state, const Day &day, const itch::BookBuilder<Book> &builder)
{
    itch::Counts expected = day.counts;
    expected.executionsOutOfTurn = 0; // not checked while timing
    if (builder.GetCounts() == expected && builder.GetBook().Size() == day.finalOrders)
        return true;
    state.SkipWithError("The replay gave a different result");
    return false;
}

template <typename Book>
void Throughput(benchmark::State &state, const Day &day)
{
    for (auto _ : state)
    {
        itch::BookBuilder<Book> builder(day.survey.limits);
        itch::MessageReader reader(day.data);
        const auto start = Clock::now();
        for (auto raw = reader.Next(); !raw.empty(); raw = reader.Next())
            builder.Apply(itch::Decode(raw));
        const auto stop = Clock::now();
        if (!Validate(state, day, builder))
            return;
        state.SetIterationTime(std::chrono::duration<double>(stop - start).count());
    }
    state.counters["messages/s"] = benchmark::Counter(
        static_cast<double>(day.survey.messages * static_cast<std::size_t>(state.iterations())), benchmark::Counter::kIsRate);
}

template <typename Book>
void Latency(benchmark::State &state, const Day &day)
{
    std::vector<std::uint32_t> samples(day.survey.messages);
    for (auto _ : state)
    {
        itch::BookBuilder<Book> builder(day.survey.limits);
        itch::MessageReader reader(day.data);
        std::uint64_t total = 0;
        for (std::uint32_t &sample : samples)
        {
            const std::uint64_t start = ReadTsc();
            builder.Apply(itch::Decode(reader.Next()));
            const std::uint64_t elapsed = ReadTsc() - start;
            sample = static_cast<std::uint32_t>(std::min<std::uint64_t>(elapsed, UINT32_MAX));
            total += elapsed;
        }
        if (!Validate(state, day, builder))
            return;
        state.SetIterationTime(static_cast<double>(total) * NsPerTick() * 1e-9);
    }
    state.counters["p50_ns"] = Percentile(samples, 0.50);
    state.counters["p99_ns"] = Percentile(samples, 0.99);
    state.counters["p99.9_ns"] = Percentile(samples, 0.999);
}

template <typename Book>
void Register(const std::string &bookName, const std::string &stock, const std::shared_ptr<const Day> &day)
{
    const std::string suffix = "<" + bookName + ">/" + stock;
    benchmark::RegisterBenchmark("ItchThroughput" + suffix, [day](benchmark::State &state) { Throughput<Book>(state, *day); })
        ->Iterations(1)->UseManualTime()->Unit(benchmark::kMillisecond);
    benchmark::RegisterBenchmark("ItchLatency" + suffix, [day](benchmark::State &state) { Latency<Book>(state, *day); })
        ->Iterations(1)->UseManualTime()->Unit(benchmark::kMillisecond);
}
} // namespace

int main(int argc, char **argv)
{
    benchmark::Initialize(&argc, argv);
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: bench_itch [benchmark flags] STOCK.itch...\n");
        return 2;
    }
    try
    {
        for (int i = 1; i < argc; ++i)
        {
            const auto day = std::make_shared<const Day>(Load(argv[i]));
            const std::string stock = std::filesystem::path(argv[i]).stem().string();
            Register<Orderbook>("Orderbook", stock, day);
            Register<FastOrderbook>("FastOrderbook", stock, day);
        }
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
}
