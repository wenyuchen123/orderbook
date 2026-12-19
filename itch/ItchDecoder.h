#pragma once

// Decodes the messages of Nasdaq TotalView-ITCH 5.0 that change the displayed book.
// Offsets are from the "Nasdaq TotalView-ITCH 5.0" specification, sections 1.3 and 1.4.

#include "../Side.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace itch
{
// Fields are big endian and unaligned.
template <typename T>
T ReadBigEndian(const std::byte *from)
{
    static_assert(std::endian::native == std::endian::little);
    T value;
    std::memcpy(&value, from, sizeof value);
    if constexpr (sizeof(T) == 2)
        return __builtin_bswap16(value);
    else if constexpr (sizeof(T) == 4)
        return __builtin_bswap32(value);
    else
    {
        static_assert(sizeof(T) == 8);
        return __builtin_bswap64(value);
    }
}

enum class Kind : std::uint8_t
{
    Other, // does not change the book
    Add,
    Execute,          // at the order's displayed price
    ExecuteWithPrice, // at another price, for example in an auction
    Reduce,
    Delete,
    Replace
};

// Only the fields that a kind of message has are meaningful.
struct Message
{
    Kind kind = Kind::Other;
    Side side = Side::Buy;
    std::uint64_t id = 0;
    std::uint64_t newId = 0;
    std::uint32_t shares = 0;
    std::uint32_t price = 0; // dollars with four decimals, so 10000 is $1
};

// The number of bytes that each book message must have, or 0 for other messages.
constexpr std::size_t BookMessageSize(char type)
{
    switch (type)
    {
    case 'A': return 36;
    case 'F': return 40;
    case 'E': return 31;
    case 'C': return 36;
    case 'X': return 23;
    case 'D': return 19;
    case 'U': return 35;
    default: return 0;
    }
}

inline char TypeOf(std::span<const std::byte> message) { return static_cast<char>(message[0]); }
inline std::uint16_t LocateOf(std::span<const std::byte> message) { return ReadBigEndian<std::uint16_t>(&message[1]); }

// A book message must have at least BookMessageSize bytes; see MessageReader.
inline Message Decode(std::span<const std::byte> message)
{
    const std::byte *p = message.data();
    Message m;
    switch (TypeOf(message))
    {
    case 'A':
    case 'F':
        m.kind = Kind::Add;
        m.id = ReadBigEndian<std::uint64_t>(p + 11);
        m.side = static_cast<char>(p[19]) == 'B' ? Side::Buy : Side::Sell;
        m.shares = ReadBigEndian<std::uint32_t>(p + 20);
        m.price = ReadBigEndian<std::uint32_t>(p + 32);
        break;
    case 'E':
    case 'C':
        m.kind = TypeOf(message) == 'E' ? Kind::Execute : Kind::ExecuteWithPrice;
        m.id = ReadBigEndian<std::uint64_t>(p + 11);
        m.shares = ReadBigEndian<std::uint32_t>(p + 19);
        break;
    case 'X':
        m.kind = Kind::Reduce;
        m.id = ReadBigEndian<std::uint64_t>(p + 11);
        m.shares = ReadBigEndian<std::uint32_t>(p + 19);
        break;
    case 'D':
        m.kind = Kind::Delete;
        m.id = ReadBigEndian<std::uint64_t>(p + 11);
        break;
    case 'U':
        m.kind = Kind::Replace;
        m.id = ReadBigEndian<std::uint64_t>(p + 11);
        m.newId = ReadBigEndian<std::uint64_t>(p + 19);
        m.shares = ReadBigEndian<std::uint32_t>(p + 27);
        m.price = ReadBigEndian<std::uint32_t>(p + 31);
        break;
    default:
        break;
    }
    return m;
}

// Walks over messages stored back to back, each after its length in two bytes, as in
// Nasdaq's daily files. Stops at a message that is cut off or has the wrong size.
class MessageReader
{
public:
    explicit MessageReader(std::span<const std::byte> data) : rest_(data) {}

    // Returns an empty span at the end, or when the data is malformed; see Remaining.
    std::span<const std::byte> Next()
    {
        if (rest_.size() < 2)
            return {};
        const std::size_t size = ReadBigEndian<std::uint16_t>(rest_.data());
        if (size == 0 || rest_.size() < 2 + size)
            return {};

        const auto message = rest_.subspan(2, size);
        const std::size_t expected = BookMessageSize(TypeOf(message));
        if (expected != 0 && size != expected)
            return {};
        rest_ = rest_.subspan(2 + size);
        return message;
    }

    // Bytes not consumed. Zero once everything was read successfully.
    std::size_t Remaining() const { return rest_.size(); }

private:
    std::span<const std::byte> rest_;
};
} // namespace itch
