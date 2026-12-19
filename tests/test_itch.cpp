#include "compare.h"
#include "itch/BookBuilder.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <vector>

namespace
{
using namespace itch;

// Writes messages byte by byte from the specification, independently of the decoder.
class Writer
{
public:
    std::vector<std::byte> data;

    void Add(char type, std::uint64_t id, char side, std::uint32_t shares, std::uint32_t price)
    {
        Begin(type, type == 'F' ? 40 : 36);
        Put(id, 8);
        Put(static_cast<unsigned char>(side), 1);
        Put(shares, 4);
        Put(0x5445535420202020, 8); // "TEST    "
        Put(price, 4);
        if (type == 'F')
            Put(0x41424344, 4);
    }
    void Execute(std::uint64_t id, std::uint32_t shares)
    {
        Begin('E', 31);
        Put(id, 8);
        Put(shares, 4);
        Put(99, 8);
    }
    void ExecuteWithPrice(std::uint64_t id, std::uint32_t shares, std::uint32_t price)
    {
        Begin('C', 36);
        Put(id, 8);
        Put(shares, 4);
        Put(99, 8);
        Put('Y', 1);
        Put(price, 4);
    }
    void Reduce(std::uint64_t id, std::uint32_t shares)
    {
        Begin('X', 23);
        Put(id, 8);
        Put(shares, 4);
    }
    void Delete(std::uint64_t id)
    {
        Begin('D', 19);
        Put(id, 8);
    }
    void Replace(std::uint64_t oldId, std::uint64_t newId, std::uint32_t shares, std::uint32_t price)
    {
        Begin('U', 35);
        Put(oldId, 8);
        Put(newId, 8);
        Put(shares, 4);
        Put(price, 4);
    }
    void SystemEvent()
    {
        Begin('S', 12);
        Put('O', 1);
    }

private:
    void Begin(char type, unsigned size)
    {
        Put(size, 2);
        Put(static_cast<unsigned char>(type), 1);
        Put(7, 2);            // stock locate
        Put(0, 2);            // tracking number
        Put(34'200'000'000'000, 6); // 09:30
    }
    void Put(std::uint64_t value, int bytes)
    {
        for (int i = bytes - 1; i >= 0; --i)
            data.push_back(static_cast<std::byte>(value >> (8 * i)));
    }
};

template <typename Book>
BookBuilder<Book> Build(const std::vector<std::byte> &data, const Limits &limits)
{
    BookBuilder<Book> builder(limits);
    MessageReader reader(data);
    for (auto raw = reader.Next(); !raw.empty(); raw = reader.Next())
        builder.template Apply<true>(Decode(raw));
    EXPECT_EQ(reader.Remaining(), 0u);
    return builder;
}

TEST(ItchTest, DecodesEveryField)
{
    Writer w;
    w.Add('A', 0x0102030405060708, 'B', 300, 1'234'500);
    w.Add('F', 2, 'S', 400, 1'234'600);
    w.Execute(3, 50);
    w.ExecuteWithPrice(4, 60, 1'000'000);
    w.Reduce(5, 70);
    w.Delete(6);
    w.Replace(7, 8, 80, 900'000);
    w.SystemEvent();

    MessageReader reader(w.data);
    auto next = [&]
    {
        const auto raw = reader.Next();
        EXPECT_FALSE(raw.empty());
        EXPECT_EQ(LocateOf(raw), 7u);
        return Decode(raw);
    };

    Message m = next();
    EXPECT_EQ(m.kind, Kind::Add);
    EXPECT_EQ(m.id, 0x0102030405060708u);
    EXPECT_EQ(m.side, Side::Buy);
    EXPECT_EQ(m.shares, 300u);
    EXPECT_EQ(m.price, 1'234'500u);
    m = next();
    EXPECT_EQ(m.kind, Kind::Add);
    EXPECT_EQ(m.side, Side::Sell);
    EXPECT_EQ(m.price, 1'234'600u);
    m = next();
    EXPECT_EQ(m.kind, Kind::Execute);
    EXPECT_EQ(m.id, 3u);
    EXPECT_EQ(m.shares, 50u);
    m = next();
    EXPECT_EQ(m.kind, Kind::ExecuteWithPrice);
    EXPECT_EQ(m.shares, 60u);
    m = next();
    EXPECT_EQ(m.kind, Kind::Reduce);
    EXPECT_EQ(m.shares, 70u);
    m = next();
    EXPECT_EQ(m.kind, Kind::Delete);
    EXPECT_EQ(m.id, 6u);
    m = next();
    EXPECT_EQ(m.kind, Kind::Replace);
    EXPECT_EQ(m.id, 7u);
    EXPECT_EQ(m.newId, 8u);
    EXPECT_EQ(m.shares, 80u);
    EXPECT_EQ(m.price, 900'000u);
    EXPECT_EQ(next().kind, Kind::Other);
    EXPECT_EQ(reader.Remaining(), 0u);
}

TEST(ItchTest, ReaderStopsAtTruncatedOrMisSizedMessages)
{
    Writer w;
    w.Delete(1);
    w.Delete(2);
    for (std::size_t cut = 1; cut < 21; ++cut)
    {
        MessageReader reader(std::span(w.data).first(w.data.size() - cut));
        EXPECT_FALSE(reader.Next().empty());
        EXPECT_TRUE(reader.Next().empty());
        EXPECT_GT(reader.Remaining(), 0u);
    }

    w.data[1] = std::byte{18}; // a delete message must have 19 bytes
    MessageReader reader(w.data);
    EXPECT_TRUE(reader.Next().empty());
    EXPECT_EQ(reader.Remaining(), w.data.size());
}

TEST(ItchTest, BuildsBookAndChecksPriority)
{
    Writer w;
    w.Add('A', 1, 'B', 100, 1'000'000);
    w.Add('A', 2, 'B', 100, 1'000'000);
    w.Add('F', 3, 'S', 100, 1'010'000);
    w.Reduce(1, 40);             // keeps its place
    w.Execute(1, 10);            // in turn
    w.Execute(2, 10);            // out of turn: order 1 is ahead
    w.Replace(1, 4, 70, 1'000'000); // goes behind order 2
    w.Execute(2, 90);            // in turn, and fills it
    w.Delete(3);

    const auto builder = Build<FastOrderbook>(w.data, {10, 20'000});
    EXPECT_EQ(builder.GetCounts().errors, 0u);
    EXPECT_EQ(builder.GetCounts().executions, 3u);
    EXPECT_EQ(builder.GetCounts().executionsOutOfTurn, 1u);
    EXPECT_EQ(builder.GetBook().GetOrderInfos().getBids(), (std::vector<LevelInfo>{{10'000, 70}}));
    EXPECT_TRUE(builder.GetBook().GetOrderInfos().getAsks().empty());
}

TEST(ItchTest, OrdersOutsideThePriceRangeAreSetAsideUntilTheyReturn)
{
    Writer w;
    w.Add('A', 1, 'S', 100, 1'999'999'900); // placeholder quote
    w.Add('A', 2, 'B', 100, 10'050);        // $1.0050 is not a whole cent
    w.Add('A', 3, 'S', 100, 1'000'000);
    w.Reduce(1, 10);
    w.Delete(2);
    w.Replace(1, 4, 50, 1'000'000);     // comes into range as a sell
    w.Replace(3, 5, 60, 1'999'999'900); // leaves it

    const auto builder = Build<FastOrderbook>(w.data, {10, 20'000});
    EXPECT_EQ(builder.GetCounts().errors, 0u);
    EXPECT_EQ(builder.GetCounts().setAside, 3u);
    EXPECT_EQ(builder.SetAsideNow(), 1u);
    EXPECT_EQ(builder.GetBook().GetOrderInfos().getAsks(), (std::vector<LevelInfo>{{10'000, 50}}));
}

TEST(ItchTest, MessagesForUnknownOrdersAreErrors)
{
    Writer w;
    w.Add('A', 1, 'B', 100, 1'000'000);
    w.Execute(9, 1);
    w.Reduce(1, 101); // more than it has
    w.Delete(9);
    w.Replace(9, 10, 1, 1'000'000);
    w.Replace(9, 10, 1, 1'999'999'900);
    w.Add('A', 1, 'B', 100, 1'000'000);
    EXPECT_EQ(Build<FastOrderbook>(w.data, {10, 20'000}).GetCounts().errors, 6u);
    EXPECT_EQ(Build<Orderbook>(w.data, {10, 20'000}).GetCounts().errors, 6u);
}

TEST(ItchTest, SurveyFindsPeakAndPriceRange)
{
    Writer w;
    w.Add('A', 1, 'B', 100, 1'000'000);
    w.Add('A', 2, 'B', 100, 1'000'000);
    w.Add('A', 3, 'S', 100, 1'999'999'900);
    w.Execute(1, 100);
    w.Replace(2, 4, 10, 990'000);
    w.Delete(3);
    const Survey survey = SurveyMessages(w.data);
    EXPECT_EQ(survey.messages, 6u);
    EXPECT_EQ(survey.peakOrders, 3u);
    EXPECT_EQ(survey.limits.maxCents, 20'000);

    w.data.pop_back();
    EXPECT_THROW(SurveyMessages(w.data), std::runtime_error);
}

TEST(ItchTest, BothBooksAgreeOnARandomStream)
{
    Writer w;
    std::mt19937 random(1);
    std::uint64_t nextId = 1;
    for (int i = 0; i < 50'000; ++i)
    {
        const std::uint64_t id = nextId > 200 ? nextId - 1 - random() % 200 : 1 + random() % nextId;
        const std::uint32_t shares = 1 + random() % 100;
        const std::uint32_t price = (9'900 + random() % 200) * 100 + (random() % 50 == 0 ? 50 : 0);
        switch (random() % 8)
        {
        case 0: case 1: case 2: w.Add('A', nextId++, random() % 2 ? 'B' : 'S', shares, price); break;
        case 3: w.Execute(id, shares); break;
        case 4: w.Reduce(id, shares); break;
        case 5: w.Delete(id); break;
        default: w.Replace(id, nextId++, shares, price); break;
        }
    }
    const Limits limits{50'000, 20'000};
    const auto fast = Build<FastOrderbook>(w.data, limits);
    const auto original = Build<Orderbook>(w.data, limits);
    EXPECT_EQ(fast.GetCounts(), original.GetCounts());
    EXPECT_GT(fast.GetBook().Size(), 0u);
    EXPECT_EQ(fast.GetBook().GetOrderInfos().getBids(), original.GetBook().GetOrderInfos().getBids());
    EXPECT_EQ(fast.GetBook().GetOrderInfos().getAsks(), original.GetBook().GetOrderInfos().getAsks());
}
} // namespace
