// How full can the ID table get before it slows down?

#include "OrderIdTable.h"
#include "workload.h"

#include <benchmark/benchmark.h>

#include <cstddef>
#include <utility>
#include <vector>

namespace
{
// Erases a random ID, then inserts a new one, at a constant number of entries.
//   load:   percentage of slots in use
//   random: 1 for random IDs, 0 for sequential ones, which spread unusually evenly
void BM_IdTableChurn(benchmark::State &state)
{
    constexpr std::size_t entries = 1 << 20;
    constexpr std::size_t steps = 1'000'000;
    const double load = static_cast<double>(state.range(0)) / 100;
    const bool randomIds = state.range(1) != 0;

    workload::detail::Random random(1);
    std::vector<OrderId> live(entries);
    OrderId sequence = 1;
    auto newId = [&] { return randomIds ? random.Next() : sequence++; };

    OrderIdTable table(entries, load);
    for (OrderId &id : live)
        table.Insert(id = newId(), 0);

    auto makeSteps = [&]
    {
        std::vector<std::pair<OrderId, OrderId>> result(steps); // {erase, insert}
        for (auto &[erased, inserted] : result)
        {
            OrderId &slot = live[random.Below(entries)];
            erased = slot;
            inserted = slot = newId();
        }
        return result;
    };
    auto run = [&](const auto &list)
    {
        for (const auto &[erased, inserted] : list)
        {
            benchmark::DoNotOptimize(table.Erase(erased));
            table.Insert(inserted, 0);
        }
    };

    run(makeSteps());
    run(makeSteps()); // replace most of the first entries before timing

    for (auto _ : state)
    {
        state.PauseTiming();
        const auto list = makeSteps();
        state.ResumeTiming();
        run(list);
    }
    state.counters["pairs/s"] = benchmark::Counter(static_cast<double>(steps * state.iterations()), benchmark::Counter::kIsRate);
    state.counters["MB"] = static_cast<double>(entries) / load * 16 / 1e6;
}
BENCHMARK(BM_IdTableChurn)
    ->ArgNames({"load", "random"})
    ->ArgsProduct({{25, 50, 60, 70, 80, 90, 95}, {0, 1}})
    ->Iterations(3)
    ->Unit(benchmark::kMillisecond);
} // namespace
