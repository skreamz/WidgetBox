// The UTF-8 decoder shared by access_map.cpp (UTF-16 offsets) and access_text.cpp (code point
// offsets), so both count a malformed byte the same way. Internal; pure.
#pragma once

#include <cstddef>
#include <string_view>

namespace wb::native::detail {

// The length of the valid UTF-8 sequence at s[i], its UTF-16 units and its code point; {1, 1,
// U+FFFD} for a byte that does not start one.
struct CodePoint {
    std::size_t bytes;
    int units;
    char32_t value = 0xFFFD;
};
inline CodePoint codePointAt(std::string_view s, std::size_t i) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    std::size_t len = 0;
    if (b0 < 0x80) return {1, 1, b0};
    if (b0 >= 0xC2 && b0 <= 0xDF) len = 2;
    else if (b0 >= 0xE0 && b0 <= 0xEF) len = 3;
    else if (b0 >= 0xF0 && b0 <= 0xF4) len = 4;
    else return {1, 1};
    if (i + len > s.size()) return {1, 1};
    for (std::size_t k = 1; k < len; ++k)
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return {1, 1};
    // Overlong three- and four-byte forms, surrogates and code points past U+10FFFF.
    const auto b1 = static_cast<unsigned char>(s[i + 1]);
    if (b0 == 0xE0 && b1 < 0xA0) return {1, 1};
    if (b0 == 0xED && b1 >= 0xA0) return {1, 1};
    if (b0 == 0xF0 && b1 < 0x90) return {1, 1};
    if (b0 == 0xF4 && b1 >= 0x90) return {1, 1};
    char32_t v = b0 & (len == 2 ? 0x1Fu : len == 3 ? 0x0Fu : 0x07u);
    for (std::size_t k = 1; k < len; ++k) v = (v << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
    return {len, len == 4 ? 2 : 1, v};
}

}  // namespace wb::native::detail
