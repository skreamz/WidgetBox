#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;

namespace {

// Places w on a Canvas at r (anchors 0, offsets as the rect).
void place(wb::Widget& w, wb::Rect r) {
    auto& lp = w.layout();
    lp.offsets = {r.x, r.y, r.x + r.w, r.y + r.h};
}

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

}  // namespace

TEST_CASE("effect parameters are sanitised") {
    wb::Effects e{.spread = wb::SpreadEffect{.radius = kNaN, .strength = 9},
                  .color = wb::ColorEffect{.amount = 2},
                  .deform = wb::DeformEffect{.speed = kInf, .gridX = 0, .gridY = 10000}};
    wb::detail::sanitize(e);
    CHECK(e.spread->radius == 8);
    CHECK(e.spread->strength == 4);
    CHECK(e.color->amount == 1);
    CHECK(e.deform->speed == 1);
    CHECK(e.deform->gridX == 1);
    CHECK(e.deform->gridY == 64);

    wb::Effects f{.spread = wb::SpreadEffect{.radius = -3}, .color = wb::ColorEffect{.amount = -1},
                  .backdrop = wb::BackdropBlur{.radius = 500}};
    wb::detail::sanitize(f);
    CHECK(f.spread->radius == 0);
    CHECK(f.color->amount == 0);
    CHECK(f.backdrop->radius == 64);

    wb::Effects g{.spread = wb::SpreadEffect{.radius = 500, .offset = {kNaN, 2}},
                  .deform = wb::DeformEffect{.amplitude = -kInf, .phase = kNaN},
                  .shader = wb::CustomShader{.params = {kNaN, 3}}};
    wb::detail::sanitize(g);
    CHECK(g.spread->radius == 64);
    CHECK(g.spread->offset == wb::Vec2{0, 2});
    CHECK(g.deform->amplitude == 4);
    CHECK(g.deform->phase == 0);
    CHECK(g.shader->params[0] == 0);
    CHECK(g.shader->params[1] == 3);

    // A widget's override is sanitised too.
    wb::Widget w;
    w.setEffects(wb::Effects{.spread = wb::SpreadEffect{.radius = -3}});
    CHECK(w.effects().spread->radius == 0);
}

TEST_CASE("the effect predicates") {
    CHECK_FALSE(wb::Effects{}.any());
    CHECK_FALSE(wb::Effects{}.needsLayer());
    CHECK(wb::Effects{.isolate = true}.needsLayer());
    CHECK(wb::Effects{.backdrop = wb::BackdropBlur{}}.any());
    CHECK_FALSE(wb::Effects{.backdrop = wb::BackdropBlur{}}.needsLayer());
    CHECK(wb::Effects{.spread = wb::SpreadEffect{}}.needsLayer());
    CHECK(wb::Effects{.deform = wb::DeformEffect{}}.timeDriven());
    CHECK_FALSE(wb::Effects{.deform = wb::DeformEffect{.speed = 0}}.timeDriven());
    CHECK(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Shine}}.timeDriven());
    CHECK_FALSE(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Tint}}.timeDriven());
    CHECK(wb::Effects{.shader = wb::CustomShader{}}.timeDriven());
    CHECK_FALSE(wb::Effects{.spread = wb::SpreadEffect{}}.timeDriven());
}

TEST_CASE("an override wins over the theme and nullopt restores it") {
    wb::Context ctx;
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Widget"}, {.spread = wb::SpreadEffect{.radius = 4}});
    ctx.setTheme(t);
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& x = win.root().add<wb::Widget>();
    ctx.update(0);
    REQUIRE(x.effects().spread);
    CHECK(x.effects().spread->radius == 4);

    x.setEffects(wb::Effects{.isolate = true});
    CHECK_FALSE(x.effects().spread);
    CHECK(x.effects().isolate);

    x.setEffects(std::nullopt);
    REQUIRE(x.effects().spread);
    CHECK(x.effects().spread->radius == 4);
    CHECK_FALSE(x.effects().isolate);
}

TEST_CASE("clearEffects clears the effects before the patch's own fields") {
    wb::Theme t(wb::themes::darkTokens());
    t.rule({"Widget"}, {.spread = wb::SpreadEffect{.radius = 4}, .isolate = true});
    t.rule({"Widget", "x"}, {.deform = wb::DeformEffect{}, .clearEffects = true});
    const wb::Style s = t.resolve("Widget", "x", {});
    CHECK_FALSE(s.effects.spread);
    CHECK_FALSE(s.effects.isolate);
    CHECK(s.effects.deform);
    const wb::Style plain = t.resolve("Widget", "", {});
    CHECK(plain.effects.spread);
    CHECK(plain.effects.isolate);
    CHECK_FALSE(plain.effects.deform);
}

TEST_CASE("a hover rule's glow applies only while hovered") {
    wb::Context ctx;
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Widget", "", wb::WidgetState::Hovered}, {.spread = wb::SpreadEffect{.color = {255, 0, 0, 255}, .radius = 6}});
    ctx.setTheme(t);
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& x = win.root().add<wb::Widget>();
    ctx.update(0);
    CHECK_FALSE(x.effects().spread);
    wb::test::setState(x, wb::WidgetState::Hovered);
    ctx.update(1);
    REQUIRE(x.effects().spread);
    CHECK(x.effects().spread->kind == wb::SpreadKind::Glow);
    CHECK(x.effects().spread->radius == 6);
    wb::test::setState(x, wb::WidgetState::Normal);
    ctx.update(1);
    CHECK_FALSE(x.effects().spread);
}

TEST_CASE("lerp blends the same kind and snaps different kinds") {
    const wb::Effects a{.spread = wb::SpreadEffect{.color = {0, 0, 0, 255}, .radius = 4}};
    const wb::Effects b{.spread = wb::SpreadEffect{.color = {200, 100, 0, 255}, .radius = 12}};
    const wb::Effects mid = wb::lerp(a, b, 0.5f);
    REQUIRE(mid.spread);
    CHECK(mid.spread->radius == Approx(8));
    CHECK(mid.spread->color == wb::lerp(wb::Color{0, 0, 0, 255}, wb::Color{200, 100, 0, 255}, 0.5f));

    const wb::Effects outline{.spread = wb::SpreadEffect{.kind = wb::SpreadKind::Outline, .radius = 2}};
    CHECK(wb::lerp(a, outline, 0.4f).spread->kind == wb::SpreadKind::Glow);
    CHECK(wb::lerp(a, outline, 0.4f).spread->radius == 4);
    CHECK(wb::lerp(a, outline, 0.5f).spread->kind == wb::SpreadKind::Outline);
    CHECK(wb::lerp(a, outline, 0.5f).spread->radius == 2);

    // An unset side snaps at 0.5.
    const wb::Effects none{};
    CHECK(wb::lerp(a, none, 0.4f).spread);
    CHECK_FALSE(wb::lerp(a, none, 0.5f).spread);
    CHECK_FALSE(wb::lerp(none, a, 0.4f).spread);
    CHECK(wb::lerp(none, a, 0.5f).spread);
    CHECK(wb::lerp(none, wb::Effects{.isolate = true}, 0.5f).isolate);
    CHECK_FALSE(wb::lerp(none, wb::Effects{.isolate = true}, 0.4f).isolate);

    // A backdrop's corner radius blends between two lengths, and snaps at 0.5 when one side is
    // negative (the style's radius): a blend through -1 would mean nothing.
    const wb::Effects r4{.backdrop = wb::BackdropBlur{.cornerRadius = 4}};
    const wb::Effects r12{.backdrop = wb::BackdropBlur{.cornerRadius = 12}};
    const wb::Effects styled{.backdrop = wb::BackdropBlur{.cornerRadius = -1}};
    CHECK(wb::lerp(r4, r12, 0.25f).backdrop->cornerRadius == Approx(6));
    CHECK(wb::lerp(r12, styled, 0.25f).backdrop->cornerRadius == 12);
    CHECK(wb::lerp(r12, styled, 0.75f).backdrop->cornerRadius == -1);
    CHECK(wb::lerp(styled, r12, 0.25f).backdrop->cornerRadius == -1);
    CHECK(wb::lerp(styled, r12, 0.75f).backdrop->cornerRadius == 12);
    CHECK(wb::lerp(styled, wb::Effects{.backdrop = wb::BackdropBlur{.cornerRadius = -3}}, 0.5f).backdrop->cornerRadius <
          0);

    // NaN t is 0, as Style lerp.
    CHECK(wb::lerp(a, b, kNaN) == a);

    // Style lerp carries the effects.
    wb::Style sa, sb;
    sa.effects = a;
    sb.effects = b;
    CHECK(wb::lerp(sa, sb, 0.5f).effects.spread->radius == Approx(8));
}

TEST_CASE("inkBounds grows by the spread and the deform") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& x = canvas.add<wb::Widget>();
    place(x, {100, 100, 100, 40});
    ctx.update(0);
    REQUIRE(x.bounds() == wb::Rect{100, 100, 100, 40});
    CHECK(x.inkBounds() == wb::Rect{100, 100, 100, 40});

    x.setEffects(wb::Effects{.spread = wb::SpreadEffect{.radius = 8}});
    CHECK(x.inkBounds() == wb::Rect{76, 76, 148, 88});

    x.setEffects(wb::Effects{.spread = wb::SpreadEffect{.kind = wb::SpreadKind::Outline, .radius = 3}});
    CHECK(x.inkBounds() == wb::Rect{97, 97, 106, 46});

    x.setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Wobble, .amplitude = 5}});
    CHECK(x.inkBounds() == wb::Rect{95, 95, 110, 50});

    // DropShadow adds the offset's length; ScalePulse the half-diagonal times amplitude/100.
    x.setEffects(wb::Effects{.spread = wb::SpreadEffect{.kind = wb::SpreadKind::DropShadow, .radius = 2,
                                                        .offset = {3, 4}}});
    CHECK(x.inkBounds() == wb::Rect{89, 89, 122, 62});
    x.setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::ScalePulse, .amplitude = 10}});
    const float grow = std::hypot(50.f, 20.f) * 0.1f;
    CHECK(x.inkBounds().x == Approx(100 - grow));
    CHECK(x.inkBounds().w == Approx(100 + 2 * grow));

    // The spread is drawn inside the pulsing composite, so the pulse scales it too: the reach is
    // spread + (half-diagonal + spread) * amplitude / 100.
    x.setEffects(wb::Effects{.spread = wb::SpreadEffect{.radius = 2},
                             .deform = wb::DeformEffect{.kind = wb::DeformKind::ScalePulse, .amplitude = 10}});
    const float both = 6 + (std::hypot(50.f, 20.f) + 6) * 0.1f;
    CHECK(x.inkBounds().x == Approx(100 - both));
    CHECK(x.inkBounds().w == Approx(100 + 2 * both));
}

TEST_CASE("a time-driven effect ticks while drawn and stops when hidden") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& x = win.root().add<wb::Widget>();
    ctx.update(0);
    ctx.paintWindow(win);
    CHECK_FALSE(x.isTicking());

    x.setEffects(wb::Effects{.deform = wb::DeformEffect{}});
    CHECK(x.isTicking());
    wb::test::clearRedraw(ctx);
    ctx.update(0.016f);
    CHECK(x.isTicking());
    CHECK(ctx.needsRedraw());  // every tick requests a redraw
    ctx.paintWindow(win);

    x.setVisible(false);
    ctx.update(0.016f);
    CHECK_FALSE(x.isTicking());
    wb::test::clearRedraw(ctx);
    ctx.update(0.016f);
    CHECK_FALSE(ctx.needsRedraw());

    // Drawn again: the next paint starts it again.
    x.setVisible(true);
    ctx.update(0.016f);
    ctx.paintWindow(win);
    CHECK(x.isTicking());

    // No longer time-driven: it stops.
    x.setEffects(wb::Effects{.deform = wb::DeformEffect{.speed = 0}});
    ctx.update(0.016f);
    CHECK_FALSE(x.isTicking());

    // A theme's time-driven effect ticks once painted.
    x.setEffects(std::nullopt);
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Widget"}, {.colorEffect = wb::ColorEffect{.kind = wb::ColorEffectKind::Shine}});
    ctx.setTheme(t);
    ctx.update(0.016f);
    ctx.paintWindow(win);
    CHECK(x.isTicking());
}

TEST_CASE("a scrolled-out wobbling widget stops needing redraws") {
    struct View : wb::Canvas {
        bool clipsChildren() const override { return true; }
    };
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& view = canvas.add<View>();
    place(view, {0, 0, 200, 100});
    auto& x = view.add<wb::Canvas>();
    place(x, {20, 20, 60, 30});
    x.setEffects(wb::Effects{.deform = wb::DeformEffect{}});
    auto frame = [&] {
        wb::test::clearRedraw(ctx);
        ctx.update(0.016f);
        const bool redraw = ctx.needsRedraw();
        ctx.paintWindow(win);
        return redraw;
    };
    CHECK(frame());
    CHECK(frame());
    CHECK(x.isTicking());

    // Scrolled out of the view (still visible and laid out): culled by the clip, so not drawn.
    place(x, {20, 300, 60, 30});
    ctx.update(0);
    ctx.paintWindow(win);
    frame();  // its step still sees the paint before the move
    frame();  // this one sees none since: the tick is dropped
    CHECK_FALSE(x.isTicking());
    CHECK_FALSE(frame());
    CHECK_FALSE(frame());

    // Scrolled back in: the next paint starts it again.
    place(x, {20, 20, 60, 30});
    ctx.update(0);
    ctx.paintWindow(win);
    CHECK(x.isTicking());
    CHECK(frame());
}

TEST_CASE("an effect tick leaves the widget's own ticks alone") {
    struct Ticker : wb::Widget {
        int ticks = 0;
        int limit = 2;
        void begin() { startTicking(); }
        bool tick(float) override { return ++ticks < limit; }
    };
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& x = win.root().add<Ticker>();
    ctx.update(0);
    x.setEffects(wb::Effects{.deform = wb::DeformEffect{}});
    REQUIRE(x.isTicking());
    CHECK(x.ticks == 0);  // the effect does not call tick()
    x.begin();
    for (int i = 0; i < 4; ++i) {
        ctx.update(0.016f);
        ctx.paintWindow(win);  // an effect ticks while painted
    }
    CHECK(x.ticks == 2);  // its own tick stopped after returning false
    CHECK(x.isTicking());  // the effect still ticks
    x.setEffects(std::nullopt);
    ctx.update(0.016f);
    CHECK_FALSE(x.isTicking());
}

TEST_CASE("hashNoise matches its reference values") {
    // The same triples are checked on the GPU (the GLSL port of the hash).
    CHECK(wb::detail::hashNoise(0, 0, 0) == 8379828.f / 16777216.f);
    CHECK(wb::detail::hashNoise(12, 34, 7) == 16371221.f / 16777216.f);
    CHECK(wb::detail::hashNoise(4000000000u, 1, 123456789) == 7499729.f / 16777216.f);
    for (std::uint32_t i = 0; i < 1000; ++i) {
        const float v = wb::detail::hashNoise(i, i * 7u, 3);
        CHECK(v >= 0.f);
        CHECK(v < 1.f);
    }
}

TEST_CASE("deformOffset follows the formulas") {
    const wb::Size sz{200, 100};
    const float twoPi = 6.28318530718f;
    SUBCASE("wobble") {
        const wb::DeformEffect d{.kind = wb::DeformKind::Wobble, .amplitude = 4, .frequency = 1.5f, .speed = 1,
                                 .phase = 0.25f};
        const wb::Vec2 o = wb::detail::deformOffset(d, {0.2f, 0.6f}, sz, 0.5f, 2);
        CHECK(o.x == Approx(8 * std::sin(twoPi * (1.5f * 0.6f + 0.5f + 0.25f))));
        CHECK(o.y == Approx(8 * std::cos(twoPi * (1.5f * 0.2f + 0.5f + 0.25f))));
    }
    SUBCASE("ripple moves along the radius") {
        const wb::DeformEffect d{.kind = wb::DeformKind::Ripple, .amplitude = 3, .frequency = 2, .speed = 0};
        const wb::Vec2 o = wb::detail::deformOffset(d, {1.f, 0.5f}, sz, 0, 1);
        const float r = 100, bigR = std::hypot(100.f, 50.f);
        CHECK(o.x == Approx(3 * std::sin(twoPi * 2 * r / bigR)));
        CHECK(o.y == Approx(0));
        const wb::Vec2 c = wb::detail::deformOffset(d, {0.5f, 0.5f}, sz, 0, 1);
        CHECK(c == wb::Vec2{0, 0});
    }
    SUBCASE("scale pulse scales about the centre") {
        const wb::DeformEffect d{.kind = wb::DeformKind::ScalePulse, .amplitude = 10, .speed = 1};
        const wb::Vec2 o = wb::detail::deformOffset(d, {1.f, 1.f}, sz, 0.25f, 3);
        CHECK(o.x == Approx(100 * 0.1f));
        CHECK(o.y == Approx(50 * 0.1f));
        const wb::Vec2 in = wb::detail::deformOffset(d, {0.f, 0.5f}, sz, 0.25f, 3);
        CHECK(in.x == Approx(-10));
    }
}

TEST_CASE("serial is unique and never reused") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 100}});
    auto* a = &win.root().add<wb::Widget>();
    const std::uint64_t first = a->serial();
    CHECK(first != 0);
    CHECK(first != win.root().serial());
    a->remove();
    ctx.update(0);
    auto& b = win.root().add<wb::Widget>();
    CHECK(b.serial() != first);
    CHECK(b.serial() > first);
    CHECK(b.serial() == b.serial());
}

TEST_CASE("nextShaderId hands out distinct valid ids") {
    const wb::ShaderId a = wb::detail::nextShaderId();
    const wb::ShaderId b = wb::detail::nextShaderId();
    CHECK(a != wb::ShaderId::Invalid);
    CHECK(b != wb::ShaderId::Invalid);
    CHECK(static_cast<std::uint32_t>(b) > static_cast<std::uint32_t>(a));
}

TEST_CASE("shader names resolve through the context") {
    wb::Context ctx;
    CHECK(ctx.shaderByName("tint") == wb::ShaderId::Invalid);
    ctx.registerShaderName("tint", wb::ShaderId{7});
    ctx.registerShaderName("glass", wb::ShaderId{8});
    CHECK(ctx.shaderByName("tint") == wb::ShaderId{7});
    CHECK(ctx.shaderByName("glass") == wb::ShaderId{8});
    CHECK(ctx.shaderByName("Tint") == wb::ShaderId::Invalid);
    ctx.registerShaderName("tint", wb::ShaderId{9});  // replaces
    CHECK(ctx.shaderByName("tint") == wb::ShaderId{9});
    ctx.registerShaderName("tint", wb::ShaderId::Invalid);  // removes
    CHECK(ctx.shaderByName("tint") == wb::ShaderId::Invalid);
    ctx.registerShaderName("", wb::ShaderId{3});  // ignored
    CHECK(ctx.shaderByName("") == wb::ShaderId::Invalid);
}
