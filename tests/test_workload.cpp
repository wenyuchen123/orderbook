#include "benchmarks/workload.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>

using namespace workload;

namespace
{
Config SmallConfig(std::uint64_t seed = 1)
{
    Config config;
    config.liveOrders = 1000;
    config.measuredOps = 100'000;
    config.seed = seed;
    return config;
}

TEST(WorkloadTest, SameSeedGivesSameTraceAndOtherSeedDiffers)
{
    const Trace a(SmallConfig(1)), b(SmallConfig(1)), c(SmallConfig(2));
    EXPECT_TRUE(std::ranges::equal(a.Warmup(), b.Warmup()));
    EXPECT_TRUE(std::ranges::equal(a.Measured(), b.Measured()));
    EXPECT_FALSE(std::ranges::equal(a.Measured(), c.Measured()));
}

TEST(WorkloadTest, LiveOrdersStayNearTarget)
{
    for (std::size_t target : {1000u, 16000u})
    {
        Config config = SmallConfig();
        config.liveOrders = target;
        const Trace trace(config);
        EXPECT_GE(trace.GetSummary().minLive, target * 97 / 100);
        EXPECT_LE(trace.GetSummary().maxLive, target * 103 / 100);
    }
}

TEST(WorkloadTest, MixMatchesConfig)
{
    const Trace trace(SmallConfig());
    std::array<double, 4> percent{};
    for (const Op &op : trace.Measured())
        percent[static_cast<std::size_t>(op.kind)] += 100.0 / static_cast<double>(trace.Measured().size());

    EXPECT_NEAR(percent[0], 45, 1.5); // add
    EXPECT_NEAR(percent[1], 40, 1.5); // cancel
    EXPECT_NEAR(percent[2], 10, 1.5); // modify
    EXPECT_NEAR(percent[3], 5, 1.5);  // take
}

TEST(WorkloadTest, CancelsAreNotInArrivalOrder)
{
    const Trace trace(SmallConfig());
    std::size_t cancels = 0, olderThanPrevious = 0;
    OrderId previous = 0;
    for (const Op &op : trace.Measured())
    {
        if (op.kind != OpKind::Cancel)
            continue;
        ++cancels;
        olderThanPrevious += op.id < previous;
        previous = op.id;
    }
    EXPECT_GT(olderThanPrevious, cancels / 3);
}

TEST(WorkloadTest, ReplayIsValidAndOnlyTakesTrade)
{
    const Trace trace(SmallConfig());
    Orderbook book;
    for (const Op &op : trace.Warmup())
        Apply(book, op);

    std::size_t trades = 0;
    std::uint64_t checksum = 0;
    for (const Op &op : trace.Measured())
    {
        const Trades result = Apply(book, op);
        ASSERT_EQ(!result.empty(), op.kind == OpKind::Take);
        trades += result.size();
        checksum = AddToChecksum(checksum, result);
    }
    EXPECT_EQ(trades, trace.GetSummary().trades);
    EXPECT_EQ(checksum, trace.GetSummary().checksum);
    EXPECT_EQ(book.Size(), trace.GetSummary().finalLive);
}
} // namespace
