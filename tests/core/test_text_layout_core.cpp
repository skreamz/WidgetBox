#include <doctest/doctest.h>

#include <widgetbox/detail/text_layout.hpp>

#include <cmath>
#include <string_view>
#include <vector>

namespace {
std::vector<wb::detail::Cluster> cl(std::string_view s) {
    std::vector<wb::detail::Cluster> out;
    for (std::size_t i = 0; i < s.size(); ++i)
        out.push_back({static_cast<std::uint32_t>(i), 1.0f, s[i] == ' '});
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
TEST_CASE("breakLines with non-positive width gives one cluster per line") {
    CHECK(wb::detail::breakLines(cl("a b"), 0, true).size() == 3);
    CHECK(wb::detail::breakLines(cl("abc"), -1, true).size() == 3);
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
    CHECK(wb::detail::decodeUtf8("\xC3\xA9", i) == U'é'); CHECK(i == 2);
    for (std::string_view bad : {"\xFF", "\xE2\x82", "\xC0\xAF", "\xED\xA0\x80"}) {
        i = 0; CHECK(wb::detail::decodeUtf8(bad, i) == U'�'); CHECK(i == 1);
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
