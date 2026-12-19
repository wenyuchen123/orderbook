#pragma once

#include <sys/mman.h>

#include <cstddef>
#include <new>

enum class Pages
{
    Normal, // 4 KB on x86
    Huge    // 2 MB, if the kernel allows it
};

// Allocator for the book's large arrays. One 2 MB page needs a single address translation
// where 4 KB pages need 512, so far more of a big array is covered by the CPU's TLB.
//
// Huge is only a request: the kernel may ignore it, and the program still works.
template <typename T>
class PageAllocator
{
public:
    using value_type = T;

    explicit PageAllocator(Pages pages) : pages_(pages) {}

    template <typename U>
    PageAllocator(const PageAllocator<U> &other) : pages_(other.GetPages())
    {
    }

    T *allocate(std::size_t count)
    {
        // Round up to whole huge pages, so that the advice covers no one else's memory.
        const std::size_t bytes = count * sizeof(T);
        const std::size_t alignment = AlignmentFor(bytes);
        const std::size_t rounded = (bytes + alignment - 1) / alignment * alignment;

        void *memory = ::operator new(rounded, std::align_val_t{alignment});
        if (pages_ == Pages::Huge && alignment == kHugePageSize)
            madvise(memory, rounded, MADV_HUGEPAGE);
        return static_cast<T *>(memory);
    }

    void deallocate(T *memory, std::size_t count)
    {
        ::operator delete(memory, std::align_val_t{AlignmentFor(count * sizeof(T))});
    }

    Pages GetPages() const { return pages_; }

    template <typename U>
    bool operator==(const PageAllocator<U> &) const
    {
        return true; // memory from any instance can be freed by any other
    }

private:
    static constexpr std::size_t kHugePageSize = std::size_t{2} << 20;
    static constexpr std::size_t kSmallAlignment = 64; // a cache line
    static_assert(alignof(T) <= kSmallAlignment);

    static std::size_t AlignmentFor(std::size_t bytes)
    {
        return bytes >= kHugePageSize ? kHugePageSize : kSmallAlignment;
    }

    Pages pages_;
};
