#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::Key;
using wb::KeyBinding;
using wb::Modifiers;
using wb::ShortcutScope;

wb::Shortcut sc(std::string_view s) {
    auto r = wb::Shortcut::parse(s);
    REQUIRE(r.has_value());
    return *r;
}

// Key-down then key-up, then an update.
void press(wb::Context& c, wb::Window& w, Key k, Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}

void repeatKey(wb::Context& c, wb::Window& w, Key k, Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, true, m});
    c.update(0);
}

Modifiers ctrl() { return {.ctrl = true}; }

// Counts a command's triggered emits.
struct Counter {
    int n = 0;
    wb::ScopedConnection conn;
    explicit Counter(wb::Command& c) : conn(c.triggered.connect([this] { ++n; })) {}
};

struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    Fixture() : win(ctx.createWindow({.size{400, 400}})), col(win.root().add<wb::Column>()) {
        ctx.setAppleModifiers(false);
    }
    wb::CommandRegistry& reg() { return ctx.commands(); }
};

}  // namespace

TEST_CASE("an application shortcut triggers its command from any window") {
    Fixture f;
    auto& w2 = f.ctx.createWindow({.size{200, 200}});
    auto& b2 = w2.root().add<wb::Button>("b2");
    auto& cmd = f.reg().add("file.save", "&Save", sc("Primary+S"));
    Counter c(cmd);
    f.ctx.update(0);
    REQUIRE(f.win.focusedWidget() == nullptr);
    press(f.ctx, f.win, Key::S, ctrl());  // nothing focused
    CHECK(c.n == 1);
    b2.focus();
    press(f.ctx, w2, Key::S, ctrl());
    CHECK(c.n == 2);
    CHECK(cmd.scope().kind == ShortcutScope::Kind::Application);
}

TEST_CASE("Primary+S triggers on Ctrl off Apple and on Cmd on Apple") {
    Fixture f;
    auto& cmd = f.reg().add("save", "Save", sc("Primary+S"));
    Counter c(cmd);
    f.ctx.update(0);
    press(f.ctx, f.win, Key::S, Modifiers{.super = true});
    CHECK(c.n == 0);
    press(f.ctx, f.win, Key::S, ctrl());
    CHECK(c.n == 1);
    f.ctx.setAppleModifiers(true);
    press(f.ctx, f.win, Key::S, ctrl());
    CHECK(c.n == 1);
    press(f.ctx, f.win, Key::S, Modifiers{.super = true});
    CHECK(c.n == 2);
}

TEST_CASE("the focused widget handles a key before any shortcut") {
    Fixture f;
    auto& tf = f.col.add<wb::TextField>("hello");
    auto& cmd = f.reg().add("select", "Select All", sc("Primary+A"));
    Counter c(cmd);
    f.ctx.update(0);
    tf.focus();
    tf.setSelection(0, 0);
    press(f.ctx, f.win, Key::A, ctrl());
    CHECK(c.n == 0);
    CHECK(tf.selectedText() == "hello");
}

TEST_CASE("a plain-key shortcut does not fire while a text field is focused") {
    Fixture f;
    auto& tf = f.col.add<wb::TextField>("x");
    auto& btn = f.col.add<wb::Button>("b");
    auto& cf = f.reg().add("f", "F", sc("F"));
    auto& csf = f.reg().add("sf", "Shift F", sc("Shift+F"));
    auto& cins = f.reg().add("ins", "Insert", sc("Insert"));
    auto& caltgr = f.reg().add("altgr", "AltGr", sc("Ctrl+Alt+E"));
    Counter nf(cf), nsf(csf), nins(cins), naltgr(caltgr);
    f.ctx.update(0);
    tf.focus();
    REQUIRE(tf.hasFocus());
    press(f.ctx, f.win, Key::F);
    press(f.ctx, f.win, Key::F, Modifiers{.shift = true});
    press(f.ctx, f.win, Key::Insert);
    press(f.ctx, f.win, Key::E, Modifiers{.ctrl = true, .alt = true});
    CHECK(nf.n == 0);
    CHECK(nsf.n == 0);
    CHECK(nins.n == 0);
    CHECK(naltgr.n == 0);
    btn.focus();
    REQUIRE(btn.hasFocus());
    press(f.ctx, f.win, Key::F);
    CHECK(nf.n == 1);
    press(f.ctx, f.win, Key::E, Modifiers{.ctrl = true, .alt = true});
    CHECK(naltgr.n == 1);
}

TEST_CASE("on Apple, Option in a text field types text and fires no binding") {
    Fixture f;
    f.ctx.setAppleModifiers(true);
    auto& tf = f.col.add<wb::TextField>("x");
    auto& btn = f.col.add<wb::Button>("b");
    auto& copt = f.reg().add("opt", "Option E", sc("Alt+E"));
    auto& csopt = f.reg().add("sopt", "Shift Option E", sc("Alt+Shift+E"));
    auto& ccmd = f.reg().add("cmdopt", "Cmd Option E", sc("Primary+Alt+E"));
    auto& cctl = f.reg().add("ctlopt", "Ctrl Option E", sc("Ctrl+Alt+E"));
    Counter nopt(copt), nsopt(csopt), ncmd(ccmd), nctl(cctl);
    f.ctx.update(0);
    tf.focus();
    REQUIRE(tf.hasFocus());
    press(f.ctx, f.win, Key::E, Modifiers{.alt = true});
    press(f.ctx, f.win, Key::E, Modifiers{.shift = true, .alt = true});
    CHECK(nopt.n == 0);
    CHECK(nsopt.n == 0);
    // Cmd with Option is still a command chord. Ctrl+Option without Cmd falls under the AltGr
    // rule, as on every platform.
    press(f.ctx, f.win, Key::E, Modifiers{.alt = true, .super = true});
    press(f.ctx, f.win, Key::E, Modifiers{.ctrl = true, .alt = true});
    CHECK(ncmd.n == 1);
    CHECK(nctl.n == 0);
    // Outside text input, Option chords fire.
    btn.focus();
    REQUIRE(btn.hasFocus());
    press(f.ctx, f.win, Key::E, Modifiers{.alt = true});
    press(f.ctx, f.win, Key::E, Modifiers{.shift = true, .alt = true});
    CHECK(nopt.n == 1);
    CHECK(nsopt.n == 1);
}

TEST_CASE("off Apple, Alt in a text field still fires its binding") {
    Fixture f;
    auto& tf = f.col.add<wb::TextField>("x");
    auto& c = f.reg().add("alt", "Alt E", sc("Alt+E"));
    Counter n(c);
    f.ctx.update(0);
    tf.focus();
    press(f.ctx, f.win, Key::E, Modifiers{.alt = true});
    CHECK(n.n == 1);
}

TEST_CASE("an app-level Space command does not stop a focused Button being pressed with Space") {
    Fixture f;
    auto& btn = f.col.add<wb::Button>("b");
    auto& cmd = f.reg().add("play", "Play", sc("Space"));
    Counter c(cmd);
    int clicks = 0;
    auto conn = btn.clicked.connect([&] { ++clicks; });
    f.ctx.update(0);
    // Nothing focused uses Space: the command fires.
    REQUIRE(f.win.focusedWidget() == nullptr);
    press(f.ctx, f.win, Key::Space);
    CHECK(c.n == 1);
    CHECK(clicks == 0);
    btn.focus();
    REQUIRE(btn.hasFocus());
    press(f.ctx, f.win, Key::Space);
    CHECK(clicks == 1);
    CHECK(c.n == 1);
    // A modified key keeps the old order: bindings first.
    auto& shifted = f.reg().add("shiftplay", "Shift Play", sc("Shift+Space"));
    Counter cs(shifted);
    press(f.ctx, f.win, Key::Space, Modifiers{.shift = true});
    CHECK(cs.n == 1);
    CHECK(clicks == 1);
}

TEST_CASE("plain Tab and arrow bindings yield to built-in navigation") {
    Fixture f;
    auto& a = f.col.add<wb::Button>("a");
    auto& b = f.col.add<wb::Button>("b");
    auto& tab = f.reg().add("tab", "Tab", sc("Tab"));
    auto& down = f.reg().add("down", "Down", sc("Down"));
    auto& left = f.reg().add("left", "Left", sc("Left"));
    Counter ntab(tab), ndown(down), nleft(left);
    f.ctx.update(0);
    a.focus();
    press(f.ctx, f.win, Key::Tab);
    CHECK(b.hasFocus());
    CHECK(ntab.n == 0);
    press(f.ctx, f.win, Key::Tab, Modifiers{.shift = true});
    CHECK(a.hasFocus());
    press(f.ctx, f.win, Key::Down);
    CHECK(b.hasFocus());
    CHECK(ndown.n == 0);
    // No focusable widget lies to the left: navigation does not use the key.
    press(f.ctx, f.win, Key::Left);
    CHECK(b.hasFocus());
    CHECK(nleft.n == 1);
}

TEST_CASE("F2 still fires while a text field is focused") {
    Fixture f;
    auto& tf = f.col.add<wb::TextField>("x");
    auto& cmd = f.reg().add("rename", "Rename", sc("F2"));
    Counter c(cmd);
    f.ctx.update(0);
    tf.focus();
    press(f.ctx, f.win, Key::F2);
    CHECK(c.n == 1);
}

TEST_CASE("a widget-scoped shortcut fires only with focus inside that widget, innermost first") {
    Fixture f;
    auto& a = f.col.add<wb::Panel>();
    auto& ba = a.add<wb::Button>("a");
    auto& b = f.col.add<wb::Panel>();
    auto& bb = b.add<wb::Button>("b");
    auto& inner = b.add<wb::Panel>();
    auto& bi = inner.add<wb::Button>("i");
    auto& be = f.col.add<wb::Button>("elsewhere");
    // The inner scope is registered first and the outer ones after it: the level decides, not
    // the registration order.
    auto& ci = f.reg().add("i.del", "Delete inner", sc("Delete"));
    ci.setScope(ShortcutScope::of(inner));
    auto& cb = f.reg().add("b.del", "Delete B", sc("Delete"));
    cb.setScope(ShortcutScope::of(b));
    auto& ca = f.reg().add("a.del", "Delete A", sc("Delete"));
    ca.setScope(ShortcutScope::of(a));
    CHECK(ci.scope().kind == ShortcutScope::Kind::Widget);
    CHECK(ci.scope().widget == &inner);
    Counter na(ca), nb(cb), ni(ci);
    f.ctx.update(0);
    bi.focus();
    press(f.ctx, f.win, Key::Delete);
    CHECK(ni.n == 1);
    CHECK(nb.n == 0);
    CHECK(na.n == 0);
    bb.focus();
    press(f.ctx, f.win, Key::Delete);
    CHECK(nb.n == 1);
    CHECK(ni.n == 1);
    ba.focus();
    press(f.ctx, f.win, Key::Delete);
    CHECK(na.n == 1);
    be.focus();
    press(f.ctx, f.win, Key::Delete);
    CHECK(na.n == 1);
    CHECK(nb.n == 1);
    CHECK(ni.n == 1);
}

TEST_CASE("a window-scoped shortcut beats an application one and fires only in its window") {
    Fixture f;
    auto& w2 = f.ctx.createWindow({.size{200, 200}});
    // The window binding is registered first, the application one after it: the level decides.
    auto& win = f.reg().add("win", "Win", sc("F5"));
    win.setScope(ShortcutScope::of(f.win));
    CHECK(win.scope().window == &f.win);
    auto& app = f.reg().add("app", "App", sc("F5"));
    // A raw application binding registered last of all loses too.
    int raw = 0;
    KeyBinding kb = f.reg().bindKey(sc("F5"), ShortcutScope::application(), [&] {
        ++raw;
        return true;
    });
    Counter na(app), nw(win);
    f.ctx.update(0);
    press(f.ctx, f.win, Key::F5);
    CHECK(nw.n == 1);
    CHECK(na.n == 0);
    CHECK(raw == 0);
    kb.disconnect();
    press(f.ctx, w2, Key::F5);  // the window scope does not apply in another window
    CHECK(nw.n == 1);
    CHECK(na.n == 1);
    // Re-registering the application command (a shortcut change) does not let it win.
    app.setShortcut(std::nullopt).setShortcut(sc("F5"));
    press(f.ctx, f.win, Key::F5);
    CHECK(nw.n == 2);
    CHECK(na.n == 1);
}

TEST_CASE("a widget-scoped shortcut beats a more recent window-scoped one") {
    Fixture f;
    auto& panel = f.col.add<wb::Panel>();
    auto& in = panel.add<wb::Button>("in");
    auto& out = f.col.add<wb::Button>("out");
    auto& wid = f.reg().add("wid", "Widget", sc("F5"));
    wid.setScope(ShortcutScope::of(panel));
    auto& win = f.reg().add("win", "Window", sc("F5"));
    win.setScope(ShortcutScope::of(f.win));
    Counter nwid(wid), nwin(win);
    f.ctx.update(0);
    in.focus();
    press(f.ctx, f.win, Key::F5);
    CHECK(nwid.n == 1);
    CHECK(nwin.n == 0);
    out.focus();
    press(f.ctx, f.win, Key::F5);
    CHECK(nwid.n == 1);
    CHECK(nwin.n == 1);
}

TEST_CASE("a disabled command's shortcut falls through to the next binding") {
    Fixture f;
    auto& older = f.reg().add("older", "Older", sc("F4"));
    auto& newer = f.reg().add("newer", "Newer", sc("F4"));
    Counter no(older), nn(newer);
    f.ctx.update(0);
    press(f.ctx, f.win, Key::F4);
    CHECK(nn.n == 1);  // most recently registered first
    CHECK(no.n == 0);
    newer.setEnabled(false);
    CHECK_FALSE(newer.trigger());
    press(f.ctx, f.win, Key::F4);
    CHECK(nn.n == 1);
    CHECK(no.n == 1);
}

TEST_CASE("the updater runs before a shortcut is matched") {
    Fixture f;
    auto& cmd = f.reg().add("u", "U", sc("F7"));
    int runs = 0;
    cmd.setUpdater([&](wb::Command& c) {
        ++runs;
        c.setEnabled(false);
    });
    Counter c(cmd);
    f.ctx.update(0);
    press(f.ctx, f.win, Key::F7);
    CHECK(runs == 1);
    CHECK(c.n == 0);
    CHECK_FALSE(cmd.enabled());
    cmd.update();
    CHECK(runs == 2);
}

TEST_CASE("a repeat triggers only an auto-repeat command and is consumed either way") {
    Fixture f;
    auto& row = f.col.add<wb::Row>();
    auto& b1 = row.add<wb::Button>("one");
    auto& b2 = row.add<wb::Button>("two");
    // Shift+Right: a modified arrow reaches bindings before spatial navigation.
    auto& cmd = f.reg().add("right", "Right", sc("Shift+Right"));
    Counter c(cmd);
    f.ctx.update(0);
    b1.focus();
    repeatKey(f.ctx, f.win, Key::Right, Modifiers{.shift = true});
    CHECK(c.n == 0);
    CHECK(b1.hasFocus());  // consumed: no spatial navigation
    CHECK_FALSE(cmd.autoRepeat());
    cmd.setAutoRepeat(true);
    repeatKey(f.ctx, f.win, Key::Right, Modifiers{.shift = true});
    CHECK(c.n == 1);
    CHECK(b1.hasFocus());
    CHECK_FALSE(b2.hasFocus());
}

TEST_CASE("checkable commands toggle on trigger and emit changed once") {
    Fixture f;
    auto& cmd = f.reg().add("wrap", "Word Wrap");
    int changes = 0;
    wb::ScopedConnection sc1 = cmd.changed.connect([&] { ++changes; });
    cmd.setCheckable(true);
    CHECK(cmd.checkable());
    CHECK(changes == 1);
    changes = 0;
    CHECK(cmd.trigger());
    CHECK(cmd.checked());
    CHECK(changes == 1);
    CHECK(cmd.trigger());
    CHECK_FALSE(cmd.checked());
    CHECK(changes == 2);
    // A setter that changes nothing emits nothing.
    cmd.setCheckable(true).setLabel("Word Wrap").setEnabled(true);
    CHECK(changes == 2);
    cmd.setLabel("Wrap");
    CHECK(changes == 3);
    CHECK(cmd.label() == "Wrap");
    // A plain command does not toggle.
    auto& plain = f.reg().add("plain", "Plain");
    CHECK(plain.trigger());
    CHECK_FALSE(plain.checked());
}

TEST_CASE("radio group commands check exactly one") {
    Fixture f;
    auto& a = f.reg().add("a", "A");
    auto& b = f.reg().add("b", "B");
    auto& c = f.reg().add("c", "C");
    a.setGroup("g");
    b.setGroup("g");
    c.setGroup("g");
    CHECK(a.checkable());
    CHECK(a.group() == "g");
    a.trigger();
    CHECK(a.checked());
    b.trigger();
    CHECK_FALSE(a.checked());
    CHECK(b.checked());
    CHECK_FALSE(c.checked());
    b.trigger();  // a checked radio stays checked
    CHECK(b.checked());
    c.setChecked(true);
    CHECK_FALSE(a.checked());
    CHECK_FALSE(b.checked());
    CHECK(c.checked());
}

TEST_CASE("removing a command from its own triggered handler is safe") {
    Fixture f;
    auto& cmd = f.reg().add("bye", "Bye", sc("F8"));
    int removed = 0, after = 0;
    wb::ScopedConnection r = cmd.removed.connect([&] { ++removed; });
    cmd.onTriggered([&] {
        CHECK(f.reg().remove("bye"));
        CHECK(f.reg().find("bye") == nullptr);
    });
    cmd.onTriggered([&] { ++after; });  // still runs: the command lives until trigger() returns
    f.ctx.update(0);
    press(f.ctx, f.win, Key::F8);
    CHECK(removed == 1);
    CHECK(after == 1);
    CHECK(f.reg().commands().empty());
    CHECK_FALSE(f.reg().remove("bye"));
    int reached = 0;
    KeyBinding probe = f.reg().bindKey(
        sc("F8"), ShortcutScope::application(),
        [&] {
            ++reached;
            return true;
        },
        KeyBinding::Fallback);
    press(f.ctx, f.win, Key::F8);  // the binding went with it: the key reaches the fallback
    CHECK(reached == 1);
    CHECK(after == 1);
    CHECK(removed == 1);
}

TEST_CASE("a binding scoped to a destroyed widget never fires") {
    Fixture f;
    auto& panel = f.col.add<wb::Panel>();
    auto& in = panel.add<wb::Button>("in");
    auto& out = f.col.add<wb::Button>("out");
    auto& cmd = f.reg().add("p", "P", sc("F3"));
    cmd.setScope(ShortcutScope::of(panel));
    int raw = 0;
    KeyBinding kb = f.reg().bindKey(sc("F3"), ShortcutScope::of(panel), [&] {
        ++raw;
        return false;  // lets the key continue to the command
    });
    CHECK(kb.active());
    Counter c(cmd);
    f.ctx.update(0);
    in.focus();
    press(f.ctx, f.win, Key::F3);  // alive: both fire
    CHECK(raw == 1);
    CHECK(c.n == 1);
    panel.remove();
    f.ctx.update(0);
    out.focus();
    press(f.ctx, f.win, Key::F3);
    CHECK(c.n == 1);
    CHECK(raw == 1);
    CHECK_FALSE(kb.active());
    CHECK(cmd.scope().kind == ShortcutScope::Kind::Widget);
    CHECK(cmd.scope().widget == nullptr);
    // A new panel (perhaps at the old address) does not pick up the dead bindings.
    auto& again = f.col.add<wb::Panel>();
    auto& in2 = again.add<wb::Button>("in2");
    f.ctx.update(0);
    in2.focus();
    press(f.ctx, f.win, Key::F3);
    CHECK(c.n == 1);
    CHECK(raw == 1);
    // A window scope dies with its window too.
    auto& w2 = f.ctx.createWindow({.size{100, 100}});
    auto& wcmd = f.reg().add("w", "W", sc("F9"));
    wcmd.setScope(ShortcutScope::of(w2));
    KeyBinding wkb = f.reg().bindKey(sc("F9"), ShortcutScope::of(w2), [] { return true; });
    f.ctx.destroyWindow(w2);
    CHECK_FALSE(wkb.active());
    CHECK(wcmd.scope().kind == ShortcutScope::Kind::Window);
    CHECK(wcmd.scope().window == nullptr);
}

TEST_CASE("a KeyBinding unregisters when destroyed") {
    Fixture f;
    int n = 0;
    {
        KeyBinding kb = f.reg().bindKey(sc("F10"), ShortcutScope::application(), [&] {
            ++n;
            return true;
        });
        f.ctx.update(0);
        press(f.ctx, f.win, Key::F10);
        CHECK(n == 1);
        KeyBinding moved = std::move(kb);
        CHECK_FALSE(kb.active());
        CHECK(moved.active());
        press(f.ctx, f.win, Key::F10);
        CHECK(n == 2);
    }
    press(f.ctx, f.win, Key::F10);
    CHECK(n == 2);
    KeyBinding d = f.reg().bindKey(sc("F10"), ShortcutScope::application(), [&] {
        ++n;
        return true;
    });
    d.disconnect();
    CHECK_FALSE(d.active());
    press(f.ctx, f.win, Key::F10);
    CHECK(n == 2);
}

TEST_CASE("a KeyBinding destroyed after its Context is safe") {
    KeyBinding none;
    CHECK_FALSE(none.active());
    none.disconnect();
    KeyBinding kb;
    {
        auto ctx = std::make_unique<wb::Context>();
        auto& w = ctx->createWindow({.size{100, 100}});
        auto& p = w.root().add<wb::Panel>();
        kb = ctx->commands().bindKey(sc("F11"), ShortcutScope::of(p), [] { return true; });
        CHECK(kb.active());
    }
    CHECK_FALSE(kb.active());
    kb.disconnect();
}

TEST_CASE("bindKey and setScope throw logic_error for a widget outside a window") {
    Fixture f;
    wb::Panel loose;
    auto& cmd = f.reg().add("x", "X", sc("F1"));
    CHECK_THROWS_AS((void)f.reg().bindKey(sc("F1"), ShortcutScope::of(loose), [] { return true; }),
                    std::logic_error);
    CHECK_THROWS_AS(cmd.setScope(ShortcutScope::of(loose)), std::logic_error);
    CHECK(cmd.scope().kind == ShortcutScope::Kind::Application);
}

TEST_CASE("bindKey and setScope throw logic_error for a widget being destroyed") {
    Fixture f;
    auto& panel = f.col.add<wb::Panel>();
    auto& child = panel.add<wb::Button>("child");
    auto& cmd = f.reg().add("x", "X", sc("F1"));
    int ownThrows = 0, parentThrows = 0;
    // Destroyed handlers must not throw: each catches what it provokes.
    wb::ScopedConnection own = panel.destroyed.connect([&] {
        try {
            (void)f.reg().bindKey(sc("F1"), ShortcutScope::of(panel), [] { return true; });
        } catch (const std::logic_error&) {
            ++ownThrows;
        }
        try {
            cmd.setScope(ShortcutScope::of(panel));
        } catch (const std::logic_error&) {
            ++ownThrows;
        }
    });
    // The child goes first; its parent is already dying then.
    wb::ScopedConnection fromChild = child.destroyed.connect([&] {
        try {
            (void)f.reg().bindKey(sc("F1"), ShortcutScope::of(panel), [] { return true; });
        } catch (const std::logic_error&) {
            ++parentThrows;
        }
    });
    panel.remove();
    CHECK(ownThrows == 2);
    CHECK(parentThrows == 1);
    CHECK(cmd.scope().kind == ShortcutScope::Kind::Application);
}

TEST_CASE("a fallback binding is tried after every normal binding at every level") {
    Fixture f;
    int fallback = 0, normal = 0;
    KeyBinding fb = f.reg().bindKey(
        sc("Alt+F"), ShortcutScope::of(f.win),
        [&] {
            ++fallback;
            return true;
        },
        KeyBinding::Fallback);
    f.ctx.update(0);
    press(f.ctx, f.win, Key::F, Modifiers{.alt = true});
    CHECK(fallback == 1);  // no normal binding: it fires
    KeyBinding app = f.reg().bindKey(sc("Alt+F"), ShortcutScope::application(), [&] {
        ++normal;
        return true;
    });
    press(f.ctx, f.win, Key::F, Modifiers{.alt = true});
    CHECK(normal == 1);
    CHECK(fallback == 1);
}

TEST_CASE("fallbacks at several levels are tried innermost first") {
    Fixture f;
    auto& panel = f.col.add<wb::Panel>();
    auto& in = panel.add<wb::Button>("in");
    std::vector<std::string> calls;
    auto fb = [&](std::string name, bool consume) {
        return [&calls, name, consume] {
            calls.push_back(name);
            return consume;
        };
    };
    // Registered innermost first, so recency alone would pick the application one.
    KeyBinding w = f.reg().bindKey(sc("Alt+G"), ShortcutScope::of(panel), fb("widget", false),
                                   KeyBinding::Fallback);
    KeyBinding n = f.reg().bindKey(sc("Alt+G"), ShortcutScope::of(f.win), fb("window", false),
                                   KeyBinding::Fallback);
    KeyBinding a = f.reg().bindKey(sc("Alt+G"), ShortcutScope::application(), fb("app", true),
                                   KeyBinding::Fallback);
    f.ctx.update(0);
    in.focus();
    press(f.ctx, f.win, Key::G, Modifiers{.alt = true});
    CHECK(calls == std::vector<std::string>{"widget", "window", "app"});
}

TEST_CASE("a fallback fires when the normal command is disabled") {
    Fixture f;
    auto& cmd = f.reg().add("alt.h", "H", sc("Alt+H"));
    int fallback = 0;
    KeyBinding fb = f.reg().bindKey(
        sc("Alt+H"), ShortcutScope::of(f.win),
        [&] {
            ++fallback;
            return true;
        },
        KeyBinding::Fallback);
    Counter c(cmd);
    f.ctx.update(0);
    press(f.ctx, f.win, Key::H, Modifiers{.alt = true});
    CHECK(c.n == 1);
    CHECK(fallback == 0);
    cmd.setEnabled(false);
    press(f.ctx, f.win, Key::H, Modifiers{.alt = true});
    CHECK(c.n == 1);
    CHECK(fallback == 1);
}

TEST_CASE("an updater that removes its own command is safe") {
    Fixture f;
    auto& cmd = f.reg().add("gone", "Gone", sc("F12"));
    int runs = 0, removed = 0;
    wb::ScopedConnection r = cmd.removed.connect([&] { ++removed; });
    cmd.setUpdater([&](wb::Command&) {
        ++runs;
        f.reg().remove("gone");
    });
    f.ctx.update(0);
    press(f.ctx, f.win, Key::F12);
    CHECK(runs == 1);
    CHECK(removed == 1);
    CHECK(f.reg().find("gone") == nullptr);
}

TEST_CASE("plainLabel strips mnemonic marks") {
    Fixture f;
    auto& a = f.reg().add("file", "&File");
    auto& b = f.reg().add("fish", "Fish && Chips");
    auto& c = f.reg().add("odd", "Save &As&");
    CHECK(a.plainLabel() == "File");
    CHECK(a.label() == "&File");
    CHECK(b.plainLabel() == "Fish & Chips");
    CHECK(c.plainLabel() == "Save As");
    CHECK_FALSE(a.autoRepeat());
    a.setAutoRepeat(true);
    CHECK(a.autoRepeat());
    a.setAutoRepeat(false);
    CHECK_FALSE(a.autoRepeat());
}

TEST_CASE("add throws on a duplicate id") {
    Fixture f;
    auto& a = f.reg().add("dup", "One");
    CHECK_THROWS_AS(f.reg().add("dup", "Two"), std::logic_error);
    CHECK(f.reg().find("dup") == &a);
    CHECK(f.reg().commands().size() == 1);
}

TEST_CASE("a shortcut scoped to a panel fires while a popup anchored in it is focused") {
    Fixture f;
    auto& panel = f.col.add<wb::Panel>();
    auto& dd = panel.add<wb::Dropdown>(std::vector<std::string>{"one", "two"});
    auto& cmd = f.reg().add("del", "Delete", sc("Delete"));
    cmd.setScope(ShortcutScope::of(panel));
    Counter c(cmd);
    f.ctx.update(0);
    dd.focus();
    press(f.ctx, f.win, Key::Enter);  // opens the list and focuses an item
    f.ctx.update(0);
    REQUIRE(dd.isOpen());
    REQUIRE(f.win.focusedWidget() != nullptr);
    REQUIRE(f.win.focusedWidget()->typeName() == "DropdownItem");
    press(f.ctx, f.win, Key::Delete);
    CHECK(c.n == 1);
}

TEST_CASE("a handler returning false lets the key continue") {
    Fixture f;
    auto& row = f.col.add<wb::Row>();
    auto& b1 = row.add<wb::Button>("one");
    auto& b2 = row.add<wb::Button>("two");
    int calls = 0;
    // Shift+Right: a modified arrow reaches bindings before spatial navigation.
    KeyBinding kb = f.reg().bindKey(sc("Shift+Right"), ShortcutScope::application(), [&] {
        ++calls;
        return false;
    });
    f.ctx.update(0);
    b1.focus();
    press(f.ctx, f.win, Key::Right, Modifiers{.shift = true});
    CHECK(calls == 1);
    CHECK(b2.hasFocus());
}

TEST_CASE("commandsFor lists the commands on a shortcut in add order") {
    Fixture f;
    auto& a = f.reg().add("a", "A", sc("Primary+K"));
    f.reg().add("b", "B", sc("Primary+J"));
    auto& c = f.reg().add("c", "C", sc("Primary+K"));
    CHECK(f.reg().commandsFor(sc("Primary+K")) == std::vector<wb::Command*>{&a, &c});
    CHECK(f.reg().commandsFor(sc("Primary+L")).empty());
    auto all = f.reg().commands();
    REQUIRE(all.size() == 3);
    CHECK(all[0]->id() == "a");
    CHECK(all[2]->id() == "c");
    wb::Icon icon{};
    a.setIcon(icon);
    CHECK(a.icon() == icon);
    CHECK(a.icon()->size == wb::Size{16, 16});
}

namespace {
// Focusable; on any key-down it removes its parent (deferred: routing runs in a dispatch scope)
// and declines the key.
struct RemovesParent : wb::Widget {
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down && parent()) parent()->remove();
        return false;
    }
};
}  // namespace

TEST_CASE("a widget scope pending removal is skipped by routing") {
    Fixture f;
    auto& panel = f.col.add<wb::Panel>();
    auto& w = panel.add<RemovesParent>();
    auto& wid = f.reg().add("wid", "Widget", sc("F3"));
    wid.setScope(ShortcutScope::of(panel));
    auto& app = f.reg().add("app", "App", sc("F3"));
    Counter nwid(wid), napp(app);
    f.ctx.update(0);
    w.focus();
    REQUIRE(w.hasFocus());
    press(f.ctx, f.win, Key::F3);
    CHECK(nwid.n == 0);  // the focused widget's panel awaits removal
    CHECK(napp.n == 1);  // other levels still apply
    CHECK(f.col.children().empty());
}

TEST_CASE("a shortcut handler runs in a dispatch scope, so removals wait") {
    Fixture f;
    auto& panel = f.col.add<wb::Panel>();
    auto& in = panel.add<wb::Button>("in");
    auto& cmd = f.reg().add("close", "Close", sc("F3"));
    cmd.setScope(ShortcutScope::of(panel));
    bool stillAttached = false;
    cmd.onTriggered([&] {
        panel.remove();  // the scope widget and the focused widget
        stillAttached = panel.parent() == &f.col && in.window() == &f.win;
    });
    f.ctx.update(0);
    in.focus();
    press(f.ctx, f.win, Key::F3);
    CHECK(stillAttached);
    CHECK(f.col.children().empty());
    CHECK(cmd.scope().widget == nullptr);
}

TEST_CASE("a keypad key types in a text widget, as a digit does") {
    Fixture f;
    auto& tf = f.col.add<wb::TextField>("a");
    auto& te = f.col.add<wb::TextEdit>("b");
    auto& cmd = f.reg().add("pad", "Pad", sc("Keypad5"));
    Counter c(cmd);
    int raw = 0, digit = 0;
    auto k1 = f.reg().bindKey(sc("KeypadAdd"), ShortcutScope::application(), [&] {
        ++raw;
        return true;
    });
    auto k2 = f.reg().bindKey(sc("5"), ShortcutScope::application(), [&] {
        ++digit;
        return true;
    });
    int chord = 0, fkey = 0;
    auto k3 = f.reg().bindKey(sc("Ctrl+Keypad5"), ShortcutScope::application(), [&] {
        ++chord;
        return true;
    });
    auto k4 = f.reg().bindKey(sc("F13"), ShortcutScope::application(), [&] {
        ++fkey;
        return true;
    });
    f.ctx.update(0);
    for (wb::Widget* w : {static_cast<wb::Widget*>(&tf), static_cast<wb::Widget*>(&te)}) {
        w->focus();
        press(f.ctx, f.win, Key::Keypad5);
        press(f.ctx, f.win, Key::KeypadAdd);
        press(f.ctx, f.win, Key::Num5);
        press(f.ctx, f.win, Key::Keypad5, {.shift = true});
        CHECK(c.n == 0);
        CHECK(raw == 0);
        CHECK(digit == 0);
        press(f.ctx, f.win, Key::Keypad5, ctrl());
        press(f.ctx, f.win, Key::F13);
    }
    CHECK(chord == 2);
    CHECK(fkey == 2);
    // The text itself still arrives as text input.
    tf.focus();
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"5"});
    f.ctx.update(0);
    CHECK(tf.text().find('5') != std::string::npos);
    te.focus();
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"7"});
    f.ctx.update(0);
    CHECK(te.text().find('7') != std::string::npos);
    f.win.clearFocus();
}

// --- Context::commandWindow -------------------------------------------------------------------

namespace {

// Two windows and a command that notes the window it is used from, in its updater and its handler.
struct TwoWindows : Fixture {
    wb::Window& other = ctx.createWindow({.size{300, 300}});
    wb::Command& cmd = reg().add("edit.undo", "Undo", sc("Ctrl+Z"));
    std::vector<wb::Window*> updated, ran;
    TwoWindows() {
        cmd.setUpdater([this](wb::Command&) { updated.push_back(ctx.commandWindow()); });
        cmd.onTriggered([this] { ran.push_back(ctx.commandWindow()); });
        ctx.update(0);
    }
    ~TwoWindows() { CHECK(ctx.commandWindow() == nullptr); }
    // What was noted since the last call: every window of it the same one, or null.
    void check(wb::Window* updatedFrom, wb::Window* ranFrom) {
        REQUIRE_FALSE(updated.empty());
        for (const wb::Window* w : updated) CHECK(w == updatedFrom);
        REQUIRE(ran.size() == 1);
        CHECK(ran[0] == ranFrom);
        CHECK(ctx.commandWindow() == nullptr);
        updated.clear();
        ran.clear();
    }
    void mouse(wb::Window& w, wb::Vec2 at, int button) {
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, at, button});
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, at, button});
        ctx.update(0);
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("commandWindow: keys and a pad's buttons") {
    TwoWindows f;
    CHECK(f.ctx.commandWindow() == nullptr);
    press(f.ctx, f.win, Key::Z, ctrl());
    f.check(&f.win, &f.win);
    press(f.ctx, f.other, Key::Z, ctrl());
    f.check(&f.other, &f.other);
    f.cmd.setGamepadButton(wb::GamepadButton::Start);
    f.ctx.queueEvent(f.other.id(), wb::GamepadEvent{wb::GamepadButton::Start, true});
    f.ctx.update(0);
    f.check(&f.other, &f.other);
    // A player's pad, from the player's part of the window.
    auto& part = f.other.root().add<wb::Column>();
    part.setPlayerScope(1);
    part.add<wb::Button>("p");
    f.ctx.queueGamepadDevice({7, true, wb::GamepadType::Xbox, "Pad"});
    f.ctx.update(0);
    f.ctx.setGamepadPlayer(7, 1);
    f.ctx.queueEvent(f.other.id(), wb::GamepadEvent{.button = wb::GamepadButton::Start, .down = true, .gamepadId = 7});
    f.ctx.update(0);
    f.check(&f.other, &f.other);
    // The raw bindings' handlers know it too.
    wb::Window* seen = nullptr;
    const KeyBinding raw = f.reg().bindKey(sc("Ctrl+K"), ShortcutScope::application(), [&] {
        seen = f.ctx.commandWindow();
        return true;
    });
    press(f.ctx, f.other, Key::K, ctrl());
    CHECK(seen == &f.other);
}

TEST_CASE("commandWindow: from code it is null") {
    TwoWindows f;
    press(f.ctx, f.other, Key::Z, ctrl());
    f.check(&f.other, &f.other);
    f.cmd.update();
    f.cmd.trigger();
    f.check(nullptr, nullptr);
    // A plain button's handler is code too.
    auto& b = f.other.root().add<wb::Button>("b");
    b.layout().offsets = {0, 0, 50, 30};
    b.onClick([&] {
        f.cmd.update();
        f.cmd.trigger();
    });
    f.ctx.update(0);
    f.mouse(f.other, {10, 10}, 0);
    f.check(nullptr, nullptr);
}

TEST_CASE("commandWindow: a menu, a context menu, a menu bar and a toolbar") {
    TwoWindows f;
    auto& col = f.other.root().add<wb::Column>();
    SUBCASE("a menu, asked again after it opened") {
        auto& at = col.add<wb::Button>("at");
        auto& menu = f.other.overlay().add<wb::Menu>();
        wb::MenuItem& it = menu.addCommand(f.cmd);
        f.ctx.update(0);
        menu.showBelow(at, true);
        f.ctx.update(0);
        CHECK(f.updated.size() >= 2);
        f.mouse(f.other, it.bounds().center(), 0);
        f.check(&f.other, &f.other);
    }
    SUBCASE("a context menu") {
        auto& at = col.add<wb::Button>("at");
        auto& menu = f.other.overlay().add<wb::Menu>();
        wb::MenuItem& it = menu.addCommand(f.cmd);
        at.setContextMenu(&menu);
        f.ctx.update(0);
        f.mouse(f.other, at.bounds().center(), 2);
        REQUIRE(menu.isOpen());
        f.mouse(f.other, it.bounds().center(), 0);
        f.check(&f.other, &f.other);
    }
    SUBCASE("a menu bar") {
        auto& bar = col.add<wb::MenuBar>();
        wb::Menu& menu = bar.addMenu("&Edit");
        menu.addCommand(f.cmd);
        f.ctx.update(0);
        press(f.ctx, f.other, Key::E, {.alt = true});
        REQUIRE(menu.isOpen());
        press(f.ctx, f.other, Key::Enter);
        f.check(&f.other, &f.other);
    }
    SUBCASE("a toolbar") {
        auto& bar = col.add<wb::Toolbar>();
        wb::ToolButton& b = bar.addCommand(f.cmd);
        f.ctx.update(0);
        f.mouse(f.other, b.bounds().center(), 0);
        f.check(&f.other, &f.other);
    }
    SUBCASE("a menu that moved to another window") {
        auto& at = f.col.add<wb::Button>("at");
        auto& menu = f.other.overlay().add<wb::Menu>();
        wb::MenuItem& it = menu.addCommand(f.cmd);
        REQUIRE(menu.moveTo(f.win.overlay()));
        f.ctx.update(0);
        menu.showBelow(at, false);
        f.ctx.update(0);
        f.mouse(f.win, it.bounds().center(), 0);
        f.check(&f.win, &f.win);
    }
}

TEST_CASE("commandWindow: commands that run others") {
    TwoWindows f;
    // A handler that triggers another command does it for its own window.
    wb::Command& outer = f.reg().add("outer", "Outer", sc("Ctrl+O"));
    wb::Window* after = nullptr;
    outer.onTriggered([&] {
        f.cmd.update();
        f.cmd.trigger();
        after = f.ctx.commandWindow();
    });
    press(f.ctx, f.other, Key::O, ctrl());
    f.check(&f.other, &f.other);
    CHECK(after == &f.other);
    // One that opens another window's menu: that menu's commands are asked for its own window.
    auto& at = f.win.root().add<wb::Button>("at");
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addCommand(f.cmd);
    f.ctx.update(0);
    wb::Command& opens = f.reg().add("opens", "Opens", sc("Ctrl+M"));
    opens.onTriggered([&] {
        menu.showBelow(at, false);
        after = f.ctx.commandWindow();
    });
    after = nullptr;
    press(f.ctx, f.other, Key::M, ctrl());
    CHECK(after == &f.other);
    REQUIRE_FALSE(f.updated.empty());
    for (const wb::Window* w : f.updated) CHECK(w == &f.win);
}

TEST_CASE("commandWindow: a handler that destroys the window, and one that throws") {
    TwoWindows f;
    wb::Window* after = nullptr;
    f.cmd.onTriggered([&] {
        f.ctx.destroyWindow(f.other);
        after = f.ctx.commandWindow();  // it goes once the handlers have returned
    });
    SUBCASE("from a key") { press(f.ctx, f.other, Key::Z, ctrl()); }
    SUBCASE("from a toolbar") {
        wb::ToolButton& b = f.other.root().add<wb::Column>().add<wb::Toolbar>().addCommand(f.cmd);
        f.ctx.update(0);
        f.mouse(f.other, b.bounds().center(), 0);
    }
    SUBCASE("from a menu") {
        auto& menu = f.other.overlay().add<wb::Menu>();
        wb::MenuItem& it = menu.addCommand(f.cmd);
        f.ctx.update(0);
        menu.showAt(f.other.root(), {20, 20}, false);
        f.ctx.update(0);
        f.mouse(f.other, it.bounds().center(), 0);
    }
    CHECK(after == &f.other);
    REQUIRE(f.ctx.windows().size() == 1);
    CHECK(f.ctx.windows()[0] == &f.win);
    CHECK(f.ctx.commandWindow() == nullptr);
    wb::Command& bad = f.reg().add("bad", "Bad", sc("Ctrl+B"));
    bad.onTriggered([] { throw std::runtime_error("no"); });
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::B, true, false, ctrl()});
    CHECK_THROWS(f.ctx.update(0));
    CHECK(f.ctx.commandWindow() == nullptr);
    f.ctx.update(0);
}
