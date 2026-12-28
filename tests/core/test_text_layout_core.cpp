#include <doctest/doctest.h>

#include <widgetbox/detail/text_layout.hpp>
#include <widgetbox/font.hpp>

#include <cmath>
#include <limits>
#include <string_view>
#include <vector>

namespace {
std::vector<wb::detail::Cluster> cl(std::string_view s) {
    std::vector<wb::detail::Cluster> out;
    for (std::size_t i = 0; i < s.size(); ++i)
        out.push_back({static_cast<std::uint32_t>(i), 1.0f, s[i] == ' '});
    wb::detail::markBreaks(out, s, 0, nullptr);
    return out;
}
} // namespace

TEST_CASE("breakLines wraps after spaces and hangs trailing spaces") {
    auto c = cl("aaa bbb ccc");
    auto l = wb::detail::breakLines(c, 7, true);
    REQUIRE(l.size() == 2);
    CHECK(l[0].first == 0); CHECK(l[0].last == 8); CHECK(l[0].width == 7);
    CHECK(l[1].first == 8); CHECK(l[1].last == 11); CHECK(l[1].width == 3);
    CHECK(wb::detail::breakLines(c, 5, true).size() == 3);
}
TEST_CASE("breakLines splits an over-long word at cluster boundaries") {
    auto l = wb::detail::breakLines(cl("aaaaaaaaaa"), 4, true);
    REQUIRE(l.size() == 3); CHECK(l[2].last - l[2].first == 2);
    CHECK(wb::detail::breakLines(cl("abc"), 0.5f, true).size() == 3);  // progress guaranteed
}
TEST_CASE("breakLines with non-positive width gives one word per line, never breaking a word") {
    auto l = wb::detail::breakLines(cl("aa bbbb  c"), 0, true);
    REQUIRE(l.size() == 3);
    CHECK(l[0].first == 0); CHECK(l[0].last == 3); CHECK(l[0].width == 2);
    CHECK(l[1].first == 3); CHECK(l[1].last == 9); CHECK(l[1].width == 4);  // the widest word
    CHECK(l[2].first == 9); CHECK(l[2].last == 10); CHECK(l[2].width == 1);
    CHECK(wb::detail::breakLines(cl("abc"), -1, true).size() == 1);
    // Leading spaces stay with the first word; spaces alone are one line.
    auto lead = wb::detail::breakLines(cl("  ab cd"), 0, true);
    REQUIRE(lead.size() == 2);
    CHECK(lead[0].last == 5); CHECK(lead[0].width == 4);
    CHECK(wb::detail::breakLines(cl("   "), 0, true).size() == 1);
}
TEST_CASE("breakLines without wrap, NaN or infinite width, or no clusters gives one line") {
    CHECK(wb::detail::breakLines(cl("aaa bbb"), 2, false).size() == 1);
    CHECK(wb::detail::breakLines(cl("aaa bbb"), std::nanf(""), true).size() == 1);
    CHECK(wb::detail::breakLines(cl("aaa bbb"), HUGE_VALF, true).size() == 1);
    auto e = wb::detail::breakLines({}, 10, true);
    REQUIRE(e.size() == 1); CHECK(e[0].width == 0);
}
TEST_CASE("elideKeep trims trailing spaces before the ellipsis") {
    auto c = cl("Hello world");
    CHECK(wb::detail::elideKeep(c, 6, 1) == 5);
    CHECK(wb::detail::elideKeep(c, 7, 1) == 5);
    CHECK(wb::detail::elideKeep(c, 0.5f, 1) == 0);
}
TEST_CASE("decodeUtf8 replaces invalid bytes one at a time") {
    std::size_t i = 0;
    CHECK(wb::detail::decodeUtf8("\xC3\xA9", i) == U'\u00E9'); CHECK(i == 2);
    for (std::string_view bad : {"\xFF", "\xE2\x82", "\xC0\xAF", "\xED\xA0\x80"}) {
        i = 0; CHECK(wb::detail::decodeUtf8(bad, i) == U'\uFFFD'); CHECK(i == 1);
    }
    i = 0;
    CHECK(wb::detail::decodeUtf8("\xF0\x9F\x98\x80", i) == U'\U0001F600'); CHECK(i == 4);
}
TEST_CASE("splitParagraphs splits at newlines and drops CR before LF") {
    auto p = wb::detail::splitParagraphs("a\r\nb\n");
    REQUIRE(p.size() == 3);
    CHECK((p[0].begin == 0 && p[0].end == 1)); CHECK((p[1].begin == 3 && p[1].end == 4));
    CHECK((p[2].begin == 5 && p[2].end == 5));
    CHECK(wb::detail::splitParagraphs("").size() == 1);
}

TEST_CASE("elideKeep treats NaN and infinite width as unbounded, and handles oversize ellipsis") {
    auto c = cl("Hello world ");
    CHECK(wb::detail::elideKeep(c, std::nanf(""), 1) == 11);
    CHECK(wb::detail::elideKeep(c, HUGE_VALF, 1) == 11);
    CHECK(wb::detail::elideKeep(c, 3, 5) == 0);
    CHECK(wb::detail::elideKeep(cl("  abc"), 4, 1) == 3);
}
TEST_CASE("breakLines with -inf width gives one word per line") {
    CHECK(wb::detail::breakLines(cl("abc"), -HUGE_VALF, true).size() == 1);
    CHECK(wb::detail::breakLines(cl("ab c"), -HUGE_VALF, true).size() == 2);
}
TEST_CASE("decodeUtf8 at or past the end yields U+FFFD and advances by 1") {
    std::size_t i = 0;
    CHECK(wb::detail::decodeUtf8("", i) == U'\uFFFD'); CHECK(i == 1);
    i = 5;
    CHECK(wb::detail::decodeUtf8("ab", i) == U'\uFFFD'); CHECK(i == 6);
}
TEST_CASE("decodeUtf8 hostile sequences") {
    for (std::string_view bad : {"\xF0\x9F\x98", "\xE2\x28\xA1", "\xE0\x80\x80", "\xF4\x90\x80\x80",
                                 "\x80", "\xC2", "\xE2", "\xF0"}) {
        std::size_t i = 0;
        CHECK(wb::detail::decodeUtf8(bad, i) == U'\uFFFD'); CHECK(i == 1);
    }
    std::size_t i = 2;
    CHECK(wb::detail::decodeUtf8("ab\xC3\xA9z", i) == U'\u00E9'); CHECK(i == 4);
    CHECK(wb::detail::decodeUtf8("ab\xC3\xA9z", i) == U'z'); CHECK(i == 5);
}
TEST_CASE("splitParagraphs hostile input") {
    auto p = wb::detail::splitParagraphs("\n\n");
    REQUIRE(p.size() == 3);
    for (auto& r : p) CHECK(r.begin == r.end);
    auto q = wb::detail::splitParagraphs("a\r");
    REQUIRE(q.size() == 1);
    CHECK((q[0].begin == 0 && q[0].end == 2));
}
TEST_CASE("breakLines edge clusters and tiling") {
    std::vector<wb::detail::Cluster> z{{0, 1, false}, {1, 0, false}, {2, 1, false}};
    auto lz = wb::detail::breakLines(z, 1, true);
    REQUIRE(lz.size() == 2);
    CHECK((lz[0].first == 0 && lz[0].last == 2 && lz[0].width == 1));
    CHECK((lz[1].first == 2 && lz[1].last == 3 && lz[1].width == 1));
    auto sp = wb::detail::breakLines(cl("     "), 2, true);
    for (auto& l : sp) CHECK(l.width == 0);
    auto lead = wb::detail::breakLines(cl("  abc"), 2, true);
    REQUIRE(lead.size() == 3);
    CHECK((lead[0].first == 0 && lead[0].last == 2 && lead[0].width == 0));
    CHECK((lead[1].first == 2 && lead[1].last == 4 && lead[1].width == 2));
    CHECK((lead[2].first == 4 && lead[2].last == 5 && lead[2].width == 1));
    for (auto text : {"  abc def  ", "     ", "aaaaaaaaaaaa", "a b c d e f", ""}) {
        auto c = cl(text);
        for (float w : {-1.0f, 0.0f, 0.5f, 1.0f, 2.0f, 3.5f, 5.0f, 100.0f}) {
            for (auto cs : {std::span<const wb::detail::Cluster>(c), std::span<const wb::detail::Cluster>(z)}) {
                auto ls = wb::detail::breakLines(cs, w, true);
                REQUIRE(!ls.empty());
                CHECK(ls.front().first == 0); CHECK(ls.back().last == cs.size());
                for (std::size_t k = 0; k < ls.size(); ++k) {
                    if (!cs.empty()) CHECK(ls[k].last > ls[k].first);
                    if (k) CHECK(ls[k].first == ls[k - 1].last);
                }
            }
        }
    }
}

TEST_CASE("MonoTestFont metrics, newlines, wrap and elide") {
    wb::MonoTestFont f;  // size 10: cell 6 wide, line 12
    auto m = f.metrics("", 10, 1);
    CHECK(m.ascent == doctest::Approx(8)); CHECK(m.descent == doctest::Approx(2)); CHECK(m.lineHeight == doctest::Approx(12));
    auto nl = f.shape("ab\ncde", "", 10, 1, {});
    CHECK(nl.lineCount == 2); CHECK(nl.size.w == doctest::Approx(18)); CHECK(nl.size.h == doctest::Approx(24));
    CHECK(nl.dst.back().y == doctest::Approx(12)); CHECK(nl.clusters == std::vector<std::uint32_t>{0, 1, 3, 4, 5});
    auto w = f.measure("aaa bbb ccc", "", 10, 1, {.maxWidth = 45, .wrap = true});
    CHECK(w.w == doctest::Approx(42)); CHECK(w.h == doctest::Approx(24));
    auto e = f.shape("Hello world", "", 10, 1, {.maxWidth = 31, .elide = true});
    CHECK(e.elided); CHECK(e.dst.size() == 5); CHECK(e.size.w == doctest::Approx(30));
}
TEST_CASE("MonoTestFont degenerate sizes and empty text") {
    wb::MonoTestFont f;
    for (float s : {0.f, -3.f, std::nanf(""), INFINITY}) {
        CHECK(f.measure("x", "", s, 1, {}).w == 0);
        CHECK(f.shape("x", "", s, 1, {}).dst.empty());
        CHECK(f.shape("x", "", s, 1, {}).lineCount == 0);
    }
    CHECK(f.measure("", "", 10, 1, {}).h == doctest::Approx(12));
    CHECK(f.shape("", "", 10, 1, {}).lineCount == 1);
}
TEST_CASE("MonoTestFont elide edge cases") {
    wb::MonoTestFont f;
    auto tiny = f.shape("Hello", "", 10, 1, {.maxWidth = 5, .elide = true});
    CHECK(tiny.elided); CHECK(tiny.dst.empty());
    auto fits = f.shape("Hello", "", 10, 1, {.maxWidth = 30, .elide = true});
    CHECK_FALSE(fits.elided); CHECK(fits.dst.size() == 5);
    auto wrapped = f.shape("aaa bbb ccc", "", 10, 1, {.maxWidth = 25, .wrap = true, .elide = true});
    CHECK_FALSE(wrapped.elided); CHECK(wrapped.lineCount == 3);
}
TEST_CASE("breakLines and elideKeep tolerate float round-off at the width limit") {
    const float under = 3.0f * (1.0f - 1e-6f);  // 3 clusters measured, then scaled and unscaled
    CHECK(wb::detail::breakLines(cl("abc"), under, true).size() == 1);
    CHECK(wb::detail::breakLines(cl("abc"), 2.99f, true).size() == 2);  // a real overflow still wraps
    CHECK(wb::detail::elideKeep(cl("abcd"), 4.0f * (1.0f - 1e-6f), 1) == 3);
    CHECK(wb::detail::elideKeep(cl("abcd"), 3.99f, 1) == 2);
    CHECK(wb::detail::elideKeep(cl("abcd"), 1.0f * (1.0f - 1e-6f), 1) == 0);  // the ellipsis alone fits
    CHECK(wb::detail::fitsWidth(100.01f, 100.0f));
    CHECK_FALSE(wb::detail::fitsWidth(100.05f, 100.0f));  // tolerance is capped at 1/64 px
    CHECK_FALSE(wb::detail::fitsWidth(1.0f, std::nanf("")));
}
TEST_CASE("fitsWidth tolerance is capped so a wide line cannot overflow by several px") {
    std::vector<wb::detail::Cluster> wide;
    for (std::uint32_t i = 0; i < 20; ++i) wide.push_back({i, 100.0f, false});  // 2000 wide
    CHECK(wb::detail::breakLines(wide, 1998.5f, true).size() == 2);
}
TEST_CASE("MonoTestFont: a tab advances to the next four-cell stop, other control characters are invisible") {
    wb::MonoTestFont f;  // size 10: cell 6, tab stops every 24
    auto tab = f.shape("a\tb", "", 10, 1, {});
    CHECK(tab.dst.size() == 2);
    CHECK(tab.size.w == doctest::Approx(30));  // a, tab to 24, b
    CHECK(tab.dst[1].x == doctest::Approx(24));
    auto cr = f.shape("a\rb", "", 10, 1, {});
    CHECK(cr.dst.size() == 2);
    CHECK(cr.size.w == doctest::Approx(12));
    auto c1 = f.shape("a\x01\x7F\xC2\x85" "b", "", 10, 1, {});  // SOH, DEL, NEL (C1)
    CHECK(c1.dst.size() == 2);
    CHECK(c1.size.w == doctest::Approx(12));
}

namespace {
std::vector<std::uint32_t> stopBytes(const std::vector<wb::CaretStop>& s) {
    std::vector<std::uint32_t> out;
    for (const auto& c : s) out.push_back(c.byte);
    return out;
}
std::vector<float> stopXs(const std::vector<wb::CaretStop>& s) {
    std::vector<float> out;
    for (const auto& c : s) out.push_back(c.x);
    return out;
}
}  // namespace

TEST_CASE("MonoTestFont caret stops: one per code point at 0.6 * size") {
    wb::MonoTestFont f;  // size 10: cell 6
    const auto ab = f.caretStops("ab", "", 10, 1);
    CHECK(stopBytes(ab) == std::vector<std::uint32_t>{0, 1, 2});
    CHECK(stopXs(ab) == std::vector<float>{0, 6, 12});
    CHECK(stopBytes(f.caretStops("\xC3\xA9x", "", 10, 1)) == std::vector<std::uint32_t>{0, 2, 3});
    const auto empty = f.caretStops("", "", 10, 1);
    REQUIRE(empty.size() == 1);
    CHECK(empty[0].byte == 0);
    CHECK(empty[0].x == 0);
    for (float sc : {0.f, -1.f, std::nanf(""), INFINITY}) {
        const auto bad = f.caretStops("ab", "", 10, sc);
        CHECK(stopBytes(bad) == std::vector<std::uint32_t>{0, 1, 2});
        CHECK(stopXs(bad) == std::vector<float>{0, 0, 0});
    }
}
TEST_CASE("trailing spaces get caret stops") {
    wb::MonoTestFont f;
    const auto s = f.caretStops("a  ", "", 10, 1);
    CHECK(stopBytes(s) == std::vector<std::uint32_t>{0, 1, 2, 3});
    CHECK(s.back().x == doctest::Approx(18));
}
TEST_CASE("a tab advances to the next four-cell stop") {
    wb::MonoTestFont f;  // size 10: cell 6, tab stops every 24
    CHECK(stopXs(f.caretStops("a\tb", "", 10, 1)) == std::vector<float>{0, 6, 24, 30});
    CHECK(f.measure("a\tb", "", 10, 1, {}).w == doctest::Approx(30));
    // A pen already on a stop moves to the next one: strictly greater.
    CHECK(stopXs(f.caretStops("aaaa\tb", "", 10, 1))[5] == doctest::Approx(48));
    CHECK(f.shape("aaaa\tb", "", 10, 1, {}).dst[4].x == doctest::Approx(48));
    CHECK(stopXs(f.caretStops("\t\t", "", 10, 1)) == std::vector<float>{0, 24, 48});
}
TEST_CASE("MonoTestFont: tab stops are measured from each wrapped line's start") {
    wb::MonoTestFont f;  // size 10: cell 6, tab stops every 24
    // "aaaaa " wraps; the second line "aa\tb" puts b at 24, not at a paragraph-relative stop.
    auto run = f.shape("aaaaa aa\tb", "", 10, 1, {.maxWidth = 40, .wrap = true});
    REQUIRE(run.lineCount == 2);
    REQUIRE(run.dst.size() == 8);
    CHECK(run.dst.back().y == doctest::Approx(12));
    CHECK(run.dst.back().x == doctest::Approx(24));
    CHECK(run.size.w == doctest::Approx(30));
}
TEST_CASE("breakLines computes tab advances from each line's start") {
    // Clusters 1 wide, tab stops every 4: "ab\tc" is a(0) b(1) tab(2..4) c(4..5), 5 wide.
    std::vector<wb::detail::Cluster> c{{0, 1, false}, {1, 1, false}, {2, 0, true, true}, {3, 1, false}};
    const auto one = wb::detail::breakLines(c, HUGE_VALF, false, 4);
    REQUIRE(one.size() == 1);
    CHECK(one[0].width == doctest::Approx(5));
    CHECK(wb::detail::tabAdvance(0, 4) == doctest::Approx(4));
    CHECK(wb::detail::tabAdvance(2.5f, 4) == doctest::Approx(1.5f));
    CHECK(wb::detail::tabAdvance(4, 4) == doctest::Approx(4));
    CHECK(wb::detail::tabAdvance(3, 0) == 0);
}

TEST_CASE("elideKeep cuts at whole characters") {
    auto c = cl("abcdef");
    c[2].joined = c[3].joined = true;
    CHECK(wb::detail::elideKeep(c, 4, 1) == 1);  // room for "abc", but b, c and d are one character
    CHECK(wb::detail::elideKeep(c, 5, 1) == 4);
    c = cl("abcd");
    c[1].joined = true;
    CHECK(wb::detail::elideKeep(c, 2, 1) == 0);
}
TEST_CASE("a NaN width elides nothing under a line limit") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    for (const char* s : {"ab", "ab\ncd"}) {
        const wb::GlyphRun run =
            f.shapeFor(s, {}, 10, 1, {.maxWidth = std::numeric_limits<float>::quiet_NaN(), .maxLines = 2});
        CHECK_FALSE(run.elided);
        CHECK(run.clusters.size() == (s[2] ? 4 : 2));
    }
}

TEST_CASE("MonoTestFont elides as its rich text does") {
    wb::MonoTestFont mono;
    wb::FontProvider& f = mono;
    for (const char* s : {"hello wide world", "hello\nwide world", "wide world\nab", "a\n\n", "wide world  ", "  ab\n  cd ef  gh", "\n\n  abcd",
                          "ae\xCC\x81\xCC\x81" "bcde\xCC\x81", "e\xCC\x81\xCC\x81\nab"}) {
        wb::TextRun run;
        run.utf8 = s;
        run.size = 10;
        for (int lines = 1; lines <= 4; ++lines)
            for (int cells = 0; cells < 14; ++cells)
                for (const bool wrap : {false, true}) {
                    CAPTURE(s);
                    CAPTURE(lines);
                    CAPTURE(cells);
                    CAPTURE(wrap);
                    const wb::TextOptions o{.maxWidth = 6.f * static_cast<float>(cells) + 1, .wrap = wrap, .maxLines = lines};
                    const wb::GlyphRun plain = f.shapeFor(s, {}, 10, 1, o), rich = f.shapeRunsFor({&run, 1}, 1, o);
                    CHECK(plain.clusters == rich.clusters);
                    CHECK(plain.elided == rich.elided);
                    CHECK(plain.lineCount == rich.lineCount);
                    CHECK(plain.size.w == doctest::Approx(rich.size.w));
                    CHECK(f.measureFor(s, {}, 10, 1, o) == plain.size);
                }
    }
}
