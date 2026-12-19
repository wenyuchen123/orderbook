#include "OrderPool.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
TEST(OrderPoolTest, NodesNeverStraddleCacheLines)
{
    OrderPool pool(4);
    for (OrderIndex i = 0; i < 4; ++i)
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(&pool[i]) % 32, 0u);
}

TEST(OrderPoolTest, FullPoolReturnsNoOrderUntilOneIsFreed)
{
    OrderPool pool(2);
    const OrderIndex a = pool.Allocate();
    const OrderIndex b = pool.Allocate();
    EXPECT_NE(a, b);
    EXPECT_EQ(pool.Allocate(), kNoOrder);
    EXPECT_EQ(pool.Size(), 2u);

    pool.Free(a);
    EXPECT_EQ(pool.Size(), 1u);
    EXPECT_EQ(pool.Allocate(), a);
    EXPECT_EQ(pool.Allocate(), kNoOrder);
}

TEST(OrderPoolTest, MostRecentlyFreedIsReusedFirst)
{
    OrderPool pool(3);
    const OrderIndex a = pool.Allocate();
    const OrderIndex b = pool.Allocate();
    pool.Free(a);
    pool.Free(b);
    EXPECT_EQ(pool.Allocate(), b);
    EXPECT_EQ(pool.Allocate(), a);
}

TEST(OrderPoolTest, EmptyAndOversizedPools)
{
    OrderPool empty(0);
    EXPECT_EQ(empty.Allocate(), kNoOrder);
    EXPECT_THROW(OrderPool(std::size_t{kNoOrder} + 1), std::invalid_argument);
}

// If a position were ever handed out twice, one owner would overwrite the other's ID.
TEST(OrderPoolTest, RandomChurnNeverSharesANode)
{
    constexpr std::size_t capacity = 500;
    OrderPool pool(capacity);
    std::vector<std::pair<OrderIndex, OrderId>> live;
    std::mt19937 random(1);
    OrderId nextId = 1;
    std::size_t timesFull = 0;

    for (int step = 0; step < 200'000; ++step)
    {
        if (live.empty() || random() % 100 < 52)
        {
            const OrderIndex index = pool.Allocate();
            ASSERT_EQ(index == kNoOrder, live.size() == capacity);
            if (index == kNoOrder)
            {
                ++timesFull;
                continue;
            }
            ASSERT_LT(index, capacity);
            pool[index].id = nextId;
            live.emplace_back(index, nextId++);
        }
        else
        {
            std::swap(live[random() % live.size()], live.back());
            const auto [index, id] = live.back();
            ASSERT_EQ(pool[index].id, id);
            pool.Free(index);
            live.pop_back();
        }
        ASSERT_EQ(pool.Size(), live.size());
    }

    EXPECT_GT(timesFull, 0u); // the full case was really exercised
    for (const auto &[index, id] : live)
        EXPECT_EQ(pool[index].id, id);
}
} // namespace
