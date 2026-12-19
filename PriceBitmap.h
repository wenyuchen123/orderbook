#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

// A set of small integers that can quickly find its next member. Each bit of an upper
// layer says whether a whole 64-bit word of the layer below has any bit set, so a search
// over a million positions reads a handful of words instead of scanning.
class PriceBitmap
{
public:
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

    explicit PriceBitmap(std::size_t size)
        : bits_(size / 64 + 1), middle_(bits_.size() / 64 + 1), top_(middle_.size() / 64 + 1)
    {
    }

    void Set(std::size_t i)
    {
        bits_[i / 64] |= Bit(i);
        middle_[i / 64 / 64] |= Bit(i / 64);
        top_[i / 64 / 64 / 64] |= Bit(i / 64 / 64);
    }

    void Clear(std::size_t i)
    {
        if ((bits_[i / 64] &= ~Bit(i)) != 0)
            return;
        i /= 64;
        if ((middle_[i / 64] &= ~Bit(i)) != 0)
            return;
        i /= 64;
        top_[i / 64] &= ~Bit(i);
    }

    // The smallest member that is at least i, or kNone.
    std::size_t FindFrom(std::size_t i) const
    {
        if (i / 64 >= bits_.size())
            return kNone;
        if (const std::uint64_t word = bits_[i / 64] & From(i))
            return i / 64 * 64 + Lowest(word);

        // nothing left in this word: find the next non-empty word, then look inside it
        const std::size_t word = NextWord(i / 64 + 1);
        return word == kNone ? kNone : word * 64 + Lowest(bits_[word]);
    }

private:
    static std::uint64_t Bit(std::size_t i) { return std::uint64_t{1} << (i % 64); }
    static std::uint64_t From(std::size_t i) { return ~std::uint64_t{0} << (i % 64); }
    static std::size_t Lowest(std::uint64_t word) { return static_cast<std::size_t>(std::countr_zero(word)); }

    // The first non-empty word of bits_ at position i or later.
    std::size_t NextWord(std::size_t i) const
    {
        if (i / 64 >= middle_.size())
            return kNone;
        if (const std::uint64_t word = middle_[i / 64] & From(i))
            return i / 64 * 64 + Lowest(word);

        i = i / 64 + 1;
        std::size_t t = i / 64;
        if (t >= top_.size())
            return kNone;
        std::uint64_t word = top_[t] & From(i);
        while (word == 0)
        {
            if (++t == top_.size())
                return kNone;
            word = top_[t];
        }
        const std::size_t m = t * 64 + Lowest(word);
        return m * 64 + Lowest(middle_[m]);
    }

    std::vector<std::uint64_t> bits_;   // one bit per position
    std::vector<std::uint64_t> middle_; // one bit per word of bits_
    std::vector<std::uint64_t> top_;    // one bit per word of middle_
};
