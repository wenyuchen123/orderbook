#pragma once

#include "OrderbookLevelInfos.h"
#include "Trade.h"

#include <ostream>

// Equality and printing, so a failed check shows the actual trades and levels.
// These must be in the global namespace, like the types, for GoogleTest to find them.
inline bool operator==(const Trade &a, const Trade &b)
{
    return a.buyId == b.buyId && a.sellId == b.sellId && a.price == b.price && a.qty == b.qty;
}

inline void PrintTo(const Trade &t, std::ostream *os)
{
    *os << "{buy " << t.buyId << ", sell " << t.sellId << ", " << t.qty << " @ " << t.price << "}";
}

inline bool operator==(const LevelInfo &a, const LevelInfo &b)
{
    return a.price == b.price && a.totalQuantity == b.totalQuantity;
}

inline void PrintTo(const LevelInfo &l, std::ostream *os)
{
    *os << "{" << l.totalQuantity << " @ " << l.price << "}";
}
