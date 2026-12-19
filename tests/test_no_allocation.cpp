// Counts every call to operator new in this program, to prove that FastOrderbook
// does not touch the heap once it has been constructed.

#include "benchmarks/workload.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>

static std::atomic<std::size_t> allocations{0};

static void *CountedAllocate(std::size_t size, std::size_t alignment)
{
    ++allocations;
    // aligned_alloc wants a size that is a multiple of the alignment
    if (void *memory = std::aligned_alloc(alignment, (size + alignment - 1) / alignment * alignment))
        return memory;
    throw std::bad_alloc();
}

void *operator new(std::size_t size) { return CountedAllocate(size, __STDCPP_DEFAULT_NEW_ALIGNMENT__); }
void *operator new(std::size_t size, std::align_val_t alignment)
{
    return CountedAllocate(size, static_cast<std::size_t>(alignment));
}
void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }
void operator delete(void *memory, std::align_val_t) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t, std::align_val_t) noexcept { std::free(memory); }

namespace
{
template <typename Book>
std::size_t CountAllocationsDuringReplay()
{
    workload::Config config;
    config.liveOrders = 10'000;
    config.measuredOps = 200'000;
    const workload::Trace trace(config);
    Book book = workload::MakeBook<Book>(config);
    Trades trades;
    trades.reserve(1024);

    const std::size_t before = allocations;
    std::size_t tradeCount = 0;
    for (const workload::Op &op : trace.Warmup())
        workload::Replay(book, op, trades);
    for (const workload::Op &op : trace.Measured())
        tradeCount += workload::Replay(book, op, trades).size();
    const std::size_t count = allocations - before;

    EXPECT_EQ(tradeCount, trace.GetSummary().trades);
    return count;
}

// Covers add, cancel, modify and matching, including filling the book from empty.
TEST(NoAllocationTest, FastOrderbookNeverAllocatesAfterConstruction)
{
    EXPECT_EQ(CountAllocationsDuringReplay<FastOrderbook>(), 0u);
}

// Shows that the counter works.
TEST(NoAllocationTest, BaselineDoesAllocate)
{
    EXPECT_GT(CountAllocationsDuringReplay<Orderbook>(), 200'000u);
}
} // namespace
