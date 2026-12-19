#pragma once

#include "OrderPool.h"
#include "PriceBitmap.h"
#include "Side.h"
#include "Usings.h"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

// All orders at one price, oldest first. The orders themselves are linked through the pool.
struct PriceLevel
{
    std::uint64_t totalQuantity = 0;
    OrderIndex first = kNoOrder;
    OrderIndex last = kNoOrder;

    bool Empty() const { return first == kNoOrder; }
};

// The price levels of one side of the book: an array with one entry for every price in a
// fixed range, so finding a level is a subtraction instead of a tree search.
//
// Entries are ordered from best to worst (highest bid first, lowest ask first), so on both
// sides the best level is the lowest position that holds orders.
template <Side S>
class PriceLevels
{
public:
    PriceLevels(Price minPrice, Price maxPrice)
        : minPrice_(minPrice), maxPrice_(maxPrice), levels_(CountPrices(minPrice, maxPrice)), occupied_(levels_.size())
    {
    }

    bool Empty() const { return best_ == PriceBitmap::kNone; }
    Price BestPrice() const { return PriceAt(best_); }

    // The level at this price. The caller must put an order in it if it is empty.
    PriceLevel &GetOrCreate(Price price)
    {
        const std::size_t position = PositionOf(price);
        PriceLevel &level = levels_[position];
        if (level.Empty())
        {
            occupied_.Set(position);
            if (position < best_) // also true when there is no best level
                best_ = position;
        }
        return level;
    }

    // The level at this price, which must hold orders.
    PriceLevel &Get(Price price) { return levels_[PositionOf(price)]; }

    // Call when the level at this price has become empty.
    void Remove(Price price)
    {
        const std::size_t position = PositionOf(price);
        occupied_.Clear(position);
        if (position == best_)
            best_ = occupied_.FindFrom(position);
    }

    // Calls visit(price, level) from best to worst until it returns false.
    template <typename Visitor>
    void ForEach(Visitor visit) const
    {
        for (std::size_t i = best_; i != PriceBitmap::kNone; i = occupied_.FindFrom(i + 1))
            if (!visit(PriceAt(i), levels_[i]))
                return;
    }

private:
    static std::size_t CountPrices(Price minPrice, Price maxPrice)
    {
        if (minPrice > maxPrice)
            throw std::invalid_argument("The price range is empty");
        return static_cast<std::size_t>(static_cast<std::int64_t>(maxPrice) - minPrice + 1);
    }

    std::size_t PositionOf(Price price) const
    {
        return static_cast<std::size_t>(S == Side::Buy ? static_cast<std::int64_t>(maxPrice_) - price
                                                       : static_cast<std::int64_t>(price) - minPrice_);
    }

    Price PriceAt(std::size_t position) const
    {
        const auto offset = static_cast<std::int64_t>(position);
        return static_cast<Price>(S == Side::Buy ? maxPrice_ - offset : minPrice_ + offset);
    }

    Price minPrice_;
    Price maxPrice_;
    std::size_t best_ = PriceBitmap::kNone;
    std::vector<PriceLevel> levels_;
    PriceBitmap occupied_;
};
