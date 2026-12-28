// Word classes and the chunks of a long line (see text_segment.hpp).
#include "text_segment.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "unicode_walk.hpp"
#include "widgetbox/detail/unicode_text.hpp"

namespace wb::detail {

int charClass(char32_t cp) {
    if (cp == U' ' || cp == U'\t' || cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
        cp == 0x202F || cp == 0x205F || cp == 0x3000)
        return 0;
    if (cp < 0x80) {
        const bool alnum = (cp >= U'0' && cp <= U'9') || (cp >= U'a' && cp <= U'z') || (cp >= U'A' && cp <= U'Z');
        return alnum || cp == U'_' ? 1 : 2;
    }
    if ((cp >= 0xA1 && cp <= 0xBF && cp != 0xAA && cp != 0xB5 && cp != 0xBA) || cp == 0xD7 || cp == 0xF7 ||
        (cp >= 0x2010 && cp <= 0x205E) || (cp >= 0x3001 && cp <= 0x303F) || (cp >= 0xFF01 && cp <= 0xFF0F))
        return 2;
    return 1;
}

std::size_t chunkEnd(std::string_view s, std::size_t pos, std::size_t maxBytes, bool* splits) {
    constexpr std::size_t kWindow = 256;
    if (splits) *splits = false;
    if (s[pos] == '\t') return pos + 1;
    const std::size_t limit = std::min(s.size(), pos + maxBytes);
    // No further than the limit: the rest of the line can be long, and a line has many chunks.
    const std::size_t tab = s.substr(pos, limit - pos).find('\t');
    const std::size_t end = tab == std::string_view::npos ? limit : pos + tab;
    if (end != limit || limit == s.size() || s[limit] == '\t') return end;
    // Every byte read below lies in [pos, limit + 4): the code point at limit takes up to three
    // after it. So a chunk's end depends only on s[pos, pos + maxBytes + 4), as TextEdit's chunk
    // reuse assumes.
    const std::string_view seen = s.substr(0, limit + 4);
    const std::size_t low = limit - std::min(kWindow, limit - pos - 1);
    const auto ascii = [&](std::size_t i) { return static_cast<unsigned char>(s[i]) < 0x80; };
    // Between two ASCII characters (the document holds no CR) there is always a boundary.
    const auto plain = [&](std::size_t i) { return ascii(i) && ascii(i - 1); };
    // Where characters start in (low, limit], found in one walk when first asked for.
    std::array<bool, kWindow + 1> starts{};
    bool walked = false;
    const auto starter = [&](std::size_t i) {
        if (plain(i)) return true;
        if (isContinuation(s[i])) return false;
        // Most characters need no walk: letters and ideographs.
        if (const int b = boundaryByNeighbours(seen.substr(pos), i - pos); b >= 0) return b == 1;
        if (!walked) {
            walked = true;
            std::size_t at = low;
            while (at > pos && !plain(at)) --at;
            for (at = nextGrapheme(seen, at); at <= limit; at = nextGrapheme(seen, at))
                if (at > low) starts[at - low] = true;
        }
        return starts[i - low];
    };
    // After the last space in the final window (spaces end a row when wrapping).
    for (std::size_t i = limit; i > low; --i)
        if (s[i - 1] == ' ' && starter(i)) return i;
    // Before a character chosen by the bytes around it rather than by its distance from pos: the
    // last one in the window whose three bytes up to its first hash to a multiple of kCutEvery. An
    // insertion or deletion so moves the cuts after it with the text (as spaces do), and the
    // chunks after an edit keep their bytes (and their measurements) even in a line without
    // spaces (base64, minified code, CJK).
    constexpr std::uint32_t kCutEvery = 32;
    auto cutHere = [&](std::size_t i) {
        std::uint32_t h = static_cast<unsigned char>(s[i - 2]) * 0x9E3779B1u;
        h ^= static_cast<unsigned char>(s[i - 1]) * 0x85EBCA77u;
        h ^= static_cast<unsigned char>(s[i]) * 0xC2B2AE3Du;
        h ^= h >> 15;
        return h % kCutEvery == 0;
    };
    for (std::size_t i = limit; i > low; --i)
        if (cutHere(i) && starter(i)) return i;
    // Else before the last ASCII character, else before the last one of any kind.
    for (std::size_t i = limit; i > low; --i)
        if (ascii(i) && starter(i)) return i;
    for (std::size_t i = limit; i > low; --i)
        if (starter(i)) return i;
    if (splits) *splits = true;
    std::size_t cut = limit;
    while (cut > pos + 1 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return cut;
}

}  // namespace wb::detail
