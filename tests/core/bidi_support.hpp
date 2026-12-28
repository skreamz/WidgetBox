#pragma once
// Text for tests of right-to-left layout, written as in UAX #9: a capital letter stands for a
// Hebrew one, so "car means CAR" is an English line with a Hebrew word, shown as "car means RAC".
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/font.hpp"

namespace wb::test {

// U+05D0 for 'A' to U+05E9 for 'Z'.
inline std::string bidiText(std::string_view s) {
    std::string out;
    for (const char c : s) {
        if (c >= 'A' && c <= 'Z') {
            const int cp = 0x5D0 + (c - 'A');
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// The character of bidiText that starts at `byte`, written the same way.
inline char bidiChar(std::string_view text, std::size_t byte) {
    const char32_t cp = detail::decodeUtf8(text, byte);
    if (cp >= 0x5D0 && cp <= 0x5E9) return static_cast<char>('A' + (cp - 0x5D0));
    return cp < 0x80 ? static_cast<char>(cp) : '?';
}

// The clusters of one line as shown, from left to right, by the boxes its stops give them.
inline std::string shownOrder(std::string_view text, const std::vector<CaretStop>& stops) {
    std::vector<std::size_t> at;
    for (std::size_t i = 0; i + 1 < stops.size(); ++i) at.push_back(i);
    // By both edges, so that a mark without width comes before what starts at the same place.
    std::ranges::stable_sort(at, {}, [&](std::size_t i) {
        return std::minmax({stops[i].x, stops[i + 1].before});
    });
    std::string out;
    for (const std::size_t i : at) out.push_back(bidiChar(text, stops[i].byte));
    return out;
}

// The quads of each line of a run, from left to right (spaces have none).
inline std::vector<std::string> shownLines(std::string_view text, const GlyphRun& run) {
    std::vector<std::string> out;
    const float pitch = run.size.h / static_cast<float>(std::max(run.lineCount, 1));
    for (int l = 0; l < run.lineCount; ++l) {
        std::vector<std::size_t> at;
        for (std::size_t i = 0; i < run.dst.size(); ++i)
            if (static_cast<int>((run.dst[i].y + run.dst[i].h / 2) / pitch) == l) at.push_back(i);
        std::ranges::stable_sort(at, {}, [&](std::size_t i) { return run.dst[i].x; });
        std::string line;
        for (const std::size_t i : at) line.push_back(bidiChar(text, run.clusters[i]));
        out.push_back(line);
    }
    return out;
}

// What CaretStop promises of the stops of one line: ascending bytes over the whole text, boxes that
// tile [0, width) without a hole or an overlap, on the side `rtl` says, and `before` apart from `x`
// only where the level changes. Returns the width.
inline float checkStops(std::string_view text, const std::vector<CaretStop>& s, const TextOptions& o = {}) {
    REQUIRE(!s.empty());
    CHECK(s.front().byte == 0);
    CHECK(s.back().byte == text.size());
    CHECK(s.front().before == s.front().x);
    CHECK(s.back().before == s.back().x);
    std::vector<std::uint8_t> level(text.size() + 1, 0);
    const detail::BidiParagraph p = detail::readingOrder(text, o.direction, o.singleRun);
    const std::vector<detail::BidiRun> line =
        detail::visualRuns(p, text, 0, static_cast<std::uint32_t>(text.size()));
    for (const detail::BidiRun& r : line) std::fill(level.begin() + r.begin, level.begin() + r.end, r.level);
    struct Box {
        float lo, hi;
    };
    std::vector<Box> boxes;
    for (std::size_t i = 0; i + 1 < s.size(); ++i) {
        CAPTURE(i);
        CHECK(s[i].byte < s[i + 1].byte);
        CHECK(s[i].rtl == ((level[s[i].byte] & 1) != 0));
        if (i > 0) {
            // The stop before, not the byte before: a joiner that ends a cluster can have another level.
            if (level[s[i].byte] == level[s[i - 1].byte]) CHECK(s[i].before == s[i].x);
            else if (s[i].rtl != s[i - 1].rtl && s[i].before != s[i - 1].x && s[i + 1].before != s[i].x)
                CHECK(s[i].before != s[i].x);  // neither side is an invisible mark
        }
        const float a = s[i].x, b = s[i + 1].before;
        if (s[i].rtl) CHECK(b <= a);
        else CHECK(a <= b);
        boxes.push_back({std::min(a, b), std::max(a, b)});
    }
    if (s.size() > 1) CHECK(s.back().rtl == s[s.size() - 2].rtl);
    std::ranges::sort(boxes, [](const Box& a, const Box& b) { return a.lo != b.lo ? a.lo < b.lo : a.hi < b.hi; });
    float x = 0;
    for (const Box& b : boxes) {
        CHECK(std::fabs(b.lo - x) < 1e-3f);
        x = b.hi;
    }
    return x;
}

}  // namespace wb::test
