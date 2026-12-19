#pragma once

// The matching engine as a stage between two queues:
//
//   gateway thread -> [orders] -> matching thread -> [events] -> publisher thread
//
// One thread owns the book, so matching needs no locks and keeps a strict order.

#include "FastOrderbook.h"
#include "SpscQueue.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

enum class Action : std::uint8_t
{
    Add,
    Cancel,
    Modify
};

// A request from a client.
struct OrderMessage
{
    OrderId id;
    std::uint64_t time; // set by the sender and copied to every resulting event
    Price price;
    Quantity quantity;
    OrderType type : 8;
    Side side : 8;
    Action action : 8;
};
static_assert(sizeof(OrderMessage) == 32);

// What the engine reports: any number of trades, then one acknowledgement per request.
struct Event
{
    enum class Kind : std::uint8_t
    {
        Trade,
        Acknowledgement
    };

    std::uint64_t time;
    OrderId id;     // the buyer in a trade
    OrderId sellId; // trades only
    Price price;    // trades only
    Quantity quantity; // trades only
    Kind kind;
    FastOrderbook::Status status; // acknowledgements only
};

// Runs one request and passes each event to emit. trades is scratch space.
template <typename Emit>
void Execute(FastOrderbook &book, const OrderMessage &m, Trades &trades, Emit &&emit)
{
    trades.clear();
    FastOrderbook::Status status{};
    switch (m.action)
    {
    case Action::Add:
        status = book.AddOrder(m.type, m.id, m.side, m.price, m.quantity, trades);
        break;
    case Action::Cancel:
        status = book.CancelOrder(m.id);
        break;
    case Action::Modify:
        status = book.ModifyOrder(m.id, m.side, m.price, m.quantity, trades);
        break;
    }
    for (const Trade &t : trades)
        emit(Event{m.time, t.buyId, t.sellId, t.price, t.qty, Event::Kind::Trade, {}});
    emit(Event{m.time, m.id, 0, 0, 0, Event::Kind::Acknowledgement, status});
}

// The matching thread: handles orders until their queue is closed and empty, then closes events.
//
// With prefetch, the requests already waiting in the queue are used to load their orders
// early. That pays off for books much larger than the cache; see RESULTS.md.
inline void RunMatcher(FastOrderbook &book, SpscQueue<OrderMessage> &orders, SpscQueue<Event> &events, bool prefetch)
{
    // Orders leave the queue in batches, but each one's events are published at once.
    constexpr std::size_t maxBatch = 64;
    constexpr std::size_t idAhead = 12, orderAhead = 8, neighbourAhead = 4;

    Trades trades;
    trades.reserve(1024);
    auto publish = [&](const Event &event) { events.Push(event); };

    while (const std::size_t waiting = orders.WaitReadable(maxBatch))
    {
        const std::size_t batch = std::min(waiting, maxBatch);

        // Hint stages may run up to the end of what is waiting, beyond this batch.
        auto hint = [&](std::size_t i, auto stage)
        {
            if (i >= waiting)
                return;
            const OrderMessage &m = orders.Peek(i);
            stage(m);
        };
        auto hintId = [&](const OrderMessage &m) { book.PrefetchId(m.id); };
        auto hintOrder = [&](const OrderMessage &m) { if (m.action != Action::Add) book.PrefetchOrder(m.id); };
        auto hintNeighbours = [&](const OrderMessage &m) { if (m.action != Action::Add) book.PrefetchNeighbours(m.id); };

        const bool useHints = prefetch && waiting > 1;
        if (useHints)
        {
            // the first few of a batch have no earlier iteration to prepare them
            for (std::size_t i = 0; i < idAhead; ++i)
                hint(i, hintId);
            for (std::size_t i = 0; i < orderAhead; ++i)
                hint(i, hintOrder);
            for (std::size_t i = 0; i < neighbourAhead; ++i)
                hint(i, hintNeighbours);
        }
        for (std::size_t i = 0; i < batch; ++i)
        {
            if (useHints)
            {
                hint(i + idAhead, hintId);
                hint(i + orderAhead, hintOrder);
                hint(i + neighbourAhead, hintNeighbours);
            }
            Execute(book, orders.Peek(i), trades, publish);
        }
        orders.Pop(batch);
    }
    events.Close();
}
