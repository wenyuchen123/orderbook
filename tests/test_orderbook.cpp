#include "Orderbook.h"

#include <gtest/gtest.h>

#include <memory>
#include <ostream>
#include <stdexcept>
#include <vector>

// Equality and printing, so a failed check shows the actual trades and levels.
// These must be in the global namespace, like the types, for GoogleTest to find them.
static bool operator==(const Trade &a, const Trade &b)
{
    return a.buyId == b.buyId && a.sellId == b.sellId && a.price == b.price && a.qty == b.qty;
}

static void PrintTo(const Trade &t, std::ostream *os)
{
    *os << "{buy " << t.buyId << ", sell " << t.sellId << ", " << t.qty << " @ " << t.price << "}";
}

static bool operator==(const LevelInfo &a, const LevelInfo &b)
{
    return a.price == b.price && a.totalQuantity == b.totalQuantity;
}

static void PrintTo(const LevelInfo &l, std::ostream *os)
{
    *os << "{" << l.totalQuantity << " @ " << l.price << "}";
}

namespace
{
using enum OrderType;
using enum Side;
using Levels = std::vector<LevelInfo>;

class OrderbookTest : public ::testing::Test
{
protected:
    Orderbook book;

    Trades Add(OrderType type, OrderId id, Side side, Price price, Quantity qty)
    {
        return book.AddOrder(std::make_shared<Order>(type, id, side, price, qty));
    }

    Trades AddMarket(OrderId id, Side side, Quantity qty)
    {
        return book.AddOrder(std::make_shared<Order>(Market, id, side, qty));
    }

    Levels Bids() const { return book.GetOrderInfos().getBids(); }
    Levels Asks() const { return book.GetOrderInfos().getAsks(); }
};

// --- Resting orders and matching ---

TEST_F(OrderbookTest, OrdersThatDoNotCrossRestBestPriceFirst)
{
    EXPECT_TRUE(Add(GoodTillCancel, 1, Buy, 99, 10).empty());
    EXPECT_TRUE(Add(GoodTillCancel, 2, Buy, 100, 5).empty());
    EXPECT_TRUE(Add(GoodTillCancel, 3, Buy, 100, 7).empty());
    EXPECT_TRUE(Add(GoodTillCancel, 4, Sell, 103, 4).empty());
    EXPECT_TRUE(Add(GoodForDay, 5, Sell, 102, 20).empty());

    EXPECT_EQ(Bids(), (Levels{{100, 12}, {99, 10}}));
    EXPECT_EQ(Asks(), (Levels{{102, 20}, {103, 4}}));
    EXPECT_EQ(book.Size(), 5u);
}

TEST_F(OrderbookTest, FullFillRemovesBothOrders)
{
    Add(GoodTillCancel, 1, Sell, 100, 10);
    EXPECT_EQ(Add(GoodTillCancel, 2, Buy, 100, 10), (Trades{{2, 1, 100, 10}}));
    EXPECT_EQ(book.Size(), 0u);
    EXPECT_TRUE(Bids().empty());
    EXPECT_TRUE(Asks().empty());
}

TEST_F(OrderbookTest, IncomingRemainderRests)
{
    Add(GoodTillCancel, 1, Sell, 100, 4);
    EXPECT_EQ(Add(GoodTillCancel, 2, Buy, 100, 10), (Trades{{2, 1, 100, 4}}));
    EXPECT_EQ(Bids(), (Levels{{100, 6}}));
    EXPECT_TRUE(Asks().empty());
}

TEST_F(OrderbookTest, BuySweepsAsksFromLowestPrice)
{
    Add(GoodTillCancel, 1, Sell, 102, 5);
    Add(GoodTillCancel, 2, Sell, 101, 5);
    Add(GoodTillCancel, 3, Sell, 103, 5);
    EXPECT_EQ(Add(GoodTillCancel, 4, Buy, 102, 12), (Trades{{4, 2, 101, 5}, {4, 1, 102, 5}}));
    EXPECT_EQ(Bids(), (Levels{{102, 2}}));
    EXPECT_EQ(Asks(), (Levels{{103, 5}}));
}

// --- Time priority ---

TEST_F(OrderbookTest, SamePriceFillsInArrivalOrder)
{
    Add(GoodTillCancel, 1, Sell, 100, 5);
    Add(GoodTillCancel, 2, Sell, 100, 5);
    Add(GoodTillCancel, 3, Sell, 100, 5);
    EXPECT_EQ(Add(GoodTillCancel, 4, Buy, 100, 12),
              (Trades{{4, 1, 100, 5}, {4, 2, 100, 5}, {4, 3, 100, 2}}));
}

TEST_F(OrderbookTest, PartiallyFilledOrderKeepsItsPlace)
{
    Add(GoodTillCancel, 1, Buy, 100, 10);
    Add(GoodTillCancel, 2, Buy, 100, 10);
    EXPECT_EQ(Add(GoodTillCancel, 3, Sell, 100, 4), (Trades{{1, 3, 100, 4}}));
    EXPECT_EQ(Add(GoodTillCancel, 4, Sell, 100, 8), (Trades{{1, 4, 100, 6}, {2, 4, 100, 2}}));
}

// --- Trade price: the resting order sets it ---

TEST_F(OrderbookTest, IncomingBuyTradesAtRestingAskPrice)
{
    Add(GoodTillCancel, 1, Sell, 100, 10);
    EXPECT_EQ(Add(GoodTillCancel, 2, Buy, 105, 10), (Trades{{2, 1, 100, 10}}));
}

TEST_F(OrderbookTest, IncomingSellTradesAtRestingBidPrice)
{
    Add(GoodTillCancel, 1, Buy, 105, 10);
    EXPECT_EQ(Add(GoodTillCancel, 2, Sell, 100, 10), (Trades{{1, 2, 105, 10}}));
}

// --- Market ---

TEST_F(OrderbookTest, MarketBuySweepsAndNeverRests)
{
    Add(GoodTillCancel, 1, Sell, 100, 5);
    Add(GoodTillCancel, 2, Sell, 101, 5);
    EXPECT_EQ(AddMarket(3, Buy, 20), (Trades{{3, 1, 100, 5}, {3, 2, 101, 5}}));
    EXPECT_EQ(book.Size(), 0u);
    EXPECT_TRUE(Bids().empty());
}

TEST_F(OrderbookTest, MarketSellLeavesPartlyFilledBid)
{
    Add(GoodTillCancel, 1, Buy, 99, 5);
    Add(GoodTillCancel, 2, Buy, 100, 5);
    EXPECT_EQ(AddMarket(3, Sell, 7), (Trades{{2, 3, 100, 5}, {1, 3, 99, 2}}));
    EXPECT_EQ(Bids(), (Levels{{99, 3}}));
}

TEST_F(OrderbookTest, MarketOrderOnEmptyBookDoesNothing)
{
    EXPECT_TRUE(AddMarket(1, Buy, 10).empty());
    EXPECT_EQ(book.Size(), 0u);
}

// --- Immediate-or-cancel ---

TEST_F(OrderbookTest, IocFullyFilled)
{
    Add(GoodTillCancel, 1, Sell, 100, 10);
    EXPECT_EQ(Add(ImmediateOrCancel, 2, Buy, 100, 10), (Trades{{2, 1, 100, 10}}));
    EXPECT_EQ(book.Size(), 0u);
}

TEST_F(OrderbookTest, IocPartlyFilledDropsRemainder)
{
    Add(GoodTillCancel, 1, Sell, 100, 4);
    EXPECT_EQ(Add(ImmediateOrCancel, 2, Buy, 100, 10), (Trades{{2, 1, 100, 4}}));
    EXPECT_EQ(book.Size(), 0u);
    EXPECT_TRUE(Bids().empty());
}

TEST_F(OrderbookTest, IocThatCannotMatchLeavesBookUnchanged)
{
    Add(GoodTillCancel, 1, Buy, 100, 4);
    EXPECT_TRUE(Add(ImmediateOrCancel, 2, Sell, 101, 10).empty());
    EXPECT_EQ(Bids(), (Levels{{100, 4}}));
    EXPECT_TRUE(Asks().empty());
}

// --- Fill-or-kill ---

TEST_F(OrderbookTest, FokFillsAcrossLevels)
{
    Add(GoodTillCancel, 1, Sell, 100, 5);
    Add(GoodTillCancel, 2, Sell, 101, 5);
    EXPECT_EQ(Add(FillOrKill, 3, Buy, 101, 8), (Trades{{3, 1, 100, 5}, {3, 2, 101, 3}}));
    EXPECT_EQ(Asks(), (Levels{{101, 2}}));
}

TEST_F(OrderbookTest, FokIgnoresQuantityBeyondItsLimitPrice)
{
    Add(GoodTillCancel, 1, Buy, 100, 5);
    Add(GoodTillCancel, 2, Buy, 99, 50);
    EXPECT_TRUE(Add(FillOrKill, 3, Sell, 100, 6).empty());
    EXPECT_EQ(Bids(), (Levels{{100, 5}, {99, 50}}));
    EXPECT_TRUE(Asks().empty());
}

// --- Cancel ---

TEST_F(OrderbookTest, CancelFromMiddleKeepsOthersInOrder)
{
    Add(GoodTillCancel, 1, Sell, 100, 5);
    Add(GoodTillCancel, 2, Sell, 100, 5);
    Add(GoodTillCancel, 3, Sell, 100, 5);
    book.CancelOrder(2);
    EXPECT_EQ(Add(GoodTillCancel, 4, Buy, 100, 10), (Trades{{4, 1, 100, 5}, {4, 3, 100, 5}}));
}

TEST_F(OrderbookTest, CancelPartlyFilledOrderRemovesLevel)
{
    Add(GoodTillCancel, 1, Buy, 100, 10);
    Add(GoodTillCancel, 2, Sell, 100, 4);
    book.CancelOrder(1);
    EXPECT_EQ(book.Size(), 0u);
    EXPECT_TRUE(Bids().empty());
}

TEST_F(OrderbookTest, UnknownAndDuplicateIdsThrow)
{
    EXPECT_THROW(book.CancelOrder(1), std::runtime_error);
    EXPECT_THROW(book.ModifyOrders(OrderModify(1, Buy, 100, 5)), std::runtime_error);

    Add(GoodTillCancel, 1, Buy, 100, 10);
    EXPECT_THROW(Add(GoodTillCancel, 1, Buy, 101, 10), std::runtime_error);
    EXPECT_EQ(Bids(), (Levels{{100, 10}}));
}

// --- Modify (cancel, then add) ---

TEST_F(OrderbookTest, ModifyMovesOrderToBackOfQueue)
{
    Add(GoodTillCancel, 1, Sell, 100, 5);
    Add(GoodTillCancel, 2, Sell, 100, 5);
    EXPECT_TRUE(book.ModifyOrders(OrderModify(1, Sell, 100, 6)).empty());
    EXPECT_EQ(Add(GoodTillCancel, 3, Buy, 100, 11), (Trades{{3, 2, 100, 5}, {3, 1, 100, 6}}));
}

TEST_F(OrderbookTest, ModifyCanCrossAndTrade)
{
    Add(GoodTillCancel, 1, Buy, 98, 10);
    Add(GoodTillCancel, 2, Sell, 100, 4);
    EXPECT_EQ(book.ModifyOrders(OrderModify(1, Buy, 100, 10)), (Trades{{1, 2, 100, 4}}));
    EXPECT_EQ(Bids(), (Levels{{100, 6}}));
}
} // namespace
