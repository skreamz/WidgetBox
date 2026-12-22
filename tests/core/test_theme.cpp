#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/widgets.hpp"

TEST_CASE("specificity: tag beats type, state beats tag") {
    wb::Theme t(wb::themes::dark()->tokens());
    t.rule({"Button"}, {.background = wb::Color{1,0,0,255}});
    t.rule({"", "danger"}, {.background = wb::Color{2,0,0,255}});
    t.rule({"Button", "", wb::WidgetState::Hovered}, {.background = wb::Color{3,0,0,255}});
    CHECK(t.resolve("Button", "", {}).background.r == 1);
    CHECK(t.resolve("Button", "danger", {}).background.r == 2);
    CHECK(t.resolve("Button", "danger", wb::WidgetState::Hovered).background.r == 3);
}

TEST_CASE("equal specificity resolves by insertion order") {
    wb::Theme t(wb::themes::dark()->tokens());
    t.rule({"Button"}, {.background = wb::Color{1,0,0,255}});
    t.rule({"Button"}, {.background = wb::Color{9,0,0,255}});
    CHECK(t.resolve("Button", "", {}).background.r == 9);
    CHECK(t.resolve("Label", "", {}).background.a == 0);
}

TEST_CASE("selector specificity and matching") {
    wb::Selector s{"Button", "x", wb::WidgetState::Hovered | wb::WidgetState::Pressed};
    CHECK(s.specificity() == 1 + 10 + 200);
    CHECK(s.matches("Button", "x", wb::WidgetState::Hovered | wb::WidgetState::Pressed | wb::WidgetState::Focused));
    CHECK_FALSE(s.matches("Button", "x", wb::WidgetState::Hovered));
    CHECK_FALSE(s.matches("Label", "x", wb::WidgetState::Hovered | wb::WidgetState::Pressed));
}

TEST_CASE("WidgetState flags combine into a WidgetStates mask") {
    using wb::WidgetState;
    using wb::WidgetStates;
    wb::Selector s{"Button", "", WidgetState::Hovered | WidgetState::Pressed};
    CHECK(s.states == (WidgetState::Hovered | WidgetState::Pressed));
    WidgetState h = WidgetState::Hovered;  // non-constant operands too
    wb::Selector t{"Button", "", h | WidgetState::Pressed | WidgetState::Focused};
    CHECK(t.states.bits() == 7);
    static_assert(std::is_same_v<decltype(WidgetState::Hovered | WidgetState::Pressed), WidgetStates>);
    static_assert((WidgetState::Hovered | WidgetState::Pressed).bits() == 3);
    // Integers convert only explicitly, keeping the defined bits.
    static_assert(!std::is_convertible_v<int, WidgetStates>);
    static_assert(!std::is_convertible_v<bool, WidgetStates>);
    static_assert(!std::is_convertible_v<WidgetStates, std::uint8_t>);
    static_assert(WidgetStates{std::uint8_t{0xFF}}.bits() == WidgetStates::kAllBits);
    std::uint8_t dynamicMask = 4;
    CHECK((WidgetStates{dynamicMask} | WidgetState::Hovered).bits() == 5);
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
    t->rule({"Widget", "", wb::WidgetState::Hovered}, {.background = wb::Color{200,200,200,255}});
    ctx.setTheme(t);
    auto& x = w.root().add<wb::Widget>(); ctx.update(0);
    wb::test::setState(x, wb::WidgetState::Hovered);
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
        auto base = th->resolve("Button", "", {});
        CHECK(base.background == p.surfaceRaised);
        CHECK(base.padding.left == 12); CHECK(base.padding.top == 6);
        CHECK(base.shadow.has_value());
        CHECK(base.transitionSeconds == doctest::Approx(0.12));
        auto hov = th->resolve("Button", "", wb::WidgetState::Hovered);
        CHECK(hov.background == (dark ? lerp(p.surfaceRaised, wb::Color{255,255,255,255}, 0.06f)
                                      : lerp(p.surfaceRaised, wb::Color{0,0,0,255}, 0.04f)));
        CHECK(hov.background != base.background);
        auto pr = th->resolve("Button", "", wb::WidgetState::Pressed);
        CHECK(pr.background == lerp(p.surfaceRaised, dark ? wb::Color{255,255,255,255} : wb::Color{0,0,0,255}, 0.12f));
        CHECK(pr.foreground == p.text);
        auto dis = th->resolve("Button", "", wb::WidgetState::Disabled);
        CHECK(dis.foreground == p.textMuted); CHECK_FALSE(dis.shadow.has_value());
        CHECK(th->resolve("Button", "primary", {}).border == p.primary);
        CHECK(th->resolve("Button", "danger", {}).background == p.danger);
        CHECK(th->resolve("Panel", "", {}).padding.left == 12);
        CHECK(th->resolve("Label", "", {}).background.a == 0);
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
        for (wb::WidgetStates st : {wb::WidgetStates{wb::WidgetState::Hovered}, wb::WidgetStates{wb::WidgetState::Pressed}}) {
            CAPTURE(int{st.bits()});
            auto danger = th->resolve("Button", "danger", st);
            CHECK(danger.background.r > danger.background.g);
            CHECK(danger.background.r > danger.background.b);
            CHECK(danger.foreground == p.onPrimary);
            auto primary = th->resolve("Button", "primary", st);
            CHECK(primary.background.b > primary.background.r);
            CHECK(primary.background.b > primary.background.g);
            CHECK(primary.foreground == p.onPrimary);
        }
        CHECK(th->resolve("Button", "danger", wb::WidgetState::Hovered).background == hoverOf(p.danger));
        CHECK(th->resolve("Button", "primary", wb::WidgetState::Hovered).background == hoverOf(p.primary));
        const wb::Color pressToward = dark ? wb::Color{255, 255, 255, 255} : wb::Color{0, 0, 0, 255};
        CHECK(th->resolve("Button", "danger", wb::WidgetState::Pressed).background == lerp(p.danger, pressToward, 0.12f));
        CHECK(th->resolve("Button", "primary", wb::WidgetState::Pressed).background == lerp(p.primary, pressToward, 0.12f));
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
    CHECK(t->resolve("Button", "primary", {}).background == brand);
    CHECK(t->resolve("Button", "primary", wb::WidgetState::Hovered).background == lerp(brand, wb::Color{255, 255, 255, 255}, 0.06f));
    auto plain = t->resolve("Button", "", {});
    CHECK(plain.background.a > 0);
    CHECK(plain.padding.left > 0);
    CHECK(plain.padding.top > 0);
    // Users can extend it in place.
    t->rule({"Button", "brand"}, {.background = wb::Color{1, 2, 3, 255}});
    CHECK(t->resolve("Button", "brand", {}).background == wb::Color{1, 2, 3, 255});
    // Copying a built-in theme gives an independent, mutable theme.
    auto copy = std::make_shared<wb::Theme>(*wb::themes::dark());
    copy->rule({"Label"}, {.foreground = brand});
    CHECK(copy->resolve("Label", "", {}).foreground == brand);
    CHECK(wb::themes::dark()->resolve("Label", "", {}).foreground != brand);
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
    t->rule({"Widget", "", wb::WidgetState::Disabled}, {.background = wb::Color{100,0,0,255}});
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
        t->rule({"Widget", "", wb::WidgetState::Hovered}, {.background = wb::Color{200,0,0,255}});
        ctx.setTheme(t);
        auto& x = w.root().add<wb::Widget>(); ctx.update(0);
        wb::test::setState(x, wb::WidgetState::Hovered);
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

namespace {
constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kGreen{0, 255, 0, 255};
constexpr wb::Color kBlue{0, 0, 255, 255};
constexpr wb::Color kWhite{255, 255, 255, 255};
constexpr wb::Color kBlack{0, 0, 0, 255};
}  // namespace

TEST_CASE("relative mixes tint the colour that lower-specificity rules produced") {
    wb::Theme t(wb::themes::darkTokens());
    t.rule({"Button"}, {.background = kRed});
    t.rule({"Button", "x"}, {.background = kBlue});
    t.rule({"Button", "", wb::WidgetState::Hovered}, {.backgroundMix = wb::ColorMix{kWhite, 0.5f}});
    CHECK(t.resolve("Button", "x", wb::WidgetState::Hovered).background == lerp(kBlue, kWhite, 0.5f));
    CHECK(t.resolve("Button", "", wb::WidgetState::Hovered).background == lerp(kRed, kWhite, 0.5f));
    CHECK(t.resolve("Button", "x", {}).background == kBlue);
}

TEST_CASE("mixes run after every absolute field of the same patch and clean their amount") {
    wb::Style s;
    s.background = kRed; s.foreground = kRed; s.border = kRed;
    wb::StylePatch{.background = kBlue, .foreground = kBlue, .border = kBlue,
                   .backgroundMix = wb::ColorMix{kWhite, 0.5f},
                   .foregroundMix = wb::ColorMix{kBlack, 0.25f},
                   .borderMix = wb::ColorMix{kGreen, 1.0f}}.applyTo(s);
    CHECK(s.background == lerp(kBlue, kWhite, 0.5f));
    CHECK(s.foreground == lerp(kBlue, kBlack, 0.25f));
    CHECK(s.border == kGreen);
    wb::Style n;
    n.background = kRed;
    wb::StylePatch{.backgroundMix = wb::ColorMix{kWhite, std::numeric_limits<float>::quiet_NaN()}}.applyTo(n);
    CHECK(n.background == kRed);
    wb::StylePatch{.backgroundMix = wb::ColorMix{kWhite, -3.f}}.applyTo(n);
    CHECK(n.background == kRed);
    wb::StylePatch{.backgroundMix = wb::ColorMix{kWhite, 7.f}}.applyTo(n);
    CHECK(n.background == kWhite);
    CHECK(wb::ColorMix{kWhite, 0.5f} == wb::ColorMix{kWhite, 0.5f});
    CHECK_FALSE(wb::ColorMix{kWhite, 0.5f} == wb::ColorMix{kWhite, 0.25f});
    CHECK(wb::FocusRing{kRed, 3, 1} == wb::FocusRing{kRed, 3, 1});
    CHECK_FALSE(wb::FocusRing{kRed, 3, 1} == wb::FocusRing{kRed, 3, 0});
}

TEST_CASE("built-in hover and press tint every button tag") {
    for (bool dark : {true, false}) {
        CAPTURE(dark);
        auto th = dark ? wb::themes::dark() : wb::themes::light();
        auto& p = th->tokens().palette;
        const wb::Color hoverToward = dark ? kWhite : kBlack;
        const float hoverAmount = dark ? 0.06f : 0.04f;
        for (std::string_view tag : {"", "primary", "danger"}) {
            CAPTURE(tag);
            const wb::Color base = th->resolve("Button", tag, {}).background;
            CHECK(th->resolve("Button", tag, wb::WidgetState::Hovered).background == lerp(base, hoverToward, hoverAmount));
            // Press goes the theme's own way (dark: toward white), over hover.
            CHECK(th->resolve("Button", tag, wb::WidgetState::Pressed).background == lerp(base, hoverToward, 0.12f));
            CHECK(th->resolve("Button", tag, wb::WidgetState::Hovered | wb::WidgetState::Pressed).background ==
                  lerp(lerp(base, hoverToward, hoverAmount), hoverToward, 0.12f));
            if (!tag.empty())
                for (wb::WidgetStates st : {wb::WidgetStates{}, wb::WidgetStates{wb::WidgetState::Hovered},
                                            wb::WidgetStates{wb::WidgetState::Pressed},
                                            wb::WidgetState::Hovered | wb::WidgetState::Pressed}) {
                    CAPTURE(int{st.bits()});
                    CHECK(th->resolve("Button", tag, st).foreground == p.onPrimary);
                }
        }
    }
}

TEST_CASE("resolve defaults the focus ring and font family from the tokens") {
    auto tokens = wb::themes::darkTokens();
    tokens.fontFamily = "Brand";
    wb::Theme t(tokens);
    auto s = t.resolve("Anything", "", {});
    CHECK(s.fontFamily == "Brand");
    CHECK(s.focusRing == wb::FocusRing{tokens.palette.focusRing, 2, 0});
    t.rule({"Label"}, {.focusRing = wb::FocusRing{kRed, 3, 1}, .fontFamily = "Inter SemiBold"});
    auto l = t.resolve("Label", "", {});
    CHECK(l.fontFamily == "Inter SemiBold");
    CHECK(l.focusRing == wb::FocusRing{kRed, 3, 1});
}

TEST_CASE("style lerp: the focus ring interpolates, fontFamily snaps at 0.5") {
    wb::Style a, b;
    a.focusRing = {kBlack, 2, 0};
    b.focusRing = {kWhite, 4, 2};
    a.fontFamily = "A"; b.fontFamily = "B";
    auto m = lerp(a, b, 0.25f);
    CHECK(m.focusRing.color == lerp(kBlack, kWhite, 0.25f));
    CHECK(m.focusRing.width == doctest::Approx(2.5));
    CHECK(m.focusRing.offset == doctest::Approx(0.5));
    CHECK(m.fontFamily == "A");
    CHECK(lerp(a, b, 0.5f).fontFamily == "B");
}

namespace {
struct Recorder : wb::MonoTestFont {
    std::vector<std::string>* families;
    explicit Recorder(std::vector<std::string>* f) : families(f) {}
    wb::Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                     const wb::TextOptions& opts) override {
        families->emplace_back(family);
        return MonoTestFont::measure(utf8, family, size, scale, opts);
    }
    wb::GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                       const wb::TextOptions& opts) override {
        families->emplace_back(family);
        return MonoTestFont::shape(utf8, family, size, scale, opts);
    }
};
}  // namespace

TEST_CASE("fontFamily in the style reaches the font provider") {
    for (bool custom : {false, true}) {
        CAPTURE(custom);
        std::vector<std::string> families;
        wb::Context ctx;
        ctx.setFontProvider(std::make_unique<Recorder>(&families));
        auto t = wb::themes::fromTokens(wb::themes::darkTokens());
        if (custom) t->rule({"Label"}, {.fontFamily = "Inter SemiBold"});
        ctx.setTheme(t);
        auto& w = ctx.createWindow({.size{200, 100}});
        w.root().add<wb::Label>("Hi");
        ctx.update(0);
        ctx.paintWindow(w);
        REQUIRE_FALSE(families.empty());
        const std::string expected = custom ? "Inter SemiBold" : t->tokens().fontFamily;
        for (const auto& f : families) CHECK(f == expected);
    }
}

TEST_CASE("part rules match only parts") {
    wb::Theme t(wb::themes::darkTokens());
    t.rule({"Checkbox", "", {}, "indicator"}, {.radius = 3});
    CHECK(t.resolve("Checkbox", "", {}, "indicator").radius == 3);
    CHECK(t.resolve("Checkbox", "", {}).radius == 0);
    t.rule({"Checkbox"}, {.radius = 9});
    CHECK(t.resolve("Checkbox", "", {}, "indicator").radius == 3);
    CHECK(t.resolve("Checkbox", "", {}).radius == 9);
    wb::Selector s{"Checkbox", "", {}, "indicator"};
    CHECK(s.specificity() == 1);
    CHECK(s.matches("Checkbox", "", {}, "indicator"));
    CHECK_FALSE(s.matches("Checkbox", "", {}));
    CHECK_FALSE(wb::Selector{"Checkbox"}.matches("Checkbox", "", {}, "indicator"));
}

namespace {
struct PartProbe : wb::Widget {
    std::string_view typeName() const override { return "Probe"; }
    const wb::Style& knob() const { return partStyle(0); }
protected:
    std::span<const std::string_view> styleParts() const override {
        static constexpr std::array<std::string_view, 1> parts{"knob"};
        return parts;
    }
};
}  // namespace

TEST_CASE("partStyle animates with the widget state on its own duration") {
    const wb::Color a{0, 0, 0, 255}, b{200, 0, 0, 255};
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = std::make_shared<wb::Theme>(wb::themes::darkTokens());
    t->rule({"Probe"}, {.background = a, .transitionSeconds = 0});
    t->rule({"Probe", "", wb::WidgetState::Hovered}, {.background = b});
    t->rule({"Probe", "", {}, "knob"}, {.background = a, .transitionSeconds = 0.2f});
    t->rule({"Probe", "", wb::WidgetState::Hovered, "knob"}, {.background = b});
    ctx.setTheme(t);
    auto& x = w.root().add<PartProbe>();
    CHECK(x.knob().background == a);  // resolved lazily
    ctx.update(0);
    wb::test::setState(x, wb::WidgetState::Hovered);
    ctx.update(0.1);
    CHECK(x.style().background == b);
    CHECK(x.knob().background.r > a.r);
    CHECK(x.knob().background.r < b.r);
    wb::test::clearRedraw(ctx);
    ctx.update(0.2);
    CHECK(x.knob().background == b);
    CHECK(ctx.needsRedraw());
    // Snapped with the widget.
    x.setTag("other");
    wb::test::setState(x, {});
    x.setTag("");
    CHECK(x.knob().background == a);
}

TEST_CASE("a theme mutated after setTheme re-resolves on the next update without animating") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = wb::themes::fromTokens(wb::themes::darkTokens());
    ctx.setTheme(t);
    auto& b = w.root().add<Counting>();
    ctx.update(0);
    int before = b.n;
    t->rule({"Widget"}, {.radius = 9, .transitionSeconds = 1.0f});
    wb::test::clearRedraw(ctx);
    ctx.update(0);
    CHECK(b.style().radius == 9);
    CHECK(ctx.needsRedraw());
    CHECK(b.n == before + 1);
    auto& btn = w.root().add<wb::Button>("x");
    ctx.update(0);
    t->rule({"Button"}, {.radius = 9});
    ctx.update(0);
    CHECK(btn.style().radius == 9);
}

TEST_CASE("mutating the theme mid-transition snaps to the new style") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = wb::themes::fromTokens(wb::themes::darkTokens());
    ctx.setTheme(t);
    auto& b = w.root().add<wb::Button>("x");
    ctx.update(0);
    wb::test::setState(b, wb::WidgetState::Hovered);
    ctx.update(0.05);
    REQUIRE(b.style().background != t->resolve("Button", "", wb::WidgetState::Hovered).background);  // mid-transition
    t->rule({"Button", "", wb::WidgetState::Hovered}, {.background = kGreen});
    ctx.update(0);
    CHECK(b.style().background == kGreen);
    ctx.update(0.2);
    CHECK(b.style().background == kGreen);
}

TEST_CASE("assign on a theme in use re-resolves its widgets on the next update") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = std::make_shared<wb::Theme>(wb::themes::darkTokens());
    t->rule({"Widget"}, {.radius = 1});
    auto& x = w.root().add<wb::Widget>();
    ctx.update(0);
    x.setTheme(t);
    CHECK(x.style().radius == 1);
    auto u = std::make_shared<wb::Theme>(wb::themes::darkTokens());
    u->rule({"Widget"}, {.radius = 5, .transitionSeconds = 1.0f});
    t->assign(*u);
    ctx.update(0);
    CHECK(x.style().radius == 5);
}

TEST_CASE("assign keeps identity and renews the generation") {
    auto t = std::make_shared<wb::Theme>(wb::themes::darkTokens());
    const wb::Theme* id = t.get();
    auto g0 = t->generation();
    wb::Theme other(wb::themes::lightTokens());
    other.rule({"Label"}, {.radius = 4});
    t->assign(other);
    CHECK(t.get() == id);
    CHECK(t->generation() != g0);
    CHECK(t->generation() != other.generation());
    CHECK(t->tokens().isLight);
    CHECK(t->resolve("Label", "", {}).radius == 4);
    auto g1 = t->generation();
    t->rule({"Label"}, {.radius = 6});
    auto g2 = t->generation();
    CHECK(g2 != g1);
    t->setTokens(wb::themes::darkTokens());
    auto g3 = t->generation();
    CHECK(g3 != g2);
    CHECK_FALSE(t->tokens().isLight);
    t->clearRules();
    CHECK(t->generation() != g3);
    CHECK(t->resolve("Label", "", {}).radius == 0);
}

TEST_CASE("copies get a fresh generation") {
    wb::Theme a(wb::themes::darkTokens());
    a.rule({"Label"}, {.radius = 4});
    wb::Theme b(a);
    CHECK(b.generation() != a.generation());
    CHECK(b.resolve("Label", "", {}).radius == 4);
    wb::Theme c(wb::themes::lightTokens());
    auto gc = c.generation();
    c = a;
    CHECK(c.generation() != gc);
    CHECK(c.generation() != a.generation());
    CHECK(c.resolve("Label", "", {}).radius == 4);
    CHECK_FALSE(c.tokens().isLight);
}

TEST_CASE("generations differ across distinct themes") {
    wb::Theme a(wb::themes::darkTokens()), b(wb::themes::darkTokens());
    CHECK(a.generation() != b.generation());
    CHECK(wb::themes::dark()->generation() != wb::themes::light()->generation());
}

TEST_CASE("each widget reports its own Role") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{100, 100}});
    auto& root = win.root();
    using R = wb::Role;
    const std::vector<std::pair<const wb::Widget*, R>> expected{
        {&root, R::Window},
        {&root.add<wb::Widget>(), R::Generic},
        {&root.add<wb::Panel>(), R::Panel},
        {&root.add<wb::Label>("l"), R::Label},
        {&root.add<wb::Button>("b"), R::Button},
        {&root.add<wb::Image>(wb::TextureId{1}, wb::Size{1, 1}), R::Image},
        {&root.add<wb::Checkbox>("c"), R::Checkbox},
        {&root.add<wb::Radio>("r"), R::Radio},
        {&root.add<wb::Slider>(), R::Slider},
        {&root.add<wb::ProgressBar>(), R::ProgressBar},
        {&root.add<wb::TextField>(), R::TextField},
        {&root.add<wb::Dropdown>(), R::Dropdown},
        {&root.add<wb::ScrollArea>(), R::ScrollArea},
        {&root.add<wb::Separator>(), R::Separator},
        {&win.overlay().add<wb::Popup>(), R::Popup}};
    std::vector<R> seen;
    for (const auto& [w, role] : expected) {
        CAPTURE(w->typeName());
        CHECK(w->role() == role);
        CHECK(std::find(seen.begin(), seen.end(), role) == seen.end());
        seen.push_back(role);
    }
}

namespace {
// A base whose constructor resolves the style before the derived part list exists.
struct EagerBase : wb::Widget {
    EagerBase() { (void)style(); }
    std::string_view typeName() const override { return "Eager"; }
};
struct EagerKnob : EagerBase {
    static constexpr std::array<std::string_view, 1> kParts{"knob"};
    std::span<const std::string_view> styleParts() const override { return kParts; }
    const wb::Style& knob() const { return partStyle(0); }
};
}  // namespace

TEST_CASE("parts resolve even when the style was first resolved in a base constructor") {
    wb::Context ctx;
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    th->rule({"Eager", "", {}, "knob"}, {.background = kRed});
    th->rule({"Eager", "", wb::WidgetState::Hovered, "knob"}, {.background = kWhite});
    ctx.setTheme(th);
    auto& win = ctx.createWindow({.size{100, 100}});
    auto& k = win.root().add<EagerKnob>();
    CHECK(k.knob().background == kRed);
    ctx.update(0);
    wb::test::setState(k, wb::WidgetState::Hovered);
    ctx.update(1);
    CHECK(k.knob().background == kWhite);
}

namespace {
// The largest per-channel difference (RGB) between two colours.
int channelDelta(wb::Color a, wb::Color b) {
    auto d = [](std::uint8_t x, std::uint8_t y) { return x > y ? x - y : y - x; };
    return std::max({d(a.r, b.r), d(a.g, b.g), d(a.b, b.b)});
}
constexpr int kMinContrast = 20;  // a track against the surfaces it sits on
constexpr int kMinPressDelta = 16;  // press against hover and rest
}  // namespace

TEST_CASE("built-in Slider track and ProgressBar track stand out from surface and background") {
    for (bool dark : {true, false}) {
        CAPTURE(dark);
        auto th = dark ? wb::themes::dark() : wb::themes::light();
        auto& p = th->tokens().palette;
        const wb::Color slider = th->resolve("Slider", "", {}, "track").background;
        const wb::Color bar = th->resolve("ProgressBar", "", {}).background;
        for (wb::Color under : {p.surface, p.background}) {
            CHECK(channelDelta(slider, under) >= kMinContrast);
            CHECK(channelDelta(bar, under) >= kMinContrast);
        }
        CHECK(slider.a == 255);
        CHECK(bar.a == 255);
    }
}

TEST_CASE("built-in press differs clearly from hover and from rest") {
    for (bool dark : {true, false}) {
        CAPTURE(dark);
        auto th = dark ? wb::themes::dark() : wb::themes::light();
        struct Case { const char* type; const char* tag; wb::WidgetStates extra; const char* part; };
        const Case cases[] = {{"Button", "", {}, ""},        {"Button", "primary", {}, ""},
                              {"Button", "danger", {}, ""},  {"Dropdown", "", {}, ""},
                              {"Checkbox", "", {}, "indicator"}, {"Checkbox", "", wb::WidgetState::Checked, "indicator"},
                              {"Radio", "", {}, "indicator"},    {"Radio", "", wb::WidgetState::Checked, "indicator"}};
        for (const Case& c : cases) {
            CAPTURE(c.type);
            CAPTURE(c.tag);
            CAPTURE(int{c.extra.bits()});
            auto bg = [&](wb::WidgetStates st) {
                return th->resolve(c.type, c.tag, st | c.extra, c.part).background;
            };
            const wb::Color rest = bg({}), hover = bg(wb::WidgetState::Hovered), press = bg(wb::WidgetState::Pressed),
                            both = bg(wb::WidgetState::Hovered | wb::WidgetState::Pressed);
            CHECK(channelDelta(both, hover) >= kMinPressDelta);
            CHECK(channelDelta(both, rest) >= kMinPressDelta);
            CHECK(channelDelta(press, rest) >= kMinPressDelta);
        }
    }
}

TEST_CASE("built-in disabled indicators and Slider parts look muted") {
    for (bool dark : {true, false}) {
        CAPTURE(dark);
        auto th = dark ? wb::themes::dark() : wb::themes::light();
        auto& p = th->tokens().palette;
        for (const char* type : {"Checkbox", "Radio"}) {
            CAPTURE(type);
            const auto on = th->resolve(type, "", wb::WidgetState::Checked | wb::WidgetState::Disabled, "indicator");
            CHECK(on.background == p.border);
            CHECK(on.border == p.border);
            CHECK(on.foreground == p.textMuted);
            const auto off = th->resolve(type, "", wb::WidgetState::Hovered | wb::WidgetState::Disabled, "indicator");
            CHECK(off.border == p.border);
        }
        CHECK(th->resolve("Slider", "", wb::WidgetState::Disabled, "fill").background == p.textMuted);
        const auto thumb = th->resolve("Slider", "", wb::WidgetState::Disabled, "thumb");
        CHECK(thumb.background == p.textMuted);
        CHECK(thumb.border == p.textMuted);
        CHECK_FALSE(thumb.shadow.has_value());
    }
}

TEST_CASE("built-in TextField and Dropdown placeholder and selection parts") {
    for (bool dark : {true, false}) {
        CAPTURE(dark);
        auto th = dark ? wb::themes::dark() : wb::themes::light();
        auto& p = th->tokens().palette;
        wb::Color sel = p.primary;
        sel.a = 0x66;
        CHECK(th->resolve("TextField", "", {}, "selection").background == sel);
        CHECK(th->resolve("TextField", "", {}, "placeholder").foreground == p.textMuted);
        CHECK(th->resolve("Dropdown", "", {}, "placeholder").foreground == p.textMuted);
    }
}

TEST_CASE("built-in Checkbox and Radio have a rounded focus ring") {
    for (bool dark : {true, false}) {
        auto th = dark ? wb::themes::dark() : wb::themes::light();
        for (const char* type : {"Checkbox", "Radio"}) {
            CAPTURE(type);
            CHECK(th->resolve(type, "", wb::WidgetState::Focused).radius == th->tokens().radiusSm);
            CHECK(th->resolve(type, "", {}).background.a == 0);  // the radius only shapes the ring
        }
    }
}

TEST_CASE("Theme::selectors lists every rule's selector in insertion order") {
    wb::Theme t{wb::ThemeTokens{}};
    CHECK(t.selectors().empty());
    t.rule({"Button", "primary", wb::WidgetState::Hovered}, {});
    t.rule({"Slider", "", {}, "thumb"}, {});
    const auto s = t.selectors();
    REQUIRE(s.size() == 2);
    CHECK(s[0].type == "Button");
    CHECK(s[0].tag == "primary");
    CHECK(s[0].states == wb::WidgetState::Hovered);
    CHECK(s[1].part == "thumb");
}

TEST_CASE("the default tokens reproduce the Layer 1 paddings") {
    for (auto th : {wb::themes::dark(), wb::themes::light()}) {
        CHECK(th->resolve("Button", "", {}).padding == wb::Insets{12, 6, 12, 6});
        CHECK(th->resolve("Panel", "", {}).padding == wb::Insets::all(12));
        CHECK(th->resolve("TextField", "", {}).padding == wb::Insets{8, 6, 8, 6});
        CHECK(th->resolve("Dropdown", "", {}).padding == wb::Insets{12, 6, 32, 6});
        CHECK(th->resolve("DropdownItem", "", {}).padding == wb::Insets{8, 5, 8, 5});
        CHECK(th->resolve("Tooltip", "", {}).padding == wb::Insets{8, 4, 8, 4});
    }
}

TEST_CASE("the editor density preset is denser") {
    auto heightOf = [](std::shared_ptr<const wb::Theme> th) {
        wb::Context ctx; auto& w = ctx.createWindow({});
        ctx.setTheme(th);
        auto& b = w.root().add<wb::Button>("OK");
        ctx.update(0);
        return b.measure({}).h;
    };
    CHECK(heightOf(wb::themes::dark()) == doctest::Approx(14 * 1.2 + 12));
    CHECK(heightOf(wb::themes::editorDark()) == doctest::Approx(12 * 1.2 + 6));
    CHECK(wb::themes::editorDark()->resolve("Panel", "", {}).padding == wb::Insets::all(6));
}

TEST_CASE("editorDark and editorLight are shared instances") {
    CHECK(wb::themes::editorDark() == wb::themes::editorDark());
    CHECK(wb::themes::editorLight() == wb::themes::editorLight());
    CHECK(wb::themes::editorDark() != wb::themes::dark());
    CHECK(wb::themes::editorLight()->tokens().isLight);
    CHECK(wb::themes::editorLight()->tokens().controlPadX == 8);
    CHECK(wb::themes::editorLight()->tokens().palette.scrim == wb::Color::fromHex(0x0000004D));
    CHECK(wb::themes::editorDark()->tokens().palette.scrim == wb::Color::fromHex(0x00000080));
}

TEST_CASE("a token change through a theme swap re-measures a Button") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 400}});
    ctx.setTheme(wb::themes::dark());
    auto& col = w.root().add<wb::Column>();
    auto& b = col.add<wb::Button>("OK");
    ctx.update(0);
    const float before = b.bounds().h;
    REQUIRE(b.measureCached({}).h == doctest::Approx(before));
    wb::ThemeTokens k = wb::themes::dark()->tokens();
    k.controlPadY = 1;
    ctx.setTheme(wb::themes::fromTokens(k));
    ctx.update(0);
    // Through layout: the Column measures the Button through measureCached, so a stale cache
    // would keep the old height.
    CHECK(b.bounds().h == doctest::Approx(before - 10));
    CHECK(b.measureCached({}).h == doctest::Approx(before - 10));
    CHECK(b.style().padding.top == 1);
}

TEST_CASE("lerp snaps overscroll at 0.5") {
    wb::Style a, b;
    a.overscroll = wb::Overscroll::Bounce;
    b.overscroll = wb::Overscroll::Stretch;
    CHECK(wb::Style{}.overscroll == wb::Overscroll::Platform);
    CHECK(lerp(a, b, 0.f).overscroll == wb::Overscroll::Bounce);
    CHECK(lerp(a, b, 0.49f).overscroll == wb::Overscroll::Bounce);
    CHECK(lerp(a, b, 0.5f).overscroll == wb::Overscroll::Stretch);
    CHECK(lerp(a, b, 1.f).overscroll == wb::Overscroll::Stretch);
    wb::Style s;
    wb::StylePatch{.overscroll = wb::Overscroll::Off}.applyTo(s);
    CHECK(s.overscroll == wb::Overscroll::Off);
    wb::StylePatch{}.applyTo(s);
    CHECK(s.overscroll == wb::Overscroll::Off);
}

TEST_CASE("every built-in theme styles the selection handle and the edit bar") {
    for (const auto& th : {wb::themes::dark(), wb::themes::light(), wb::themes::editorDark(), wb::themes::editorLight()}) {
        const auto& k = th->tokens();
        const auto handle = th->resolve("SelectionHandle", "", {});
        CHECK(handle.background.a > 0);
        CHECK(handle.background == k.palette.primary);
        CHECK(handle.radius == doctest::Approx(11));
        const auto bar = th->resolve("EditBar", "", {});
        const auto menu = th->resolve("Menu", "", {});
        CHECK(bar.background.a > 0);
        CHECK(bar.background == k.palette.surfaceRaised);
        CHECK(bar.radius == doctest::Approx(menu.radius));
        CHECK(bar.shadow == menu.shadow);
        const auto item = th->resolve("EditBar", "", {}, "item");
        CHECK(item.foreground == k.palette.text);
        CHECK(item.padding == wb::Insets{12, 8, 12, 8});
        const auto menuHover = th->resolve("MenuItem", "", wb::WidgetState::Hovered);
        CHECK(th->resolve("EditBar", "", wb::WidgetState::Hovered, "item").background == menuHover.background);
        CHECK(th->resolve("EditBar", "", wb::WidgetState::Pressed, "item").background == menuHover.background);
        CHECK(th->resolve("EditBar", "", {}, "separator").background.a > 0);
    }
}

// Item views are ScrollAreas of their own types, so a ScrollArea rule does not reach them: their
// scrollbar thumbs need rules of their own, or the bars paint transparent.
TEST_CASE("built-in item views draw ScrollArea's scrollbar thumbs") {
    for (auto th : {wb::themes::dark(), wb::themes::light(), wb::themes::editorDark(), wb::themes::editorLight()}) {
        for (wb::WidgetStates state : {wb::WidgetStates{}, wb::WidgetStates{wb::WidgetState::Hovered}}) {
            const wb::Style area = th->resolve("ScrollArea", "", state, "thumb");
            REQUIRE(area.background.a > 0);
            for (std::string_view view : {"ListView", "TreeView", "GridView", "TableBody"}) {
                CAPTURE(view);
                CAPTURE(int{state.bits()});
                const wb::Style s = th->resolve(view, "", state, "thumb");
                CHECK(s.background == area.background);
                CHECK(s.radius == area.radius);
            }
        }
    }
}

TEST_CASE("WidgetState is scoped and WidgetStates is a complete flags type") {
    using wb::WidgetState;
    using wb::WidgetStates;
    static_assert(!std::is_convertible_v<WidgetState, int>);  // scoped: no wb::Hovered
    constexpr WidgetStates mask = WidgetState::Checked | WidgetState::Focused;
    static_assert(mask.has(WidgetState::Checked));
    static_assert(!mask.has(WidgetState::Hovered));
    static_assert(mask.has(WidgetState::Normal));
    static_assert(mask.hasAll(WidgetState::Checked | WidgetState::Focused));
    static_assert(mask.any() && !WidgetStates{}.any());
    static_assert((mask & ~WidgetState::Checked) == WidgetState::Focused);
    static_assert((mask & WidgetState::Hovered) == WidgetState::Normal);
    static_assert((mask ^ WidgetState::Checked) == WidgetState::Focused);
    static_assert((~WidgetStates{}).bits() == WidgetStates::kAllBits);  // ~ keeps the defined flags
    static_assert(WidgetStates{} == WidgetState::Normal);
    WidgetStates m;
    m |= WidgetState::Disabled;
    m |= WidgetState::Hovered;
    CHECK(m == (WidgetState::Disabled | WidgetState::Hovered));
    m &= ~WidgetState::Hovered;
    CHECK(m == WidgetState::Disabled);
    m ^= WidgetState::Disabled;
    CHECK_FALSE(m.any());
    CHECK(static_cast<std::uint8_t>(mask) == 20);
    // A single flag, a combination and a stored mask all pass as a Selector's states.
    const wb::Selector one{"Button", "", WidgetState::Hovered};
    const wb::Selector two{"Button", "", WidgetState::Hovered | WidgetState::Pressed};
    const wb::Selector stored{"Button", "", mask};
    CHECK(one.specificity() == 101);
    CHECK(two.specificity() == 201);
    CHECK(stored.matches("Button", "", mask | WidgetState::Hovered));
    CHECK_FALSE(stored.matches("Button", "", WidgetState::Checked));
}

// Widget::setInheritedStates: a child styled by its parent's state.

namespace {

// An icon-like decoration: its own type for theme rules, never hit.
struct IconProbe : wb::Widget {
    IconProbe() { setHitTestVisible(false); }
    std::string_view typeName() const override { return "Icon"; }
    wb::Size measure(wb::Size) override { return {16, 16}; }
};

struct InheritRig {
    wb::Context ctx;
    wb::Window& win;
    std::shared_ptr<wb::Theme> t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    wb::Canvas* canvas = nullptr;
    wb::Button* button = nullptr;
    IconProbe* icon = nullptr;
    IconProbe* plain = nullptr;
    InheritRig() : win(ctx.createWindow({.size = {300, 200}})) {
        t->rule({"Icon", "heart"}, {.foreground = wb::Color{10, 0, 0, 255}});
        t->rule({"Icon", "heart", wb::WidgetState::Checked}, {.foreground = wb::Color{20, 0, 0, 255}});
        t->rule({"Icon", "heart", wb::WidgetState::Hovered}, {.foreground = wb::Color{30, 0, 0, 255}});
        t->rule({"Icon", "heart", wb::WidgetState::Pressed}, {.foreground = wb::Color{40, 0, 0, 255}});
        ctx.setTheme(t);
        canvas = &win.root().add<wb::Canvas>();
        button = &canvas->add<wb::Button>("Like");
        button->layout().offsets = {20, 20, 140, 60};
        button->setCheckable(true);
        icon = &button->add<IconProbe>();
        icon->setTag("heart");
        plain = &button->add<IconProbe>();
        plain->setTag("heart");
        ctx.update(0);
    }
    void pointer(wb::PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p});
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("inheritedStates: none by default, set and read back, chains") {
    wb::Widget w;
    CHECK(w.inheritedStates() == wb::WidgetStates{});
    CHECK(&w.setInheritedStates(wb::WidgetState::Checked | wb::WidgetState::Hovered) == &w);
    CHECK(w.inheritedStates() == (wb::WidgetState::Checked | wb::WidgetState::Hovered));
    w.setInheritedStates(wb::WidgetState::Checked);
    CHECK(w.inheritedStates() == wb::WidgetStates{wb::WidgetState::Checked});
}

TEST_CASE("inheritedStates: an icon in a checkable Button gets :checked rules when it is checked") {
    InheritRig f;
    f.icon->setInheritedStates(wb::WidgetState::Checked);
    f.ctx.update(0);
    CHECK(f.icon->style().foreground.r == 10);
    f.button->setChecked(true);
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 20);
    // A child that does not inherit keeps its own state.
    CHECK(f.plain->style().foreground.r == 10);
    // Its state() is its own: accessibility and code see no Checked.
    CHECK_FALSE(f.icon->state().has(wb::WidgetState::Checked));
    f.button->setChecked(false);
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 10);
    // Turning inheritance off restyles it from its own state.
    f.button->setChecked(true);
    f.ctx.update(1);
    REQUIRE(f.icon->style().foreground.r == 20);
    f.icon->setInheritedStates({});
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 10);
}

TEST_CASE("inheritedStates: a click on the Button checks it and restyles the icon") {
    InheritRig f;
    f.icon->setInheritedStates(wb::WidgetState::Checked);
    f.pointer(wb::PointerAction::Down, {80, 40});
    f.pointer(wb::PointerAction::Up, {80, 40});
    REQUIRE(f.button->checked());
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 20);
}

TEST_CASE("inheritedStates: hover and pressed are inherited when asked for") {
    InheritRig f;
    f.icon->setInheritedStates(wb::WidgetState::Hovered | wb::WidgetState::Pressed);
    f.pointer(wb::PointerAction::Move, {80, 40});
    REQUIRE(f.button->state().has(wb::WidgetState::Hovered));
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 30);
    CHECK(f.plain->style().foreground.r == 10);
    f.pointer(wb::PointerAction::Down, {80, 40});
    REQUIRE(f.button->state().has(wb::WidgetState::Pressed));
    f.ctx.update(1);
    // Hovered and Pressed both match; the later rule of equal specificity wins.
    CHECK(f.icon->style().foreground.r == 40);
    f.pointer(wb::PointerAction::Up, {80, 40});
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 30);
    // Checked is not asked for: a checked Button changes nothing.
    REQUIRE(f.button->checked());
    f.pointer(wb::PointerAction::Move, {250, 150});
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 10);
}

TEST_CASE("inheritedStates: the child's transition plays when the parent's state changes") {
    InheritRig f;
    f.t->rule({"Icon", "fade"}, {.background = wb::Color{0, 0, 0, 255}, .transitionSeconds = 1.0f});
    f.t->rule({"Icon", "fade", wb::WidgetState::Checked}, {.background = wb::Color{200, 0, 0, 255}});
    f.icon->setTag("fade");
    f.icon->setInheritedStates(wb::WidgetState::Checked);
    f.ctx.update(0);
    REQUIRE(f.icon->style().background.r == 0);
    f.button->setChecked(true);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.5);
    CHECK(f.icon->style().background.r == 100);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0.6);
    CHECK(f.icon->style().background.r == 200);
}

TEST_CASE("inheritedStates: the child's own state still counts, and only the parent's state is read") {
    InheritRig f;
    // A grandchild inheriting from a plain wrapper sees the wrapper's state, not the Button's.
    auto& wrap = f.button->add<wb::Row>();
    auto& deep = wrap.add<IconProbe>();
    deep.setTag("heart");
    deep.setInheritedStates(wb::WidgetState::Checked);
    f.icon->setInheritedStates(wb::WidgetState::Checked);
    f.button->setChecked(true);
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 20);
    CHECK(deep.style().foreground.r == 10);
    // Its own state still applies on top.
    wb::test::setState(deep, wb::WidgetState::Checked);
    f.ctx.update(1);
    CHECK(deep.style().foreground.r == 20);
}

TEST_CASE("inheritedStates: a moved child follows its new parent's state") {
    InheritRig f;
    auto& other = f.canvas->add<wb::Button>("Other");
    other.layout().offsets = {160, 20, 280, 60};
    other.setCheckable(true);
    f.icon->setInheritedStates(wb::WidgetState::Checked);
    f.button->setChecked(true);
    f.ctx.update(1);
    REQUIRE(f.icon->style().foreground.r == 20);
    CHECK(f.icon->moveTo(other));
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 10);
    other.setChecked(true);
    f.ctx.update(1);
    CHECK(f.icon->style().foreground.r == 20);
}
