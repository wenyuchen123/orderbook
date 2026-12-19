#pragma once

#include "OrderIdTable.h"
#include "OrderPool.h"
#include "OrderbookLevelInfos.h"
#include "Ordertype.h"
#include "PriceLevels.h"
#include "Side.h"
#include "Trade.h"
#include "Usings.h"

#include <cstddef>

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
        BookFull
    };

    FastOrderbook(std::size_t maxOrders, Price minPrice, Price maxPrice)
        : minPrice_(minPrice), maxPrice_(maxPrice), pool_(maxOrders), bids_(minPrice, maxPrice), asks_(minPrice, maxPrice),
          ids_(maxOrders)
    {
    }

    // Each trade is appended to trades, which the caller owns and can reuse between calls.
    // price is ignored for market orders. Order types that can rest are rejected when the
    // book is full, even if they would have traded completely.
    Status AddOrder(OrderType type, OrderId id, Side side, Price price, Quantity quantity, Trades &trades);
    Status CancelOrder(OrderId id);

    // Cancel and add in one step: the order keeps its type and goes to the back of the queue.
    Status ModifyOrder(OrderId id, Side side, Price price, Quantity quantity, Trades &trades);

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
