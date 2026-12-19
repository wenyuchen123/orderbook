#include "MatchingPipeline.h"
#include "SpscQueue.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <vector>

namespace
{
TEST(SpscQueueTest, FillsDrainsAndWrapsAround)
{
    SpscQueue<int> queue(3);
    EXPECT_EQ(queue.Capacity(), 4u); // rounded up, and every slot is usable
    EXPECT_EQ(queue.Readable(), 0u);

    int next = 0, expected = 0;
    for (int round = 0; round < 10; ++round)
    {
        while (queue.TryPush(next))
            ++next;
        EXPECT_EQ(next - expected, 4);
        ASSERT_EQ(queue.Readable(4), 4u);
        for (int i = 0; i < 4; ++i)
            EXPECT_EQ(queue.Peek(static_cast<std::size_t>(i)), expected + i);
        queue.Pop(3); // leave one, so the start moves through every slot
        expected += 3;
        EXPECT_EQ(queue.Readable(4), 1u);
        EXPECT_EQ(queue.Peek(), expected);
    }
}

TEST(SpscQueueTest, CloseIsSeenOnlyAfterTheLastItem)
{
    SpscQueue<int> queue(4);
    queue.Push(1);
    queue.Close();
    EXPECT_EQ(queue.WaitReadable(), 1u);
    queue.Pop();
    EXPECT_EQ(queue.WaitReadable(), 0u);
}

TEST(SpscQueueTest, RejectsBadCapacity) { EXPECT_THROW(SpscQueue<int>(0), std::invalid_argument); }

// Two fields, so a torn or early read would show up as a mismatch.
TEST(SpscQueueTest, TwoThreadsSeeEveryItemOnceInOrder)
{
    struct Item
    {
        std::uint64_t value;
        std::uint64_t copy;
    };
    for (std::size_t capacity : {1u, 2u, 64u, 4096u})
    {
        SCOPED_TRACE(capacity);
        constexpr std::uint64_t count = 200'000;
        SpscQueue<Item> queue(capacity);
        std::thread producer([&]
        {
            for (std::uint64_t i = 0; i < count; ++i)
                queue.Push({i, ~i});
            queue.Close();
        });

        std::uint64_t expected = 0, wrong = 0;
        while (const std::size_t waiting = queue.WaitReadable(8))
        {
            for (std::size_t i = 0; i < waiting; ++i, ++expected)
                wrong += queue.Peek(i).value != expected || queue.Peek(i).copy != ~expected;
            queue.Pop(waiting);
        }
        producer.join();
        EXPECT_EQ(expected, count);
        EXPECT_EQ(wrong, 0u);
    }
}

auto Fields(const Event &e) { return std::tuple(e.time, e.id, e.sellId, e.price, e.quantity, e.kind, e.status); }

std::vector<OrderMessage> RandomMessages(std::size_t count)
{
    std::mt19937 random(1);
    std::vector<OrderMessage> messages;
    for (std::size_t i = 0; i < count; ++i)
    {
        OrderMessage m{};
        m.id = 1 + random() % 2000;
        m.time = i;
        m.side = random() % 2 ? Side::Buy : Side::Sell;
        m.price = static_cast<Price>(1 + random() % 100) + (m.side == Side::Sell ? 60 : 0);
        m.quantity = random() % 50; // sometimes zero, which the book rejects
        const unsigned roll = random() % 10;
        m.action = roll < 6 ? Action::Add : roll < 9 ? Action::Cancel : Action::Modify;
        m.type = static_cast<OrderType>(random() % 5);
        messages.push_back(m);
    }
    return messages;
}

// The threaded pipeline must report exactly what a plain loop does, in the same order.
// Tiny queues make every stage run into full and empty queues all the time.
TEST(MatchingPipelineTest, SameEventsAsSingleThread)
{
    const std::vector<OrderMessage> messages = RandomMessages(50'000);
    std::vector<Event> expected;
    FastOrderbook reference(1000, 1, 160); // small enough to be full at times
    Trades trades;
    for (const OrderMessage &m : messages)
        Execute(reference, m, trades, [&](const Event &e) { expected.push_back(e); });
    ASSERT_GT(expected.size(), messages.size() + 1000); // there were trades

    for (bool prefetch : {false, true})
        for (std::size_t capacity : {1u, 8u, 1024u})
        {
            SCOPED_TRACE(::testing::Message() << "prefetch " << prefetch << ", capacity " << capacity);
            FastOrderbook book(1000, 1, 160);
            SpscQueue<OrderMessage> orders(capacity);
            SpscQueue<Event> events(capacity);
            std::thread gateway([&]
            {
                for (const OrderMessage &m : messages)
                    orders.Push(m);
                orders.Close();
            });
            std::thread matcher([&] { RunMatcher(book, orders, events, prefetch); });

            std::vector<Event> actual;
            while (const std::size_t waiting = events.WaitReadable())
            {
                for (std::size_t i = 0; i < waiting; ++i)
                    actual.push_back(events.Peek(i));
                events.Pop(waiting);
            }
            gateway.join();
            matcher.join();

            ASSERT_EQ(actual.size(), expected.size());
            for (std::size_t i = 0; i < actual.size(); ++i)
                ASSERT_EQ(Fields(actual[i]), Fields(expected[i])) << "event " << i;
            EXPECT_EQ(book.Size(), reference.Size());
        }
}
} // namespace
