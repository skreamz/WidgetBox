#include <doctest/doctest.h>
#include <limits>
#include <widgetbox/color.hpp>
#include <widgetbox/geometry.hpp>

TEST_CASE("Rect contains is half-open") {
    wb::Rect r{10, 10, 20, 20};
    CHECK(r.contains({10, 10}));
    CHECK_FALSE(r.contains({30, 30}));
}
TEST_CASE("Rect inset never goes negative") {
    auto r = wb::Rect{0, 0, 10, 10}.inset(wb::Insets::all(8));
    CHECK(r.w == 0); CHECK(r.h == 0);
}
TEST_CASE("Rect intersect of disjoint rects is empty") {
    CHECK(wb::Rect{0,0,5,5}.intersect({10,10,5,5}).empty());
}
TEST_CASE("Rect intersect of overlapping rects") {
    auto r = wb::Rect{0,0,10,10}.intersect({5,5,10,10});
    CHECK(r.x == 5); CHECK(r.y == 5); CHECK(r.w == 5); CHECK(r.h == 5);
    CHECK(r.center() == wb::Vec2{7.5f, 7.5f});
}
TEST_CASE("Vec2 arithmetic") {
    CHECK(wb::Vec2{1,2} + wb::Vec2{3,4} == wb::Vec2{4,6});
    CHECK(wb::Vec2{3,4} - wb::Vec2{1,2} == wb::Vec2{2,2});
    CHECK(wb::Vec2{1,2} * 2.f == wb::Vec2{2,4});
}
TEST_CASE("Color fromHex and lerp") {
    auto c = wb::Color::fromHex(0x336699FF);
    CHECK(c.r == 0x33); CHECK(c.g == 0x66); CHECK(c.b == 0x99); CHECK(c.a == 0xFF);
    auto m = lerp(wb::Color{0,0,0,0}, wb::Color{200,100,50,255}, 0.5f);
    CHECK(m.r == 100); CHECK(m.g == 50); CHECK(m.b == 25); CHECK(m.a == 128);
}
TEST_CASE("Color packABGR and withAlpha") {
    CHECK(wb::Color::fromHex(0x11223344).packABGR() == 0x44332211u);
    CHECK(wb::Color{1,2,3,255}.withAlpha(0.f).a == 0);
    CHECK(wb::Color{1,2,3,0}.withAlpha(1.f).a == 255);
    CHECK(wb::Color{1,2,3,0}.withAlpha(2.f).a == 255);
}
TEST_CASE("lerp handles NaN and out-of-range t") {
    wb::Color a{10, 20, 30, 40}, b{200, 100, 50, 255};
    CHECK(lerp(a, b, std::numeric_limits<float>::quiet_NaN()) == a);
    CHECK(lerp(a, b, -1.f) == a);
    CHECK(lerp(a, b, 2.f) == b);
}
TEST_CASE("Color lerp can be called qualified") {
    const wb::Color a{0, 0, 0, 255}, b{200, 100, 50, 255};
    CHECK(wb::lerp(a, b, 0.5f) == wb::Color{100, 50, 25, 255});
}
TEST_CASE("OptionalFloat takes an int and behaves as an std::optional<float>") {
    wb::OptionalFloat a = 96;
    REQUIRE(a.has_value());
    CHECK(*a == 96.f);
    a = 24;
    CHECK(a == 24.f);
    a = 1.5f;
    CHECK(a.value_or(0.f) == 1.5f);
    a = std::nullopt;
    CHECK_FALSE(a);
    wb::OptionalFloat b;
    CHECK(a == b);  // two disengaged values are equal
    b = 3;
    CHECK_FALSE(a == b);
    a = 3;
    CHECK(a == b);
    const std::optional<float> plain = a;
    CHECK(plain == 3.f);
    wb::OptionalFloat c = plain;
    CHECK(c == a);
}

// Vec3 compares in constant expressions, like Vec2.
static_assert(wb::Vec3{1, 2, 3} == wb::Vec3{1, 2, 3});
static_assert(!(wb::Vec3{1, 2, 3} == wb::Vec3{1, 2, 4}));
TEST_CASE("Vec3 equality is constexpr") { CHECK(wb::Vec3{1, 2, 3} != wb::Vec3{1, 2, 4}); }
