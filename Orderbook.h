#pragma once

#include "Order.h"
#include "Usings.h"
#include "Trade.h"
#include "OrderModify.h"
#include "OrderbookLevelInfos.h"

#include <map>
#include <unordered_map>
#include <list>
#include <memory>
#include <optional>

class Orderbook
{
private:
    std::map<Price, OrderPtrs, std::greater<Price>> bids_; // best bid (highest price) at begin()
    std::map<Price, OrderPtrs, std::less<Price>> asks_;    // best ask (lowest price) at begin()

    // for O(1) fast lookup in a list. e.g., order cancellation
    struct OrderEntry
    {
        OrderPtr order_;
        OrderPtrs::iterator location_;
    };
    std::unordered_map<OrderId, OrderEntry> orders_;

    struct LevelData
    {
        Quantity quantity_{0};   // e.g., total shares from all orders
        Quantity orderCount_{0}; // number of orders

        enum class Action
        {
            Add,
            Remove,
            Match
        };
    };
    std::unordered_map<Price, LevelData> data_;

    // match crossing orders after an order on incomingSide was added
    Trades MatchOrders(Side incomingSide);

    // put an order at the back of the queue at its price and register its ID
    void Insert(const OrderPtr &order);

public:
    // constructor and destructor
    Orderbook() = default;
    ~Orderbook() = default;

    // getters
    const auto &getBids() const { return bids_; }
    const auto &getAsks() const { return asks_; }
    std::size_t Size() const { return orders_.size(); }

    // public methods to add, cancel, and modify orders
    Trades AddOrder(OrderPtr order);
    void CancelOrder(OrderId orderId);
    Trades ModifyOrders(OrderModify mod); // cancel + add; allow user to change price and quantity

    // For rebuilding a book from a feed whose orders were already matched elsewhere.
    // None of these match; reducing keeps the order's place in the queue, replacing does not.
    void RestOrder(OrderPtr order);
    void ReduceOrder(OrderId orderId, Quantity quantity); // removes the order when nothing is left
    void ReplaceOrder(OrderId oldId, OrderId newId, Price price, Quantity quantity);
    std::optional<Side> SideOf(OrderId orderId) const; // empty if the order is not in the book
    bool IsFirstInLine(OrderId orderId) const; // would this order be the next on its side to trade?

    OrderbookLevelInfos GetOrderInfos() const;
};