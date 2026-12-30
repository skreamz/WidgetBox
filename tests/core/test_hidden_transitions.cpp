#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

// Style transitions of a widget that is not drawn (Widget::drawn): they advance with time, and ask
// for no redraw and no layout pass, unless a layout still counts their size.

using doctest::Approx;

namespace {

constexpr wb::Color kRed{200, 0, 0, 255};
constexpr wb::Color kBlue{0, 0, 200, 255};

// MSVC rejects the gnu:: attribute (C5030), so it is spelled for gcc and clang only.
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// As large as its padding, with one style part.
class Box : public wb::Widget {
public:
    std::string_view typeName() const override { return "Box"; }
    const wb::Style& part() const { return partStyle(0); }
    int measured = 0;

protected:
    WB_TEST_NOINLINE wb::Size measure(wb::Size) override {
        ++measured;
        const wb::Insets p = style().padding;
        return {p.left + p.right, p.top + p.bottom};
    }
    WB_TEST_NOINLINE std::span<const std::string_view> styleParts() const override {
        static constexpr std::array<std::string_view, 1> kParts{"mark"};
        return kParts;
    }
};

// As large as its largest child, hidden ones too: it keeps their room.
class Reserve : public wb::Widget {
protected:
    WB_TEST_NOINLINE wb::Size measure(wb::Size available) override {
        wb::Size s{0, 0};
        for (const auto& c : children()) {
            const wb::Size k = c->measureCached(available);
            s = {std::max(s.w, k.w), std::max(s.h, k.h)};
        }
        return s;
    }
    WB_TEST_NOINLINE void arrange(wb::Rect r) override {
        wb::Widget::arrange(r);
        for (const auto& c : children())
            if (c->visible()) c->arrangeCached(r);
    }
};

// Boxes are red, disabled ones blue, over a second. With `grows` also 10 against 30 of padding.
std::shared_ptr<wb::Theme> boxTheme(bool grows = false) {
    const wb::Easing linear{wb::Ease::Linear};
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    wb::StylePatch on{.background = kRed, .transitionSeconds = 1.f, .transitionEase = linear};
    wb::StylePatch off{.background = kBlue};
    if (grows) {
        on.padding = wb::Insets{5, 5, 5, 5};
        off.padding = wb::Insets{15, 15, 15, 15};
    }
    t->rule({"Box"}, on);
    t->rule({.type = "Box", .states = wb::WidgetStates{wb::WidgetState::Disabled}}, off);
    return t;
}

struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& page = win.root().add<wb::Column>();
    wb::Column& menu = page.add<wb::Column>();
    Box& box = menu.add<Box>();
    Box& below = page.add<Box>();

    explicit Rig(bool grows = false) {
        ctx.setTheme(boxTheme(grows));
        ctx.update(0);
    }
    // Whether an update that takes `dt` leaves a redraw asked for.
    bool asks(double dt) {
        wb::test::clearRedraw(ctx);
        ctx.update(dt);
        return ctx.needsRedraw();
    }
};

}  // namespace

TEST_CASE("a transition of a hidden widget asks for no redraw and advances") {
    for (const bool byAncestor : {false, true}) {
        CAPTURE(byAncestor);
        Rig f;
        wb::Widget& hidden = byAncestor ? static_cast<wb::Widget&>(f.menu) : f.box;
        f.box.setEnabled(false);
        CHECK(f.asks(0.25));  // drawn: it does
        CHECK(f.asks(0.25));
        CHECK(f.box.style().background.r == 100);
        hidden.setVisible(false);
        f.ctx.update(0);  // lays out without it
        CHECK_FALSE(f.asks(0.25));
        CHECK(f.box.style().background.r == 50);
        // Shown again it goes on from there, and is seen to.
        hidden.setVisible(true);
        f.ctx.update(0);
        CHECK(f.box.style().background.r == 50);
        CHECK(f.asks(0.125));
        CHECK(f.box.style().background.r == 25);
        CHECK(f.asks(0.2));  // the last frame
        CHECK(f.box.style().background == kBlue);
        CHECK_FALSE(f.asks(0.1));
    }
}

TEST_CASE("a transition that starts on a hidden widget asks for no redraw") {
    Rig f;
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.box.setEnabled(false);
    CHECK_FALSE(f.asks(0.5));
    CHECK(f.box.style().background.r == 100);
    CHECK_FALSE(f.asks(1));
    CHECK(f.box.style().background == kBlue);
    // Ended before it is shown: the end state, with the one frame that shows it.
    wb::test::clearRedraw(f.ctx);
    f.menu.setVisible(true);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0.1);
    CHECK(f.box.style().background == kBlue);
    CHECK_FALSE(f.asks(0.1));
}

TEST_CASE("a hidden widget's transition of layout values asks for no layout") {
    for (const bool byAncestor : {false, true}) {
        CAPTURE(byAncestor);
        Rig f(true);
        wb::Widget& hidden = byAncestor ? static_cast<wb::Widget&>(f.menu) : f.box;
        REQUIRE(f.box.bounds().h == 10);
        hidden.setVisible(false);
        f.ctx.update(0);
        f.box.setEnabled(false);
        const int before = f.box.measured;
        CHECK_FALSE(f.asks(0.25));
        CHECK_FALSE(f.asks(0.25));
        CHECK(f.box.style().padding.top == Approx(10));
        CHECK(f.box.measured == before);
        // Shown in the middle: at the size it has by then, not the one it was hidden with.
        hidden.setVisible(true);
        f.ctx.update(0);
        CHECK(f.box.bounds().h == Approx(20));
        CHECK(f.asks(0.25));
        CHECK(f.box.bounds().h == Approx(25));
        // Ended while hidden: the same.
        hidden.setVisible(false);
        f.ctx.update(0);
        CHECK_FALSE(f.asks(1));
        hidden.setVisible(true);
        f.ctx.update(0);
        CHECK(f.box.bounds().h == Approx(30));
    }
}

TEST_CASE("a hidden widget whose parent keeps its room still lays out while it grows") {
    Rig f(true);
    auto& reserve = f.page.add<Reserve>();
    auto& kept = reserve.add<Box>();
    kept.setVisible(false);
    f.ctx.update(0);
    REQUIRE(reserve.bounds().h == 10);
    kept.setEnabled(false);
    CHECK(f.asks(0.25));
    CHECK(reserve.bounds().h == Approx(15));
    CHECK(f.asks(0.25));
    CHECK(reserve.bounds().h == Approx(20));
    CHECK(f.asks(1));
    CHECK(reserve.bounds().h == Approx(30));
    CHECK_FALSE(f.asks(0.1));
}

TEST_CASE("a TabView's hidden page still lays out while it grows") {
    Rig f(true);
    auto& tabs = f.page.add<wb::TabView>();
    tabs.addPage<Box>(wb::TabInfo{.text = "One"});
    auto& hidden = tabs.addPage<Box>(wb::TabInfo{.text = "Two"});
    f.ctx.update(1);  // the tab bar's own transitions end
    REQUIRE_FALSE(hidden.visible());
    REQUIRE_FALSE(f.asks(0.1));
    const float h = tabs.bounds().h;
    hidden.setEnabled(false);
    CHECK(f.asks(0.25));
    CHECK(tabs.bounds().h - h == Approx(5));
    CHECK(f.asks(1));
    CHECK(tabs.bounds().h - h == Approx(20));
    CHECK_FALSE(f.asks(0.1));
}

TEST_CASE("a widget scaled to nothing asks for a redraw only when its size changes") {
    for (const bool grows : {false, true}) {
        CAPTURE(grows);
        Rig f(grows);
        f.menu.setRenderTransform({.scale = {0, 0}});
        f.ctx.update(0);
        const float y = f.below.bounds().y;
        f.box.setEnabled(false);
        // Its room is still there, so what lies below it moves.
        CHECK(f.asks(0.5) == grows);
        CHECK(f.below.bounds().y - y == Approx(grows ? 10 : 0));
        f.menu.setRenderTransform({});
        CHECK(f.asks(0.25));
    }
}

TEST_CASE("a transition at opacity 0 or in a playing exit still asks for redraws") {
    Rig f;
    f.menu.setOpacity(0);
    f.box.setEnabled(false);
    f.ctx.update(0.1);
    CHECK(f.asks(0.1));  // drawn, by Widget::drawn's rule
    f.menu.setOpacity(1);
    // A ghost: its animation is in its delay, so the redraws are the box's.
    auto out = std::make_shared<wb::Animation>();
    out->tracks.push_back({.property = wb::AnimProperty::Opacity, .duration = 10,
                           .keys = {wb::AnimationKey{.at = 0, .value = 1}, wb::AnimationKey{.at = 1, .value = 0}}});
    out->delay = 5;
    auto t = std::make_shared<wb::Theme>(*boxTheme());
    t->rule({"Column"}, {.onDisappear = out});
    f.ctx.setTheme(t);
    f.box.setEnabled(true);
    f.ctx.update(2);
    f.menu.setVisible(false);
    REQUIRE(f.menu.exiting());
    f.box.setEnabled(false);
    f.ctx.update(0.1);
    CHECK(f.asks(0.1));
    CHECK(f.box.style().background.r == 160);
}

TEST_CASE("a theme transition asks for no redraw for a hidden widget") {
    // The rest of the window blends too, so this counts the requests: as many as without the boxes.
    auto requests = [](bool boxes) {
        Rig f;
        f.menu.setVisible(false);
        if (!boxes) f.box.remove();
        f.ctx.update(0);
        auto next = boxTheme();
        next->rule({"Box"}, {.background = kBlue});
        f.ctx.setTheme(next, 1.f);
        f.ctx.update(0.1);
        const std::uint64_t before = wb::TestAccess::redrawRequests(f.ctx);
        f.ctx.update(0.1);
        const std::uint64_t n = wb::TestAccess::redrawRequests(f.ctx) - before;
        if (boxes) {
            CHECK(f.box.style().background != kRed);
            CHECK(f.box.style().background != kBlue);
            f.ctx.update(1);
            CHECK(f.box.style().background == kBlue);
        }
        return n;
    };
    const std::uint64_t without = requests(false);
    CHECK(without > 0);
    CHECK(requests(true) == without);
}

TEST_CASE("a part's transition asks for no redraw on a hidden widget") {
    Rig f;
    auto t = boxTheme();
    t->rule({"Box"}, {.background = kRed, .transitionSeconds = 0.f});
    t->rule({.type = "Box", .part = "mark"}, {.background = kRed, .transitionSeconds = 1.f});
    t->rule({.type = "Box", .states = wb::WidgetStates{wb::WidgetState::Disabled}, .part = "mark"},
            {.background = kBlue});
    f.ctx.setTheme(t);
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.box.setEnabled(false);
    CHECK_FALSE(f.asks(0.5));
    CHECK(f.box.part().background != kRed);
    CHECK(f.box.part().background != kBlue);
    CHECK_FALSE(f.asks(1));
    CHECK(f.box.part().background == kBlue);
}

TEST_CASE("reduced motion and a frozen subtree with hidden widgets") {
    Rig f;
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.menu.setTimeScale(0);
    f.box.setEnabled(false);
    CHECK_FALSE(f.asks(0.5));
    CHECK(f.box.style().background == kRed);  // held
    f.ctx.setReducedMotionOverride(true);
    CHECK_FALSE(f.asks(0.1));
    CHECK(f.box.style().background == kBlue);
}
