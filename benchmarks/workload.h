#pragma once

// Generates a complete, seeded list of operations before anything is timed.
// Every book under test replays exactly the same list.

#include "FastOrderbook.h"
#include "Orderbook.h"

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace workload
{
enum class OpKind : std::uint8_t
{
    Add,    // GoodTillCancel order that rests without trading
    Cancel, // cancel a random live order
    Modify, // give a random live order a new price and quantity; never trades
    Take    // ImmediateOrCancel order that trades at once
};

struct Op
{
    OrderId id;
    Price price;
    Quantity qty;
    OpKind kind;
    Side side;

    bool operator==(const Op &) const = default;
};

struct Config
{
    std::size_t liveOrders = 1000;
    std::size_t measuredOps = 1'000'000;
    std::uint64_t seed = 1;
    double meanTicksFromMid = 50; // larger means sparser price levels

    // Share of each operation in percent; Take gets the remainder (5%).
    unsigned addPercent = 45;
    unsigned cancelPercent = 40;
    unsigned modifyPercent = 10;

    bool operator==(const Config &) const = default;
};

inline constexpr Price kMidPrice = 100'000;
inline constexpr Price kMaxTicksFromMid = 10'000;
inline constexpr Quantity kMaxQuantity = 100;
inline constexpr Price kTakeSweepTicks = 10; // how far past the best price a Take may trade

// Facts about the measured part, used to validate a replay.
struct Summary
{
    std::size_t trades = 0;
    std::size_t minLive = 0;
    std::size_t maxLive = 0;
    std::size_t finalLive = 0;
    std::uint64_t checksum = 0; // of every trade, in order
};

// Folds trades into a running checksum, so two replays can be compared cheaply.
inline std::uint64_t AddToChecksum(std::uint64_t sum, const Trade &t)
{
    return (sum ^ t.buyId ^ (t.sellId << 20) ^ (static_cast<std::uint64_t>(t.price) << 40) ^ t.qty) * 0x100000001b3ull;
}

inline std::uint64_t AddToChecksum(std::uint64_t sum, const Trades &trades)
{
    for (const Trade &t : trades)
        sum = AddToChecksum(sum, t);
    return sum;
}

// Applies one operation to the baseline book.
inline Trades Apply(Orderbook &book, const Op &op)
{
    switch (op.kind)
    {
    case OpKind::Add:
        return book.AddOrder(std::make_shared<Order>(OrderType::GoodTillCancel, op.id, op.side, op.price, op.qty));
    case OpKind::Take:
        return book.AddOrder(std::make_shared<Order>(OrderType::ImmediateOrCancel, op.id, op.side, op.price, op.qty));
    case OpKind::Modify:
        return book.ModifyOrders(OrderModify(op.id, op.side, op.price, op.qty));
    case OpKind::Cancel:
        book.CancelOrder(op.id);
        break;
    }
    return {};
}

// How each book is built and driven by a trace. Replay returns the trades of one
// operation; buffer is storage that a book may reuse between calls.
template <typename Book>
Book MakeBook(const Config &)
{
    return Book{};
}

// The fast book on ordinary 4 KB pages, to measure what huge pages add.
struct SmallPageBook : FastOrderbook
{
    using FastOrderbook::FastOrderbook;
};

template <typename Book>
Book MakeFastBook(const Config &config, Pages pages)
{
    // a little more than the trace ever holds at once
    constexpr Price reach = kMaxTicksFromMid + kTakeSweepTicks;
    return Book(config.liveOrders + config.liveOrders / 50 + 64, kMidPrice - reach, kMidPrice + reach, pages);
}

template <>
inline FastOrderbook MakeBook<FastOrderbook>(const Config &config)
{
    return MakeFastBook<FastOrderbook>(config, Pages::Huge);
}

template <>
inline SmallPageBook MakeBook<SmallPageBook>(const Config &config)
{
    return MakeFastBook<SmallPageBook>(config, Pages::Normal);
}

inline const Trades &Replay(Orderbook &book, const Op &op, Trades &buffer)
{
    buffer = Apply(book, op);
    return buffer;
}

inline const Trades &Replay(FastOrderbook &book, const Op &op, Trades &buffer)
{
    buffer.clear();
    switch (op.kind)
    {
    case OpKind::Add:
        book.AddOrder(OrderType::GoodTillCancel, op.id, op.side, op.price, op.qty, buffer);
        break;
    case OpKind::Take:
        book.AddOrder(OrderType::ImmediateOrCancel, op.id, op.side, op.price, op.qty, buffer);
        break;
    case OpKind::Modify:
        book.ModifyOrder(op.id, op.side, op.price, op.qty, buffer);
        break;
    case OpKind::Cancel:
        book.CancelOrder(op.id);
        break;
    }
    return buffer;
}

// Distances, in operations, at which each prefetch stage runs ahead of execution.
inline constexpr std::size_t kIdLookahead = 12;
inline constexpr std::size_t kOrderLookahead = 8;
inline constexpr std::size_t kNeighbourLookahead = 4;

// Issues the hints due before ops[i] runs.
inline void PrefetchAhead(const FastOrderbook &book, std::span<const Op> ops, std::size_t i)
{
    auto usesRestingOrder = [](const Op &op) { return op.kind == OpKind::Cancel || op.kind == OpKind::Modify; };

    if (i + kIdLookahead < ops.size())
        book.PrefetchId(ops[i + kIdLookahead].id);
    if (i + kOrderLookahead < ops.size() && usesRestingOrder(ops[i + kOrderLookahead]))
        book.PrefetchOrder(ops[i + kOrderLookahead].id);
    if (i + kNeighbourLookahead < ops.size() && usesRestingOrder(ops[i + kNeighbourLookahead]))
        book.PrefetchNeighbours(ops[i + kNeighbourLookahead].id);
}

namespace detail
{
// splitmix64. Unlike the std distributions, gives the same numbers with every standard library.
class Random
{
public:
    explicit Random(std::uint64_t seed) : state_(seed) {}

    std::uint64_t Next()
    {
        std::uint64_t z = (state_ += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }

    // uniform in [0, n), for n < 2^32
    std::uint64_t Below(std::uint64_t n) { return ((Next() >> 32) * n) >> 32; }

    // uniform in (0, 1]
    double Unit() { return static_cast<double>((Next() >> 11) + 1) * 0x1.0p-53; }

private:
    std::uint64_t state_;
};

// Runs a real Orderbook alongside, so it always knows which orders are still live.
class Generator
{
public:
    Generator(const Config &config, std::size_t totalOps) : config_(config), random_(config.seed)
    {
        orders_.resize(totalOps + 1); // each operation uses at most one new ID, starting at 1
    }

    std::size_t Live() const { return live_.size(); }
    std::size_t TradeCount() const { return trades_; }
    std::uint64_t Checksum() const { return checksum_; }
    void ResetChecksum() { checksum_ = 0; }

    Op Fill() { return Run(MakeAdd()); }

    Op Steady()
    {
        const std::size_t target = config_.liveOrders;
        const std::size_t band = std::max<std::size_t>(target / 100, 8);

        const std::uint64_t roll = random_.Below(100);
        const unsigned addEnd = config_.addPercent;
        const unsigned cancelEnd = addEnd + config_.cancelPercent;
        const unsigned modifyEnd = cancelEnd + config_.modifyPercent;

        if (roll < cancelEnd)
        {
            // Follow the configured mix, but turn around at the edge of the band.
            bool add = roll < addEnd;
            if (live_.size() >= target + band)
                add = false;
            else if (live_.size() + band <= target)
                add = true;
            return Run(add ? MakeAdd() : MakeCancel());
        }
        if (roll < modifyEnd)
            return Run(MakeModify());
        return Run(MakeTake());
    }

private:
    struct OrderState
    {
        std::uint32_t index; // position in live_
        Quantity remaining;
        Side side;
    };

    Side RandomSide() { return random_.Below(2) == 0 ? Side::Buy : Side::Sell; }
    Quantity RandomQuantity() { return static_cast<Quantity>(1 + random_.Below(kMaxQuantity)); }
    OrderId RandomLiveId() { return live_[random_.Below(live_.size())]; }

    // Exponential distance from a fixed mid: busy near the mid, sparse further out.
    // Bids stay below the mid and asks above it, so these orders never cross.
    Price RestingPrice(Side side)
    {
        const double distance = -std::log(random_.Unit()) * config_.meanTicksFromMid;
        const Price ticks = 1 + static_cast<Price>(std::min<double>(distance, kMaxTicksFromMid - 1));
        return side == Side::Buy ? kMidPrice - ticks : kMidPrice + ticks;
    }

    Op MakeAdd()
    {
        const Side side = RandomSide();
        const Price price = RestingPrice(side);
        return {nextId_++, price, RandomQuantity(), OpKind::Add, side};
    }

    Op MakeCancel()
    {
        const OrderId id = RandomLiveId();
        return {id, 0, 0, OpKind::Cancel, orders_[id].side};
    }

    Op MakeModify()
    {
        const OrderId id = RandomLiveId();
        const Side side = orders_[id].side;
        const Price price = RestingPrice(side);
        return {id, price, RandomQuantity(), OpKind::Modify, side};
    }

    // Priced a little past the best opposite price, so it can sweep more than one level.
    Op MakeTake()
    {
        const Side side = RandomSide();
        if (side == Side::Buy ? book_.getAsks().empty() : book_.getBids().empty())
            return MakeAdd();
        const Price price = side == Side::Buy ? book_.getAsks().begin()->first + kTakeSweepTicks
                                              : book_.getBids().begin()->first - kTakeSweepTicks;
        return {nextId_++, price, RandomQuantity(), OpKind::Take, side};
    }

    Op Run(const Op &op)
    {
        const Trades trades = Apply(book_, op);
        trades_ += trades.size();
        checksum_ = AddToChecksum(checksum_, trades);

        switch (op.kind)
        {
        case OpKind::Add:
            orders_[op.id] = {static_cast<std::uint32_t>(live_.size()), op.qty, op.side};
            live_.push_back(op.id);
            break;
        case OpKind::Cancel:
            Forget(op.id);
            break;
        case OpKind::Modify:
            orders_[op.id].remaining = op.qty;
            break;
        case OpKind::Take:
            for (const Trade &trade : trades)
            {
                const OrderId resting = op.side == Side::Buy ? trade.sellId : trade.buyId;
                orders_[resting].remaining -= trade.qty;
                if (orders_[resting].remaining == 0)
                    Forget(resting);
            }
            break;
        }
        return op;
    }

    void Forget(OrderId id)
    {
        const std::uint32_t index = orders_[id].index;
        live_[index] = live_.back();
        orders_[live_[index]].index = index;
        live_.pop_back();
    }

    Config config_;
    Random random_;
    Orderbook book_;
    std::vector<OrderId> live_;
    std::vector<OrderState> orders_; // indexed by ID
    OrderId nextId_ = 1;
    std::size_t trades_ = 0;
    std::uint64_t checksum_ = 0;
};
} // namespace detail

// The operations live in shared memory and are written by a child process, so the
// generator's many allocations never touch the heap that the measured book will use.
class Trace
{
public:
    explicit Trace(const Config &config)
        : warmupOps_(config.liveOrders * (1 + kChurnPerLiveOrder)),
          measuredOps_(config.measuredOps)
    {
        if (config.liveOrders < 100 || config.liveOrders > 100'000'000 ||
            config.addPercent + config.cancelPercent + config.modifyPercent > 100)
            throw std::invalid_argument("Invalid workload config");

        // Populate now, so that reading the trace causes no page faults while timing.
        bytes_ = sizeof(Summary) + (warmupOps_ + measuredOps_) * sizeof(Op);
        memory_ = mmap(nullptr, bytes_, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS | MAP_POPULATE, -1, 0);
        if (memory_ == MAP_FAILED)
            throw std::runtime_error("Cannot allocate the trace");

        const pid_t child = fork();
        if (child == 0)
        {
            int status = 1;
            try
            {
                Generate(config);
                status = 0;
            }
            catch (const std::exception &e)
            {
                std::fprintf(stderr, "Trace generation failed: %s\n", e.what());
            }
            _exit(status);
        }

        int status = 0;
        if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        {
            munmap(memory_, bytes_);
            throw std::runtime_error("Trace generation failed");
        }
    }

    ~Trace() { munmap(memory_, bytes_); }
    Trace(const Trace &) = delete;
    Trace &operator=(const Trace &) = delete;

    // Untimed: fill the book, then churn it so its memory layout is no longer fresh.
    std::span<const Op> Warmup() const { return {Ops(), warmupOps_}; }
    std::span<const Op> Measured() const { return {Ops() + warmupOps_, measuredOps_}; }
    const Summary &GetSummary() const { return *static_cast<const Summary *>(memory_); }

private:
    static constexpr std::size_t kChurnPerLiveOrder = 2;

    Op *Ops() const { return reinterpret_cast<Op *>(static_cast<std::byte *>(memory_) + sizeof(Summary)); }

    void Generate(const Config &config)
    {
        detail::Generator generator(config, warmupOps_ + measuredOps_);
        Op *out = Ops();

        for (std::size_t i = 0; i < config.liveOrders; ++i)
            *out++ = generator.Fill();
        for (std::size_t i = config.liveOrders; i < warmupOps_; ++i)
            *out++ = generator.Steady();

        const std::size_t tradesBefore = generator.TradeCount();
        generator.ResetChecksum();
        Summary summary;
        summary.minLive = summary.maxLive = generator.Live();
        for (std::size_t i = 0; i < measuredOps_; ++i)
        {
            *out++ = generator.Steady();
            summary.minLive = std::min(summary.minLive, generator.Live());
            summary.maxLive = std::max(summary.maxLive, generator.Live());
        }
        summary.trades = generator.TradeCount() - tradesBefore;
        summary.finalLive = generator.Live();
        summary.checksum = generator.Checksum();
        *static_cast<Summary *>(memory_) = summary;
    }

    std::size_t warmupOps_;
    std::size_t measuredOps_;
    std::size_t bytes_ = 0;
    void *memory_ = nullptr;
};
} // namespace workload
