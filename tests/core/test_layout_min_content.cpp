#include <doctest/doctest.h>

#include <limits>

#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {
constexpr float kInf = std::numeric_limits<float>::infinity();

struct Fixed : wb::Widget {
    wb::Size s;
    explicit Fixed(wb::Size size) : s(size) {}
    wb::Size measure(wb::Size) override { return s; }
};
}  // namespace

TEST_CASE("minContent keeps a Label's natural width while a stretch Label takes the shrink") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Label>("aaaaaaaaaa");
    auto& b = row.add<wb::Label>("bbbbbbbbbbbbbbbbbbbb");
    b.layout().stretch = 1;
    ctx.update(0);
    const float aw = a.measure({kInf, kInf}).w, bw = b.measure({kInf, kInf}).w;
    REQUIRE(aw + bw > 200.f);
    SUBCASE("on") {
        a.layout().minContent = true;
        ctx.update(0);
        CHECK(a.bounds().w == doctest::Approx(aw));
        CHECK(b.bounds().x == doctest::Approx(aw));
        CHECK(b.bounds().w == doctest::Approx(200.f - aw));
    }
    SUBCASE("off is unchanged: both shrink in proportion") {
        CHECK(a.bounds().w < aw);
        CHECK(b.bounds().w < bw);
        CHECK(a.bounds().w + b.bounds().w == doctest::Approx(200));
    }
}

TEST_CASE("a wrapping Label with minContent keeps its widest word and wraps") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{40, 200}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("aaa bbbbbb cc");
    l.setWrap(true);
    l.layout().minContent = true;
    auto& other = row.add<Fixed>(wb::Size{100, 10});
    ctx.update(0);
    // The widest word, "bbbbbb", is 6 x 8.4 = 50.4 wide; three lines of 16.8.
    const float word = l.measure({0.f, kInf}).w;
    CHECK(word == doctest::Approx(50.4));
    CHECK(l.bounds().w == doctest::Approx(word));
    CHECK(l.measure({word, kInf}).h == doctest::Approx(3 * 16.8));
    CHECK(other.bounds().w == doctest::Approx(0));
}

TEST_CASE("a minSize larger than the min-content wins") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Fixed>(wb::Size{40, 10});
    a.layout().minContent = true;
    a.layout().minSize.w = 70;
    row.add<Fixed>(wb::Size{100, 10});
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(70));
}

TEST_CASE("maxSize caps the min-content") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Fixed>(wb::Size{80, 10});
    a.layout().minContent = true;
    a.layout().maxSize.w = 30;
    auto& b = row.add<Fixed>(wb::Size{100, 10});
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(30));
    CHECK(b.bounds().w == doctest::Approx(70));
}

TEST_CASE("children all at their min-content overflow without negative sizes") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{50, 100}});
    auto& row = w.root().add<wb::Row>();
    row.setSpacing(4);
    auto& a = row.add<Fixed>(wb::Size{40, 10});
    auto& b = row.add<Fixed>(wb::Size{40, 10});
    auto& c = row.add<Fixed>(wb::Size{40, 10});
    a.layout().minContent = true;
    b.layout().minContent = true;
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(40));
    CHECK(b.bounds().x == doctest::Approx(44));
    CHECK(b.bounds().w == doctest::Approx(40));
    CHECK(c.bounds().w == doctest::Approx(0));
    CHECK(c.bounds().x == doctest::Approx(88));
}

TEST_CASE("minContent in a Column keeps the height") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 50}});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<Fixed>(wb::Size{10, 40});
    auto& b = col.add<Fixed>(wb::Size{10, 40});
    a.layout().minContent = true;
    ctx.update(0);
    CHECK(a.bounds().h == doctest::Approx(40));
    CHECK(b.bounds().y == doctest::Approx(40));
    CHECK(b.bounds().h == doctest::Approx(10));
}

TEST_CASE("minContent in a Grid keeps a stretch column at its content") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 300}});
    auto& g = w.root().add<wb::Grid>();
    g.setColumns({1, 1, 1});
    auto& a = g.add<Fixed>(wb::Size{160, 10});
    auto& b = g.add<Fixed>(wb::Size{10, 10});
    b.layout().gridColumn = 1;
    auto& c = g.add<Fixed>(wb::Size{10, 10});
    c.layout().gridColumn = 2;
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(100));
    a.layout().minContent = true;
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(160));
    CHECK(b.bounds().x == doctest::Approx(160));
    CHECK(b.bounds().w == doctest::Approx(70));
    CHECK(c.bounds().x == doctest::Approx(230));
    CHECK(c.bounds().w == doctest::Approx(70));
}

TEST_CASE("minContent in a Grid keeps a stretch row at its content") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& g = w.root().add<wb::Grid>();
    g.setRows({1, 1});
    auto& a = g.add<Fixed>(wb::Size{10, 70});
    auto& b = g.add<Fixed>(wb::Size{10, 10});
    b.layout().gridRow = 1;
    a.layout().minContent = true;
    ctx.update(0);
    REQUIRE(g.bounds().h == doctest::Approx(100));
    CHECK(a.bounds().h == doctest::Approx(70));
    CHECK(b.bounds().y == doctest::Approx(70));
    CHECK(b.bounds().h == doctest::Approx(30));
}

TEST_CASE("aspectRatio and minContent together keep the natural width and the ratio") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 400}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Fixed>(wb::Size{80, 40});
    a.layout().aspectRatio = 2.f;
    a.layout().minContent = true;
    auto& b = row.add<Fixed>(wb::Size{100, 10});
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(80));
    CHECK(a.bounds().h == doctest::Approx(40));
    CHECK(b.bounds().x == doctest::Approx(80));
    CHECK(b.bounds().w == doctest::Approx(20));
}

TEST_CASE("a wrapping rich-text Label with minContent keeps its widest word across runs") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{40, 200}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("");
    // "bbbbbb" spans a bold run and a plain one: 6 x 8.4 = 50.4 wide.
    l.setRichText(wb::RichText::parse("aaa [b]bbb[/b]bbb cc"));
    l.setWrap(true);
    l.layout().minContent = true;
    auto& other = row.add<Fixed>(wb::Size{100, 10});
    // The widest word alone, unwrapped, in the same runs (rich text rounds to whole pixels).
    auto& word = w.root().add<wb::Label>("");
    word.setRichText(wb::RichText::parse("[b]bbb[/b]bbb"));
    word.setVisible(false);
    ctx.update(0);
    const wb::Size one = word.measure({kInf, kInf});
    REQUIRE(one.w > 6 * 8.4f - 1.f);
    CHECK(l.measure({0.f, kInf}).w == doctest::Approx(one.w));
    CHECK(l.bounds().w == doctest::Approx(one.w));
    CHECK(other.bounds().w == doctest::Approx(0));
    // One word per line: what it measures with no room is what it lays out at that width.
    CHECK(l.measure({0.f, kInf}).h == doctest::Approx(3 * one.h));
    CHECK(l.measure({one.w, kInf}).h == doctest::Approx(3 * one.h));
}

TEST_CASE("a wrapping Label measured with no room puts one word per line") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 200}});
    auto& l = w.root().add<wb::Label>("aa bbbb  c");
    l.setWrap(true);
    ctx.update(0);
    const wb::Size zero = l.measure({0.f, kInf});
    CHECK(zero.w == doctest::Approx(4 * 8.4));
    CHECK(zero.h == doctest::Approx(3 * 16.8));
    // The same lines as at the widest word's width.
    CHECK(l.measure({4 * 8.4f, kInf}).h == doctest::Approx(zero.h));
}

TEST_CASE("a wrapping Label in a Grid stretch column gets the height of its wrapped lines") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 300}});
    auto& col = w.root().add<wb::Column>();
    auto& g = col.add<wb::Grid>();
    g.setColumns({1, 1});
    g.add<Fixed>(wb::Size{10, 10});
    // 19 characters: 159.6 on one line, two lines at the column's 100.
    auto& l = g.add<wb::Label>("aaaa bbbb cccc dddd");
    l.setWrap(true);
    l.layout().gridColumn = 1;
    auto& below = col.add<Fixed>(wb::Size{10, 10});
    ctx.update(0);
    REQUIRE(l.bounds().w == doctest::Approx(100));
    const float wrapped = l.measure({100.f, kInf}).h;
    REQUIRE(wrapped == doctest::Approx(2 * 16.8));
    CHECK(l.bounds().h == doctest::Approx(wrapped));
    CHECK(g.measure({200.f, kInf}).h == doctest::Approx(wrapped));
    CHECK(g.bounds().h == doctest::Approx(wrapped));
    CHECK(below.bounds().y == doctest::Approx(wrapped));
}

TEST_CASE("a minContent row floor in a Grid holds the wrapped height at the column width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 10}});
    auto& g = w.root().add<wb::Grid>();
    g.setColumns({1, 1});
    g.setRows({1});
    g.add<Fixed>(wb::Size{10, 10});
    auto& l = g.add<wb::Label>("aaaa bbbb cccc dddd");
    l.setWrap(true);
    l.layout().gridColumn = 1;
    l.layout().minContent = true;
    ctx.update(0);
    REQUIRE(l.bounds().w == doctest::Approx(100));
    CHECK(l.bounds().h == doctest::Approx(l.measure({100.f, kInf}).h));
    CHECK(l.bounds().h == doctest::Approx(2 * 16.8));
}

TEST_CASE("a Grid placed at its measured width in a Canvas gives a wrapping Label its lines") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 300}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& g = canvas.add<wb::Grid>();
    g.setColumns({1, 1});
    g.add<Fixed>(wb::Size{10, 10});
    // 159.6 on one line: the Grid measures 169.6 wide, so each stretch column is 84.8 there.
    auto& l = g.add<wb::Label>("aaaa bbbb cccc dddd");
    l.setWrap(true);
    l.layout().gridColumn = 1;
    ctx.update(0);
    REQUIRE(g.bounds().w == doctest::Approx(169.6));
    REQUIRE(l.bounds().w == doctest::Approx(84.8));
    const float need = l.measure({l.bounds().w, kInf}).h;
    REQUIRE(need == doctest::Approx(2 * 16.8));
    CHECK(l.bounds().h == doctest::Approx(need));
    CHECK(g.bounds().h == doctest::Approx(need));
}
