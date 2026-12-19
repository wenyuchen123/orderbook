#include "FastOrderbook.h"

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace
{
constexpr Side Opposite(Side side) { return side == Side::Buy ? Side::Sell : Side::Buy; }

// Whether an incoming order with this limit accepts the resting price.
template <Side Incoming>
bool Accepts(Price limit, Price resting)
{
    return Incoming == Side::Buy ? resting <= limit : resting >= limit;
}
} // namespace

FastOrderbook::Status FastOrderbook::AddOrder(OrderType type, OrderId id, Side side, Price price, Quantity quantity,
                                              Trades &trades)
{
    return side == Side::Buy ? Add<Side::Buy>(type, id, price, quantity, trades)
                             : Add<Side::Sell>(type, id, price, quantity, trades);
}

template <Side Incoming>
FastOrderbook::Status FastOrderbook::Add(OrderType type, OrderId id, Price price, Quantity quantity, Trades &trades)
{
    if (quantity == 0)
        return Status::ZeroQuantity;
    if (type != OrderType::Market && !InRange(price))
        return Status::PriceOutOfRange;
    if (ids_.Find(id) != kNoOrder)
        return Status::DuplicateId;

    switch (type)
    {
    case OrderType::Market:
        Match<Incoming>(id, Incoming == Side::Buy ? std::numeric_limits<Price>::max() : std::numeric_limits<Price>::min(),
                        quantity, trades);
        return Status::Ok;

    case OrderType::FillOrKill:
        if (CanFill<Incoming>(price, quantity))
            Match<Incoming>(id, price, quantity, trades);
        return Status::Ok;

    case OrderType::ImmediateOrCancel:
        Match<Incoming>(id, price, quantity, trades);
        return Status::Ok;

    case OrderType::GoodTillCancel:
    case OrderType::GoodForDay:
        break;
    }

    if (pool_.Size() == pool_.Capacity())
        return Status::BookFull;

    const Quantity left = Match<Incoming>(id, price, quantity, trades);
    if (left > 0)
        Rest<Incoming>(type, id, price, left);
    return Status::Ok;
}

template <Side Incoming>
Quantity FastOrderbook::Match(OrderId id, Price limit, Quantity quantity, Trades &trades)
{
    auto &levels = Levels<Opposite(Incoming)>();

    while (quantity > 0 && !levels.Empty())
    {
        const Price price = levels.BestPrice();
        if (!Accepts<Incoming>(limit, price))
            break;

        PriceLevel &level = levels.Get(price);
        while (quantity > 0 && !level.Empty())
        {
            const OrderIndex index = level.first;
            OrderNode &resting = pool_[index];
            const Quantity traded = std::min(quantity, resting.remaining);

            if constexpr (Incoming == Side::Buy)
                trades.push_back({id, resting.id, price, traded});
            else
                trades.push_back({resting.id, id, price, traded});

            quantity -= traded;
            resting.remaining -= traded;
            level.totalQuantity -= traded;

            if (resting.remaining == 0)
            {
                level.first = resting.next;
                if (level.Empty())
                    level.last = kNoOrder;
                else
                    pool_[level.first].prev = kNoOrder;
                ids_.Erase(resting.id);
                pool_.Free(index);
            }
        }

        if (level.Empty())
            levels.Remove(price);
    }

    return quantity;
}

template <Side Incoming>
bool FastOrderbook::CanFill(Price limit, Quantity quantity) const
{
    std::uint64_t available = 0;
    Levels<Opposite(Incoming)>().ForEach(
        [&](Price price, const PriceLevel &level)
        {
            if (!Accepts<Incoming>(limit, price))
                return false;
            available += level.totalQuantity;
            return available < quantity;
        });
    return available >= quantity;
}

template <Side S>
void FastOrderbook::Rest(OrderType type, OrderId id, Price price, Quantity quantity)
{
    PriceLevel &level = Levels<S>().GetOrCreate(price);
    const OrderIndex index = pool_.Allocate();
    pool_[index] = {id, price, quantity, level.last, kNoOrder, S, type};

    if (level.Empty())
        level.first = index;
    else
        pool_[level.last].next = index;
    level.last = index;
    level.totalQuantity += quantity;

    ids_.Insert(id, index);
}

template <Side S>
void FastOrderbook::Unlink(const OrderNode &node)
{
    PriceLevel &level = Levels<S>().Get(node.price);
    level.totalQuantity -= node.remaining;

    if (node.prev == kNoOrder)
        level.first = node.next;
    else
        pool_[node.prev].next = node.next;

    if (node.next == kNoOrder)
        level.last = node.prev;
    else
        pool_[node.next].prev = node.prev;

    if (level.Empty())
        Levels<S>().Remove(node.price);
}

void FastOrderbook::Remove(OrderIndex index)
{
    const OrderNode &node = pool_[index];
    if (node.side == Side::Buy)
        Unlink<Side::Buy>(node);
    else
        Unlink<Side::Sell>(node);
    pool_.Free(index);
}

FastOrderbook::Status FastOrderbook::CancelOrder(OrderId id)
{
    const OrderIndex index = ids_.Erase(id);
    if (index == kNoOrder)
        return Status::UnknownId;

    Remove(index);
    return Status::Ok;
}

FastOrderbook::Status FastOrderbook::ModifyOrder(OrderId id, Side side, Price price, Quantity quantity, Trades &trades)
{
    if (quantity == 0)
        return Status::ZeroQuantity;
    if (!InRange(price))
        return Status::PriceOutOfRange;

    const OrderIndex index = ids_.Erase(id);
    if (index == kNoOrder)
        return Status::UnknownId;

    const OrderType type = pool_[index].type;
    Remove(index);
    return AddOrder(type, id, side, price, quantity, trades);
}

FastOrderbook::Status FastOrderbook::RestOrder(OrderType type, OrderId id, Side side, Price price, Quantity quantity)
{
    if (quantity == 0)
        return Status::ZeroQuantity;
    if (!InRange(price))
        return Status::PriceOutOfRange;
    if (ids_.Find(id) != kNoOrder)
        return Status::DuplicateId;
    if (pool_.Size() == pool_.Capacity())
        return Status::BookFull;

    if (side == Side::Buy)
        Rest<Side::Buy>(type, id, price, quantity);
    else
        Rest<Side::Sell>(type, id, price, quantity);
    return Status::Ok;
}

FastOrderbook::Status FastOrderbook::ReduceOrder(OrderId id, Quantity quantity)
{
    const OrderIndex index = ids_.Find(id);
    if (index == kNoOrder)
        return Status::UnknownId;

    OrderNode &node = pool_[index];
    if (quantity > node.remaining)
        return Status::QuantityTooLarge;
    if (quantity == node.remaining)
        return CancelOrder(id);

    node.remaining -= quantity;
    PriceLevel &level = node.side == Side::Buy ? bids_.Get(node.price) : asks_.Get(node.price);
    level.totalQuantity -= quantity;
    return Status::Ok;
}

FastOrderbook::Status FastOrderbook::ReplaceOrder(OrderId oldId, OrderId newId, Price price, Quantity quantity)
{
    if (quantity == 0)
        return Status::ZeroQuantity;
    if (!InRange(price))
        return Status::PriceOutOfRange;
    if (newId != oldId && ids_.Find(newId) != kNoOrder)
        return Status::DuplicateId;

    const OrderIndex index = ids_.Erase(oldId);
    if (index == kNoOrder)
        return Status::UnknownId;

    const OrderType type = pool_[index].type;
    const Side side = pool_[index].side;
    Remove(index);
    return RestOrder(type, newId, side, price, quantity);
}

std::optional<Side> FastOrderbook::SideOf(OrderId id) const
{
    const OrderIndex index = ids_.Find(id);
    if (index == kNoOrder)
        return std::nullopt;
    return pool_[index].side;
}

bool FastOrderbook::IsFirstInLine(OrderId id) const
{
    const OrderIndex index = ids_.Find(id);
    if (index == kNoOrder)
        return false;

    const OrderNode &node = pool_[index];
    return node.prev == kNoOrder && node.price == (node.side == Side::Buy ? bids_.BestPrice() : asks_.BestPrice());
}

OrderbookLevelInfos FastOrderbook::GetOrderInfos() const
{
    auto summarize = [](const auto &levels)
    {
        std::vector<LevelInfo> infos;
        levels.ForEach(
            [&](Price price, const PriceLevel &level)
            {
                infos.push_back({price, static_cast<Quantity>(level.totalQuantity)});
                return true;
            });
        return infos;
    };
    return {summarize(bids_), summarize(asks_)};
}
