// Platform headers define macros that collide with common names: X11 defines `None`, and
// <windows.h> defines `min` and `max` (without NOMINMAX). The public headers must survive them.
#define None 0L
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#include <widgetbox/widgetbox.hpp>
#undef None
#undef min
#undef max

#include <doctest/doctest.h>

TEST_CASE("public headers compile after X11 and windows.h style macros") {
    CHECK(wb::Rect{0, 0, 10, 10}.intersect({5, 5, 10, 10}).w == 5);
    CHECK(wb::TextureId::Invalid == wb::TextureId{0});
}
