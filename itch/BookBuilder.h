#pragma once

// Rebuilds one stock's displayed book from its ITCH messages.

#include "../FastOrderbook.h"
#include "../Orderbook.h"
#include "ItchDecoder.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace itch
{
// Prices are stored in cents. Quotes far from the market, such as $199,999.99 placeholders,
// would need a huge price array, so orders above maxCents, or at a fraction of a cent, are
// set aside: tracked by ID, but not put in the book.
struct Limits
{
    std::size_t maxOrders = 0;
    Price maxCents = 0;
};

struct Survey
{
    std::size_t messages = 0;
    std::size_t peakOrders = 0;
    Limits limits;
};

// A first pass over the messages to find how much room the book needs.
inline Survey SurveyMessages(std::span<const std::byte> data)
{
    Survey survey;
    std::unordered_map<std::uint64_t, std::uint32_t> remaining;
    std::vector<std::uint32_t> prices;

    auto reduce = [&](std::uint64_t id, std::uint32_t shares)
    {
        const auto it = remaining.find(id);
        if (it != remaining.end() && (it->second -= std::min(shares, it->second)) == 0)
            remaining.erase(it);
    };

    MessageReader reader(data);
    for (auto raw = reader.Next(); !raw.empty(); raw = reader.Next())
    {
        ++survey.messages;
        const Message m = Decode(raw);
        switch (m.kind)
        {
        case Kind::Add:
            remaining[m.id] = m.shares;
            prices.push_back(m.price);
            break;
        case Kind::Execute:
        case Kind::ExecuteWithPrice:
        case Kind::Reduce:
            reduce(m.id, m.shares);
            break;
        case Kind::Delete:
            remaining.erase(m.id);
            break;
        case Kind::Replace:
            remaining.erase(m.id);
            remaining[m.newId] = m.shares;
            break;
        case Kind::Other:
            break;
        }
        survey.peakOrders = std::max(survey.peakOrders, remaining.size());
    }
    if (reader.Remaining() != 0)
        throw std::runtime_error("The ITCH data is malformed");
    if (prices.empty())
        throw std::runtime_error("The ITCH data has no orders");

    // twice the typical price leaves plenty of room for a day's movement
    const auto median = prices.begin() + static_cast<std::ptrdiff_t>(prices.size() / 2);
    std::nth_element(prices.begin(), median, prices.end());
    survey.limits = {survey.peakOrders, static_cast<Price>(std::max<std::uint32_t>(*median / 100 * 2, 100))};
    return survey;
}

struct Counts
{
    std::size_t adds = 0;
    std::size_t executions = 0;
    std::size_t executionsWithPrice = 0;
    std::size_t reductions = 0;
    std::size_t deletions = 0;
    std::size_t replacements = 0;
    std::size_t setAside = 0; // orders not put in the book because of their price
    std::size_t errors = 0;   // messages that do not fit the book; zero if both are right

    // Filled in only when checking.
    std::size_t executionsOutOfTurn = 0; // executed order was not the next in line

    bool operator==(const Counts &) const = default;
};

// The same small interface for both books. Each returns false if the book refused.
inline bool Rest(FastOrderbook &book, OrderId id, Side side, Price price, Quantity quantity)
{
    return book.RestOrder(OrderType::GoodForDay, id, side, price, quantity) == FastOrderbook::Status::Ok;
}
inline bool Reduce(FastOrderbook &book, OrderId id, Quantity quantity)
{
    return book.ReduceOrder(id, quantity) == FastOrderbook::Status::Ok;
}
inline bool Cancel(FastOrderbook &book, OrderId id) { return book.CancelOrder(id) == FastOrderbook::Status::Ok; }
inline bool Replace(FastOrderbook &book, OrderId oldId, OrderId newId, Price price, Quantity quantity)
{
    return book.ReplaceOrder(oldId, newId, price, quantity) == FastOrderbook::Status::Ok;
}

template <typename Call>
bool Succeeds(Call call)
{
    try
    {
        call();
        return true;
    }
    catch (const std::exception &)
    {
        return false;
    }
}
inline bool Rest(Orderbook &book, OrderId id, Side side, Price price, Quantity quantity)
{
    return Succeeds([&] { book.RestOrder(std::make_shared<Order>(OrderType::GoodForDay, id, side, price, quantity)); });
}
inline bool Reduce(Orderbook &book, OrderId id, Quantity quantity)
{
    return Succeeds([&] { book.ReduceOrder(id, quantity); });
}
inline bool Cancel(Orderbook &book, OrderId id)
{
    return Succeeds([&] { book.CancelOrder(id); });
}
inline bool Replace(Orderbook &book, OrderId oldId, OrderId newId, Price price, Quantity quantity)
{
    return Succeeds([&] { book.ReplaceOrder(oldId, newId, price, quantity); });
}

template <typename Book>
Book MakeBook(const Limits &limits);
template <>
inline Orderbook MakeBook<Orderbook>(const Limits &)
{
    return {};
}
template <>
inline FastOrderbook MakeBook<FastOrderbook>(const Limits &limits)
{
    return FastOrderbook(limits.maxOrders, 0, limits.maxCents);
}

template <typename Book>
class BookBuilder
{
public:
    explicit BookBuilder(const Limits &limits) : limits_(limits), book_(MakeBook<Book>(limits)) {}

    // Check also verifies that executions respect price-time priority.
    template <bool Check = false>
    void Apply(const Message &m)
    {
        switch (m.kind)
        {
        case Kind::Add:
            ++counts_.adds;
            Add(m.id, m.side, m.price, m.shares);
            break;

        case Kind::Execute:
            ++counts_.executions;
            if constexpr (Check)
                counts_.executionsOutOfTurn += !book_.IsFirstInLine(m.id);
            Expect(Reduce(book_, m.id, m.shares), m.id);
            break;

        case Kind::ExecuteWithPrice:
            ++counts_.executionsWithPrice;
            Expect(Reduce(book_, m.id, m.shares), m.id);
            break;

        case Kind::Reduce:
            ++counts_.reductions;
            Expect(Reduce(book_, m.id, m.shares), m.id);
            break;

        case Kind::Delete:
            ++counts_.deletions;
            if (!Cancel(book_, m.id))
                counts_.errors += setAside_.erase(m.id) == 0;
            break;

        case Kind::Replace:
            ++counts_.replacements;
            ApplyReplace(m);
            break;

        case Kind::Other:
            break;
        }
    }

    const Book &GetBook() const { return book_; }
    const Counts &GetCounts() const { return counts_; }
    std::size_t SetAsideNow() const { return setAside_.size(); }

private:
    bool Fits(std::uint32_t price) const
    {
        return price % 100 == 0 && price / 100 <= static_cast<std::uint32_t>(limits_.maxCents);
    }

    void Add(OrderId id, Side side, std::uint32_t price, Quantity shares)
    {
        if (Fits(price))
            counts_.errors += !Rest(book_, id, side, static_cast<Price>(price / 100), shares);
        else
        {
            ++counts_.setAside;
            counts_.errors += !setAside_.emplace(id, side).second;
        }
    }

    void ApplyReplace(const Message &m)
    {
        if (!setAside_.empty())
        {
            if (const auto it = setAside_.find(m.id); it != setAside_.end())
            {
                const Side side = it->second;
                setAside_.erase(it);
                Add(m.newId, side, m.price, m.shares);
                return;
            }
        }
        if (Fits(m.price))
        {
            counts_.errors += !Replace(book_, m.id, m.newId, static_cast<Price>(m.price / 100), m.shares);
            return;
        }
        // The message has no side. It only matters if the order later returns to the book.
        const auto side = book_.SideOf(m.id);
        if (!side || !Cancel(book_, m.id))
        {
            ++counts_.errors;
            return;
        }
        Add(m.newId, *side, m.price, m.shares);
    }

    // An order that was set aside may be reduced without the book knowing it.
    void Expect(bool succeeded, OrderId id) { counts_.errors += !succeeded && !setAside_.contains(id); }

    Limits limits_;
    Book book_;
    std::unordered_map<OrderId, Side> setAside_;
    Counts counts_;
};
} // namespace itch
