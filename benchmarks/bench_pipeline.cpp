// Compares matching on one thread with a pipeline of three threads joined by SPSC queues,
// and our queue with rigtorp's. Every thread is pinned to its own physical core.

#include "MatchingPipeline.h"
#include "SpscQueue.h"
#include "timing.h"
#include "workload.h"

#include <benchmark/benchmark.h>
#include <rigtorp/SPSCQueue.h>

#include <pthread.h>
#include <sched.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

// Logical CPUs on different physical cores; on this laptop 2n and 2n+1 share one.
constexpr int kGatewayCpu = 2, kMatcherCpu = 4, kPublisherCpu = 6;
constexpr std::size_t kQueueCapacity = 4096;

void PinTo(int cpu)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (pthread_setaffinity_np(pthread_self(), sizeof set, &set) != 0)
        throw std::runtime_error("Cannot pin a thread");
}

// --- The queue alone ---

struct Item
{
    std::uint64_t words[4]; // as large as an OrderMessage
};

class OurQueue
{
public:
    void Push(const Item &item) { queue_.Push(item); }
    Item Pop()
    {
        while (queue_.Readable() == 0)
            __builtin_ia32_pause();
        const Item item = queue_.Peek();
        queue_.Pop();
        return item;
    }

private:
    SpscQueue<Item> queue_{kQueueCapacity};
};

class RigtorpQueue
{
public:
    void Push(const Item &item)
    {
        while (!queue_.try_push(item))
            __builtin_ia32_pause();
    }
    Item Pop()
    {
        while (!queue_.front())
            __builtin_ia32_pause();
        const Item item = *queue_.front();
        queue_.pop();
        return item;
    }

private:
    rigtorp::SPSCQueue<Item> queue_{kQueueCapacity};
};

template <typename Queue>
void BM_QueueThroughput(benchmark::State &state)
{
    constexpr std::uint64_t items = 20'000'000;
    for (auto _ : state)
    {
        auto queue = std::make_unique<Queue>();
        std::atomic<bool> ready{false};
        std::thread consumer([&]
        {
            PinTo(kMatcherCpu);
            ready = true;
            std::uint64_t wrong = 0;
            for (std::uint64_t i = 0; i < items; ++i)
                wrong += queue->Pop().words[0] != i;
            if (wrong != 0)
                state.SkipWithError("Items were lost or reordered");
            ready = false;
        });
        PinTo(kGatewayCpu);
        while (!ready)
            __builtin_ia32_pause();
        const auto start = Clock::now();
        for (std::uint64_t i = 0; i < items; ++i)
            queue->Push({{i, 0, 0, 0}});
        while (ready)
            __builtin_ia32_pause();
        const auto stop = Clock::now();
        consumer.join();
        state.SetIterationTime(std::chrono::duration<double>(stop - start).count());
    }
    state.counters["items/s"] = benchmark::Counter(static_cast<double>(items * static_cast<std::uint64_t>(state.iterations())),
                                                   benchmark::Counter::kIsRate);
}

// One item goes there and another comes back: two handoffs, each with an empty queue.
template <typename Queue>
void BM_QueueRoundTrip(benchmark::State &state)
{
    constexpr std::size_t trips = 1'000'000;
    for (auto _ : state)
    {
        auto there = std::make_unique<Queue>(), back = std::make_unique<Queue>();
        std::thread other([&]
        {
            PinTo(kMatcherCpu);
            for (std::size_t i = 0; i < trips; ++i)
                back->Push(there->Pop());
        });
        PinTo(kGatewayCpu);
        std::vector<std::uint32_t> samples(trips);
        const auto start = Clock::now();
        for (std::uint32_t &sample : samples)
        {
            const std::uint64_t sent = ReadTsc();
            there->Push({});
            back->Pop();
            sample = static_cast<std::uint32_t>(std::min<std::uint64_t>(ReadTsc() - sent, UINT32_MAX));
        }
        state.SetIterationTime(std::chrono::duration<double>(Clock::now() - start).count());
        other.join();
        state.counters["p50_ns"] = Percentile(samples, 0.50);
        state.counters["p99_ns"] = Percentile(samples, 0.99);
    }
}

// --- The matching engine ---

enum class Mode
{
    OneThread,       // receive, match and publish in one loop
    Pipeline,        // one thread for each
    PipelinePrefetch // and the matcher looks ahead in its queue
};

const workload::Trace &GetTrace(std::size_t liveOrders)
{
    static std::unique_ptr<workload::Trace> trace;
    static std::size_t current = 0;
    if (!trace || current != liveOrders)
    {
        trace.reset();
        workload::Config config;
        config.liveOrders = liveOrders;
        trace = std::make_unique<workload::Trace>(config);
        current = liveOrders;
    }
    return *trace;
}

std::vector<OrderMessage> ToMessages(std::span<const workload::Op> ops)
{
    using workload::OpKind;
    std::vector<OrderMessage> messages;
    messages.reserve(ops.size());
    for (const workload::Op &op : ops)
    {
        OrderMessage m{};
        m.id = op.id;
        m.price = op.price;
        m.quantity = op.qty;
        m.side = op.side;
        m.type = op.kind == OpKind::Take ? OrderType::ImmediateOrCancel : OrderType::GoodTillCancel;
        m.action = op.kind == OpKind::Cancel   ? Action::Cancel
                   : op.kind == OpKind::Modify ? Action::Modify
                                               : Action::Add;
        messages.push_back(m);
    }
    return messages;
}

// Stands in for the publisher: checks every event and, if asked, records the delay of each
// acknowledgement since the time in its request.
class Publisher
{
public:
    Publisher(std::size_t requests, bool recordDelays) : delays_(recordDelays ? requests : 0) {}

    void Handle(const Event &event)
    {
        if (event.kind == Event::Kind::Trade)
        {
            ++trades_;
            checksum_ = workload::AddToChecksum(checksum_, Trade{event.id, event.sellId, event.price, event.quantity});
            return;
        }
        failures_ += event.status != FastOrderbook::Status::Ok;
        if (!delays_.empty())
        {
            const std::uint64_t now = ReadTsc();
            const std::uint64_t delay = now > event.time ? now - event.time : 0;
            delays_[acknowledged_] = static_cast<std::uint32_t>(std::min<std::uint64_t>(delay, UINT32_MAX));
        }
        ++acknowledged_;
    }

    bool Matches(const workload::Trace &trace) const
    {
        return trades_ == trace.GetSummary().trades && checksum_ == trace.GetSummary().checksum && failures_ == 0 &&
               acknowledged_ == trace.Measured().size();
    }
    std::vector<std::uint32_t> &Delays() { return delays_; }

private:
    std::vector<std::uint32_t> delays_;
    std::uint64_t checksum_ = 0;
    std::size_t trades_ = 0, acknowledged_ = 0, failures_ = 0;
};

// Runs the trace once and returns the seconds it took. pace(i) returns the time to stamp on
// request i, after waiting for that moment if requests arrive on a schedule.
template <typename MakePace>
double Run(Mode mode, const workload::Trace &trace, const std::vector<OrderMessage> &messages, Publisher &publisher,
           MakePace makePace)
{
    workload::Config config;
    config.liveOrders = trace.Warmup().size() / 3; // the fill, plus twice as many churn operations
    FastOrderbook book = workload::MakeBook<FastOrderbook>(config);
    Trades buffer;
    buffer.reserve(1024);
    for (const workload::Op &op : trace.Warmup())
        workload::Replay(book, op, buffer);

    if (mode == Mode::OneThread)
    {
        PinTo(kMatcherCpu);
        auto pace = makePace();
        const auto start = Clock::now();
        for (std::size_t i = 0; i < messages.size(); ++i)
        {
            OrderMessage m = messages[i];
            m.time = pace(i);
            Execute(book, m, buffer, [&](const Event &event) { publisher.Handle(event); });
        }
        return std::chrono::duration<double>(Clock::now() - start).count();
    }

    auto orders = std::make_unique<SpscQueue<OrderMessage>>(kQueueCapacity);
    auto events = std::make_unique<SpscQueue<Event>>(kQueueCapacity);
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    auto waitForStart = [&]
    {
        ++ready;
        while (!go)
            __builtin_ia32_pause();
    };

    std::thread matcher([&]
    {
        PinTo(kMatcherCpu);
        waitForStart();
        RunMatcher(book, *orders, *events, mode == Mode::PipelinePrefetch);
    });
    std::thread gateway([&]
    {
        PinTo(kGatewayCpu);
        waitForStart();
        auto pace = makePace();
        for (std::size_t i = 0; i < messages.size(); ++i)
        {
            OrderMessage m = messages[i];
            m.time = pace(i);
            orders->Push(m);
        }
        orders->Close();
    });

    PinTo(kPublisherCpu);
    while (ready != 2)
        __builtin_ia32_pause();
    const auto start = Clock::now();
    go = true;
    while (const std::size_t waiting = events->WaitReadable())
    {
        for (std::size_t i = 0; i < waiting; ++i)
            publisher.Handle(events->Peek(i));
        events->Pop(waiting);
    }
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    gateway.join();
    matcher.join();
    return seconds;
}

// As fast as possible: the gateway never waits unless its queue is full.
template <Mode M>
void BM_EngineThroughput(benchmark::State &state)
{
    const workload::Trace &trace = GetTrace(static_cast<std::size_t>(state.range(0)));
    const auto messages = ToMessages(trace.Measured());
    for (auto _ : state)
    {
        Publisher publisher(messages.size(), false);
        state.SetIterationTime(Run(M, trace, messages, publisher, [] { return [](std::size_t) { return std::uint64_t{0}; }; }));
        if (!publisher.Matches(trace))
            state.SkipWithError("The events do not match the generated trace");
    }
    state.counters["ops/s"] = benchmark::Counter(static_cast<double>(messages.size() * static_cast<std::size_t>(state.iterations())),
                                                 benchmark::Counter::kIsRate);
}

// Requests arrive on a fixed schedule, in bursts of the given size. Delays count from when a
// request was due, so falling behind shows up instead of slowing the arrivals down.
template <Mode M>
void BM_EngineDelay(benchmark::State &state)
{
    const workload::Trace &trace = GetTrace(static_cast<std::size_t>(state.range(0)));
    const auto messages = ToMessages(trace.Measured());
    const double ticksPerRequest = 1e9 / (static_cast<double>(state.range(1)) * 1000) / NsPerTick();
    const auto burst = static_cast<std::size_t>(state.range(2));

    for (auto _ : state)
    {
        Publisher publisher(messages.size(), true);
        auto makePace = [&]
        {
            return [=, start = ReadTsc() + 100'000](std::size_t i)
            {
                const std::size_t firstOfBurst = i / burst * burst;
                const std::uint64_t due = start + static_cast<std::uint64_t>(static_cast<double>(firstOfBurst) * ticksPerRequest);
                while (__rdtsc() < due)
                {
                }
                return due;
            };
        };
        state.SetIterationTime(Run(M, trace, messages, publisher, makePace));
        if (!publisher.Matches(trace))
        {
            state.SkipWithError("The events do not match the generated trace");
            return;
        }
        state.counters["p50_ns"] = Percentile(publisher.Delays(), 0.50);
        state.counters["p99_ns"] = Percentile(publisher.Delays(), 0.99);
        state.counters["p99.9_ns"] = Percentile(publisher.Delays(), 0.999);
    }
}

void Once(benchmark::Benchmark *b) { b->Iterations(1)->UseManualTime()->Unit(benchmark::kMillisecond); }
void Sizes(benchmark::Benchmark *b)
{
    b->ArgName("live");
    for (int live : {1 << 10, 1 << 16, 1 << 20})
        b->Arg(live);
    Once(b);
}
void Loads(benchmark::Benchmark *b)
{
    b->ArgNames({"live", "kops", "burst"})->ArgsProduct({{1 << 16, 1 << 20}, {1000, 4000}, {1, 32}});
    Once(b);
}

BENCHMARK_TEMPLATE(BM_QueueThroughput, OurQueue)->Apply(Once);
BENCHMARK_TEMPLATE(BM_QueueThroughput, RigtorpQueue)->Apply(Once);
BENCHMARK_TEMPLATE(BM_QueueRoundTrip, OurQueue)->Apply(Once);
BENCHMARK_TEMPLATE(BM_QueueRoundTrip, RigtorpQueue)->Apply(Once);
BENCHMARK_TEMPLATE(BM_EngineThroughput, Mode::OneThread)->Apply(Sizes);
BENCHMARK_TEMPLATE(BM_EngineThroughput, Mode::Pipeline)->Apply(Sizes);
BENCHMARK_TEMPLATE(BM_EngineThroughput, Mode::PipelinePrefetch)->Apply(Sizes);
BENCHMARK_TEMPLATE(BM_EngineDelay, Mode::OneThread)->Apply(Loads);
BENCHMARK_TEMPLATE(BM_EngineDelay, Mode::Pipeline)->Apply(Loads);
BENCHMARK_TEMPLATE(BM_EngineDelay, Mode::PipelinePrefetch)->Apply(Loads);
} // namespace
