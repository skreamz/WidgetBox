// Focus neighbours, focus groups (Stop, Wrap, Escape) and focus memory (Layer 3e Task 4).
#include <doctest/doctest.h>

#include <functional>
#include <optional>
#include <string_view>
#include <variant>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::FocusGroup;
using wb::FocusWrap;
using wb::Key;
using wb::NavDirection;

void key(wb::Context& c, wb::Window& w, Key k, bool down = true) {
    c.queueEvent(w.id(), wb::KeyEvent{k, down, false, {}});
    c.update(0);
}

void pad(wb::Context& c, wb::Window& w, wb::GamepadButton b, bool down = true) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, down});
    c.update(0);
}

// Counts the presses of an application binding: it fires only when navigation did not use the key.
struct Unused {
    int n = 0;
    wb::KeyBinding binding;
    Unused(wb::Context& c, std::string_view s, wb::ShortcutScope scope = wb::ShortcutScope::application())
        : binding(c.commands().bindKey(*wb::Shortcut::parse(s), scope, [this] {
              ++n;
              return true;
          })) {}
};

wb::Button& cell(wb::Grid& g, const char* text, int col, int row) {
    auto& b = g.add<wb::Button>(text);
    b.layout().gridColumn = col;
    b.layout().gridRow = row;
    return b;
}

}  // namespace

TEST_CASE("a neighbour overrides the spatial guess") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 300}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1, 1});
    auto& tl = cell(g, "tl", 0, 0); auto& tr = cell(g, "tr", 1, 0);
    cell(g, "bl", 0, 1); auto& br = cell(g, "br", 1, 1);
    tl.setFocusNeighbor(NavDirection::Right, &br);
    ctx.update(0); tl.focus();
    key(ctx, w, Key::Right); CHECK(br.hasFocus());
    tl.focus();
    pad(ctx, w, wb::GamepadButton::DPadRight); CHECK(br.hasFocus());
    // Null clears it: the spatial guess again.
    tl.setFocusNeighbor(NavDirection::Right, nullptr);
    tl.focus();
    key(ctx, w, Key::Right); CHECK(tr.hasFocus());
}

TEST_CASE("blockFocus stays put and consumes the move") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 300}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1, 1});
    auto& tl = cell(g, "tl", 0, 0); cell(g, "tr", 1, 0);
    auto& bl = cell(g, "bl", 0, 1);
    tl.blockFocus(NavDirection::Right);
    Unused right(ctx, "Right"), left(ctx, "Left");
    ctx.update(0); tl.focus();
    key(ctx, w, Key::Right); CHECK(tl.hasFocus()); CHECK(right.n == 0);
    key(ctx, w, Key::Left); CHECK(tl.hasFocus()); CHECK(left.n == 1);  // nothing there, not blocked
    key(ctx, w, Key::Down); CHECK(bl.hasFocus());                      // other directions unaffected
    // A neighbour set later replaces the block.
    tl.setFocusNeighbor(NavDirection::Right, &bl);
    tl.focus();
    key(ctx, w, Key::Right); CHECK(bl.hasFocus());
}

TEST_CASE("a neighbour that is hidden, disabled or destroyed falls back to the spatial guess") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 300}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1, 1});
    auto& tl = cell(g, "tl", 0, 0); auto& tr = cell(g, "tr", 1, 0);
    cell(g, "bl", 0, 1); auto& br = cell(g, "br", 1, 1);
    tl.setFocusNeighbor(NavDirection::Right, &br);
    ctx.update(0);
    auto right = [&] { tl.focus(); key(ctx, w, Key::Right); };

    br.setVisible(false); ctx.update(0);
    right(); CHECK(tr.hasFocus());
    br.setVisible(true); ctx.update(0);
    right(); CHECK(br.hasFocus());

    br.setEnabled(false); ctx.update(0);
    right(); CHECK(tr.hasFocus());
    br.setEnabled(true); ctx.update(0);

    // Moved to another window: ineligible here.
    auto& w2 = ctx.createWindow({.size{100, 100}});
    br.moveTo(w2.root()); ctx.update(0);
    right(); CHECK(tr.hasFocus());
    CHECK_FALSE(br.hasFocus());
    br.moveTo(g); ctx.update(0);

    br.remove(); ctx.update(0);
    right(); CHECK(tr.hasFocus());
}

TEST_CASE("a neighbour that is a container enters it through enterFocus") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 300}});
    auto& col = w.root().add<wb::Column>();
    auto& top = col.add<wb::Row>();
    auto& a = top.add<wb::Button>("a"); auto& b = top.add<wb::Button>("b");
    auto& box = col.add<wb::Row>();
    auto& x = box.add<wb::Button>("x"); box.add<wb::Button>("y");
    a.setFocusNeighbor(NavDirection::Right, &box);
    ctx.update(0); a.focus();
    key(ctx, w, Key::Right); CHECK(x.hasFocus());
    // An empty container cannot take focus: ignored.
    auto& empty = col.add<wb::Row>();
    a.setFocusNeighbor(NavDirection::Right, &empty);
    ctx.update(0); a.focus();
    key(ctx, w, Key::Right); CHECK(b.hasFocus());
}

TEST_CASE("Stop keeps focus at a group's edge and Escape leaves it") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 400}});
    auto& root = w.root().add<wb::Column>();
    auto& col = root.add<wb::Column>();
    auto& a = col.add<wb::Button>("a"); auto& b = col.add<wb::Button>("b"); auto& c = col.add<wb::Button>("c");
    auto& out = root.add<wb::Button>("out");
    col.setFocusGroup(FocusGroup{.vertical = FocusWrap::Stop});
    REQUIRE(col.focusGroup() != nullptr);
    CHECK(col.focusGroup()->vertical == FocusWrap::Stop);
    Unused down(ctx, "Down"), up(ctx, "Up");
    ctx.update(0); a.focus();
    key(ctx, w, Key::Down); CHECK(b.hasFocus());
    key(ctx, w, Key::Down); CHECK(c.hasFocus());
    key(ctx, w, Key::Down); CHECK(c.hasFocus()); CHECK(down.n == 0);
    a.focus();
    key(ctx, w, Key::Up); CHECK(a.hasFocus()); CHECK(up.n == 0);

    col.setFocusGroup(FocusGroup{});  // Escape on both axes
    c.focus();
    key(ctx, w, Key::Down); CHECK(out.hasFocus());
    key(ctx, w, Key::Down); CHECK(out.hasFocus()); CHECK(down.n == 1);  // nothing below the window's last
    col.setFocusGroup(std::nullopt);
    CHECK(col.focusGroup() == nullptr);
}

TEST_CASE("Wrap goes to the far end of the same row") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 300}});
    auto& root = w.root().add<wb::Column>();
    auto& row = root.add<wb::Row>();
    auto& a = row.add<wb::Button>("a"); row.add<wb::Button>("b"); row.add<wb::Button>("c");
    auto& d = row.add<wb::Button>("d");
    row.setFocusGroup(FocusGroup{.horizontal = FocusWrap::Wrap});
    ctx.update(0); d.focus();
    key(ctx, w, Key::Right); CHECK(a.hasFocus());
    key(ctx, w, Key::Left); CHECK(d.hasFocus());

    auto& g = root.add<wb::Grid>(); g.setColumns({1, 1, 1});
    auto& g00 = cell(g, "00", 0, 0); cell(g, "10", 1, 0); auto& g20 = cell(g, "20", 2, 0);
    auto& g01 = cell(g, "01", 0, 1); cell(g, "11", 1, 1); auto& g21 = cell(g, "21", 2, 1);
    g.setFocusGroup(FocusGroup{.horizontal = FocusWrap::Wrap});
    ctx.update(0);
    g21.focus();
    key(ctx, w, Key::Right); CHECK(g01.hasFocus());
    g20.focus();
    key(ctx, w, Key::Right); CHECK(g00.hasFocus());
    key(ctx, w, Key::Left); CHECK(g20.hasFocus());
    // Vertical stays Escape: up from the grid's top row leaves it for the row above.
    g00.focus();
    key(ctx, w, Key::Up);
    REQUIRE(w.focusedWidget() != nullptr);
    CHECK(w.focusedWidget()->parent() == &row);
}

TEST_CASE("a group's own neighbour applies when its search finds nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 400}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1, 1});
    auto& col = g.add<wb::Column>(); col.layout().gridColumn = 0; col.layout().gridRow = 0;
    auto& a = col.add<wb::Button>("a"); auto& b = col.add<wb::Button>("b");
    auto& x = cell(g, "x", 0, 1); auto& y = cell(g, "y", 1, 1);
    col.setFocusGroup(FocusGroup{});
    ctx.update(0);
    b.focus();
    key(ctx, w, Key::Down); CHECK(x.hasFocus());  // the window's spatial guess, below b
    col.setFocusNeighbor(NavDirection::Down, &y);
    a.focus();
    key(ctx, w, Key::Down); CHECK(b.hasFocus());  // the group's search wins first
    key(ctx, w, Key::Down); CHECK(y.hasFocus());  // then the group's neighbour, not x
    // A blocked group direction consumes it.
    col.blockFocus(NavDirection::Down);
    b.focus();
    key(ctx, w, Key::Down); CHECK(b.hasFocus());
}

namespace {
struct TwoColumns {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{400, 400}});
    wb::Row& row = w.root().add<wb::Row>();
    wb::Column& left = row.add<wb::Column>();
    wb::Button& l1 = left.add<wb::Button>("l1");
    wb::Button& l2 = left.add<wb::Button>("l2");
    wb::Button& l3 = left.add<wb::Button>("l3");
    wb::Column& right = row.add<wb::Column>();
    wb::Button& r1 = right.add<wb::Button>("r1");
    wb::Button& r2 = right.add<wb::Button>("r2");
    wb::Button& r3 = right.add<wb::Button>("r3");
    TwoColumns() {
        left.setFocusGroup(FocusGroup{});
        right.setFocusGroup(FocusGroup{});
        ctx.update(0);
    }
    void press(Key k) { key(ctx, w, k); }
};
}  // namespace

TEST_CASE("entering a remembering group returns to its last focused widget") {
    TwoColumns f;
    f.l2.focus();
    f.press(Key::Right); CHECK(f.r2.hasFocus());  // nothing remembered: the nearest (ruling R4)
    f.press(Key::Down); CHECK(f.r3.hasFocus());
    f.press(Key::Left); CHECK(f.l2.hasFocus());   // not l3, the spatial winner
    f.press(Key::Right); CHECK(f.r3.hasFocus());  // not r2
    f.press(Key::Up); CHECK(f.r2.hasFocus());
    f.press(Key::Up); CHECK(f.r1.hasFocus());
    f.press(Key::Left); CHECK(f.l2.hasFocus());   // not l1
    f.press(Key::Right); CHECK(f.r1.hasFocus());
    // Memory never moves focus by itself.
    f.l1.focus();
    f.ctx.update(0);
    CHECK(f.l1.hasFocus());
}

TEST_CASE("remember false always enters at the spatial winner") {
    TwoColumns f;
    f.right.setFocusGroup(FocusGroup{.remember = false});
    f.l2.focus();
    f.press(Key::Right); CHECK(f.r2.hasFocus());
    f.press(Key::Down); CHECK(f.r3.hasFocus());
    f.press(Key::Left); CHECK(f.l2.hasFocus());   // the left column still remembers
    f.press(Key::Right); CHECK(f.r2.hasFocus());  // the winner again, not r3
}

TEST_CASE("a remembered widget that was destroyed is forgotten and entering the group focuses its first") {
    TwoColumns f;
    f.l2.focus();
    f.r3.focus();
    f.l2.remove(); f.ctx.update(0);
    CHECK(f.left.enterFocus());
    CHECK(f.l1.hasFocus());                        // the first Tab stop
    f.l3.focus(); f.r1.focus();
    f.l3.remove(); f.ctx.update(0);
    f.press(Key::Left); CHECK(f.l1.hasFocus());    // navigation: the nearest, l3 forgotten
    // A hidden remembered widget is passed over too.
    auto& l4 = f.left.add<wb::Button>("l4");
    f.ctx.update(0);
    l4.focus(); f.r1.focus();
    l4.setVisible(false); f.ctx.update(0);
    CHECK(f.left.enterFocus());
    CHECK(f.l1.hasFocus());
}

TEST_CASE("focus memory is forgotten in every teardown order and shared by nested groups") {
    // Memory is an intrusive list on the remembered widget (no allocation per focus change):
    // nested groups that remember the same widget, a widget removed with or before its group, and
    // a window destroyed with memories set (its groups die before their children) all leave
    // nothing dangling (ASan builds check the reads).
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& outer = win.root().add<wb::Column>();
    outer.setFocusGroup(FocusGroup{});
    auto& first = outer.add<wb::Button>("first");
    auto& inner = outer.add<wb::Column>();
    inner.setFocusGroup(FocusGroup{});
    auto& a = inner.add<wb::Button>("a");
    auto& b = inner.add<wb::Button>("b");
    auto& outside = win.root().add<wb::Button>("outside");
    ctx.update(0);
    b.focus();  // both groups remember b
    outside.focus();
    b.remove();
    ctx.update(0);
    CHECK(outer.enterFocus());
    CHECK(first.hasFocus());  // b forgotten by both
    a.focus();
    outside.focus();
    inner.setFocusGroup(std::nullopt);  // inner forgets a; outer still remembers it
    CHECK(outer.enterFocus());
    CHECK(a.hasFocus());
    outside.focus();
    inner.remove();  // a goes with its former group
    ctx.update(0);
    CHECK(outer.enterFocus());
    CHECK(first.hasFocus());
    // The window goes with a memory set: the group's memory is dropped before its child dies.
    auto& w2 = ctx.createWindow({.size{100, 100}});
    auto& g = w2.root().add<wb::Column>();
    g.setFocusGroup(FocusGroup{});
    auto& c = g.add<wb::Button>("c");
    ctx.update(0);
    c.focus();
    ctx.destroyWindow(w2);
    ctx.update(0);
    CHECK(win.focusedWidget() == &first);
}

namespace {
// A button that runs `onKey` from its key-down handler, inside the event's dispatch, so a
// remove() there stays pending while the built-in navigation that follows runs.
struct KeyHook : wb::Button {
    std::function<void()> onKey;
    using wb::Button::Button;
    bool handleEvent(const wb::Event& e) override {
        if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down && onKey) onKey();
        return false;
    }
};
}  // namespace

TEST_CASE("a neighbour and a remembered widget that are pending removal are never focused") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 300}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1, 1});
    auto& tl = g.add<KeyHook>("tl"); tl.layout().gridColumn = 0; tl.layout().gridRow = 0;
    auto& tr = cell(g, "tr", 1, 0);
    auto& bl = cell(g, "bl", 0, 1);
    auto& br = g.add<KeyHook>("br"); br.layout().gridColumn = 1; br.layout().gridRow = 1;
    tl.setFocusNeighbor(NavDirection::Right, &br);
    ctx.update(0);
    // The neighbour waits for removal while Right is navigated: ignored, the spatial guess wins.
    bool pending = false;
    tl.onKey = [&] {
        br.remove();
        pending = wb::TestAccess::removalPending(ctx, br);
    };
    tl.focus();
    key(ctx, w, Key::Right);
    CHECK(pending);
    CHECK(tr.hasFocus());

    // Memory: a remembering column whose remembered widget is removed from inside the dispatch.
    wb::Context ctx2; auto& w2 = ctx2.createWindow({.size{400, 400}});
    auto& row = w2.root().add<wb::Row>();
    auto& left = row.add<wb::Column>();
    auto& l1 = left.add<wb::Button>("l1"); auto& l2 = left.add<wb::Button>("l2"); auto& l3 = left.add<wb::Button>("l3");
    auto& right = row.add<wb::Column>();
    right.add<wb::Button>("r1"); auto& r2 = right.add<KeyHook>("r2"); right.add<wb::Button>("r3");
    left.setFocusGroup(FocusGroup{});
    ctx2.update(0);
    l2.focus(); r2.focus();
    r2.onKey = [&] { l2.remove(); };
    key(ctx2, w2, Key::Left);
    CHECK((l1.hasFocus() || l3.hasFocus()));       // never l2, now gone
    CHECK(left.children().size() == 2);
    // enterFocus from inside the dispatch: the pending memory is passed over.
    l3.focus(); r2.focus();
    bool entered = false;
    r2.onKey = [&] {
        l3.remove();
        // Read before the built-in Down that follows moves focus on.
        entered = left.enterFocus() && l1.hasFocus();
    };
    key(ctx2, w2, Key::Down);
    CHECK(entered);
    CHECK(left.children().size() == 1);
    (void)bl;
}

TEST_CASE("a modal dialog confines neighbours and memory to its region") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 400}});
    auto& row = w.root().add<wb::Row>();
    auto& panel = row.add<wb::Column>();
    auto& p1 = panel.add<wb::Button>("p1"); auto& p2 = panel.add<wb::Button>("p2");
    auto& group = row.add<wb::Column>();
    auto& g1 = group.add<wb::Button>("g1"); auto& g2 = group.add<wb::Button>("g2");
    group.setFocusGroup(FocusGroup{});
    p1.setFocusNeighbor(NavDirection::Right, &g2);
    p2.setFocusNeighbor(NavDirection::Right, &group);
    ctx.update(0);
    g2.focus();  // remembered by the group
    w.pushModal(panel);
    ctx.update(0);
    p1.focus(); REQUIRE(p1.hasFocus());
    Unused right(ctx, "Right", wb::ShortcutScope::of(panel));  // window bindings are off under a modal
    key(ctx, w, Key::Right); CHECK(p1.hasFocus()); CHECK(right.n == 1);
    p2.focus();
    key(ctx, w, Key::Right); CHECK(p2.hasFocus()); CHECK(right.n == 2);
    CHECK_FALSE(group.enterFocus());
    CHECK(p2.hasFocus());
    w.popModal(panel);
    ctx.update(0);
    CHECK(group.enterFocus());
    CHECK(g2.hasFocus());
    CHECK_FALSE(g1.hasFocus());
}

TEST_CASE("Tab ignores groups and neighbours") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 300}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a"); auto& b = row.add<wb::Button>("b"); auto& c = row.add<wb::Button>("c");
    auto& out = w.root().add<wb::Button>("out");
    (void)out;
    row.setFocusGroup(FocusGroup{.horizontal = FocusWrap::Stop, .vertical = FocusWrap::Stop});
    a.setFocusNeighbor(NavDirection::Right, &c);
    a.blockFocus(NavDirection::Down);
    ctx.update(0); a.focus();
    key(ctx, w, Key::Tab); CHECK(b.hasFocus());
    key(ctx, w, Key::Tab); CHECK(c.hasFocus());
    key(ctx, w, Key::Tab); CHECK(out.hasFocus());  // leaves the Stop group
}

TEST_CASE("enterFocus focuses the widget itself, then memory, then the first Tab stop, and returns false on an empty subtree") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 300}});
    auto& root = w.root().add<wb::Column>();
    auto& solo = root.add<wb::Button>("solo");
    auto& col = root.add<wb::Column>();
    auto& x = col.add<wb::Button>("x"); auto& y = col.add<wb::Button>("y");
    auto& empty = root.add<wb::Column>();
    ctx.update(0);
    CHECK_FALSE(w.focusVisible());
    CHECK(solo.enterFocus()); CHECK(solo.hasFocus());
    CHECK_FALSE(w.focusVisible());  // no focus ring by itself
    // No group: the first Tab stop.
    y.focus(); solo.focus();
    CHECK(col.enterFocus()); CHECK(x.hasFocus());
    // A remembering group: its memory.
    col.setFocusGroup(FocusGroup{});
    y.focus(); solo.focus();
    CHECK(col.enterFocus()); CHECK(y.hasFocus());
    // remember false: the first Tab stop again.
    col.setFocusGroup(FocusGroup{.remember = false});
    y.focus(); solo.focus();
    CHECK(col.enterFocus()); CHECK(x.hasFocus());
    solo.focus();
    CHECK_FALSE(empty.enterFocus()); CHECK(solo.hasFocus());
    col.setVisible(false); ctx.update(0);
    CHECK_FALSE(col.enterFocus()); CHECK(solo.hasFocus());
    wb::Button loose("loose");
    CHECK_FALSE(loose.enterFocus());
    CHECK_FALSE(w.focusVisible());
}

TEST_CASE("widgets without focus settings allocate nothing extra") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 300}});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<wb::Button>("a"); auto& b = col.add<wb::Button>("b");
    CHECK(col.focusGroup() == nullptr);
    CHECK_FALSE(wb::TestAccess::hasFocusNav(col));
    CHECK_FALSE(wb::TestAccess::hasFocusNav(a));
    // Clearing a neighbour that was never set allocates nothing.
    a.setFocusNeighbor(NavDirection::Down, nullptr);
    CHECK_FALSE(wb::TestAccess::hasFocusNav(a));
    // Focusing and navigating record memory only in groups.
    ctx.update(0); a.focus();
    key(ctx, w, Key::Down); CHECK(b.hasFocus());
    CHECK_FALSE(wb::TestAccess::hasFocusNav(col));
    CHECK_FALSE(wb::TestAccess::hasFocusNav(w.root()));
    a.setFocusNeighbor(NavDirection::Down, &b);
    CHECK(wb::TestAccess::hasFocusNav(a));
    col.setFocusGroup(FocusGroup{});
    CHECK(wb::TestAccess::hasFocusNav(col));
}
