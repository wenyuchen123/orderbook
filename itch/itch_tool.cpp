// Reads a full Nasdaq ITCH 5.0 day from standard input.
//
//   gunzip -c DAY.gz | itch_tool stats                    message counts and busiest stocks
//   gunzip -c DAY.gz | itch_tool extract DIR AAPL SPY     write DIR/AAPL.itch and so on
//
// Extracted files keep Nasdaq's format, but hold only the messages of one stock that change its book.

#include "ItchDecoder.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using itch::BookMessageSize;
using itch::LocateOf;
using itch::TypeOf;

struct CloseFile
{
    void operator()(std::FILE *file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, CloseFile>;

// Calls visit(message) for each message. Returns false if the input ends in the middle of one
// or has a message of the wrong size.
template <typename Visitor>
bool ForEachMessage(std::FILE *input, Visitor visit)
{
    std::vector<std::byte> buffer(4 << 20);
    std::size_t filled = 0;
    for (;;)
    {
        const std::size_t count = std::fread(buffer.data() + filled, 1, buffer.size() - filled, input);
        filled += count;
        itch::MessageReader reader(std::span<const std::byte>(buffer.data(), filled));
        for (auto message = reader.Next(); !message.empty(); message = reader.Next())
            visit(message);

        const std::size_t rest = reader.Remaining();
        std::memmove(buffer.data(), buffer.data() + (filled - rest), rest);
        filled = rest;
        if (count == 0 || filled == buffer.size())
            return filled == 0 && !std::ferror(input);
    }
}

std::string SymbolOf(std::span<const std::byte> directoryMessage)
{
    const std::string_view padded(reinterpret_cast<const char *>(directoryMessage.data()) + 11, 8);
    return std::string(padded.substr(0, padded.find(' ')));
}

int Run(int argc, char **argv)
{
    const std::string_view command = argc > 1 ? argv[1] : "";
    const bool extract = command == "extract" && argc > 3;
    if (!extract && !(command == "stats" && argc == 2))
    {
        std::fprintf(stderr, "usage: itch_tool stats | itch_tool extract DIR SYMBOL...\n");
        return 2;
    }

    std::array<std::size_t, 256> byType{};
    std::vector<std::size_t> bookMessages(1 << 16);
    std::vector<std::string> symbols(1 << 16);
    std::vector<File> outputs(1 << 16); // by stock locate code, like the arrays above

    const bool complete = ForEachMessage(stdin, [&](std::span<const std::byte> message)
    {
        const char type = TypeOf(message);
        ++byType[static_cast<unsigned char>(type)];
        if (message.size() < 3)
            return;
        const std::uint16_t locate = LocateOf(message);

        if (type == 'R' && message.size() >= 19)
        {
            symbols[locate] = SymbolOf(message);
            for (int i = 3; extract && i < argc; ++i)
            {
                if (symbols[locate] != argv[i])
                    continue;
                const std::string path = std::string(argv[2]) + "/" + argv[i] + ".itch";
                outputs[locate].reset(std::fopen(path.c_str(), "wb"));
                if (!outputs[locate])
                    throw std::runtime_error("Cannot write " + path);
            }
        }
        if (BookMessageSize(type) == 0)
            return;
        ++bookMessages[locate];
        if (std::FILE *output = outputs[locate].get())
        {
            // the two length bytes come just before the message
            const std::size_t size = message.size() + 2;
            if (std::fwrite(message.data() - 2, 1, size, output) != size)
                throw std::runtime_error("Cannot write the output");
        }
    });

    std::size_t total = 0;
    for (std::size_t type = 0; type < byType.size(); ++type)
    {
        total += byType[type];
        if (byType[type] != 0)
            std::printf("%c %12zu\n", static_cast<char>(type), byType[type]);
    }
    std::printf("total %zu\n\n", total);

    std::vector<std::size_t> order(bookMessages.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::partial_sort(order.begin(), order.begin() + 15, order.end(),
                      [&](std::size_t a, std::size_t b) { return bookMessages[a] > bookMessages[b]; });
    for (std::size_t i = 0; i < 15; ++i)
        std::printf("%-8s %10zu book messages\n", symbols[order[i]].c_str(), bookMessages[order[i]]);

    for (File &file : outputs)
        if (file && std::fclose(file.release()) != 0)
            throw std::runtime_error("Cannot finish writing the output");
    if (!complete)
    {
        std::fprintf(stderr, "The input is malformed or incomplete\n");
        return 1;
    }
    return 0;
}
} // namespace

int main(int argc, char **argv)
{
    try
    {
        return Run(argc, argv);
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
