#include "OrderIdTable.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <stdexcept>
#include <unordered_map>

namespace
{
TEST(OrderIdTableTest, InsertFindErase)
{
    OrderIdTable table(4);
    EXPECT_EQ(table.Find(0), kNoOrder); // zero is an ordinary ID, not a marker
    table.Insert(0, 7);
    table.Insert(~OrderId{0}, 8);
    EXPECT_EQ(table.Find(0), 7u);
    EXPECT_EQ(table.Find(~OrderId{0}), 8u);
    EXPECT_EQ(table.Erase(0), 7u);
    EXPECT_EQ(table.Erase(0), kNoOrder);
    EXPECT_EQ(table.Find(0), kNoOrder);
    EXPECT_EQ(table.Find(~OrderId{0}), 8u);
}

TEST(OrderIdTableTest, RejectsImpossibleLoad)
{
    EXPECT_THROW(OrderIdTable(10, 0.0), std::invalid_argument);
    EXPECT_THROW(OrderIdTable(10, 1.1), std::invalid_argument);
}

// Small, nearly full tables: long walks, constant wrap-around and gap closing.
TEST(OrderIdTableTest, MatchesUnorderedMapWhenNearlyFull)
{
    for (std::size_t capacity : {1u, 2u, 7u, 64u, 1000u})
    {
        SCOPED_TRACE(capacity);
        OrderIdTable table(capacity, 1.0);
        std::unordered_map<OrderId, OrderIndex> expected;
        std::mt19937_64 random(capacity);

        for (OrderIndex step = 0; step < 100'000; ++step)
        {
            const OrderId id = random() % (capacity * 3 / 2 + 1);
            const auto it = expected.find(id);
            ASSERT_EQ(table.Find(id), it == expected.end() ? kNoOrder : it->second);

            if (it != expected.end() && random() % 4 == 0)
            {
                ASSERT_EQ(table.Erase(id), it->second);
                expected.erase(it);
            }
            else if (it == expected.end() && expected.size() < capacity)
            {
                table.Insert(id, step);
                expected.emplace(id, step);
            }
        }
        for (const auto &[id, index] : expected)
            ASSERT_EQ(table.Find(id), index);
    }
}
} // namespace
