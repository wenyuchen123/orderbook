#pragma once

#include "OrderPool.h"
#include "PageAllocator.h"
#include "Usings.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

// Maps order IDs to pool positions. Every entry sits in one flat array: a lookup starts at
// the slot the ID hashes to and walks forward, so it usually reads a single cache line.
// All memory is allocated in the constructor.
class OrderIdTable
{
public:
    // Share of slots in use when the table holds maxEntries. Fuller saves memory,
    // emptier shortens the walks; see RESULTS.md for the measurements.
    static constexpr double kDefaultLoad = 0.5;

    explicit OrderIdTable(std::size_t maxEntries, double load = kDefaultLoad, Pages pages = Pages::Huge)
        : slots_(CountSlots(maxEntries, load), PageAllocator<Slot>(pages))
    {
    }

    // Asks the CPU to start loading the slot where a search for this ID begins.
    void Prefetch(OrderId id) const { __builtin_prefetch(&slots_[HomeOf(id)]); }

    // Returns kNoOrder if the ID is not in the table.
    OrderIndex Find(OrderId id) const
    {
        std::size_t i = HomeOf(id);
        while (slots_[i].index != kNoOrder && slots_[i].id != id)
            i = Next(i);
        return slots_[i].index;
    }

    // The ID must not be in the table, and the table must hold fewer than maxEntries.
    void Insert(OrderId id, OrderIndex index)
    {
        std::size_t i = HomeOf(id);
        while (slots_[i].index != kNoOrder)
            i = Next(i);
        slots_[i] = {id, index};
    }

    // Removes the ID and returns its position, or kNoOrder if it is not in the table.
    OrderIndex Erase(OrderId id)
    {
        std::size_t hole = HomeOf(id);
        while (slots_[hole].index != kNoOrder && slots_[hole].id != id)
            hole = Next(hole);
        const OrderIndex found = slots_[hole].index;
        if (found == kNoOrder)
            return kNoOrder;

        // Close the gap, so lookups can keep stopping at the first empty slot. An entry may
        // move back into the hole unless that would put it before the slot it hashes to.
        for (std::size_t i = Next(hole); slots_[i].index != kNoOrder; i = Next(i))
        {
            if (Distance(HomeOf(slots_[i].id), i) >= Distance(hole, i))
            {
                slots_[hole] = slots_[i];
                hole = i;
            }
        }
        slots_[hole].index = kNoOrder;
        return found;
    }

private:
    struct Slot
    {
        OrderId id = 0;
        OrderIndex index = kNoOrder; // kNoOrder marks an empty slot, so every ID is usable
    };
    static_assert(sizeof(Slot) == 16);

    static std::size_t CountSlots(std::size_t maxEntries, double load)
    {
        if (!(load > 0 && load <= 1))
            throw std::invalid_argument("Table load must be above 0 and at most 1");
        // always leave an empty slot, or a search for a missing ID would never end
        return std::max(static_cast<std::size_t>(static_cast<double>(maxEntries) / load), maxEntries) + 1;
    }

    // Multiplying by 2^64 / golden ratio spreads sequential IDs evenly. The second
    // multiplication scales the result to the number of slots without a division.
    std::size_t HomeOf(OrderId id) const
    {
        const std::uint64_t hash = id * 0x9e3779b97f4a7c15ull;
        return static_cast<std::size_t>((static_cast<unsigned __int128>(hash) * slots_.size()) >> 64);
    }

    std::size_t Next(std::size_t i) const { return i + 1 == slots_.size() ? 0 : i + 1; }

    // Steps forward from one slot to another, wrapping around the end.
    std::size_t Distance(std::size_t from, std::size_t to) const
    {
        return to >= from ? to - from : to + slots_.size() - from;
    }

    std::vector<Slot, PageAllocator<Slot>> slots_;
};
