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
// The design follows rigtorp's SPSCQueue: each side keeps a private copy of the other side's
// position and only reads the shared one when the copy says the queue is full or empty, so
// the cache lines holding the positions move between cores far less than once per item.
// Unlike a plain queue, the consumer can look at several waiting items before removing them.
template <typename T>
class SpscQueue
{
    static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>);

public:
    // Rounded up to a power of two, so that a position becomes an index with a bit mask.
    explicit SpscQueue(std::size_t minCapacity)
        : items_(RoundUp(minCapacity), PageAllocator<T>(Pages::Huge)), mask_(items_.size() - 1)
    {
    }

    SpscQueue(const SpscQueue &) = delete;
    SpscQueue &operator=(const SpscQueue &) = delete;

    std::size_t Capacity() const { return items_.size(); }

    // --- Producer ---

    // Returns false if the queue is full.
    bool TryPush(const T &item)
    {
        const std::uint64_t tail = tail_.load(std::memory_order_relaxed); // only this thread writes it
        if (tail - cachedHead_ == items_.size())
        {
            // acquire: the consumer has finished reading a slot before we overwrite it
            cachedHead_ = head_.load(std::memory_order_acquire);
            if (tail - cachedHead_ == items_.size())
                return false;
        }
        items_[tail & mask_] = item;
        // release: whoever sees the new position also sees the item
        tail_.store(tail + 1, std::memory_order_release);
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
        const std::uint64_t head = head_.load(std::memory_order_relaxed);
        if (cachedTail_ - head < enough)
            cachedTail_ = tail_.load(std::memory_order_acquire);
        return static_cast<std::size_t>(cachedTail_ - head);
    }

    // The item i places from the front. i must be below the last result of Readable.
    const T &Peek(std::size_t i = 0) const
    {
        return items_[(head_.load(std::memory_order_relaxed) + i) & mask_];
    }

    // Removes items from the front, which must be no more than Readable returned.
    void Pop(std::size_t count = 1)
    {
        head_.store(head_.load(std::memory_order_relaxed) + count, std::memory_order_release);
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

    static constexpr std::size_t kCacheLine = 64;

    // Positions only grow; 64 bits never wrap in practice. Each group sits on its own cache
    // line, so that one thread's writes do not evict what the other is using.
    alignas(kCacheLine) std::vector<T, PageAllocator<T>> items_; // the vector itself never changes
    std::uint64_t mask_;
    std::atomic<bool> closed_{false};

    alignas(kCacheLine) std::atomic<std::uint64_t> tail_{0}; // written by the producer
    alignas(kCacheLine) std::uint64_t cachedHead_ = 0;       // private to the producer
    alignas(kCacheLine) std::atomic<std::uint64_t> head_{0}; // written by the consumer
    alignas(kCacheLine) std::uint64_t cachedTail_ = 0;       // private to the consumer
};
