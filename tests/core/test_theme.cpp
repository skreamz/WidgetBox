#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <type_traits>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/theme.hpp"

TEST_CASE("specificity: tag beats type, state beats tag") {
    wb::Theme t(wb::themes::dark()->tokens());
    t.rule({"Button"}, {.background = wb::Color{1,0,0,255}});
    t.rule({"", "danger"}, {.background = wb::Color{2,0,0,255}});
    t.rule({"Button", "", wb::Hovered}, {.background = wb::Color{3,0,0,255}});
    CHECK(t.resolve("Button", "", 0).background.r == 1);
    CHECK(t.resolve("Button", "danger", 0).background.r == 2);
    CHECK(t.resolve("Button", "danger", wb::Hovered).background.r == 3);
}

TEST_CASE("equal specificity resolves by insertion order") {
    wb::Theme t(wb::themes::dark()->tokens());
    t.rule({"Button"}, {.background = wb::Color{1,0,0,255}});
    t.rule({"Button"}, {.background = wb::Color{9,0,0,255}});
    CHECK(t.resolve("Button", "", 0).background.r == 9);
    CHECK(t.resolve("Label", "", 0).background.a == 0);
}

TEST_CASE("selector specificity and matching") {
    wb::Selector s{"Button", "x", wb::Hovered | wb::Pressed};
    CHECK(s.specificity() == 1 + 10 + 200);
    CHECK(s.matches("Button", "x", wb::Hovered | wb::Pressed | wb::Focused));
    CHECK_FALSE(s.matches("Button", "x", wb::Hovered));
    CHECK_FALSE(s.matches("Label", "x", wb::Hovered | wb::Pressed));
}

TEST_CASE("WidgetState flags combine into a state mask without narrowing") {
    wb::Selector s{"Button", "", wb::Hovered | wb::Pressed};
    CHECK(s.states == (wb::Hovered | wb::Pressed));
    wb::WidgetState h = wb::Hovered;  // non-constant operands must not narrow either
    wb::Selector t{"Button", "", h | wb::Pressed | wb::Focused};
    CHECK(t.states == 7);
    static_assert(std::is_same_v<decltype(wb::Hovered | wb::Pressed), std::uint8_t>);
    static_assert(std::is_same_v<decltype(std::uint8_t{1} | wb::Pressed), std::uint8_t>);
    static_assert((wb::Hovered | wb::Pressed) == 3);
    static_assert(std::is_same_v<decltype(1 | wb::Pressed), std::uint8_t>);
    static_assert((1 | wb::Pressed) == 3);
    int dynamicMask = 4;
    CHECK((dynamicMask | wb::Hovered) == 5);
}

TEST_CASE("scoped theme applies to subtree only") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& editor = w.root().add<wb::Widget>(); auto& viewport = w.root().add<wb::Widget>();
    viewport.setTheme(wb::themes::light());
    auto& inner = viewport.add<wb::Widget>();
    CHECK(&inner.theme() == wb::themes::light().get());
    CHECK(&editor.theme() == wb::themes::dark().get());
}

TEST_CASE("state change animates over transitionSeconds") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{0,0,0,255}, .transitionSeconds = 1.0f});
    t->rule({"Widget", "", wb::Hovered}, {.background = wb::Color{200,200,200,255}});
    ctx.setTheme(t);
    auto& x = w.root().add<wb::Widget>(); ctx.update(0);
    wb::test::setState(x, wb::Hovered);
    wb::test::clearRedraw(ctx);
    ctx.update(0.5);
    CHECK(x.style().background.r == 100);
    CHECK(ctx.needsRedraw());
    wb::test::clearRedraw(ctx);
    ctx.update(0.6);  // completing frame must still redraw
    CHECK(x.style().background.r == 200);
    CHECK(ctx.needsRedraw());
    wb::test::clearRedraw(ctx);
    ctx.update(0.1);  // idle
    CHECK_FALSE(ctx.needsRedraw());
}

TEST_CASE("built-in dark theme pins tokens") {
    auto& tk = wb::themes::dark()->tokens();
    CHECK(tk.palette.primary.packABGR() == wb::Color::fromHex(0x4C8DFFFF).packABGR());
    CHECK(tk.radiusSm == 4); CHECK(tk.transitionSeconds == doctest::Approx(0.12));
    CHECK(tk.fontFamily == "Inter");
    CHECK(tk.elevation2.offset == wb::Vec2{0, 4});
    CHECK(tk.elevation2.color == wb::Color::fromHex(0x00000066));
}

TEST_CASE("built-in themes are shared instances") {
    CHECK(wb::themes::dark() == wb::themes::dark());
    CHECK(wb::themes::light() == wb::themes::light());
    CHECK(wb::themes::dark() != wb::themes::light());
}

TEST_CASE("light theme tokens") {
    auto& d = wb::themes::dark()->tokens();
    auto& l = wb::themes::light()->tokens();
    CHECK(l.palette.background == wb::Color::fromHex(0xF6F7F9FF));
    CHECK(l.palette.primary == wb::Color::fromHex(0x2F6FEBFF));
    CHECK(l.palette.danger == d.palette.danger);
    CHECK(l.elevation1.color.a == d.elevation1.color.a / 2);
    CHECK(l.elevation2.color.a == d.elevation2.color.a / 2);
    CHECK(l.radiusLg == 10);
}

TEST_CASE("built-in button rules") {
    for (bool dark : {true, false}) {
        auto th = dark ? wb::themes::dark() : wb::themes::light();
        auto& p = th->tokens().palette;
        auto base = th->resolve("Button", "", 0);
        CHECK(base.background == p.surfaceRaised);
        CHECK(base.padding.left == 12); CHECK(base.padding.top == 6);
        CHECK(base.shadow.has_value());
        CHECK(base.transitionSeconds == doctest::Approx(0.12));
        auto hov = th->resolve("Button", "", wb::Hovered);
        CHECK(hov.background == (dark ? lerp(p.surfaceRaised, wb::Color{255,255,255,255}, 0.06f)
                                      : lerp(p.surfaceRaised, wb::Color{0,0,0,255}, 0.04f)));
        CHECK(hov.background != base.background);
        auto pr = th->resolve("Button", "", wb::Pressed);
        CHECK(pr.background == p.primary); CHECK(pr.foreground == p.onPrimary);
        auto dis = th->resolve("Button", "", wb::Disabled);
        CHECK(dis.foreground == p.textMuted); CHECK_FALSE(dis.shadow.has_value());
        CHECK(th->resolve("Button", "primary", 0).border == p.primary);
        CHECK(th->resolve("Button", "danger", 0).background == p.danger);
        CHECK(th->resolve("Panel", "", 0).padding.left == 12);
        CHECK(th->resolve("Label", "", 0).background.a == 0);
    }
}

TEST_CASE("tagged buttons keep their colour while hovered and pressed") {
    for (bool dark : {true, false}) {
        CAPTURE(dark);
        auto th = dark ? wb::themes::dark() : wb::themes::light();
        auto& p = th->tokens().palette;
        auto hoverOf = [&](wb::Color c) {
            return dark ? lerp(c, wb::Color{255, 255, 255, 255}, 0.06f) : lerp(c, wb::Color{0, 0, 0, 255}, 0.04f);
        };
        for (std::uint8_t st : {std::uint8_t{wb::Hovered}, std::uint8_t{wb::Pressed}}) {
            CAPTURE(int{st});
            auto danger = th->resolve("Button", "danger", st);
            CHECK(danger.background.r > danger.background.g);
            CHECK(danger.background.r > danger.background.b);
            CHECK(danger.foreground == p.onPrimary);
            auto primary = th->resolve("Button", "primary", st);
            CHECK(primary.background.b > primary.background.r);
            CHECK(primary.background.b > primary.background.g);
            CHECK(primary.foreground == p.onPrimary);
        }
        CHECK(th->resolve("Button", "danger", wb::Hovered).background == hoverOf(p.danger));
        CHECK(th->resolve("Button", "primary", wb::Hovered).background == hoverOf(p.primary));
        CHECK(th->resolve("Button", "danger", wb::Pressed).background == lerp(p.danger, wb::Color{0, 0, 0, 255}, 0.12f));
        CHECK(th->resolve("Button", "primary", wb::Pressed).background == lerp(p.primary, wb::Color{0, 0, 0, 255}, 0.12f));
    }
}

TEST_CASE("token accessors match the built-in themes") {
    auto d = wb::themes::darkTokens();
    auto l = wb::themes::lightTokens();
    CHECK_FALSE(d.isLight);
    CHECK(l.isLight);
    CHECK(d.palette.primary == wb::themes::dark()->tokens().palette.primary);
    CHECK(l.palette.primary == wb::themes::light()->tokens().palette.primary);
    CHECK(l.palette.background == wb::themes::light()->tokens().palette.background);
    CHECK(wb::themes::light()->tokens().isLight);
}

TEST_CASE("fromTokens builds a mutable theme from edited tokens") {
    auto tokens = wb::themes::darkTokens();
    const wb::Color brand{10, 200, 30, 255};
    tokens.palette.primary = brand;
    std::shared_ptr<wb::Theme> t = wb::themes::fromTokens(tokens);
    CHECK(t->resolve("Button", "primary", 0).background == brand);
    CHECK(t->resolve("Button", "primary", wb::Hovered).background == lerp(brand, wb::Color{255, 255, 255, 255}, 0.06f));
    auto plain = t->resolve("Button", "", 0);
    CHECK(plain.background.a > 0);
    CHECK(plain.padding.left > 0);
    CHECK(plain.padding.top > 0);
    // Users can extend it in place.
    t->rule({"Button", "brand"}, {.background = wb::Color{1, 2, 3, 255}});
    CHECK(t->resolve("Button", "brand", 0).background == wb::Color{1, 2, 3, 255});
    // Copying a built-in theme gives an independent, mutable theme.
    auto copy = std::make_shared<wb::Theme>(*wb::themes::dark());
    copy->rule({"Label"}, {.foreground = brand});
    CHECK(copy->resolve("Label", "", 0).foreground == brand);
    CHECK(wb::themes::dark()->resolve("Label", "", 0).foreground != brand);
}

TEST_CASE("style lerp: floats interpolate, optionals snap at 0.5") {
    wb::Style a, b;
    a.radius = 0; b.radius = 10;
    b.shadow = wb::Shadow{};
    auto m = lerp(a, b, 0.25f);
    CHECK(m.radius == doctest::Approx(2.5));
    CHECK_FALSE(m.shadow.has_value());
    CHECK(lerp(a, b, 0.5f).shadow.has_value());
    CHECK(lerp(a, b, std::numeric_limits<float>::quiet_NaN()).radius == 0);
}

TEST_CASE("first resolve and theme changes snap") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{10,0,0,255}, .transitionSeconds = 1.0f});
    auto t2 = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t2->rule({"Widget"}, {.background = wb::Color{250,0,0,255}, .transitionSeconds = 1.0f});
    ctx.setTheme(t);
    auto& x = w.root().add<wb::Widget>();
    CHECK(x.style().background.r == 10);  // snapped on first resolve
    ctx.setTheme(t2);
    CHECK(x.style().background.r == 250);
    x.setTheme(t);
    CHECK(x.style().background.r == 10);
    ctx.update(0.1);
    CHECK(x.style().background.r == 10);
}

TEST_CASE("setEnabled on an ancestor starts a transition") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{0,0,0,255}, .transitionSeconds = 1.0f});
    t->rule({"Widget", "", wb::Disabled}, {.background = wb::Color{100,0,0,255}});
    ctx.setTheme(t);
    auto& parent = w.root().add<wb::Widget>();
    auto& x = parent.add<wb::Widget>(); ctx.update(0);
    parent.setEnabled(false);
    ctx.update(0.5);
    CHECK(x.style().background.r == 50);
    ctx.update(1.0);
    CHECK(x.style().background.r == 100);
}

TEST_CASE("non-positive or NaN transitionSeconds snaps") {
    for (float secs : {0.f, -1.f, std::numeric_limits<float>::quiet_NaN()}) {
        wb::Context ctx; auto& w = ctx.createWindow({});
        auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
        t->rule({"Widget"}, {.background = wb::Color{0,0,0,255}, .transitionSeconds = secs});
        t->rule({"Widget", "", wb::Hovered}, {.background = wb::Color{200,0,0,255}});
        ctx.setTheme(t);
        auto& x = w.root().add<wb::Widget>(); ctx.update(0);
        wb::test::setState(x, wb::Hovered);
        ctx.update(0.01);
        CHECK(x.style().background.r == 200);
    }
}

namespace {
struct Counting : wb::Widget {
    int n = 0;
    void arrange(wb::Rect r) override { ++n; wb::Widget::arrange(r); }
};
}

TEST_CASE("theme change invalidates layout and paint") {
    for (bool onContext : {false, true}) {
        wb::Context ctx;
        auto& w = ctx.createWindow({});
        auto& x = w.root().add<Counting>(); ctx.update(0);
        int before = x.n;
        wb::test::clearRedraw(ctx);
        if (onContext) ctx.setTheme(wb::themes::light()); else x.setTheme(wb::themes::light());
        CHECK(ctx.needsRedraw());
        ctx.update(0);
        CHECK(x.n == before + 1);
    }
}

TEST_CASE("setTag re-resolves without animating and invalidates") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{0,0,0,255}, .transitionSeconds = 1.0f});
    t->rule({"", "hot"}, {.background = wb::Color{200,0,0,255}});
    ctx.setTheme(t);
    auto& x = w.root().add<Counting>(); ctx.update(0);
    int before = x.n;
    wb::test::clearRedraw(ctx);
    x.setTag("hot");
    CHECK(x.style().background.r == 200);
    CHECK(ctx.needsRedraw());
    ctx.update(0.1);
    CHECK(x.style().background.r == 200);
    CHECK(x.n == before + 1);
}

TEST_CASE("StylePatch clear flags remove shadow and skin and win over values") {
    wb::Style s;
    s.shadow = wb::Shadow{}; s.skin = wb::NineSlice{};
    wb::StylePatch{.clearShadow = true, .clearSkin = true}.applyTo(s);
    CHECK_FALSE(s.shadow.has_value()); CHECK_FALSE(s.skin.has_value());
    wb::StylePatch{.shadow = wb::Shadow{{0, 1}, 2, {}}}.applyTo(s);
    CHECK(s.shadow.has_value());
    wb::StylePatch{.shadow = wb::Shadow{}, .clearShadow = true}.applyTo(s);
    CHECK_FALSE(s.shadow.has_value());
}
