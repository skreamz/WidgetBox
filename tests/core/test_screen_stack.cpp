// The screen stack: push, back, focus memory and transitions (Layer 3e Task 6).
#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::GamepadButton;
using wb::Key;
using wb::ScreenStack;
using wb::ScreenTransition;
using wb::test::CountingLeaf;

void pad(wb::Context& c, wb::Window& w, GamepadButton b, bool down = true, bool repeat = false) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, down, 0, repeat});
    c.update(0);
}
void tap(wb::Context& c, wb::Window& w, GamepadButton b) {
    pad(c, w, b, true);
    pad(c, w, b, false);
}
void key(wb::Context& c, wb::Window& w, Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}
void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p, 0});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p, 0});
    c.update(0);
}

// A menu screen: a column of `n` buttons, counting their clicks.
struct Menu : wb::Column {
    std::vector<wb::Button*> items;
    int clicks = 0;
    explicit Menu(int n = 3) {
        for (int i = 0; i < n; ++i) {
            auto& b = add<wb::Button>("item " + std::to_string(i));
            b.onClick([this] { ++clicks; });
            items.push_back(&b);
        }
    }
};

// Sets *flag when w is destroyed.
void watch(wb::Widget& w, bool& flag) {
    flag = false;
    w.destroyed.connect([&flag] { flag = true; });
}

struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    ScreenStack& stack;
    Fixture() : win(ctx.createWindow({.size{300, 300}})), stack(win.root().add<ScreenStack>()) { ctx.update(0); }
    wb::Widget* focused() const { return win.focusedWidget(); }
};

}  // namespace

TEST_CASE("push shows the new top, hides the one below and focuses its first") {
    Fixture f;
    auto& main = f.stack.push<Menu>(3);
    f.ctx.update(0);
    CHECK(f.stack.depth() == 1);
    CHECK(f.stack.top() == &main);
    CHECK(main.items[0]->hasFocus());
    REQUIRE(main.focusGroup() != nullptr);  // a pushed screen remembers its focus
    CHECK(main.focusGroup()->remember);
    CHECK(main.bounds() == f.stack.bounds());  // every screen fills the stack

    std::vector<wb::Widget*> pushes;
    f.stack.pushed.connect([&](wb::Widget& w) { pushes.push_back(&w); });
    auto& settings = f.stack.push<Menu>(2);
    f.ctx.update(0);
    CHECK(f.stack.depth() == 2);
    CHECK(f.stack.top() == &settings);
    CHECK(settings.visible());
    CHECK_FALSE(main.visible());
    CHECK(settings.items[0]->hasFocus());
    CHECK(pushes == std::vector<wb::Widget*>{&settings});
    CHECK(settings.bounds() == f.stack.bounds());

    // A created screen filled after the push takes focus once it has content.
    auto& later = f.stack.push<wb::Column>();
    auto& b = later.add<wb::Button>("late");
    f.ctx.update(0);
    CHECK(b.hasFocus());

    // A screen that already has a group keeps it.
    auto& grouped = f.win.root().add<Menu>(2);
    grouped.setFocusGroup(wb::FocusGroup{wb::FocusWrap::Wrap, wb::FocusWrap::Stop, true});
    f.stack.push(grouped);
    CHECK(grouped.parent() == &f.stack);
    CHECK(grouped.focusGroup()->vertical == wb::FocusWrap::Stop);
}

TEST_CASE("pop restores the focus the screen had") {
    Fixture f;
    auto& main = f.stack.push<Menu>(5);
    f.ctx.update(0);
    main.items[3]->focus();
    auto& settings = f.stack.push<Menu>(2);
    bool gone = false;
    watch(settings, gone);
    f.ctx.update(0);
    CHECK(settings.items[0]->hasFocus());
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(f.stack.depth() == 1);
    CHECK(gone);
    CHECK(main.visible());
    CHECK(main.items[3]->hasFocus());
    // Escape and Back pop too.
    f.stack.push<Menu>(1);
    f.ctx.update(0);
    key(f.ctx, f.win, Key::Escape);
    CHECK(f.stack.depth() == 1);
    CHECK(main.items[3]->hasFocus());
    f.stack.push<Menu>(1);
    f.ctx.update(0);
    key(f.ctx, f.win, Key::Back);
    CHECK(f.stack.depth() == 1);
    // A modified Escape, a repeat and a B up are not back.
    f.stack.push<Menu>(1);
    f.ctx.update(0);
    key(f.ctx, f.win, Key::Escape, wb::Modifiers{.shift = true});
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Escape, true, true, {}});
    f.ctx.update(0);
    pad(f.ctx, f.win, GamepadButton::B, false);
    pad(f.ctx, f.win, GamepadButton::B, true, true);
    CHECK(f.stack.depth() == 2);
    // backPops off: B does not pop.
    f.stack.setBackPops(false);
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(f.stack.depth() == 2);
    CHECK(f.stack.pop());
    CHECK_FALSE(f.stack.pop());
    CHECK(f.stack.depth() == 1);
}

TEST_CASE("a created screen is destroyed on pop and an existing one is hidden") {
    Fixture f;
    auto& main = f.stack.push<Menu>(2);
    auto& page = f.win.root().add<Menu>(2);  // elsewhere in the window
    f.ctx.update(0);
    f.stack.push(page);
    f.ctx.update(0);
    CHECK(page.parent() == &f.stack);
    CHECK(f.stack.top() == &page);
    CHECK(page.items[0]->hasFocus());
    f.stack.push(page);  // already on the stack: a no-op
    CHECK(f.stack.depth() == 2);
    CHECK(f.stack.pop());
    f.ctx.update(0);
    CHECK(page.parent() == &f.stack);  // kept, hidden
    CHECK_FALSE(page.visible());
    CHECK(main.visible());
    // Pushed again, it shows with its state.
    f.stack.push(page);
    f.ctx.update(0);
    CHECK(page.visible());

    auto& created = f.stack.push<Menu>(1);
    bool gone = false;
    std::vector<std::string> order;
    created.destroyed.connect([&] {
        gone = true;
        order.push_back("destroyed");
    });
    f.stack.popped.connect([&](wb::Widget& w) {
        CHECK_FALSE(gone);
        order.push_back(&w == &created ? "popped created" : "popped other");
    });
    f.ctx.update(0);
    CHECK(f.stack.pop());
    f.ctx.update(0);
    CHECK(gone);
    CHECK(order == std::vector<std::string>{"popped created", "destroyed"});

    // A widget from another window is not pushed.
    auto& other = f.ctx.createWindow({.size{100, 100}});
    auto& stranger = other.root().add<Menu>(1);
    f.stack.push(stranger);
    CHECK(stranger.window() == &other);
    CHECK(f.stack.depth() == 2);
}

TEST_CASE("back on the bottom screen is not consumed") {
    Fixture f;
    auto& main = f.stack.push<Menu>(2);
    f.ctx.update(0);
    REQUIRE(main.items[0]->hasFocus());
    int backs = 0;
    f.win.backRequested.connect([&] { ++backs; });
    key(f.ctx, f.win, Key::Back);
    CHECK(backs == 1);
    int bs = 0;
    auto binding = f.ctx.commands().bindButton(GamepadButton::B, wb::ShortcutScope::application(), [&] {
        ++bs;
        return true;
    });
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(bs == 1);
    int escapes = 0;
    auto esc = f.ctx.commands().bindKey(*wb::Shortcut::parse("Escape"), wb::ShortcutScope::application(), [&] {
        ++escapes;
        return true;
    });
    key(f.ctx, f.win, Key::Escape);
    CHECK(escapes == 1);
    CHECK(f.stack.depth() == 1);
    // With two screens the stack takes B before the binding.
    f.stack.push<Menu>(1);
    f.ctx.update(0);
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(f.stack.depth() == 1);
    CHECK(bs == 1);
}

TEST_CASE("a dialog over the top screen takes B before the stack") {
    Fixture f;
    f.stack.push<Menu>(2);
    auto& settings = f.stack.push<Menu>(2);
    f.ctx.update(0);
    auto& d = f.win.overlay().add<wb::Dialog>("Sure?");
    d.addButton("OK", wb::Dialog::Accepted);
    int rejected = 0;
    d.finished.connect([&](int r) {
        if (r == wb::Dialog::Rejected) ++rejected;
    });
    d.open();
    f.ctx.update(0);
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(rejected == 1);
    CHECK(f.stack.depth() == 2);
    CHECK(settings.items[0]->hasFocus());  // the dialog returned focus
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(f.stack.depth() == 1);
}

TEST_CASE("a screen whose remembered widget was removed focuses its first on pop") {
    Fixture f;
    auto& main = f.stack.push<Menu>(4);
    f.ctx.update(0);
    main.items[2]->focus();
    f.stack.push<Menu>(1);
    f.ctx.update(0);
    main.items[2]->remove();
    f.ctx.update(0);
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(f.stack.depth() == 1);
    CHECK(main.items[0]->hasFocus());
}

TEST_CASE("a screen with nothing focusable still pops on B") {
    Fixture f;
    auto& main = f.stack.push<Menu>(2);
    f.ctx.update(0);
    main.items[1]->focus();
    auto& empty = f.stack.push<wb::Column>();
    empty.add<wb::Label>("Loading");
    f.ctx.update(0);
    CHECK(f.stack.focusable());
    CHECK(f.stack.hasFocus());
    CHECK(wb::test::skipsTab(f.stack));
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(f.stack.depth() == 1);
    CHECK(main.items[1]->hasFocus());
    CHECK_FALSE(f.stack.focusable());
    f.stack.push<wb::Column>();
    f.ctx.update(0);
    key(f.ctx, f.win, Key::Escape);
    CHECK(f.stack.depth() == 1);
    CHECK(main.items[1]->hasFocus());
}

TEST_CASE("focused widget hidden on the top screen, then Back pops") {
    Fixture f;
    auto& main = f.stack.push<Menu>(2);
    f.ctx.update(0);
    main.items[1]->focus();
    auto& top = f.stack.push<Menu>(1);
    f.ctx.update(0);
    REQUIRE(top.items[0]->hasFocus());
    int backs = 0;
    f.win.backRequested.connect([&] { ++backs; });
    top.items[0]->setVisible(false, wb::Transition::Immediate);  // focus goes nowhere
    f.ctx.update(0);
    CHECK(f.stack.hasFocus());  // the stack took it back: the top has nothing focusable left
    key(f.ctx, f.win, Key::Back);
    CHECK(f.stack.depth() == 1);
    CHECK(backs == 0);
    CHECK(main.items[1]->hasFocus());

    // The same after clearFocus() with something focusable left on the top: it is refocused.
    auto& next = f.stack.push<Menu>(2);
    f.ctx.update(0);
    f.win.clearFocus();
    f.ctx.update(0);
    CHECK(next.items[0]->hasFocus());
    tap(f.ctx, f.win, GamepadButton::B);
    CHECK(f.stack.depth() == 1);
    CHECK(backs == 0);
}

TEST_CASE("a focused screen stack whose top has nothing focusable draws no focus ring") {
    // Ruling R10: the stack takes focus only so back input reaches it; the built-in themes give
    // ScreenStack no ring, so nothing outlines the whole screen.
    Fixture f;
    f.stack.push<Menu>(2);
    f.ctx.update(0);
    auto& empty = f.stack.push<wb::Column>();
    empty.add<wb::Label>("Loading");
    f.ctx.update(0);
    REQUIRE(f.stack.hasFocus());
    tap(f.ctx, f.win, GamepadButton::DPadDown);  // pad input: focus shows, and stays on the stack
    REQUIRE(f.stack.hasFocus());
    REQUIRE(f.win.focusVisible());
    CHECK(f.stack.style().focusRing.color.a == 0);
    const wb::Color ring = f.ctx.theme().tokens().palette.focusRing;
    const auto ringVertices = [&] {
        std::size_t n = 0;
        for (const wb::Vertex& v : f.ctx.paintWindow(f.win).vertices) n += v.color == ring.packABGR();
        return n;
    };
    const std::size_t focusedVertices = f.ctx.paintWindow(f.win).vertices.size();
    CHECK(ringVertices() == 0);
    // Painted before the next update: afterwards the stack takes focus back (back must reach it).
    f.win.clearFocus();
    REQUIRE_FALSE(f.stack.hasFocus());
    CHECK(f.ctx.paintWindow(f.win).vertices.size() == focusedVertices);  // focus adds nothing
    f.ctx.update(0);
    CHECK(f.stack.hasFocus());
}

namespace {

// Layout passes that reach a container's own measure and arrange: a cached pass (the rect
// unchanged, nothing stale) never gets here, so any count during an animation means something
// invalidated the layout of the stack (or the row) on that frame.
struct LayoutCounts {
    int measures = 0, arranges = 0;
    friend bool operator==(const LayoutCounts&, const LayoutCounts&) = default;
};
struct CountingStack : ScreenStack {
    LayoutCounts counts;
    wb::Size measure(wb::Size available) override {
        ++counts.measures;
        return ScreenStack::measure(available);
    }
    void arrange(wb::Rect r) override {
        ++counts.arranges;
        ScreenStack::arrange(r);
    }
};
struct CountingRow : wb::Row {
    LayoutCounts counts;
    wb::Size measure(wb::Size available) override {
        ++counts.measures;
        return wb::Row::measure(available);
    }
    void arrange(wb::Rect r) override {
        ++counts.arranges;
        wb::Row::arrange(r);
    }
};

}  // namespace

TEST_CASE("Slide and Fade animate without relayout and hide the exiting screen at the end") {
    // Section 8: a push or pop with an animated transition relayouts nothing per frame. The
    // stack, its row and the incoming screen are counted directly (their own measure and
    // arrange), so a layout invalidated on any mid-transition frame shows up.
    for (const auto kind : {ScreenTransition::Kind::Slide, ScreenTransition::Kind::Fade}) {
        CAPTURE(static_cast<int>(kind));
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{300, 200}});
        auto& row = win.root().add<CountingRow>();
        auto& sibling = row.add<CountingLeaf>(wb::Size{50, 10});
        auto& stack = row.add<CountingStack>();
        stack.layout().stretch = 1;
        stack.setTransition({kind, 0.5f, wb::Ease::Linear});
        auto& bottom = stack.push<CountingLeaf>();
        auto& a = stack.push<CountingLeaf>();
        ctx.update(0);
        CHECK(bottom.visible());  // exiting
        ctx.update(1);
        ctx.update(0);
        CHECK_FALSE(bottom.visible());
        CHECK(a.visible());
        sibling.reset();
        bottom.reset();
        a.reset();

        auto& b = stack.push<CountingLeaf>();
        ctx.update(0.1f);  // the push's own layout pass (b is new) runs here
        REQUIRE(b.arranges > 0);
        const LayoutCounts stackAfterPush = stack.counts, rowAfterPush = row.counts;
        const int bArranges = b.arranges, bMeasures = b.measures;
        CHECK(a.visible());  // exiting, still drawn
        CHECK(b.visible());
        CHECK_FALSE(bottom.visible());
        CHECK(b.opacity() < 1.f);
        if (kind == ScreenTransition::Kind::Slide) {
            CHECK(b.renderTransform().translate.x > 0.f);
        } else {
            CHECK(a.opacity() < 1.f);
        }
        ctx.update(0.1f);
        ctx.update(0.1f);
        CHECK(a.visible());
        CHECK(b.opacity() < 1.f);  // still mid-transition
        CHECK(stack.counts == stackAfterPush);
        CHECK(row.counts == rowAfterPush);
        CHECK(b.arranges == bArranges);
        CHECK(b.measures == bMeasures);
        CHECK(sibling.arranges == 0);
        CHECK(bottom.arranges == 0);
        CHECK(sibling.measures == 0);
        ctx.update(0.5f);
        ctx.update(0);
        CHECK_FALSE(a.visible());
        CHECK(a.opacity() == 1.f);
        CHECK(a.renderTransform().translate.x == 0.f);
        CHECK(b.opacity() == 1.f);
        CHECK(b.renderTransform().translate.x == 0.f);
        CHECK(sibling.arranges == 0);
        CHECK(bottom.arranges == 0);
        CHECK(a.arranges == 0);  // the exiting screen kept its rect: never arranged again
        CHECK(b.arranges == bArranges);
        CHECK(b.measures == bMeasures);

        // Pop mirrors it; the created screen is destroyed at the end.
        bool gone = false;
        watch(b, gone);
        sibling.reset();
        a.reset();
        CHECK(stack.pop());
        ctx.update(0.1f);  // the pop's own layout pass
        const LayoutCounts stackAfterPop = stack.counts, rowAfterPop = row.counts;
        const int aArranges = a.arranges, aMeasures = a.measures;
        CHECK_FALSE(gone);
        CHECK(a.visible());
        if (kind == ScreenTransition::Kind::Slide) CHECK(b.renderTransform().translate.x > 0.f);
        CHECK(b.opacity() < 1.f);
        ctx.update(0.1f);
        ctx.update(0.1f);
        CHECK_FALSE(gone);  // still mid-transition
        CHECK(stack.counts == stackAfterPop);
        CHECK(row.counts == rowAfterPop);
        CHECK(a.arranges == aArranges);
        CHECK(a.measures == aMeasures);
        ctx.update(0.5f);
        ctx.update(0);
        CHECK(gone);
        CHECK(a.visible());
        CHECK(a.opacity() == 1.f);
        CHECK(sibling.arranges == 0);
        CHECK(bottom.arranges == 0);
    }
}

TEST_CASE("two pops inside one transition settle on the right screen") {
    Fixture f;
    f.stack.setTransition({ScreenTransition::Kind::Slide, 0.5f, wb::Ease::Linear});
    auto& a = f.stack.push<Menu>(2);
    auto& b = f.win.root().add<Menu>(2);
    f.stack.push(b);
    auto& c = f.stack.push<Menu>(2);
    bool cGone = false;
    watch(c, cGone);
    f.ctx.update(1);
    f.ctx.update(0);
    REQUIRE(c.items[0]->hasFocus());
    a.items[1]->focus();  // refused: a is hidden
    CHECK(c.items[0]->hasFocus());

    tap(f.ctx, f.win, GamepadButton::B);
    f.ctx.update(0.1f);
    CHECK(f.stack.top() == &b);
    CHECK(c.visible());  // exiting
    CHECK(b.items[0]->hasFocus());
    tap(f.ctx, f.win, GamepadButton::B);
    // The first pop finished at once: c is gone (its removal flushed by the update).
    CHECK(cGone);
    CHECK(f.stack.top() == &a);
    CHECK(f.stack.depth() == 1);
    CHECK(b.visible());  // exiting now
    CHECK(a.items[0]->hasFocus());
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK_FALSE(b.visible());
    CHECK(a.visible());
    CHECK(b.opacity() == 1.f);
    CHECK(b.renderTransform().translate.x == 0.f);
    CHECK(a.items[0]->hasFocus());
}

TEST_CASE("a push during a pop's transition finishes the pop first") {
    Fixture f;
    f.stack.setTransition({ScreenTransition::Kind::Slide, 0.5f, wb::Ease::Linear});
    auto& a = f.stack.push<Menu>(2);
    auto& b = f.win.root().add<Menu>(2);
    f.stack.push(b);
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK(f.stack.pop());
    f.ctx.update(0.1f);
    CHECK(b.visible());
    auto& c = f.stack.push<Menu>(1);
    // The pop ended at once: b is hidden and reset; a is now the exiting screen.
    CHECK_FALSE(b.visible());
    CHECK(b.opacity() == 1.f);
    CHECK(b.renderTransform().translate.x == 0.f);
    CHECK(a.visible());
    CHECK(f.stack.depth() == 2);
    CHECK(f.stack.top() == &c);
    f.ctx.update(0.1f);
    CHECK(c.items[0]->hasFocus());
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK_FALSE(a.visible());
    CHECK_FALSE(b.visible());
    CHECK(c.visible());
}

TEST_CASE("the exiting screen takes no pointer input") {
    Fixture f;
    f.stack.setTransition({ScreenTransition::Kind::Fade, 1.f, wb::Ease::Linear});
    auto& a = f.stack.push<Menu>(3);
    f.ctx.update(0);
    auto& b = f.stack.push<Menu>(3);
    f.ctx.update(2);
    f.ctx.update(0);
    const wb::Vec2 spot = b.items[1]->bounds().center();
    REQUIRE(a.items[1]->bounds().center() == spot);  // the same layout under it

    // Pop: b is exiting above a. The click reaches a, not b.
    CHECK(f.stack.pop());
    f.ctx.update(0.1f);
    REQUIRE(b.visible());
    click(f.ctx, f.win, spot);
    CHECK(b.clicks == 0);
    CHECK(a.clicks == 1);
    // Nor does focus reach it.
    for (int i = 0; i < 4; ++i) {
        key(f.ctx, f.win, Key::Tab);
        const wb::Widget* fw = f.focused();
        for (const wb::Widget* x = fw; x; x = x->parent()) CHECK(x != &b);
    }
    b.items[0]->focus();
    CHECK_FALSE(b.items[0]->hasFocus());
    f.ctx.update(2);

    // Push: a is exiting under an empty column; a click on a's button does nothing.
    f.stack.push<wb::Column>();
    f.ctx.update(0.1f);
    REQUIRE(a.visible());
    const int before = a.clicks;
    click(f.ctx, f.win, spot);
    CHECK(a.clicks == before);
}

TEST_CASE("a finger held on a popped screen's button cannot click it during the exit") {
    Fixture f;
    f.stack.setTransition({ScreenTransition::Kind::Fade, 1.f, wb::Ease::Linear});
    f.stack.push<Menu>(3);
    f.ctx.update(0);
    auto& b = f.stack.push<Menu>(3);
    f.ctx.update(2);
    f.ctx.update(0);
    const wb::Vec2 spot = b.items[1]->bounds().center();
    using A = wb::PointerAction;
    constexpr auto T = wb::PointerType::Touch;
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Down, T, spot, 0, 7});
    f.ctx.update(0);
    REQUIRE((b.items[1]->state() & wb::WidgetState::Pressed) != 0);
    CHECK(f.stack.pop());  // b exits while the finger is still down on its button
    f.ctx.update(0.1f);
    REQUIRE(b.visible());
    CHECK((b.items[1]->state() & wb::WidgetState::Pressed) == 0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, T, spot, 0, 7});
    f.ctx.update(0);
    CHECK(b.clicks == 0);
}

TEST_CASE("popTo pops every screen above the target") {
    Fixture f;
    f.stack.setTransition({ScreenTransition::Kind::Slide, 0.5f, wb::Ease::Linear});
    auto& a = f.stack.push<Menu>(3);
    f.ctx.update(0);
    a.items[2]->focus();
    auto& b = f.stack.push<Menu>(1);
    auto& c = f.win.root().add<Menu>(1);
    f.stack.push(c);
    auto& d = f.stack.push<Menu>(1);
    f.ctx.update(1);
    f.ctx.update(0);
    std::vector<wb::Widget*> pops;
    f.stack.popped.connect([&](wb::Widget& w) { pops.push_back(&w); });
    bool bGone = false;
    watch(b, bGone);

    auto& stranger = f.win.root().add<Menu>(1);
    f.stack.popTo(stranger);  // not on the stack: a no-op
    f.stack.popTo(d);         // the top: a no-op
    CHECK(f.stack.depth() == 4);
    CHECK(pops.empty());

    f.stack.popTo(a);
    CHECK(f.stack.depth() == 1);
    CHECK(f.stack.top() == &a);
    CHECK(pops == std::vector<wb::Widget*>{&d, &c, &b});
    f.ctx.update(0.1f);
    // One transition, from d to a: the screens between stay hidden.
    CHECK(d.visible());
    CHECK_FALSE(c.visible());
    CHECK(c.parent() == &f.stack);
    CHECK(bGone);
    CHECK(a.items[2]->hasFocus());
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK(a.visible());
    CHECK(f.stack.depth() == 1);
}
