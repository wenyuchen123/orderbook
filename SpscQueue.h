#pragma once

#include "PageAllocator.h"

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <type_traits>
#include <vector>

// Fixed-size ring buffer that hands items from one thread to one other thread without locks.
//
// Exactly one thread may call the producer functions and exactly one the consumer functions.
// Unlike a plain queue, the consumer can look at several waiting items before removing them.
//
// What makes it fast is keeping cache lines from moving between the two cores. The layout
// follows Erik Rigtorp's SPSCQueue 2.0 (https://github.com/rigtorp/SPSCQueue):
//  - Each side caches the other's position and reads the shared one only when the cached
//    value says the queue is full or empty.
//  - Each side also keeps a private copy of its own position. The shared one is only for the
//    other side, whose reads pull that cache line away.
template <typename T>
class SpscQueue
{
    static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>);

public:
    // Rounded up to a power of two, so that a position becomes an index with a bit mask.
    explicit SpscQueue(std::size_t minCapacity) : items_(RoundUp(minCapacity), PageAllocator<T>(Pages::Huge))
    {
        producer_.items = consumer_.items = items_.data();
        producer_.mask = consumer_.mask = items_.size() - 1;
    }

    SpscQueue(const SpscQueue &) = delete;
    SpscQueue &operator=(const SpscQueue &) = delete;

    std::size_t Capacity() const { return items_.size(); }

    // --- Producer ---

    // Returns false if the queue is full.
    bool TryPush(const T &item)
    {
        Side &me = producer_;
        if (me.position - me.otherPosition > me.mask)
        {
            // acquire: the consumer has finished reading a slot before we overwrite it
            me.otherPosition = head_.load(std::memory_order_acquire);
            if (me.position - me.otherPosition > me.mask)
                return false;
        }
        me.items[me.position & me.mask] = item;
        // release: whoever sees the new position also sees the item
        tail_.store(++me.position, std::memory_order_release);
        return true;
    }

    // Waits for room. Spins, because sleeping would cost far more than the wait.
    void Push(const T &item)
    {
        while (!TryPush(item))
            __builtin_ia32_pause();
    }

    // Announces that nothing more will be pushed.
    void Close() { closed_.store(true, std::memory_order_release); }

    // --- Consumer ---

    // How many items are waiting. Checks the producer's position only when fewer than
    // enough are already known to be there.
    std::size_t Readable(std::size_t enough = 1)
    {
        Side &me = consumer_;
        if (me.otherPosition - me.position < enough)
            me.otherPosition = tail_.load(std::memory_order_acquire);
        return static_cast<std::size_t>(me.otherPosition - me.position);
    }

    // The item i places from the front. i must be below the last result of Readable.
    const T &Peek(std::size_t i = 0) const { return consumer_.items[(consumer_.position + i) & consumer_.mask]; }

    // Removes items from the front, which must be no more than Readable returned.
    void Pop(std::size_t count = 1)
    {
        consumer_.position += count;
        head_.store(consumer_.position, std::memory_order_release);
    }

    // Waits until something is readable. Returns 0 once the queue is closed and empty.
    std::size_t WaitReadable(std::size_t enough = 1)
    {
        for (;;)
        {
            if (const std::size_t count = Readable(enough))
                return count;
            // After seeing closed, look once more: the last items came before it.
            if (closed_.load(std::memory_order_acquire))
                return Readable(enough);
            __builtin_ia32_pause();
        }
    }

private:
    static std::size_t RoundUp(std::size_t minCapacity)
    {
        if (minCapacity == 0 || minCapacity > (std::size_t{1} << 32))
            throw std::invalid_argument("Queue capacity must be between 1 and 2^32");
        return std::bit_ceil(minCapacity);
    }

    // Two cache lines, because the CPU may fetch neighbouring lines in pairs.
    static constexpr std::size_t kSeparation = 128;

    // What one thread needs to work, private to it. Positions only grow; 64 bits never wrap
    // in practice.
    struct alignas(kSeparation) Side
    {
        std::uint64_t position = 0;      // its own
        std::uint64_t otherPosition = 0; // the other side's, when last checked
        T *items = nullptr;
        std::uint64_t mask = 0;
    };

    std::vector<T, PageAllocator<T>> items_;
    std::atomic<bool> closed_{false};
    Side producer_;
    Side consumer_;
    alignas(kSeparation) std::atomic<std::uint64_t> tail_{0}; // producer_.position, published
    alignas(kSeparation) std::atomic<std::uint64_t> head_{0}; // consumer_.position, published
};
