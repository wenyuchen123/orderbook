#pragma once

#include "Ordertype.h"
#include "PageAllocator.h"
#include "Side.h"
#include "Usings.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

// Position of an order in the pool. Half the size of a pointer.
using OrderIndex = std::uint32_t;
inline constexpr OrderIndex kNoOrder = std::numeric_limits<OrderIndex>::max();

// A resting order together with its links to its neighbours at the same price.
// Aligned to its own size, so two fit in a 64-byte cache line and none straddles two lines.
struct alignas(32) OrderNode
{
    OrderId id;
    Price price;
    Quantity remaining;
    OrderIndex prev;
    OrderIndex next;
    Side side;
    OrderType type;
};
static_assert(sizeof(OrderNode) == 32);

// Fixed-capacity storage for orders. All memory is allocated and touched in the
// constructor; Allocate and Free never call the heap.
class OrderPool
{
public:
    explicit OrderPool(std::size_t capacity, Pages pages = Pages::Huge)
        : nodes_(CheckCapacity(capacity), PageAllocator<OrderNode>(pages))
    {
    }

    // Returns kNoOrder when the pool is full. The contents of the node are unspecified.
    [[nodiscard]] OrderIndex Allocate()
    {
        OrderIndex index;
        if (firstFree_ != kNoOrder)
        {
            // most recently freed first, since it is the most likely to still be in cache
            index = firstFree_;
            firstFree_ = nodes_[index].next;
        }
        else if (neverUsed_ < nodes_.size())
            index = neverUsed_++;
        else
            return kNoOrder;

        ++size_;
        return index;
    }

    // index must come from Allocate and must not have been freed since.
    void Free(OrderIndex index)
    {
        nodes_[index].next = firstFree_;
        firstFree_ = index;
        --size_;
    }

    // Asks the CPU to start loading a node that will be needed soon.
    void Prefetch(OrderIndex index) const
    {
        if (index != kNoOrder)
            __builtin_prefetch(&nodes_[index]);
    }

    OrderNode &operator[](OrderIndex index) { return nodes_[index]; }
    const OrderNode &operator[](OrderIndex index) const { return nodes_[index]; }

    std::size_t Size() const { return size_; }
    std::size_t Capacity() const { return nodes_.size(); }

private:
    static std::size_t CheckCapacity(std::size_t capacity)
    {
        if (capacity > kNoOrder) // the largest index is reserved for "no order"
            throw std::invalid_argument("Order pool capacity is too large");
        return capacity;
    }

    std::vector<OrderNode, PageAllocator<OrderNode>> nodes_;
    OrderIndex firstFree_ = kNoOrder; // freed nodes, linked through next
    OrderIndex neverUsed_ = 0;        // nodes from here on have never been handed out
    std::size_t size_ = 0;
};
