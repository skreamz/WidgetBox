// Widget::measureText, drawText, drawTextAt and resolveStyle over the deterministic MonoTestFont:
// placement, clipping, overrides and the font scale. tests/text/test_widget_text_label.cpp compares
// them with a Label over real glyphs.
#include <doctest/doctest.h>

#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using doctest::Approx;

struct Drawing : wb::Widget {
    std::function<void(const Drawing&, wb::Painter&)> draw;
    std::string_view typeName() const override { return "Drawing"; }

protected:
    void paintContent(wb::Painter& p) override {
        if (draw) draw(*this, p);
    }
};

// A Drawing filling a 400 x 300 window.
struct Scene {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    Drawing& w = win.root().add<Drawing>();
    Scene() { ctx.update(0); }
    void fontScale(float f) {
        wb::ScalePreset p = wb::presets::desktop();
        p.fontScale = f;
        ctx.setScalePreset(p);
        ctx.update(0);
    }
    wb::DrawList paint(std::function<void(const Drawing&, wb::Painter&)> fn) {
        w.draw = std::move(fn);
        return ctx.paintWindow(win);
    }
};

// The glyph quads of `dl` (each four vertices, from the top left clockwise).
std::vector<wb::Rect> quads(const wb::DrawList& dl) {
    std::vector<wb::Rect> out;
    for (std::size_t i = 0; i + 4 <= dl.vertices.size(); i += 4) {
        const wb::Vec2 a = dl.vertices[i].pos, b = dl.vertices[i + 2].pos;
        out.push_back({a.x, a.y, b.x - a.x, b.y - a.y});
    }
    return out;
}

void checkRect(const wb::Rect& r, const wb::Rect& want) {
    CHECK(r.x == Approx(want.x));
    CHECK(r.y == Approx(want.y));
    CHECK(r.w == Approx(want.w));
    CHECK(r.h == Approx(want.h));
}

constexpr wb::Align kAligns[] = {wb::Align::Start, wb::Align::Center, wb::Align::End};

}  // namespace

TEST_CASE("measureText is the size of the box drawText returns, in the widget's own style") {
    Scene s;
    s.w.setStylePatch(wb::StylePatch{.fontSize = 20});
    const wb::Size m = s.w.measureText("abcd");
    CHECK(m.w == Approx(4 * 12));
    CHECK(m.h == Approx(24));
    wb::Rect box;
    const auto dl = s.paint([&](const Drawing& w, wb::Painter& p) { box = w.drawText(p, "abcd", {10, 20, 200, 100}); });
    checkRect(box, {10, 20 + 38, m.w, m.h});
    CHECK(quads(dl).size() == 4);
}

TEST_CASE("drawTextAt puts the part of the text its alignments name on the point") {
    Scene s;
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j) {
            CAPTURE(i);
            CAPTURE(j);
            const wb::TextSpec spec{.fontSize = 20.f, .align = kAligns[i], .verticalAlign = kAligns[j]};
            wb::Rect box;
            const auto dl =
                s.paint([&](const Drawing& w, wb::Painter& p) { box = w.drawTextAt(p, "abcd", {100, 100}, spec); });
            const float fx = static_cast<float>(i) * 0.5f, fy = static_cast<float>(j) * 0.5f;
            const wb::Rect want{100 - 48 * fx, 100 - 24 * fy, 48, 24};
            checkRect(box, want);
            const auto q = quads(dl);
            REQUIRE(q.size() == 4);
            CHECK(q[0].x == Approx(want.x));
            CHECK(q[3].x + q[3].w == Approx(want.x + want.w));
            // In a box, the same alignments put the text against its sides.
            s.paint([&](const Drawing& w, wb::Painter& p) { box = w.drawText(p, "abcd", {10, 20, 100, 60}, spec); });
            checkRect(box, {10 + 52 * fx, 20 + 36 * fy, 48, 24});
        }
    // Fill counts as Start.
    wb::Rect box;
    s.paint([&](const Drawing& w, wb::Painter& p) {
        box = w.drawTextAt(p, "abcd", {100, 100},
                           {.fontSize = 20.f, .align = wb::Align::Fill, .verticalAlign = wb::Align::Fill});
    });
    checkRect(box, {100, 100, 48, 24});
}

TEST_CASE("drawTextAt aligns several lines one by one on its point") {
    Scene s;
    wb::Rect box;
    const auto dl = s.paint([&](const Drawing& w, wb::Painter& p) {
        box = w.drawTextAt(p, "abcd\nxy", {200, 50},
                           {.fontSize = 20.f, .align = wb::Align::End, .verticalAlign = wb::Align::Start});
    });
    checkRect(box, {152, 50, 48, 48});
    const auto q = quads(dl);
    REQUIRE(q.size() == 6);
    CHECK(q[3].x + q[3].w == Approx(200));
    CHECK(q[5].x + q[5].w == Approx(200));
    CHECK(q[4].x == Approx(176));
}

TEST_CASE("drawText clips text bigger than its box and drawTextAt never clips") {
    Scene s;
    const wb::TextSpec spec{.fontSize = 20.f};
    const wb::Rect small{40, 40, 30, 30};
    wb::Rect box;
    auto dl = s.paint([&](const Drawing& w, wb::Painter& p) { box = w.drawText(p, "abcdef", small, spec); });
    REQUIRE(dl.commands.size() == 1);
    checkRect(dl.commands[0].clip, small);
    checkRect(box, {40, 43, 72, 24});  // the whole text's box, not the clipped part
    dl = s.paint([&](const Drawing& w, wb::Painter& p) { w.drawTextAt(p, "abcdef", {40, 40}, spec); });
    REQUIRE(dl.commands.size() == 1);
    checkRect(dl.commands[0].clip, {0, 0, 400, 300});
    // Text that fits is not clipped either.
    dl = s.paint([&](const Drawing& w, wb::Painter& p) { w.drawText(p, "ab", small, spec); });
    REQUIRE(dl.commands.size() == 1);
    checkRect(dl.commands[0].clip, {0, 0, 400, 300});
}

TEST_CASE("text that wraps or elides fits the box's width unless maxWidth is set") {
    Scene s;
    wb::TextSpec spec{.fontSize = 20.f, .options = {.wrap = true}};
    wb::Rect box;
    const auto draw = [&](const char* t, wb::Rect in) {
        return s.paint([&, t, in](const Drawing& w, wb::Painter& p) { box = w.drawText(p, t, in, spec); });
    };
    draw("abc def", {0, 0, 60, 200});
    CHECK(box.h == Approx(48));
    // Measured unbounded it is one line, and at the box's width what was drawn.
    CHECK(s.w.measureText("abc def", spec).h == Approx(24));
    spec.options.maxWidth = 60;
    CHECK(s.w.measureText("abc def", spec) == wb::Size{box.w, box.h});
    // A width of its own wins over the box's.
    draw("abc def", {0, 0, 300, 200});
    CHECK(box.h == Approx(48));
    spec.options = {.elide = true};
    CHECK(quads(draw("abcdefgh", {0, 0, 60, 30})).size() == 5);  // four letters and the ellipsis
    CHECK(box.w <= 60);
    spec.options = {.maxLines = 1};
    draw("ab\ncd", {0, 0, 60, 90});
    CHECK(box.h == Approx(24));
}

TEST_CASE("a TextSpec's size, colour and bad values") {
    Scene s;
    s.w.setStylePatch(wb::StylePatch{.foreground = wb::Color{1, 2, 3, 255}, .fontSize = 10});
    CHECK(s.w.measureText("ab", {.fontSize = 30.f}).h == Approx(36));
    for (const float bad : {0.f, -3.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        CHECK(s.w.measureText("ab", {.fontSize = bad}) == s.w.measureText("ab"));
    auto dl = s.paint([](const Drawing& w, wb::Painter& p) { w.drawTextAt(p, "a", {10, 10}); });
    REQUIRE(dl.vertices.size() == 4);
    CHECK(dl.vertices[0].color == wb::Color{1, 2, 3, 255}.packABGR());
    dl = s.paint([](const Drawing& w, wb::Painter& p) {
        w.drawTextAt(p, "a", {10, 10}, {.color = wb::Color{9, 8, 7, 255}});
    });
    REQUIRE(dl.vertices.size() == 4);
    CHECK(dl.vertices[0].color == wb::Color{9, 8, 7, 255}.packABGR());
    // Positions that are not finite draw nothing.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    dl = s.paint([&](const Drawing& w, wb::Painter& p) {
        CHECK(w.drawTextAt(p, "a", {nan, 10}) == wb::Rect{});
        CHECK(w.drawText(p, "a", {0, 0, nan, 10}) == wb::Rect{});
    });
    CHECK(dl.vertices.empty());
}

TEST_CASE("empty and transparent text draw nothing but still have a box") {
    Scene s;
    wb::Rect empty, clear;
    const wb::Color none{0, 0, 0, 0};
    auto dl = s.paint([&](const Drawing& w, wb::Painter& p) {
        empty = w.drawText(p, "", {0, 0, 100, 100}, {.fontSize = 20.f});
        clear = w.drawText(p, "abc", {0, 0, 100, 100}, {.fontSize = 20.f, .color = none});
    });
    CHECK(dl.vertices.empty());
    CHECK(wb::Size{empty.w, empty.h} == s.w.measureText("", {.fontSize = 20.f}));
    CHECK(wb::Size{clear.w, clear.h} == s.w.measureText("abc", {.fontSize = 20.f}));
    // A shadow still shows under a transparent fill.
    s.w.setStylePatch(wb::StylePatch{.textShadow = wb::TextShadow{{2, 3}, 0, {0, 0, 255, 255}}});
    dl = s.paint([&](const Drawing& w, wb::Painter& p) { w.drawTextAt(p, "abc", {50, 50}, {.color = none}); });
    CHECK(quads(dl).size() == 3);
}

TEST_CASE("a widget outside a Context measures nothing and draws nothing") {
    wb::Label l("x");
    CHECK(l.measureText("abc") == wb::Size{});
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 100, 100});
    CHECK(l.drawText(p, "abc", {0, 0, 50, 50}) == wb::Rect{});
    CHECK(l.drawTextAt(p, "abc", {10, 10}) == wb::Rect{});
    CHECK(dl.vertices.empty());
    // resolveStyle is the theme's answer (no font scale without a Context).
    CHECK(l.resolveStyle("Label", "", {}) == l.theme().resolve("Label", "", {}));
}

TEST_CASE("the font scale applies once, to resolveStyle and to TextSpec::fontSize") {
    Scene s;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"Cell", "big"}, {.fontSize = 20});
    theme->rule({"Cell", "big", wb::WidgetState::Hovered}, {.fontSize = 24});
    theme->rule({"Cell", "big", {}, "mark"}, {.fontSize = 10});
    s.ctx.setTheme(theme);
    s.ctx.update(0);
    CHECK(s.w.resolveStyle("Cell", "big", {}).fontSize == Approx(20));
    const float before = s.w.measureText("ab").w;
    s.fontScale(1.5f);
    const wb::Style cell = s.w.resolveStyle("Cell", "big", {});
    CHECK(cell.fontSize == Approx(30));
    CHECK(s.w.resolveStyle("Cell", "big", wb::WidgetState::Hovered).fontSize == Approx(36));
    CHECK(s.w.resolveStyle("Cell", "big", {}, "mark").fontSize == Approx(15));
    // The style already has the scale; a size written in the spec gets it.
    CHECK(s.w.measureText("ab", {.style = &cell}).h == Approx(36));
    CHECK(s.w.measureText("ab", {.fontSize = 20.f}).h == Approx(36));
    CHECK(s.w.measureText("ab", {.style = &cell, .fontSize = 20.f}).h == Approx(36));
    CHECK(s.w.measureText("ab").w == Approx(before * 1.5f));
    wb::Rect box;
    s.paint([&](const Drawing& w, wb::Painter& p) { box = w.drawTextAt(p, "ab", {0, 0}, {.style = &cell}); });
    CHECK(box.h == Approx(36));
}

TEST_CASE("resolveStyle uses the widget's nearest theme") {
    Scene s;
    auto scoped = std::make_shared<wb::Theme>(*wb::themes::dark());
    scoped->rule({"Cell"}, {.fontSize = 33});
    s.w.setTheme(scoped);
    CHECK(s.w.resolveStyle("Cell", "", {}).fontSize == Approx(33));
    CHECK(s.win.root().resolveStyle("Cell", "", {}).fontSize != Approx(33));
}

TEST_CASE("text drawn under a scale is shaped at the painter's scale and boxed in layout units") {
    Scene s;
    wb::Rect box;
    const auto dl = s.paint([&](const Drawing& w, wb::Painter& p) {
        p.pushTransform(wb::Affine2::scaling({2, 2}));
        box = w.drawTextAt(p, "ab", {30, 40}, {.fontSize = 20.f, .verticalAlign = wb::Align::Start});
        p.popTransform();
    });
    checkRect(box, {30, 40, 24, 24});
    CHECK(s.w.measureText("ab", {.fontSize = 20.f}) == wb::Size{box.w, box.h});
    const auto q = quads(dl);
    REQUIRE(q.size() == 2);
    CHECK(q[0].x == Approx(60));
    CHECK(q[1].x + q[1].w == Approx(108));
}
