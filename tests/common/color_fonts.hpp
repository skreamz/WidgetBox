#pragma once
// The colour fonts of tests/fonts and changes to their bytes.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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

// The made emoji font: a picture for each of its characters, the digits too, and for four sequences.
inline constexpr const char* kEmoji = "emoji-sbix.ttf";
enum EmojiGlyph : std::uint32_t {
    kEHash = 2, kEStar, kEOne, kEJoiner, kEKey, kEHeart, kEFlagF, kEFlagI, kETone, kEWave, kEMan, kEWoman, kEFire, kEGrin,
    kEOneKey, kEFlag, kEWaveTone, kECouple
};
// A font without colour that has some of the same characters and the letters A and B.
inline constexpr const char* kPlainEmoji = "emoji-plain.ttf";
enum PlainGlyph : std::uint32_t { kPHash = 2, kPStar, kPOne, kPA, kPB, kPHand, kPHeart, kPMan, kPGrin };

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

// The fonts `files` in one collection.
inline std::vector<std::byte> collection(const std::vector<std::vector<std::byte>>& files) {
    std::vector<std::byte> out(12 + files.size() * 4);
    putBe(out, 0, 4, 0x74746366);  // 'ttcf'
    putBe(out, 4, 4, 0x00010000);
    putBe(out, 8, 4, static_cast<std::uint32_t>(files.size()));
    for (std::size_t i = 0; i < files.size(); ++i) {
        out.resize((out.size() + 3) / 4 * 4);
        const std::size_t base = out.size();
        putBe(out, 12 + i * 4, 4, static_cast<std::uint32_t>(base));
        out.insert(out.end(), files[i].begin(), files[i].end());
        for (std::size_t t = 0; t < be(files[i], 4, 2); ++t) {
            const std::size_t at = 12 + t * 16 + 8;
            putBe(out, base + at, 4, static_cast<std::uint32_t>(base + be(files[i], at, 4)));
        }
    }
    return out;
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

// `font` with `data` as its table `tag`, which it has. The new table is at the end.
inline std::vector<std::byte> setTable(std::vector<std::byte> font, std::string_view tag,
                                       std::span<const std::byte> data) {
    const std::size_t record = fontTable(font, tag)->record;
    font.resize((font.size() + 3) / 4 * 4);
    putBe(font, record + 8, 4, static_cast<std::uint32_t>(font.size()));
    putBe(font, record + 12, 4, static_cast<std::uint32_t>(data.size()));
    font.insert(font.end(), data.begin(), data.end());
    return font;
}

// The hand's PNG in the sbix font: the bytes of the glyph's data after its two offsets and its type.
inline std::span<std::byte> handPng(std::span<std::byte> sbixFont) {
    const std::size_t table = fontTable(sbixFont, "sbix")->begin;
    const std::size_t strike = table + be(sbixFont, table + 8, 4);
    const std::size_t a = be(sbixFont, strike + 4 + kHandGlyph * 4, 4);
    const std::size_t b = be(sbixFont, strike + 4 + (kHandGlyph + 1) * 4, 4);
    return sbixFont.subspan(strike + a + 8, b - a - 8);
}

// The hand of COLR version 0 with all of its layers in the text's colour, which is drawn mid grey.
inline std::vector<std::byte> greyHand() {
    auto font = colorFont(kColr0);
    const std::size_t colr = fontTable(font, "COLR")->begin;
    const std::size_t layers = colr + be(font, colr + 8, 4);
    for (std::size_t i = 0; i < be(font, colr + 12, 2); ++i) putBe(font, layers + i * 4 + 2, 2, 0xFFFF);
    return font;
}

// The last glyph of the font of COLR version 0. Nothing in the font uses it.
inline constexpr std::uint32_t kSpareGlyph = 22;

// `font`, which has that glyph, with one contour of `points` (1024 to the em) as its outline.
inline std::vector<std::byte> withOutline(std::vector<std::byte> font, std::span<const std::array<int, 2>> points) {
    const FontTable glyf = *fontTable(font, "glyf"), loca = *fontTable(font, "loca");
    const FontTable head = *fontTable(font, "head"), hmtx = *fontTable(font, "hmtx"), hhea = *fontTable(font, "hhea");
    std::vector<std::byte> data(font.begin() + static_cast<std::ptrdiff_t>(glyf.begin),
                                font.begin() + static_cast<std::ptrdiff_t>(glyf.begin + glyf.size));
    data.resize((data.size() + 3) / 4 * 4);
    // The offsets become 32-bit ones, as the new glyph is large.
    std::vector<std::byte> offsets((kSpareGlyph + 2) * 4);
    for (std::size_t g = 0; g < kSpareGlyph; ++g)
        putBe(offsets, g * 4, 4, be(font, loca.begin + g * 2, 2) * 2);
    putBe(offsets, kSpareGlyph * 4, 4, static_cast<std::uint32_t>(data.size()));
    const auto add = [&](int n, int v) {
        data.resize(data.size() + static_cast<std::size_t>(n));
        putBe(data, data.size() - static_cast<std::size_t>(n), n, static_cast<std::uint32_t>(v));
    };
    std::array<int, 2> low = points[0], high = points[0];
    for (const auto& p : points)
        for (std::size_t i = 0; i < 2; ++i) {
            low[i] = std::min(low[i], p[i]);
            high[i] = std::max(high[i], p[i]);
        }
    add(2, 1);
    for (const int v : {low[0], low[1], high[0], high[1], static_cast<int>(points.size()) - 1, 0}) add(2, v);
    for (std::size_t i = 0; i < points.size(); ++i) add(1, 1);
    for (std::size_t axis = 0; axis < 2; ++axis)
        for (int at = 0; const auto& p : points) add(2, p[axis] - std::exchange(at, p[axis]));
    data.resize((data.size() + 3) / 4 * 4);
    putBe(offsets, (kSpareGlyph + 1) * 4, 4, static_cast<std::uint32_t>(data.size()));
    putBe(font, head.begin + 50, 2, 1);
    // Its left side bearing, which would move it.
    const std::size_t wide = be(font, hhea.begin + 34, 2);
    putBe(font, hmtx.begin + wide * 4 + (kSpareGlyph - wide) * 2, 2, static_cast<std::uint32_t>(low[0]));
    return setTable(setTable(std::move(font), "glyf", data), "loca", offsets);
}

// The font of COLR version 0 whose first `glyphs` glyph ids share `count` layers, each of the outline of glyph
// `layer` and clear (in version 0 without `clear`, in the text's colour); as version 1, a paint graph of
// `count` layers, which are two paints each. The hand keeps its own version 0 layers with `hand`, in opaque
// colours.
inline std::vector<std::byte> clearLayers(int version, std::size_t glyphs, std::size_t count, std::uint32_t layer,
                                          bool hand = false, bool clear = true) {
    auto font = colorFont(kColr0);
    const FontTable old = *fontTable(font, "COLR"), cpal = *fontTable(font, "CPAL");
    std::vector<std::byte> t(version == 0 ? 14 : 34);
    const auto add = [&](int n, std::size_t v) {
        t.resize(t.size() + static_cast<std::size_t>(n));
        putBe(t, t.size() - static_cast<std::size_t>(n), n, static_cast<std::uint32_t>(v));
    };
    if (version == 0) {
        const std::size_t own = hand ? be(font, old.begin + 12, 2) : 0;
        const std::size_t layers = old.begin + be(font, old.begin + 8, 4);
        putBe(t, 2, 2, static_cast<std::uint32_t>(glyphs));
        putBe(t, 4, 4, 14);
        putBe(t, 8, 4, static_cast<std::uint32_t>(14 + glyphs * 6));
        putBe(t, 12, 2, static_cast<std::uint32_t>(count + own));
        for (std::size_t g = 0; g < glyphs; ++g) {
            const bool mine = hand && g == kHandGlyph;
            add(2, g);
            add(2, mine ? count : 0);
            add(2, mine ? own : count);
        }
        // One palette entry more, the last, is the clear one.
        const std::size_t colors = be(font, cpal.begin + 6, 2);
        for (std::size_t i = 0; i < count; ++i) {
            add(2, layer);
            add(2, clear ? colors : 0xFFFF);
        }
        for (std::size_t i = 0; i < own * 2; ++i) add(2, be(font, layers + i * 2, 2));
        std::vector<std::byte> c(14);
        putBe(c, 2, 2, static_cast<std::uint32_t>(colors + 1));
        putBe(c, 4, 2, 1);
        putBe(c, 6, 2, static_cast<std::uint32_t>(colors + 1));
        putBe(c, 8, 4, 14);
        const std::size_t from = cpal.begin + be(font, cpal.begin + 8, 4);
        for (std::size_t i = 0; i < colors * 4; ++i) c.push_back(font[from + i]);
        c.resize(c.size() + 4);
        font = setTable(std::move(font), "CPAL", c);
    } else {
        // Every base glyph has the root, whose layers are the inner layers, each of 100 times the one paint.
        const std::size_t inner = count / 100, list = 34 + 4 + glyphs * 6 + 6, paint = 4 + (100 + inner) * 4;
        putBe(t, 0, 2, 1);
        putBe(t, 14, 4, 34);
        putBe(t, 18, 4, static_cast<std::uint32_t>(list));
        add(4, glyphs);
        for (std::size_t g = 0; g < glyphs; ++g) {
            add(2, g);
            add(4, 4 + glyphs * 6);
        }
        const auto layers = [&](std::size_t n, std::size_t first) {
            add(1, 1);
            add(1, n);
            add(4, first);
        };
        layers(inner, 100);
        add(4, 100 + inner);
        for (std::size_t i = 0; i < 100; ++i) add(4, paint);
        for (std::size_t i = 0; i < inner; ++i) add(4, paint + 11);
        add(1, 10);  // the outline, filled with
        add(3, 6);
        add(2, layer);
        add(1, 2);  // the text's colour at no opacity
        add(2, 0xFFFF);
        add(2, 0);
        layers(100, 0);
    }
    return setTable(std::move(font), "COLR", t);
}

// The CBDT font whose first strike has `more` index subtables before its own, all without glyphs.
inline std::vector<std::byte> manySubtables(std::size_t more) {
    auto font = colorFont(kCbdt);
    const FontTable old = *fontTable(font, "CBLC");
    const auto from = font.begin() + static_cast<std::ptrdiff_t>(old.begin);
    const std::vector<std::byte> t(from, from + static_cast<std::ptrdiff_t>(old.size));
    // The old table, the longer list, and the old table once more: a list's offsets only go forward.
    const std::size_t list = be(t, 8, 4), n = be(t, 16, 4), begin = (t.size() + 3) / 4 * 4;
    const std::size_t copy = begin + (more + n) * 8;
    std::vector<std::byte> out = t;
    out.resize(copy);
    out.insert(out.end(), t.begin(), t.end());
    for (std::size_t i = 0; i < more + n; ++i) {
        const std::size_t source = list + (i < more ? 0 : i - more) * 8;
        putBe(out, begin + i * 8, 4, i < more ? 0xFFFFFFFF : be(t, source, 4));
        putBe(out, begin + i * 8 + 4, 4, static_cast<std::uint32_t>(copy + list + be(t, source + 4, 4) - begin));
    }
    putBe(out, 8, 4, static_cast<std::uint32_t>(begin));
    putBe(out, 12, 4, static_cast<std::uint32_t>((more + n) * 8));
    putBe(out, 16, 4, static_cast<std::uint32_t>(more + n));
    return setTable(std::move(font), "CBLC", out);
}

// A PNG of w x h black pixels of 1 bit, which are clear when `clear`. Apple's kind has no zlib header.
inline std::vector<std::byte> flatPng(std::uint32_t w, std::uint32_t h, bool clear, bool apple = false) {
    std::vector<std::byte> out(8 + 25 + (clear ? 14 : 0));
    putBe(out, 0, 4, 0x89504E47);
    putBe(out, 4, 4, 0x0D0A1A0A);
    putBe(out, 8, 4, 13);
    putBe(out, 12, 4, 0x49484452);  // IHDR
    putBe(out, 16, 4, w);
    putBe(out, 20, 4, h);
    putBe(out, 24, 1, 1);
    if (clear) {
        putBe(out, 33, 4, 2);
        putBe(out, 37, 4, 0x74524E53);  // tRNS: grey 0 is clear
    }
    // Stored blocks of zlib: each row is its filter byte and its bits. Nobody checks the sums.
    std::vector<std::byte> raw(std::size_t{h} * (1 + (std::size_t{w} + 7) / 8));
    std::vector<std::byte> z(apple ? 0 : 2);
    if (!apple) putBe(z, 0, 2, 0x7801);
    for (std::size_t at = 0; at < raw.size();) {
        const std::size_t n = raw.size() - at < 65535 ? raw.size() - at : 65535;
        const std::size_t head = z.size();
        z.resize(head + 5 + n);
        z[head] = static_cast<std::byte>(at + n == raw.size() ? 1 : 0);
        z[head + 1] = static_cast<std::byte>(n & 0xFF);
        z[head + 2] = static_cast<std::byte>(n >> 8);
        z[head + 3] = ~z[head + 1];
        z[head + 4] = ~z[head + 2];
        at += n;
    }
    z.resize(z.size() + 4);
    const std::size_t at = out.size();
    out.resize(at + 8);
    putBe(out, at, 4, static_cast<std::uint32_t>(z.size()));
    putBe(out, at + 4, 4, 0x49444154);  // IDAT
    out.insert(out.end(), z.begin(), z.end());
    const std::size_t end = out.size();
    out.resize(end + 4 + 12);
    putBe(out, end + 8, 4, 0x49454E44);  // IEND
    return out;
}

inline std::vector<std::byte> clearPng(std::uint32_t w, std::uint32_t h) { return flatPng(w, h, true); }

struct Strike {
    std::uint32_t ppem = 0;
    std::span<const std::byte> png;
};
// The sbix font with `strikes` in place of its own, each with its PNG as `glyph`, or as every glyph. One
// PNG is stored once for the strikes in turn that have it.
inline std::vector<std::byte> sbixFont(const std::vector<Strike>& strikes,
                                       std::optional<std::uint32_t> glyph = std::nullopt) {
    auto font = colorFont(kSbix);
    const FontTable maxp = *fontTable(font, "maxp"), old = *fontTable(font, "sbix");
    const std::size_t glyphs = be(font, maxp.begin + 4, 2);
    std::vector<std::byte> t(8 + strikes.size() * 4);
    putBe(t, 0, 2, 1);
    putBe(t, 2, 2, 1);
    putBe(t, 4, 4, static_cast<std::uint32_t>(strikes.size()));
    // A strike has one offset per glyph and one more. Only the asked glyph's data is not empty; for every
    // glyph, all but one are links to it.
    const std::uint32_t own = glyph.value_or(kHandGlyph);
    std::vector<std::size_t> at;
    for (std::size_t i = 0; i < strikes.size(); ++i) {
        at.push_back(t.size());
        putBe(t, 8 + i * 4, 4, static_cast<std::uint32_t>(t.size()));
        t.resize(t.size() + 4 + (glyphs + 1) * 4);
        putBe(t, at[i], 2, strikes[i].ppem);
        putBe(t, at[i] + 2, 2, 72);
    }
    for (std::size_t i = 0; i < strikes.size();) {
        std::size_t next = i + 1;
        while (next < strikes.size() && strikes[next].png.data() == strikes[i].png.data()) ++next;
        std::vector<std::size_t> starts;
        for (std::size_t g = 0; g < glyphs; ++g) {
            starts.push_back(t.size());
            if (g == own) {
                t.resize(t.size() + 8);
                putBe(t, t.size() - 4, 4, 0x706E6720);  // 'png '
                t.insert(t.end(), strikes[i].png.begin(), strikes[i].png.end());
            } else if (!glyph) {
                t.resize(t.size() + 10);
                putBe(t, t.size() - 6, 4, 0x64757065);  // 'dupe'
                putBe(t, t.size() - 2, 2, own);
            }
        }
        starts.push_back(t.size());
        for (; i < next; ++i)
            for (std::size_t g = 0; g <= glyphs; ++g)
                putBe(t, at[i] + 4 + g * 4, 4, static_cast<std::uint32_t>(starts[g] - at[i]));
    }
    font.resize((font.size() + 3) / 4 * 4);
    putBe(font, old.record + 8, 4, static_cast<std::uint32_t>(font.size()));
    putBe(font, old.record + 12, 4, static_cast<std::uint32_t>(t.size()));
    font.insert(font.end(), t.begin(), t.end());
    return font;
}

}  // namespace wb::test
