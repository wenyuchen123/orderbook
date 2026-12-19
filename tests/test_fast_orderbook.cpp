#include "FastOrderbook.h"
#include "Orderbook.h"
#include "compare.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <random>
#include <stdexcept>
#include <vector>

namespace
{
using enum OrderType;
using enum Side;
using Status = FastOrderbook::Status;
using Levels = std::vector<LevelInfo>;

// --- Rejections, which the original book does not have ---

TEST(FastOrderbookTest, FullBookRejectsOnlyOrdersThatCanRest)
{
    FastOrderbook book(2, 50, 150);
    Trades trades;
    EXPECT_EQ(book.AddOrder(GoodTillCancel, 1, Buy, 100, 5, trades), Status::Ok);
    EXPECT_EQ(book.AddOrder(GoodTillCancel, 2, Buy, 99, 5, trades), Status::Ok);

    EXPECT_EQ(book.AddOrder(GoodTillCancel, 3, Sell, 100, 5, trades), Status::BookFull);
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.GetOrderInfos().getBids(), (Levels{{100, 5}, {99, 5}}));

    EXPECT_EQ(book.AddOrder(ImmediateOrCancel, 4, Sell, 100, 5, trades), Status::Ok);
    EXPECT_EQ(trades, (Trades{{1, 4, 100, 5}}));
    EXPECT_EQ(book.AddOrder(GoodTillCancel, 5, Buy, 98, 5, trades), Status::Ok);
}

TEST(FastOrderbookTest, ModifyWorksWhenBookIsFull)
{
    FastOrderbook book(1, 50, 150);
    Trades trades;
    book.AddOrder(GoodTillCancel, 1, Buy, 100, 5, trades);
    EXPECT_EQ(book.ModifyOrder(1, Buy, 101, 6, trades), Status::Ok);
    EXPECT_EQ(book.GetOrderInfos().getBids(), (Levels{{101, 6}}));
}

TEST(FastOrderbookTest, RejectedCallsLeaveTheBookUnchanged)
{
    FastOrderbook book(10, 50, 150);
    Trades trades;
    book.AddOrder(GoodTillCancel, 1, Buy, 100, 5, trades);

    EXPECT_EQ(book.AddOrder(GoodTillCancel, 1, Sell, 100, 5, trades), Status::DuplicateId);
    EXPECT_EQ(book.AddOrder(GoodTillCancel, 2, Sell, 100, 0, trades), Status::ZeroQuantity);
    EXPECT_EQ(book.ModifyOrder(1, Buy, 101, 0, trades), Status::ZeroQuantity);
    EXPECT_EQ(book.ModifyOrder(2, Buy, 101, 5, trades), Status::UnknownId);
    EXPECT_EQ(book.CancelOrder(2), Status::UnknownId);
    EXPECT_EQ(book.AddOrder(GoodTillCancel, 2, Sell, 49, 5, trades), Status::PriceOutOfRange);
    EXPECT_EQ(book.AddOrder(ImmediateOrCancel, 2, Buy, 151, 5, trades), Status::PriceOutOfRange);
    EXPECT_EQ(book.ModifyOrder(1, Buy, 151, 5, trades), Status::PriceOutOfRange);

    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.Size(), 1u);
    EXPECT_EQ(book.GetOrderInfos().getBids(), (Levels{{100, 5}}));
}

TEST(FastOrderbookTest, FillOrKillSumsDoNotOverflow)
{
    FastOrderbook book(10, 50, 150);
    Trades trades;
    book.AddOrder(GoodTillCancel, 1, Sell, 100, 4'000'000'000u, trades);
    book.AddOrder(GoodTillCancel, 2, Sell, 101, 4'000'000'000u, trades);
    EXPECT_EQ(book.AddOrder(FillOrKill, 3, Buy, 101, 4'200'000'000u, trades), Status::Ok);
    EXPECT_EQ(trades, (Trades{{3, 1, 100, 4'000'000'000u}, {3, 2, 101, 200'000'000u}}));
}

// --- Differential test: both books must do exactly the same ---

struct DifferentialCase
{
    std::uint32_t seed;
    int priceRange; // few prices give deep queues, many give a sparse book
    int idRange;    // few IDs give frequent duplicates and reuse
};

class DifferentialTest : public ::testing::TestWithParam<DifferentialCase>
{
};

TEST_P(DifferentialTest, MatchesOriginalBook)
{
    const auto [seed, priceRange, idRange] = GetParam();
    constexpr int steps = 400'000;
    std::mt19937 random(seed);
    auto below = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };

    Orderbook original;
    FastOrderbook fast(static_cast<std::size_t>(idRange), 1000, 1000 + priceRange * 9 / 5);
    Trades expected, actual;
    std::size_t totalTrades = 0;

    for (int step = 0; step < steps; ++step)
    {
        SCOPED_TRACE(::testing::Message() << "seed " << seed << ", step " << step);
        const OrderId id = static_cast<OrderId>(1 + below(idRange));
        const Side side = below(2) == 0 ? Buy : Sell;
        const Quantity quantity = static_cast<Quantity>(1 + below(50));
        // Sides overlap by a fifth of the range, so limit orders often cross.
        const Price price = 1000 + below(priceRange) + (side == Sell ? priceRange * 4 / 5 : 0);

        bool accepted = true;
        Status status;
        expected.clear();
        actual.clear();

        // 30% cancel, 15% modify, 55% new orders
        const int action = below(100);

        // hints may name any ID, live or not, and must never change the result
        fast.PrefetchId(id);
        fast.PrefetchOrder(id);
        fast.PrefetchNeighbours(static_cast<OrderId>(1 + below(idRange)));
        const OrderType type = action < 80   ? GoodTillCancel
                               : action < 85 ? GoodForDay
                               : action < 90 ? ImmediateOrCancel
                               : action < 95 ? FillOrKill
                                             : Market;
        try
        {
            if (action < 30)
                original.CancelOrder(id);
            else if (action < 45)
                expected = original.ModifyOrders(OrderModify(id, side, price, quantity));
            else
                expected = original.AddOrder(type == Market ? std::make_shared<Order>(type, id, side, quantity)
                                                            : std::make_shared<Order>(type, id, side, price, quantity));
        }
        catch (const std::runtime_error &)
        {
            accepted = false;
        }

        if (action < 30)
            status = fast.CancelOrder(id);
        else if (action < 45)
            status = fast.ModifyOrder(id, side, price, quantity, actual);
        else
            status = fast.AddOrder(type, id, side, price, quantity, actual);

        // Every ID rests at most once, so a book with room for all IDs is full only
        // when each one is in use, and then any new order is a duplicate.
        ASSERT_EQ(status == Status::Ok, accepted);
        ASSERT_EQ(actual, expected);
        ASSERT_EQ(fast.Size(), original.Size());
        totalTrades += actual.size();

        if (step % 97 == 0 || step == steps - 1)
        {
            const auto a = fast.GetOrderInfos(), b = original.GetOrderInfos();
            ASSERT_EQ(a.getBids(), b.getBids());
            ASSERT_EQ(a.getAsks(), b.getAsks());
        }
    }
    EXPECT_GT(totalTrades, 10'000u); // the run really exercised matching
}

// The operations that rebuild a book from a feed. They never match, so the books get crossed.
TEST(FeedOperationsTest, MatchOriginalBook)
{
    for (int priceRange : {3, 50, 2000})
    {
        SCOPED_TRACE(priceRange);
        constexpr int idRange = 800, steps = 300'000;
        std::mt19937 random(static_cast<unsigned>(priceRange));
        auto below = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
        Orderbook original;
        FastOrderbook fast(idRange, 1, priceRange);
        int acceptedSteps = 0, firstInLine = 0;

        for (int step = 0; step < steps; ++step)
        {
            const OrderId id = static_cast<OrderId>(1 + below(idRange));
            const OrderId otherId = static_cast<OrderId>(1 + below(idRange));
            const Side side = below(2) == 0 ? Buy : Sell;
            const Price price = 1 + below(priceRange);
            const Quantity quantity = static_cast<Quantity>(1 + below(40));
            const int action = below(10);

            bool accepted = true;
            try
            {
                if (action < 4)
                    original.RestOrder(std::make_shared<Order>(GoodTillCancel, id, side, price, quantity));
                else if (action < 7)
                    original.ReduceOrder(id, quantity);
                else if (action < 9)
                    original.ReplaceOrder(id, otherId, price, quantity);
                else
                    original.CancelOrder(id);
            }
            catch (const std::exception &)
            {
                accepted = false;
            }

            const Status status = action < 4   ? fast.RestOrder(GoodTillCancel, id, side, price, quantity)
                                  : action < 7 ? fast.ReduceOrder(id, quantity)
                                  : action < 9 ? fast.ReplaceOrder(id, otherId, price, quantity)
                                               : fast.CancelOrder(id);
            ASSERT_EQ(status == Status::Ok, accepted) << "step " << step;
            ASSERT_EQ(fast.Size(), original.Size()) << "step " << step;
            ASSERT_EQ(fast.IsFirstInLine(otherId), original.IsFirstInLine(otherId)) << "step " << step;
            acceptedSteps += accepted;
            firstInLine += fast.IsFirstInLine(otherId);

            if (step % 97 == 0 || step == steps - 1)
            {
                const auto a = fast.GetOrderInfos(), b = original.GetOrderInfos();
                ASSERT_EQ(a.getBids(), b.getBids()) << "step " << step;
                ASSERT_EQ(a.getAsks(), b.getAsks()) << "step " << step;
            }
        }
        EXPECT_GT(acceptedSteps, steps / 4);
        EXPECT_GT(firstInLine, 100);
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, DifferentialTest,
                         ::testing::Values(DifferentialCase{1, 10, 300}, DifferentialCase{2, 10, 2000},
                                           DifferentialCase{3, 100, 2000}, DifferentialCase{4, 1000, 2000},
                                           DifferentialCase{5, 5000, 500}, DifferentialCase{6, 40, 20}));
} // namespace
