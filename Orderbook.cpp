#include "Orderbook.h"
#include "Order.h"
#include <stdexcept>

Trades Orderbook::AddOrder(OrderPtr order)
{
    if (orders_.contains(order->getOrderId()))
        throw std::runtime_error("Duplicate order ID");

    Trades trades;

    // 1. Market Orders
    if (order->getOrderType() == OrderType::Market)
    {
        if (order->getSide() == Side::Buy)
        {
            while (order->getRemainingQuantity() > 0 && !asks_.empty())
            {
                auto &bestAsk = *asks_.begin();
                auto askOrder = bestAsk.second.front();
                auto askId = askOrder->getOrderId();

                Quantity qty = std::min(order->getRemainingQuantity(), askOrder->getRemainingQuantity());
                order->Fill(qty);
                askOrder->Fill(qty);

                trades.push_back({order->getOrderId(), askOrder->getOrderId(), bestAsk.first, qty});

                if (askOrder->isFilled())
                {
                    bestAsk.second.pop_front();
                    orders_.erase(askId);
                    if (bestAsk.second.empty())
                        asks_.erase(bestAsk.first);
                }
                else
                {
                    auto entryIt = orders_.find(askId);
                    if (entryIt != orders_.end())
                        entryIt->second.location_ = bestAsk.second.begin();
                }
            }
        }
        else
        { // Market Sell
            while (order->getRemainingQuantity() > 0 && !bids_.empty())
            {
                auto &bestBid = *bids_.begin();
                auto bidOrder = bestBid.second.front();
                auto bidId = bidOrder->getOrderId();

                Quantity qty = std::min(order->getRemainingQuantity(), bidOrder->getRemainingQuantity());
                order->Fill(qty);
                bidOrder->Fill(qty);

                trades.push_back({bidOrder->getOrderId(), order->getOrderId(), bestBid.first, qty});

                if (bidOrder->isFilled())
                {
                    bestBid.second.pop_front();
                    orders_.erase(bidId);
                    if (bestBid.second.empty())
                        bids_.erase(bestBid.first);
                }
                else
                {
                    auto entryIt = orders_.find(bidId);
                    if (entryIt != orders_.end())
                        entryIt->second.location_ = bestBid.second.begin();
                }
            }
        }
        return trades;
    }

    // 2. Fill-Or-Kill (FOK)
    if (order->getOrderType() == OrderType::FillOrKill)
    {
        Quantity needed = order->getRemainingQuantity();
        Quantity available = 0;

        if (order->getSide() == Side::Buy)
        {
            for (auto &[price, bucket] : asks_)
            {
                if (price > order->getPrice())
                    break;
                for (auto &o : bucket)
                {
                    available += o->getRemainingQuantity();
                    if (available >= needed)
                        break;
                }
                if (available >= needed)
                    break;
            }
        }
        else
        {
            for (auto &[price, bucket] : bids_)
            {
                if (price < order->getPrice())
                    break;
                for (auto &o : bucket)
                {
                    available += o->getRemainingQuantity();
                    if (available >= needed)
                        break;
                }
                if (available >= needed)
                    break;
            }
        }

        if (available < needed)
            return {};
    }

    // 3. Every order with a limit price: insert, register, then match
    Insert(order);

    auto newTrades = MatchOrders(order->getSide());
    trades.insert(trades.end(), newTrades.begin(), newTrades.end());

    // Immediate-Or-Cancel (IOC): whatever did not match must not rest
    if (order->getOrderType() == OrderType::ImmediateOrCancel && !order->isFilled())
        CancelOrder(order->getOrderId());

    return trades;
};

void Orderbook::CancelOrder(OrderId orderId)
{
    auto it = orders_.find(orderId);
    if (it == orders_.end())
        throw std::runtime_error("Order not found");

    auto &entry = it->second;
    OrderPtr order = entry.order_;

    if (order->getSide() == Side::Buy)
    {
        auto &bucket = bids_[order->getPrice()];
        bucket.erase(entry.location_);
        if (bucket.empty())
            bids_.erase(order->getPrice());
    }
    else
    {
        auto &bucket = asks_[order->getPrice()];
        bucket.erase(entry.location_);
        if (bucket.empty())
            asks_.erase(order->getPrice());
    }

    orders_.erase(it);
};

Trades Orderbook::MatchOrders(Side incomingSide)
{
    Trades trades;

    while (!bids_.empty() && !asks_.empty())
    {
        auto &bestBid = *bids_.begin(); // highest buy
        auto &bestAsk = *asks_.begin(); // lowest ask

        Price bidPrice = bestBid.first;
        Price askPrice = bestAsk.first;
        if (bidPrice < askPrice)
            break; // no match

        auto &bidOrder = bestBid.second.front();
        auto &askOrder = bestAsk.second.front();
        auto bidId = bidOrder->getOrderId();
        auto askId = askOrder->getOrderId();

        Quantity qty = std::min(bidOrder->getRemainingQuantity(), askOrder->getRemainingQuantity());
        bidOrder->Fill(qty);
        askOrder->Fill(qty);

        // the order that was already resting sets the trade price
        Price tradePrice = incomingSide == Side::Buy ? askPrice : bidPrice;
        trades.push_back({bidOrder->getOrderId(), askOrder->getOrderId(), tradePrice, qty});

        if (bidOrder->isFilled())
        {
            bestBid.second.pop_front();
            orders_.erase(bidId);
            if (bestBid.second.empty())
                bids_.erase(bidPrice);
        }
        else
        {
            auto entryIt = orders_.find(bidId);
            if (entryIt != orders_.end())
                entryIt->second.location_ = bestBid.second.begin();
        }
        if (askOrder->isFilled())
        {
            bestAsk.second.pop_front();
            orders_.erase(askId);
            if (bestAsk.second.empty())
                asks_.erase(askPrice);
        }
        else
        {
            auto entryIt = orders_.find(askId);
            if (entryIt != orders_.end())
                entryIt->second.location_ = bestAsk.second.begin();
        }
    }

    return trades;
};

Trades Orderbook::ModifyOrders(OrderModify mod)
{
    auto it = orders_.find(mod.getOrderId());
    if (it == orders_.end())
        throw std::runtime_error("Order not found for modification");

    OrderType originalType = it->second.order_->getOrderType();
    CancelOrder(mod.getOrderId());
    auto newOrder = mod.ToOrderPointer(originalType);

    return AddOrder(newOrder);
}

void Orderbook::Insert(const OrderPtr &order)
{
    auto &bucket = order->getSide() == Side::Buy ? bids_[order->getPrice()] : asks_[order->getPrice()];
    bucket.push_back(order);
    orders_[order->getOrderId()] = {order, std::prev(bucket.end())};
}

void Orderbook::RestOrder(OrderPtr order)
{
    if (orders_.contains(order->getOrderId()))
        throw std::runtime_error("Duplicate order ID");
    Insert(order);
}

void Orderbook::ReduceOrder(OrderId orderId, Quantity quantity)
{
    auto it = orders_.find(orderId);
    if (it == orders_.end())
        throw std::runtime_error("Order not found");

    it->second.order_->Fill(quantity); // throws if it is more than what remains
    if (it->second.order_->isFilled())
        CancelOrder(orderId);
}

void Orderbook::ReplaceOrder(OrderId oldId, OrderId newId, Price price, Quantity quantity)
{
    auto it = orders_.find(oldId);
    if (it == orders_.end())
        throw std::runtime_error("Order not found");
    if (newId != oldId && orders_.contains(newId))
        throw std::runtime_error("Duplicate order ID");

    const Order &old = *it->second.order_;
    auto replacement = std::make_shared<Order>(old.getOrderType(), newId, old.getSide(), price, quantity);
    CancelOrder(oldId);
    Insert(replacement);
}

std::optional<Side> Orderbook::SideOf(OrderId orderId) const
{
    auto it = orders_.find(orderId);
    if (it == orders_.end())
        return std::nullopt;
    return it->second.order_->getSide();
}

bool Orderbook::IsFirstInLine(OrderId orderId) const
{
    auto it = orders_.find(orderId);
    if (it == orders_.end())
        return false;

    const OrderPtr &order = it->second.order_;
    return order->getSide() == Side::Buy ? bids_.begin()->second.front() == order
                                         : asks_.begin()->second.front() == order;
}

OrderbookLevelInfos Orderbook::GetOrderInfos() const
{
    // Both maps already iterate from best price to worst.
    auto summarize = [](const auto &levels)
    {
        std::vector<LevelInfo> infos;
        infos.reserve(levels.size());

        for (const auto &[price, bucket] : levels)
        {
            Quantity total = 0;
            for (const auto &order : bucket)
                total += order->getRemainingQuantity();
            infos.push_back({price, total});
        }

        return infos;
    };

    return {summarize(bids_), summarize(asks_)};
}
