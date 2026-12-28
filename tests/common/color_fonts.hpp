#pragma once
// The colour fonts of tests/fonts and changes to their bytes.
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wb::test {

inline constexpr std::string_view kHand = "\xE2\x9C\x8D";    // U+270D, in every colour font
inline constexpr std::string_view kSquare = "\xE2\x9C\x8C";  // U+270C, in hand-cbdt.ttf
inline constexpr std::string_view kChecks = "\xE2\x9C\x8A";  // U+270A, in hand-cbdt.ttf

// The hand's glyph in all of them.
inline constexpr std::uint32_t kHandGlyph = 7;

inline constexpr const char* kColr1 = "noto_handwriting-glyf_colr_1.ttf";
inline constexpr const char* kColr0 = "hand-colr0.ttf";
inline constexpr const char* kSbix = "noto_handwriting-sbix.ttf";
inline constexpr const char* kCbdt = "hand-cbdt.ttf";

inline std::vector<std::byte> colorFont(const char* name) {
    std::ifstream in(std::string(WB_TEST_FONTS_DIR) + "/" + name, std::ios::binary);
    std::vector<std::byte> out;
    std::istreambuf_iterator<char> it(in), end;
    for (; it != end; ++it) out.push_back(static_cast<std::byte>(*it));
    return out;
}

inline std::uint32_t be(std::span<const std::byte> d, std::size_t at, int n) {
    std::uint32_t v = 0;
    for (int i = 0; i < n; ++i) v = v << 8 | std::to_integer<std::uint32_t>(d[at + static_cast<std::size_t>(i)]);
    return v;
}
inline void putBe(std::span<std::byte> d, std::size_t at, int n, std::uint32_t v) {
    for (int i = n - 1; i >= 0; --i, v >>= 8) d[at + static_cast<std::size_t>(i)] = static_cast<std::byte>(v & 0xFF);
}

// A table of an sfnt file: its record in the directory, and its data.
struct FontTable {
    std::size_t record = 0, begin = 0, size = 0;
};
inline std::optional<FontTable> fontTable(std::span<const std::byte> font, std::string_view tag) {
    for (std::size_t i = 0; i < be(font, 4, 2); ++i) {
        const std::size_t at = 12 + i * 16;
        bool same = true;
        for (std::size_t k = 0; k < 4; ++k) same = same && std::to_integer<char>(font[at + k]) == tag[k];
        if (same) return FontTable{at, be(font, at + 8, 4), be(font, at + 12, 4)};
    }
    return std::nullopt;
}

// `font` with its table `t` cut to the first `size` bytes. They are the end of the new font's memory, so
// that a sanitizer sees a read past them.
inline std::vector<std::byte> cutTable(std::span<const std::byte> font, const FontTable& t, std::size_t size) {
    std::vector<std::byte> out;
    const std::size_t begin = (font.size() + 3) / 4 * 4;
    out.reserve(begin + size);
    out.assign(font.begin(), font.end());
    out.resize(begin);
    const std::span<const std::byte> kept = font.subspan(t.begin, size);
    out.insert(out.end(), kept.begin(), kept.end());
    putBe(out, t.record + 8, 4, static_cast<std::uint32_t>(begin));
    putBe(out, t.record + 12, 4, static_cast<std::uint32_t>(size));
    return out;
}

// The hand's PNG in the sbix font: the bytes of the glyph's data after its two offsets and its type.
inline std::span<std::byte> handPng(std::span<std::byte> sbixFont) {
    const std::size_t table = fontTable(sbixFont, "sbix")->begin;
    const std::size_t strike = table + be(sbixFont, table + 8, 4);
    const std::size_t a = be(sbixFont, strike + 4 + kHandGlyph * 4, 4);
    const std::size_t b = be(sbixFont, strike + 4 + (kHandGlyph + 1) * 4, 4);
    return sbixFont.subspan(strike + a + 8, b - a - 8);
}

}  // namespace wb::test
