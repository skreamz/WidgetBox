#include <doctest/doctest.h>

#include "text_support.hpp"
#include "widgetbox/text.hpp"

TEST_CASE("embedded Inter is the pinned TrueType data") {
    auto r = wb::text::interRegular(), s = wb::text::interSemiBold();
    CHECK(r.size() == 411640);
    CHECK(s.size() == 419744);
    CHECK(r[0] == std::byte{0});
    CHECK(r[1] == std::byte{1});
    CHECK(r[2] == std::byte{0});
    CHECK(r[3] == std::byte{0});
}

TEST_CASE("the Hebrew test font is available") { CHECK(wb::test::hebrewFont().size() == 16836); }
