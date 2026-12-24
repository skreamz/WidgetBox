// ScreenStack options: per-screen transitions, replace, translucent and pausing screens (gap 23).
#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// The overrides are never inlined: gcc -O3 otherwise devirtualizes a plain Column's calls to them
// speculatively and warns (-Warray-bounds) about the fields this subclass adds. MSVC rejects the
// gnu:: attribute (C5030), so it is spelled for gcc and clang only.
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

namespace {

using wb::GamepadButton;
using wb::Key;
using wb::ScreenOptions;
using wb::ScreenStack;
using wb::ScreenTransition;
using wb::SlideFrom;

void pad(wb::Context& c, wb::Window& w, GamepadButton b, bool down = true) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, down, 0, false});
    c.update(0);
}
void tapB(wb::Context& c, wb::Window& w) {
    pad(c, w, GamepadButton::B, true);
    pad(c, w, GamepadButton::B, false);
}
void key(wb::Context& c, wb::Window& w, Key k) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, {}});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, {}});
    c.update(0);
}
void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p, 0});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p, 0});
    c.update(0);
}

// A screen: a column of `n` buttons, counting their clicks and its own paints. typeName
// "TestScreen", so a theme rule can give it a disappear trigger.
struct Screen : wb::Column {
    std::vector<wb::Button*> items;
    int clicks = 0;
    int paints = 0;
    explicit Screen(int n = 2) {
        for (int i = 0; i < n; ++i) {
            auto& b = add<wb::Button>("item " + std::to_string(i));
            b.onClick([this] { ++clicks; });
            items.push_back(&b);
        }
    }
    WB_TEST_NOINLINE std::string_view typeName() const override { return "TestScreen"; }
    WB_TEST_NOINLINE void paintContent(wb::Painter& p) override {
        ++paints;
        wb::Column::paintContent(p);
    }
};

// Sets *flag when w is destroyed.
void watch(wb::Widget& w, bool& flag) {
    flag = false;
    w.destroyed.connect([&flag] { flag = true; });
}

// Whether the focused widget lies inside w.
bool focusInside(const wb::Window& win, const wb::Widget& w) {
    for (const wb::Widget* x = win.focusedWidget(); x; x = x->parent())
        if (x == &w) return true;
    return false;
}

// Opacity 1 to 0 over `seconds`, linear.
std::shared_ptr<wb::Animation> fadeOut(float seconds) {
    auto a = std::make_shared<wb::Animation>();
    a->name = "fade-out";
    a->tracks.push_back({.property = wb::AnimProperty::Opacity, .duration = seconds,
                         .keys = {wb::AnimationKey{.at = 0, .value = 1}, wb::AnimationKey{.at = 1, .value = 0}}});
    return a;
}

struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    ScreenStack& stack;
    Fixture() : win(ctx.createWindow({.size{300, 300}})), stack(win.root().add<ScreenStack>()) { ctx.update(0); }
    // Paints the window and returns how often `s` painted in it.
    int paintsOf(Screen& s) {
        const int before = s.paints;
        ctx.paintWindow(win);
        return s.paints - before;
    }
};

const ScreenTransition kSlide{ScreenTransition::Kind::Slide, 0.5f, wb::Ease::Linear};
const ScreenTransition kFade{ScreenTransition::Kind::Fade, 0.5f, wb::Ease::Linear};

}  // namespace

TEST_CASE("pushWith uses the screen's enter and pop its exit") {
    Fixture f;
    auto& a = f.stack.push<Screen>(2);
    f.ctx.update(0);
    auto& b = f.stack.pushWith<Screen>(ScreenOptions{.enter = kSlide, .exit = kFade}, 2);
    f.ctx.update(0.1f);
    CHECK(b.renderTransform().translate.x > 0.f);  // sliding in from the right
    CHECK(b.opacity() < 1.f);
    CHECK(a.visible());          // drawn under the incoming screen
    CHECK(a.opacity() == 1.f);   // a slide moves only the pushed screen
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK_FALSE(a.visible());
    CHECK(b.renderTransform().translate.x == 0.f);
    CHECK(b.opacity() == 1.f);

    bool gone = false;
    watch(b, gone);
    CHECK(f.stack.pop());
    f.ctx.update(0.1f);
    CHECK(b.renderTransform().translate.x == 0.f);  // a fade, not a slide
    CHECK(b.opacity() < 1.f);
    CHECK(a.opacity() < 1.f);  // cross-faded in
    CHECK_FALSE(gone);
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK(gone);
    CHECK(a.opacity() == 1.f);

    // The stack's own transition (Theme) still applies to a screen that names none.
    auto& c = f.stack.push<Screen>(1);
    f.ctx.update(0.1f);
    CHECK(c.opacity() == 1.f);
    CHECK(c.renderTransform().translate.x == 0.f);
    CHECK_FALSE(a.visible());
}

TEST_CASE("SlideFrom Top starts the screen above the stack") {
    struct Want {
        SlideFrom from;
        float x, y;  // the starting translation, in screen widths and heights
    };
    for (const Want want : {Want{SlideFrom::Top, 0, -1}, Want{SlideFrom::Left, -1, 0}, Want{SlideFrom::Bottom, 0, 1},
                            Want{SlideFrom::Right, 1, 0}}) {
        CAPTURE(static_cast<int>(want.from));
        Fixture f;
        auto& a = f.stack.push<Screen>(1);
        f.ctx.update(0);
        const ScreenTransition t{ScreenTransition::Kind::Slide, 1.f, wb::Ease::Linear, want.from};
        auto& b = f.stack.pushWith<Screen>(ScreenOptions{.enter = t, .exit = t}, 1);
        f.ctx.update(0);
        const wb::Rect r = b.bounds();
        REQUIRE(r.w > 0.f);
        REQUIRE(r.h > 0.f);
        const wb::Vec2 start = b.renderTransform().translate;
        CHECK(std::abs(start.x - want.x * r.w) < 0.01f);
        CHECK(std::abs(start.y - want.y * r.h) < 0.01f);
        f.ctx.update(2);
        f.ctx.update(0);
        CHECK(b.renderTransform().translate.x == 0.f);
        CHECK(b.renderTransform().translate.y == 0.f);

        // A pop mirrors it: the screen slides back out towards the same side.
        CHECK(f.stack.pop());
        f.ctx.update(0);
        f.ctx.update(0.5f);
        const wb::Vec2 mid = b.renderTransform().translate;
        CHECK(std::abs(mid.x - want.x * r.w * 0.5f) < 0.01f);
        CHECK(std::abs(mid.y - want.y * r.h * 0.5f) < 0.01f);
        CHECK(a.renderTransform().translate.x == 0.f);
        CHECK(a.renderTransform().translate.y == 0.f);
    }
}

TEST_CASE("replace swaps the top with one transition and one popped and pushed") {
    Fixture f;
    f.stack.setTransition(kFade);
    auto& a = f.stack.push<Screen>(2);
    auto& b = f.stack.push<Screen>(2);
    f.ctx.update(1);
    f.ctx.update(0);
    std::vector<wb::Widget*> pops, pushes;
    f.stack.popped.connect([&](wb::Widget& w) { pops.push_back(&w); });
    f.stack.pushed.connect([&](wb::Widget& w) { pushes.push_back(&w); });
    bool bGone = false;
    watch(b, bGone);

    auto& c = f.stack.replace<Screen>(3);
    CHECK(f.stack.depth() == 2);
    CHECK(f.stack.top() == &c);
    CHECK(pops == std::vector<wb::Widget*>{&b});
    CHECK(pushes == std::vector<wb::Widget*>{&c});
    f.ctx.update(0.1f);
    // One cross-fade from b to c; a stays hidden below.
    CHECK(b.visible());
    CHECK(b.opacity() < 1.f);
    CHECK(c.opacity() < 1.f);
    CHECK_FALSE(a.visible());
    CHECK(c.items[0]->hasFocus());
    CHECK_FALSE(bGone);
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK(bGone);
    CHECK(c.opacity() == 1.f);
    CHECK_FALSE(a.visible());

    // An existing widget replaces with its own enter; a replaced existing screen is hidden, kept.
    auto& d = f.win.root().add<Screen>(1);
    f.stack.replace(d, ScreenOptions{.enter = kSlide});
    CHECK(f.stack.top() == &d);
    CHECK(d.parent() == &f.stack);
    f.ctx.update(0.1f);
    CHECK(d.renderTransform().translate.x > 0.f);
    f.ctx.update(1);
    f.ctx.update(0);
    auto& e = f.stack.replace<Screen>(1);
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK(f.stack.top() == &e);
    CHECK(f.stack.depth() == 2);
    CHECK(d.parent() == &f.stack);
    CHECK_FALSE(d.visible());
    CHECK(pops == std::vector<wb::Widget*>{&b, &c, &d});
    CHECK(pushes == std::vector<wb::Widget*>{&c, &d, &e});

    // Back still pops to the screen below.
    tapB(f.ctx, f.win);
    CHECK(f.stack.top() == &a);
}

TEST_CASE("replace at depth 0 is a push") {
    Fixture f;
    std::vector<wb::Widget*> pops, pushes;
    f.stack.popped.connect([&](wb::Widget& w) { pops.push_back(&w); });
    f.stack.pushed.connect([&](wb::Widget& w) { pushes.push_back(&w); });
    auto& a = f.stack.replace<Screen>(1);
    CHECK(f.stack.depth() == 1);
    CHECK(f.stack.top() == &a);
    CHECK(pops.empty());
    CHECK(pushes == std::vector<wb::Widget*>{&a});
    f.ctx.update(0);
    CHECK(a.items[0]->hasFocus());

    // At depth 1 it swaps the only screen.
    bool aGone = false;
    watch(a, aGone);
    auto& b = f.stack.replaceWith<Screen>(ScreenOptions{.coversBelow = false}, 2);
    f.ctx.update(0);
    CHECK(aGone);
    CHECK(f.stack.depth() == 1);
    CHECK(f.stack.top() == &b);
    CHECK(pops == std::vector<wb::Widget*>{&a});
    CHECK(b.items[0]->hasFocus());
}

TEST_CASE("replace with a widget already on the stack does nothing") {
    Fixture f;
    auto& a = f.stack.push<Screen>(1);
    auto& b = f.win.root().add<Screen>(1);
    f.stack.push(b);
    f.ctx.update(0);
    std::vector<wb::Widget*> pops, pushes;
    f.stack.popped.connect([&](wb::Widget& w) { pops.push_back(&w); });
    f.stack.pushed.connect([&](wb::Widget& w) { pushes.push_back(&w); });
    f.stack.replace(a);  // below the top
    f.stack.replace(b);  // the top
    f.stack.replace(f.stack);
    CHECK(f.stack.depth() == 2);
    CHECK(f.stack.top() == &b);
    CHECK(pops.empty());
    CHECK(pushes.empty());
    f.ctx.update(0);
    CHECK(b.visible());
    CHECK_FALSE(a.visible());
    CHECK(b.items[0]->hasFocus());
}

TEST_CASE("replace and pop during a running transition finish it first") {
    Fixture f;
    f.stack.setTransition(kSlide);
    auto& x = f.stack.push<Screen>(1);
    auto& a = f.stack.push<Screen>(2);
    auto& b = f.stack.push<Screen>(2);
    f.ctx.update(1);
    f.ctx.update(0);
    bool aGone = false, bGone = false;
    watch(a, aGone);
    watch(b, bGone);

    // A replace during a pop's transition: the pop ends at once (b goes), then a slides away
    // under c.
    CHECK(f.stack.pop());
    f.ctx.update(0.1f);
    REQUIRE(b.visible());
    auto& c = f.stack.replace<Screen>(1);
    f.ctx.update(0.1f);
    CHECK(bGone);
    CHECK(f.stack.depth() == 2);
    CHECK(f.stack.top() == &c);
    CHECK(a.visible());  // exiting now
    CHECK(c.renderTransform().translate.x > 0.f);
    CHECK_FALSE(x.visible());
    bool cGone = false;
    watch(c, cGone);

    // A pop during the replace's transition: the replace ends at once (a goes), then c slides out.
    CHECK(f.stack.pop());
    f.ctx.update(0.1f);
    CHECK(aGone);
    CHECK(f.stack.top() == &x);
    CHECK(c.visible());
    CHECK(c.renderTransform().translate.x > 0.f);
    CHECK(x.visible());
    CHECK(x.renderTransform().translate.x == 0.f);
    CHECK_FALSE(cGone);
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK(cGone);
    CHECK(x.items[0]->hasFocus());
}

TEST_CASE("a translucent screen keeps the one below painted and without input") {
    Fixture f;
    auto& a = f.stack.push<Screen>(3);
    f.ctx.update(0);
    a.items[1]->focus();
    auto& p = f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 1);
    p.setHitTestVisible(false);  // a click beside its button would reach a, were a not excluded
    f.ctx.update(0);
    f.ctx.update(1);
    CHECK(f.stack.top() == &p);
    CHECK(a.visible());
    CHECK(a.opacity() == 1.f);
    CHECK(p.items[0]->hasFocus());
    CHECK(f.paintsOf(a) == 1);
    CHECK(f.paintsOf(p) == 1);

    // No pointer input and no focus reach a.
    const wb::Vec2 spot = a.items[2]->bounds().center();
    click(f.ctx, f.win, spot);
    CHECK(a.clicks == 0);
    for (int i = 0; i < 4; ++i) {
        key(f.ctx, f.win, Key::Tab);
        CHECK_FALSE(focusInside(f.win, a));
    }
    a.items[0]->focus();
    CHECK_FALSE(a.items[0]->hasFocus());

    // Still laid out: a button added below shows up with a size.
    auto& late = a.add<wb::Button>("late");
    f.ctx.update(0);
    CHECK(late.bounds().h > 0.f);
    CHECK(late.bounds().y > a.items[2]->bounds().y);

    // Back stays on the top: it pops p, and a takes input and its remembered focus again.
    tapB(f.ctx, f.win);
    CHECK(f.stack.top() == &a);
    CHECK(a.items[1]->hasFocus());
    click(f.ctx, f.win, spot);
    CHECK(a.clicks == 1);
}

TEST_CASE("two translucent screens keep everything painted down to the first that covers") {
    Fixture f;
    auto& low = f.stack.push<Screen>(3);
    auto& base = f.stack.push<Screen>(3);
    auto& mid = f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 2);
    auto& top = f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 1);
    mid.setHitTestVisible(false);
    top.setHitTestVisible(false);
    f.ctx.update(0);
    f.ctx.update(1);
    CHECK_FALSE(low.visible());
    CHECK(base.visible());
    CHECK(mid.visible());
    CHECK(f.paintsOf(low) == 0);
    CHECK(f.paintsOf(base) == 1);
    CHECK(f.paintsOf(mid) == 1);
    CHECK(f.paintsOf(top) == 1);
    click(f.ctx, f.win, base.items[2]->bounds().center());
    click(f.ctx, f.win, mid.items[1]->bounds().center());
    CHECK(base.clicks == 0);
    CHECK(mid.clicks == 0);
    CHECK(top.items[0]->hasFocus());

    // Popping the top: mid takes input, base stays painted under it.
    tapB(f.ctx, f.win);
    CHECK(f.stack.top() == &mid);
    CHECK(base.visible());
    CHECK_FALSE(low.visible());
    click(f.ctx, f.win, mid.items[1]->bounds().center());
    CHECK(mid.clicks == 1);
    click(f.ctx, f.win, base.items[2]->bounds().center());
    CHECK(base.clicks == 0);

    // A covering screen hides them all; popping it shows them again.
    auto& cover = f.stack.push<Screen>(1);
    bool coverGone = false;
    watch(cover, coverGone);
    f.ctx.update(0);
    CHECK_FALSE(mid.visible());
    CHECK_FALSE(base.visible());
    CHECK(f.paintsOf(base) == 0);
    f.stack.popTo(mid);
    f.ctx.update(0);
    CHECK(f.stack.top() == &mid);
    CHECK(base.visible());
    CHECK(mid.visible());
    CHECK_FALSE(low.visible());
    CHECK(coverGone);
}

TEST_CASE("a covering push over a translucent screen keeps its view until the transition ends") {
    Fixture f;
    auto& base = f.stack.push<Screen>(1);
    auto& p = f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 1);
    f.ctx.update(0);
    f.stack.pushWith<Screen>(ScreenOptions{.enter = kFade}, 1);
    f.ctx.update(0.1f);
    CHECK(p.visible());     // exiting
    CHECK(base.visible());  // still shown under it
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK_FALSE(p.visible());
    CHECK_FALSE(base.visible());

    // A translucent screen popped by a fade fades out alone over the one it showed.
    Fixture g;
    auto& b2 = g.stack.push<Screen>(1);
    auto& p2 = g.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false, .exit = kFade}, 1);
    g.ctx.update(0);
    CHECK(g.stack.pop());
    g.ctx.update(0.1f);
    CHECK(p2.opacity() < 1.f);
    CHECK(b2.opacity() == 1.f);
    // And pushed by a fade, it fades in alone.
    auto& p3 = g.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false, .enter = kFade}, 1);
    g.ctx.update(0.1f);
    CHECK(p3.opacity() < 1.f);
    CHECK(b2.opacity() == 1.f);
    CHECK(b2.visible());
    g.ctx.update(1);
    g.ctx.update(0);
    CHECK(b2.visible());
    CHECK(p3.opacity() == 1.f);
}

TEST_CASE("pauseBelow freezes the screens below and restores them when popped") {
    Fixture f;
    auto& hud = f.stack.push<Screen>(1);
    int ticks = 0;
    hud.onTick([&ticks](float) {
        ++ticks;
        return true;
    });
    hud.setTimeScale(0.5f);
    f.ctx.update(0.1f);
    REQUIRE(ticks > 0);

    auto& pause = f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false, .pauseBelow = true}, 1);
    CHECK(hud.timeScale() == 0.f);
    CHECK(pause.effectiveTimeScale() == 1.f);
    f.ctx.update(0.1f);
    const int frozenAt = ticks;
    for (int i = 0; i < 5; ++i) f.ctx.update(0.1f);
    CHECK(ticks == frozenAt);
    CHECK(hud.visible());

    // A translucent screen over the pause (without pauseBelow) keeps the HUD frozen.
    auto& confirm = f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 1);
    bool confirmGone = false;
    watch(confirm, confirmGone);
    f.ctx.update(0.1f);
    CHECK(hud.timeScale() == 0.f);
    CHECK(pause.timeScale() == 1.f);
    CHECK(ticks == frozenAt);
    f.stack.popTo(pause);
    f.ctx.update(0);
    CHECK(confirmGone);
    CHECK(hud.timeScale() == 0.f);
    CHECK(f.stack.top() == &pause);

    CHECK(f.stack.pop());
    CHECK(hud.timeScale() == 0.5f);  // its own scale back
    f.ctx.update(0.1f);
    CHECK(ticks > frozenAt);

    // A translucent screen without pauseBelow freezes nothing.
    f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 1);
    CHECK(hud.timeScale() == 0.5f);
}

TEST_CASE("pauseBelow is restored when the pausing screen is replaced or covered") {
    Fixture f;
    auto& hud = f.stack.push<Screen>(1);
    f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false, .pauseBelow = true}, 1);
    CHECK(hud.timeScale() == 0.f);
    // Replaced by another pausing screen: still frozen, the saved scale kept.
    auto& p2 = f.stack.replaceWith<Screen>(ScreenOptions{.coversBelow = false, .pauseBelow = true}, 1);
    f.ctx.update(0);
    CHECK(hud.timeScale() == 0.f);
    CHECK(hud.visible());
    // A covering screen over the pause hides the HUD; it stays frozen until the pause leaves.
    f.stack.push<Screen>(1);
    f.ctx.update(0);
    CHECK_FALSE(hud.visible());
    CHECK(hud.timeScale() == 0.f);
    f.stack.popTo(p2);
    f.ctx.update(0);
    CHECK(hud.visible());
    CHECK(hud.timeScale() == 0.f);
    // Replaced by a covering screen: the HUD gets 1 back.
    f.stack.replace<Screen>(1);
    f.ctx.update(0);
    CHECK(hud.timeScale() == 1.f);
    CHECK_FALSE(hud.visible());
}

TEST_CASE("a paused screen that leaves the stack still finishes its exit") {
    // An exit ghost runs on its subtree's animation time: one left frozen would never end.
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TestScreen"}, {.onDisappear = fadeOut(0.5f)});
    wb::Context ctx;
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& stack = win.root().add<ScreenStack>();
    ctx.update(0);
    const ScreenOptions pausing{.coversBelow = false, .pauseBelow = true};

    SUBCASE("removed by other code") {
        auto& hud = stack.push<Screen>(1);
        stack.pushWith<Screen>(pausing, 1);
        ctx.update(0);
        REQUIRE(hud.timeScale() == 0.f);
        bool gone = false;
        watch(hud, gone);
        hud.remove();
        REQUIRE(hud.exiting());
        ctx.update(0);
        ctx.update(1);
        ctx.update(0);
        CHECK(gone);
        CHECK(stack.depth() == 1);
    }
    SUBCASE("hidden by other code") {
        auto& hud = stack.push<Screen>(1);
        stack.pushWith<Screen>(pausing, 1);
        ctx.update(0);
        hud.setVisible(false);
        REQUIRE(hud.exiting());
        ctx.update(0);
        ctx.update(1);
        ctx.update(0);
        CHECK_FALSE(hud.exiting());
        CHECK_FALSE(hud.visible());
        CHECK(stack.depth() == 2);
    }
    SUBCASE("popped by popTo") {
        auto& base = stack.push<Screen>(1);
        auto& mid = stack.push<Screen>(1);
        auto& kept = win.root().add<Screen>(1);
        stack.push(kept);
        auto& pause = stack.pushWith<Screen>(pausing, 1);
        ctx.update(0);
        REQUIRE(kept.timeScale() == 0.f);
        bool midGone = false, pauseGone = false;
        watch(mid, midGone);
        watch(pause, pauseGone);
        stack.popTo(base);
        CHECK(kept.timeScale() == 1.f);
        ctx.update(0);
        ctx.update(1);
        ctx.update(0);
        CHECK(midGone);
        CHECK(pauseGone);
        CHECK(kept.parent() == &stack);
        CHECK_FALSE(kept.visible());
        CHECK_FALSE(kept.exiting());
    }
    SUBCASE("moved away") {
        auto& kept = win.root().add<Screen>(1);
        stack.push(kept);
        stack.pushWith<Screen>(pausing, 1);
        ctx.update(0);
        REQUIRE(kept.timeScale() == 0.f);
        kept.moveTo(win.root());
        CHECK(kept.timeScale() == 1.f);
        CHECK(stack.depth() == 1);
    }
    SUBCASE("the pausing screen replaced while the one below is translucent too") {
        auto& base = stack.push<Screen>(1);
        auto& mid = stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 1);
        stack.pushWith<Screen>(pausing, 1);
        ctx.update(0);
        REQUIRE(base.timeScale() == 0.f);
        REQUIRE(mid.timeScale() == 0.f);
        bool midGone = false;
        watch(mid, midGone);
        stack.popTo(base);  // mid leaves while frozen: its scale back, then removed
        ctx.update(0);
        ctx.update(1);
        ctx.update(0);
        CHECK(midGone);
        CHECK(base.timeScale() == 1.f);
        CHECK(stack.depth() == 1);
    }
}

TEST_CASE("push and push(Widget&) without options behave as before") {
    Fixture f;
    auto& a = f.stack.push<Screen>(2);
    auto& b = f.win.root().add<Screen>(2);
    f.stack.push(b);
    f.ctx.update(0);
    CHECK_FALSE(a.visible());
    CHECK(f.paintsOf(a) == 0);
    CHECK(a.timeScale() == 1.f);
    CHECK(b.items[0]->hasFocus());
    auto& c = f.stack.push<Screen>(1);
    f.ctx.update(0);
    CHECK_FALSE(b.visible());
    CHECK(b.parent() == &f.stack);
    CHECK(b.timeScale() == 1.f);
    CHECK(c.items[0]->hasFocus());
    tapB(f.ctx, f.win);
    tapB(f.ctx, f.win);
    CHECK(f.stack.top() == &a);
    CHECK_FALSE(b.visible());
    click(f.ctx, f.win, a.items[1]->bounds().center());
    CHECK(a.clicks == 1);
}

TEST_CASE("a Theme ghost of a translucent screen keeps the screens below shown only while it plays") {
    // Under the default Theme transition the leaving translucent screen plays its disappear
    // ghost while staying a child: once the ghost has played, what it showed below it hides.
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TestScreen"}, {.onDisappear = fadeOut(0.5f)});
    wb::Context ctx;
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& stack = win.root().add<ScreenStack>();
    ctx.update(0);
    auto& base = stack.push<Screen>(1);
    const auto paintsOfBase = [&] {
        const int before = base.paints;
        ctx.paintWindow(win);
        return base.paints - before;
    };

    SUBCASE("a covering push over it") {
        auto& p = stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 1);
        ctx.update(0);
        REQUIRE(base.visible());
        stack.push<Screen>(1);
        ctx.update(0);
        CHECK(p.exiting());
        CHECK(base.visible());  // shown while the ghost plays
        ctx.update(0.25f);
        CHECK(base.visible());
        ctx.update(1);
        ctx.update(0.016f);  // the stack's tick sees the ghost has played
        CHECK_FALSE(p.exiting());
        CHECK_FALSE(p.visible());
        CHECK(p.parent() == &stack);  // still on the stack, below
        CHECK_FALSE(base.visible());
        CHECK(paintsOfBase() == 0);
        // Popping back shows both again.
        CHECK(stack.pop());
        ctx.update(0);
        CHECK(p.visible());
        CHECK(base.visible());
    }
    SUBCASE("an existing translucent screen replaced by a covering one") {
        auto& p = win.root().add<Screen>(1);
        stack.push(p, ScreenOptions{.coversBelow = false});
        ctx.update(0);
        REQUIRE(base.visible());
        stack.replace<Screen>(1);
        ctx.update(0);
        CHECK(p.exiting());
        CHECK(base.visible());
        ctx.update(1);
        ctx.update(0.016f);  // the stack's tick sees the ghost has played
        CHECK_FALSE(p.exiting());
        CHECK(p.parent() == &stack);  // an existing screen is hidden, kept
        CHECK_FALSE(base.visible());
        CHECK(paintsOfBase() == 0);
    }
}

TEST_CASE("a translucent push closes the popups anchored in the screens it shows below") {
    Fixture f;
    auto& hud = f.stack.push<Screen>(2);
    f.ctx.update(0);
    auto& menu = f.win.overlay().add<wb::Popup>();
    menu.add<wb::Button>("entry");
    int closed = 0;
    menu.onClosed([&closed] { ++closed; });
    menu.open(*hud.items[0]);
    f.ctx.update(0);
    REQUIRE(menu.isOpen());

    auto& pause = f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false, .pauseBelow = true}, 1);
    CHECK(menu.isOpen());  // no user code in the push: the close waits for the update
    f.ctx.update(0);
    CHECK_FALSE(menu.isOpen());
    CHECK(closed == 1);
    CHECK(hud.visible());
    CHECK(hud.timeScale() == 0.f);

    // One Escape pops the pause screen (no popup takes it first).
    key(f.ctx, f.win, Key::Escape);
    CHECK(f.stack.depth() == 1);
    CHECK(f.stack.top() == &hud);
    (void)pause;

    // A popup anchored in the top screen itself stays open under a translucent push's own top.
    auto& over = f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false}, 1);
    f.ctx.update(0);
    menu.open(*over.items[0]);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(menu.isOpen());
}

TEST_CASE("replace emits pushed for the new screen when a popped handler pushes another") {
    Fixture f;
    f.stack.push<Screen>(1);
    f.ctx.update(0);
    std::vector<std::pair<std::string, wb::Widget*>> log;
    wb::Widget* c = nullptr;
    f.stack.popped.connect([&](wb::Widget& w) {
        log.emplace_back("popped", &w);
        if (!c) c = &f.stack.push<Screen>(1);
    });
    f.stack.pushed.connect([&](wb::Widget& w) { log.emplace_back("pushed", &w); });
    auto conn = f.ctx.feedback.connect([&](wb::UiFeedback fb, wb::Widget* w) {
        if (fb == wb::UiFeedback::Open) log.emplace_back("Open", w);
    });
    wb::Widget* a = f.stack.top();
    auto& b = f.stack.replace<Screen>(2);
    REQUIRE(c);
    CHECK(f.stack.top() == c);
    CHECK(f.stack.depth() == 2);
    using Log = std::vector<std::pair<std::string, wb::Widget*>>;
    CHECK(log == Log{{"popped", a}, {"Open", c}, {"pushed", c}, {"Open", &b}, {"pushed", &b}});
}

TEST_CASE("a pausing screen freezes every screen below it, shown or hidden") {
    Fixture f;
    auto& game = f.stack.push<Screen>(1);
    auto& inventory = f.stack.push<Screen>(1);  // covers: the game is hidden
    f.ctx.update(0);
    REQUIRE_FALSE(game.visible());
    f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false, .pauseBelow = true}, 1);
    CHECK(game.effectiveTimeScale() == 0.f);
    CHECK(inventory.effectiveTimeScale() == 0.f);
    game.setTimeScale(0.5f);  // its owner's non-zero scale while frozen is kept
    CHECK(f.stack.pop());
    CHECK(game.timeScale() == 0.5f);
    CHECK(inventory.effectiveTimeScale() == 1.f);

    // Frozen again, and restored to its saved scale when the pausing screen leaves.
    f.stack.pushWith<Screen>(ScreenOptions{.pauseBelow = true}, 1);
    CHECK(game.timeScale() == 0.f);
    CHECK(inventory.timeScale() == 0.f);
    CHECK(f.stack.pop());
    CHECK(game.timeScale() == 0.5f);
    CHECK(inventory.timeScale() == 1.f);
}

TEST_CASE("a popup code opens on a screen under a translucent top closes after the update") {
    Fixture f;
    auto& hud = f.stack.push<Screen>(2);
    f.ctx.update(0);
    auto& menu = f.win.overlay().add<wb::Popup>();
    menu.add<wb::Button>("entry");
    int closed = 0;
    menu.onClosed([&closed] { ++closed; });
    f.stack.pushWith<Screen>(ScreenOptions{.coversBelow = false, .pauseBelow = true}, 1);
    f.ctx.update(0);
    // A Timer (the app clock is never frozen) opens a popup on the HUD while Pause is up.
    f.ctx.addTimer(0.05, [&] { menu.open(*hud.items[0]); });
    f.ctx.update(0.1f);
    CHECK_FALSE(menu.isOpen());
    CHECK(closed == 1);
    key(f.ctx, f.win, Key::Escape);
    CHECK(f.stack.depth() == 1);
    CHECK(f.stack.top() == &hud);

    // Back on the HUD, a popup opens and stays open.
    menu.open(*hud.items[0]);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(menu.isOpen());
    CHECK(closed == 1);
}

TEST_CASE("a screen's popups close as it starts exiting in a Fade") {
    Fixture f;
    auto& hud = f.stack.push<Screen>(2);
    f.ctx.update(0);
    auto& menu = f.win.overlay().add<wb::Popup>();
    menu.add<wb::Button>("entry");
    menu.open(*hud.items[0]);
    f.ctx.update(0);
    REQUIRE(menu.isOpen());
    f.stack.pushWith<Screen>(ScreenOptions{.enter = kFade}, 1);
    f.ctx.update(0.1f);
    CHECK(hud.visible());  // still fading out
    CHECK_FALSE(menu.isOpen());
}
