#include "diagnostics/GameFunctions.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

#include <zlib.h>

#include "util/Binary.hpp"
#include "util/Text.hpp"

namespace fo4mx::embedded {
extern const unsigned char kGameFunctions[];
extern const std::size_t kGameFunctionsSize;
} // namespace fo4mx::embedded

namespace fo4mx::diagnostics {

namespace {

struct Table {
    struct Function {
        uint32_t start = 0, size = 0, name = 0; // name: where it starts in `payload`
    };
    std::vector<unsigned char> payload;
    std::vector<Function> functions; // by address

    Table()
    {
        // The format: tools/build_game_functions.py. Anything unexpected leaves the table empty.
        const unsigned char* data = embedded::kGameFunctions;
        const size_t size = embedded::kGameFunctionsSize;
        if (size < 20 || std::memcmp(data, "FO4FUNC\0", 8) != 0 || loadLE<uint32_t>(data + 8) != 1)
            return;
        const uint32_t unpacked = loadLE<uint32_t>(data + 12), packed = loadLE<uint32_t>(data + 16);
        if (packed != size - 20 || unpacked < 12 || unpacked > (64u << 20))
            return;
        payload.resize(unpacked);
        uLongf got = unpacked;
        if (uncompress(payload.data(), &got, data + 20, packed) != Z_OK || got != unpacked)
            return;
        const uint32_t count = loadLE<uint32_t>(payload.data()), names = loadLE<uint32_t>(payload.data() + 4),
                       text = loadLE<uint32_t>(payload.data() + 8);
        if (text > payload.size() - 12)
            return;
        std::vector<uint32_t> at;
        at.reserve(names);
        const size_t end = 12 + size_t(text);
        for (size_t i = 12; i < end;) {
            at.push_back(static_cast<uint32_t>(i));
            const void* zero = std::memchr(payload.data() + i, 0, end - i);
            if (!zero)
                return;
            i = static_cast<size_t>(static_cast<const unsigned char*>(zero) - payload.data()) + 1;
        }
        size_t i = end;
        auto varint = [&](uint32_t& v) {
            v = 0;
            for (int shift = 0; shift < 35 && i < payload.size(); shift += 7) {
                const unsigned char b = payload[i++];
                v |= static_cast<uint32_t>(b & 0x7F) << shift;
                if (!(b & 0x80))
                    return true;
            }
            return false;
        };
        std::vector<Function> read;
        read.reserve(std::min<size_t>(count, payload.size()));
        uint32_t start = 0;
        for (uint32_t n = 0; n < count; ++n) {
            uint32_t step = 0, bytes = 0, name = 0;
            if (!varint(step) || !varint(bytes) || !varint(name) || name >= at.size())
                return;
            start += step;
            read.push_back({start, bytes, at[name]});
        }
        functions = std::move(read);
    }
};

const Table& table()
{
    static const Table t; // read when first asked for
    return t;
}

} // namespace

bool gameFunctionsKnown(std::string_view game)
{
    const size_t at = game.find("1.10.163");
    return at != std::string_view::npos && (at == 0 || !std::isdigit(static_cast<unsigned char>(game[at - 1]))) &&
           (at + 8 == game.size() || !std::isdigit(static_cast<unsigned char>(game[at + 8])));
}

std::string_view gameFunctionAt(uint32_t offset, bool returnAddress)
{
    if (returnAddress && offset)
        --offset;
    const auto& t = table();
    auto it = std::upper_bound(t.functions.begin(), t.functions.end(), offset,
                               [](uint32_t at, const Table::Function& f) { return at < f.start; });
    if (it == t.functions.begin())
        return {};
    --it;
    if (offset - it->start >= it->size)
        return {};
    return reinterpret_cast<const char*>(t.payload.data() + it->name);
}

std::string gameFunctionsIn(std::string_view stack, size_t most)
{
    std::vector<std::string_view> named;
    bool first = true;
    while (!stack.empty() && named.size() < most) {
        const size_t arrow = stack.find(" <- ");
        const std::string_view place = stack.substr(0, arrow);
        stack = arrow == std::string_view::npos ? std::string_view{} : stack.substr(arrow + 4);
        const bool returns = !first;
        first = false;
        const size_t plus = place.find("+0x");
        if (plus == std::string_view::npos || !iequals(place.substr(0, plus), "Fallout4.exe"))
            continue;
        uint64_t offset = 0;
        for (size_t i = plus + 3; i < place.size() && std::isxdigit(static_cast<unsigned char>(place[i])); ++i) {
            const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(place[i])));
            offset = offset * 16 + static_cast<uint64_t>(c <= '9' ? c - '0' : c - 'a' + 10);
            if (offset > 0xFFFFFFFFull)
                break;
        }
        if (offset > 0xFFFFFFFFull)
            continue;
        const auto name = gameFunctionAt(static_cast<uint32_t>(offset), returns);
        if (!name.empty() && std::find(named.begin(), named.end(), name) == named.end())
            named.push_back(name);
    }
    std::string out;
    for (const auto& n : named)
        out += (out.empty() ? "" : " <- ") + std::string(n);
    return out;
}

} // namespace fo4mx::diagnostics
