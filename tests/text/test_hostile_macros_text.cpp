// The text target's public header must survive the same platform macros as core's (see
// tests/core/test_hostile_macros.cpp): X11's `None` and <windows.h>'s `min` and `max`.
#define None 0L
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#include <widgetbox/text.hpp>
#undef None
#undef min
#undef max

#include <doctest/doctest.h>

TEST_CASE("widgetbox/text.hpp compiles after X11 and windows.h style macros") {
    CHECK(wb::text::FontSystemOptions{}.maxPages == 4);
    CHECK(wb::text::interRegular().size() > 0);
}
