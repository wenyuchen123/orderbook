#include "PriceBitmap.h"
#include "PriceLevels.h"

#include <gtest/gtest.h>

#include <random>
#include <set>
#include <stdexcept>
#include <vector>

namespace
{
// Sizes on both sides of the points where the bitmap needs another word in each layer.
TEST(PriceBitmapTest, MatchesSetAtManySizes)
{
    for (std::size_t size : {1u, 63u, 64u, 65u, 4096u, 4097u, 262'144u, 600'000u})
    {
        SCOPED_TRACE(size);
        PriceBitmap bitmap(size);
        std::set<std::size_t> expected;
        std::mt19937 random(static_cast<unsigned>(size));

        for (int step = 0; step < 20'000; ++step)
        {
            // keep the set small, so searches often have to cross many empty words
            const std::size_t i = random() % size;
            if (expected.size() > 12)
            {
                bitmap.Clear(*expected.begin());
                expected.erase(expected.begin());
            }
            if (random() % 2 == 0)
            {
                bitmap.Set(i);
                expected.insert(i);
            }
            else
            {
                bitmap.Clear(i);
                expected.erase(i);
            }

            for (std::size_t from : {std::size_t{0}, i, i + 1, size - 1, size})
            {
                const auto it = expected.lower_bound(from);
                ASSERT_EQ(bitmap.FindFrom(from), it == expected.end() ? PriceBitmap::kNone : *it);
            }
        }
    }
}

template <Side S>
void ExpectPrices(const PriceLevels<S> &levels, const std::vector<Price> &expected)
{
    std::vector<Price> prices;
    levels.ForEach([&](Price price, const PriceLevel &) { prices.push_back(price); return true; });
    EXPECT_EQ(prices, expected);
    ASSERT_EQ(levels.Empty(), expected.empty());
    if (!expected.empty())
    {
        EXPECT_EQ(levels.BestPrice(), expected.front());
    }
}

TEST(PriceLevelsTest, BestIsHighestBidAndLowestAskUpToTheEdges)
{
    PriceLevels<Side::Buy> bids(-5, 200);
    PriceLevels<Side::Sell> asks(-5, 200);
    for (Price price : {100, -5, 200, 99})
    {
        bids.GetOrCreate(price).first = 0;
        asks.GetOrCreate(price).first = 0;
    }
    ExpectPrices(bids, {200, 100, 99, -5});
    ExpectPrices(asks, {-5, 99, 100, 200});

    bids.Get(200) = {};
    bids.Remove(200);
    asks.Get(99) = {};
    asks.Remove(99);
    ExpectPrices(bids, {100, 99, -5});
    ExpectPrices(asks, {-5, 100, 200});
}

TEST(PriceLevelsTest, RejectsEmptyRange)
{
    EXPECT_THROW(PriceLevels<Side::Buy>(10, 9), std::invalid_argument);
}
} // namespace
