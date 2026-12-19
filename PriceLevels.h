#pragma once

#include "OrderPool.h"
#include "Side.h"
#include "Usings.h"

#include <cstdint>
#include <functional>
#include <map>
#include <type_traits>

// All orders at one price, oldest first. The orders themselves are linked through the pool.
struct PriceLevel
{
    std::uint64_t totalQuantity = 0;
    OrderIndex first = kNoOrder;
    OrderIndex last = kNoOrder;

    bool Empty() const { return first == kNoOrder; }
};

// The price levels of one side of the book. "Best" is the highest bid or the lowest ask.
// Only levels that hold orders are present.
template <Side S>
class PriceLevels
{
public:
    bool Empty() const { return levels_.empty(); }
    Price BestPrice() const { return levels_.begin()->first; }

    // The level at this price, created if it does not exist yet.
    PriceLevel &GetOrCreate(Price price) { return levels_[price]; }

    // The level at this price, which must exist.
    PriceLevel &Get(Price price) { return levels_.find(price)->second; }

    // Call when the level at this price has become empty.
    void Remove(Price price) { levels_.erase(price); }

    // Calls visit(price, level) from best to worst until it returns false.
    template <typename Visitor>
    void ForEach(Visitor visit) const
    {
        for (const auto &[price, level] : levels_)
            if (!visit(price, level))
                return;
    }

private:
    using Compare = std::conditional_t<S == Side::Buy, std::greater<Price>, std::less<Price>>;
    std::map<Price, PriceLevel, Compare> levels_;
};
