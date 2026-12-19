#pragma once

#include "OrderIdTable.h"
#include "OrderPool.h"
#include "OrderbookLevelInfos.h"
#include "Ordertype.h"
#include "PageAllocator.h"
#include "PriceLevels.h"
#include "Side.h"
#include "Trade.h"
#include "Usings.h"

#include <cstddef>
#include <optional>

// Same matching rules as Orderbook, with a memory layout designed for the cache.
//
// Holds a fixed number of orders at prices in a fixed range. Problems are reported as a Status rather than thrown,
// and a rejected call leaves the book unchanged. After construction nothing allocates,
// as long as the caller's trades vector has room.
class FastOrderbook
{
public:
    enum class Status
    {
        Ok,
        DuplicateId,
        UnknownId,
        ZeroQuantity,
        PriceOutOfRange,
        BookFull,
        QuantityTooLarge
    };

    FastOrderbook(std::size_t maxOrders, Price minPrice, Price maxPrice, Pages pages = Pages::Huge)
        : minPrice_(minPrice), maxPrice_(maxPrice), pool_(maxOrders, pages), bids_(minPrice, maxPrice),
          asks_(minPrice, maxPrice), ids_(maxOrders, OrderIdTable::kDefaultLoad, pages)
    {
    }

    // Each trade is appended to trades, which the caller owns and can reuse between calls.
    // price is ignored for market orders. Order types that can rest are rejected when the
    // book is full, even if they would have traded completely.
    Status AddOrder(OrderType type, OrderId id, Side side, Price price, Quantity quantity, Trades &trades);
    Status CancelOrder(OrderId id);

    // Cancel and add in one step: the order keeps its type and goes to the back of the queue.
    Status ModifyOrder(OrderId id, Side side, Price price, Quantity quantity, Trades &trades);

    // For rebuilding a book from a feed whose orders were already matched elsewhere.
    // None of these match, so the book may be crossed if the feed says so.
    Status RestOrder(OrderType type, OrderId id, Side side, Price price, Quantity quantity);

    // Takes quantity off an order, which keeps its place in the queue. Removes it when nothing is left.
    Status ReduceOrder(OrderId id, Quantity quantity);

    // Swaps an order for a new one on the same side, at the back of the queue at its price.
    Status ReplaceOrder(OrderId oldId, OrderId newId, Price price, Quantity quantity);

    // Empty if the order is not in the book.
    std::optional<Side> SideOf(OrderId id) const;

    // Whether this order would be the next on its side to trade.
    bool IsFirstInLine(OrderId id) const;

    // Optional hints for callers that can see a few operations ahead, for example because a
    // network packet carries several. They never change the book. The work for one order is
    // split into stages that each depend on memory loaded by the one before, so call them in
    // order, a few operations apart, and different orders' loads overlap.
    void PrefetchId(OrderId id) const { ids_.Prefetch(id); }
    void PrefetchOrder(OrderId id) const { pool_.Prefetch(ids_.Find(id)); }
    void PrefetchNeighbours(OrderId id) const
    {
        const OrderIndex index = ids_.Find(id);
        if (index == kNoOrder)
            return;
        pool_.Prefetch(pool_[index].prev);
        pool_.Prefetch(pool_[index].next);
    }

    std::size_t Size() const { return pool_.Size(); }
    OrderbookLevelInfos GetOrderInfos() const;

private:
    bool InRange(Price price) const { return price >= minPrice_ && price <= maxPrice_; }

    template <Side Incoming>
    Status Add(OrderType type, OrderId id, Price price, Quantity quantity, Trades &trades);

    // Trades against the other side up to the limit price; returns the quantity left over.
    template <Side Incoming>
    Quantity Match(OrderId id, Price limit, Quantity quantity, Trades &trades);

    template <Side Incoming>
    bool CanFill(Price limit, Quantity quantity) const;

    template <Side S>
    void Rest(OrderType type, OrderId id, Price price, Quantity quantity);

    template <Side S>
    void Unlink(const OrderNode &node);

    void Remove(OrderIndex index);

    template <Side S>
    auto &Levels()
    {
        if constexpr (S == Side::Buy)
            return bids_;
        else
            return asks_;
    }

    template <Side S>
    const auto &Levels() const
    {
        if constexpr (S == Side::Buy)
            return bids_;
        else
            return asks_;
    }

    Price minPrice_;
    Price maxPrice_;
    OrderPool pool_;
    PriceLevels<Side::Buy> bids_;
    PriceLevels<Side::Sell> asks_;
    OrderIdTable ids_;
};
