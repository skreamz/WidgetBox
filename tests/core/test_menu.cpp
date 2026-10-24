#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p});
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p});
    c.update(0);
}

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, p});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}

void collectItems(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
    for (auto& c : w.children()) {
        if (auto* it = dynamic_cast<wb::MenuItem*>(c.get())) out.push_back(it);
        collectItems(*c, out);
    }
}

std::vector<wb::MenuItem*> itemsOf(const wb::Menu& m) {
    std::vector<wb::MenuItem*> out;
    collectItems(m, out);
    return out;
}

bool checked(const wb::Widget& w) { return (w.state() & wb::Checked) != 0; }

// Solid axis-aligned quads (Painter::fillRect) exactly 1 layout unit high in colour c: the
// mnemonic underlines.
int underlines(const wb::DrawList& dl, wb::Color c, float scale = 1) {
    const std::uint32_t col = c.packABGR();
    int n = 0;
    for (const wb::DrawCmd& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t k = cmd.indexOffset; k + 6 <= cmd.indexOffset + cmd.indexCount; k += 3) {
            const std::uint32_t a = dl.indices[k];
            if (dl.indices[k + 1] != a + 1 || dl.indices[k + 2] != a + 2 || dl.indices[k + 3] != a ||
                dl.indices[k + 4] != a + 2 || dl.indices[k + 5] != a + 3)
                continue;
            const wb::Vertex* v = &dl.vertices[a];
            bool same = true;
            for (int i = 0; i < 4; ++i) same = same && v[i].color == col;
            if (!same || v[0].pos.y != v[1].pos.y || v[2].pos.y != v[3].pos.y || v[0].pos.x != v[3].pos.x ||
                v[1].pos.x != v[2].pos.x)
                continue;
            if (v[2].pos.y - v[0].pos.y == doctest::Approx(scale)) ++n;
        }
    }
    return n;
}

// A 300 x 300 window: a Column with two buttons (a, b) and a Menu in the overlay.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::Button& a;
    wb::Button& b;
    wb::Menu& m;

    explicit Fixture(wb::Size size = {300, 300})
        : win(ctx.createWindow({.size = size})),
          col(win.root().add<wb::Column>()),
          a(col.add<wb::Button>("Anchor")),
          b(col.add<wb::Button>("Other")),
          m(win.overlay().add<wb::Menu>()) {
        ctx.setAppleModifiers(false);
        a.layout().crossAlign = wb::Align::Start;
        b.layout().crossAlign = wb::Align::Start;
        ctx.update(0);
    }
    wb::Command& cmd(std::string id, std::string label, std::optional<wb::Shortcut> s = std::nullopt) {
        return ctx.commands().add(std::move(id), std::move(label), s);
    }
    std::size_t overlayCount() const { return win.overlay().children().size(); }
};

}  // namespace

TEST_CASE("a menu lists command items with their shortcut text") {
    Fixture f;
    CHECK(f.m.typeName() == "Menu");
    CHECK(f.m.role() == wb::Role::Menu);
    CHECK(f.m.focusable());
    wb::Command& save = f.cmd("save", "&Save", wb::Shortcut::parse("Primary+S"));
    wb::MenuItem& it = f.m.addCommand(save);
    CHECK(it.typeName() == "MenuItem");
    CHECK(it.role() == wb::Role::MenuItem);
    CHECK(it.focusable());
    CHECK(it.text() == "Save");
    CHECK(it.command() == &save);
    CHECK(it.submenu() == nullptr);
    CHECK(it.mnemonic() == U'S');
    CHECK(it.shortcutText() == "Ctrl+S");
    f.ctx.setAppleModifiers(true);
    CHECK(it.shortcutText() == "\xE2\x8C\x98S");
    // An action shows its shortcut without binding it.
    f.ctx.setAppleModifiers(false);
    wb::MenuItem& act = f.m.addAction("&Print", [] {}, wb::Shortcut::parse("Ctrl+P"));
    CHECK(act.command() == nullptr);
    CHECK(act.shortcutText() == "Ctrl+P");
    CHECK(f.m.addAction("Plain", [] {}).shortcutText().empty());
    // Following the command: label, shortcut, enabled.
    save.setLabel("Save &As");
    CHECK(it.text() == "Save As");
    CHECK(it.mnemonic() == U'A');
    save.setShortcut(wb::Shortcut::parse("Ctrl+Shift+S"));
    CHECK(it.shortcutText() == "Ctrl+Shift+S");
    save.setEnabled(false);
    CHECK_FALSE(it.enabled());
    save.setEnabled(true);
    CHECK(it.enabled());
}

TEST_CASE("clicking an item closes the menu and then triggers its command") {
    Fixture f;
    std::vector<std::string> log;
    wb::Command& c = f.cmd("go", "Go");
    c.onTriggered([&] { log.push_back(f.m.isOpen() ? "triggered while open" : "triggered"); });
    f.m.onClosed([&] { log.push_back("closed"); });
    wb::MenuItem& it = f.m.addCommand(c);
    f.a.focus();
    f.m.showBelow(f.a);
    f.ctx.update(0);
    REQUIRE(f.m.isOpen());
    CHECK(f.m.hasFocus());  // a mouse-opened menu focuses itself
    CHECK(f.m.bounds().y >= f.a.bounds().y + f.a.bounds().h);
    click(f.ctx, f.win, it.bounds().center());
    CHECK(log == std::vector<std::string>{"closed", "triggered"});
    CHECK_FALSE(f.m.isOpen());
    CHECK(f.a.hasFocus());
}

TEST_CASE("a context menu on a non-focusable panel returns focus to the TextField that had it") {
    Fixture f;
    auto& panel = f.col.add<wb::Panel>();
    panel.layout().preferred = wb::Size{100, 50};
    auto& tf = f.col.add<wb::TextField>("text");
    int ran = 0;
    wb::Widget* target = nullptr;
    wb::Vec2 at{};
    f.m.aboutToOpen.connect([&](wb::Widget& t, wb::Vec2 p) {
        target = &t;
        at = p;
    });
    f.m.addAction("Cut", [&] { ++ran; });
    f.ctx.update(0);
    tf.focus();
    const wb::Vec2 point = panel.bounds().center();
    f.m.showAt(panel, point);
    f.ctx.update(0);
    REQUIRE(f.m.isOpen());
    CHECK(target == &panel);
    CHECK(at.x == point.x);
    CHECK(at.y == point.y);
    CHECK(f.m.bounds().x == doctest::Approx(point.x));
    CHECK(f.m.hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(f.m.isOpen());
    CHECK(tf.hasFocus());
    // The same through an item's activation.
    f.m.showAt(panel, point);
    f.ctx.update(0);
    click(f.ctx, f.win, itemsOf(f.m)[0]->bounds().center());
    CHECK(ran == 1);
    CHECK(tf.hasFocus());
}

TEST_CASE("Tab closes an open menu") {
    Fixture f;
    wb::Menu& sub = f.m.addSubmenu("&More");
    sub.addAction("Leaf", [] {});
    f.m.addAction("Second", [] {});
    f.ctx.update(0);
    f.a.focus();
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    REQUIRE(itemsOf(f.m)[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Right);
    REQUIRE(sub.isOpen());
    REQUIRE(itemsOf(sub)[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK_FALSE(sub.isOpen());
    CHECK_FALSE(f.m.isOpen());
    // Focus went back to the anchor, and the Tab (not consumed) moved it on.
    CHECK(f.b.hasFocus());
}

TEST_CASE("Right on a leaf item of a submenu emits navigateOut once from the chain root") {
    Fixture f;
    std::vector<int> rootOut, subOut;
    f.m.navigateOut.connect([&](int d) { rootOut.push_back(d); });
    wb::Menu& sub = f.m.addSubmenu("More");
    sub.navigateOut.connect([&](int d) { subOut.push_back(d); });
    sub.addAction("Leaf", [] {});
    f.m.addAction("Plain", [] {});
    f.ctx.update(0);
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Right);
    REQUIRE(sub.isOpen());
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(rootOut == std::vector<int>{1});
    CHECK(subOut.empty());
    // Left in the submenu closes it; Left on the root emits -1.
    key(f.ctx, f.win, wb::Key::Left);
    CHECK_FALSE(sub.isOpen());
    CHECK(itemsOf(f.m)[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(rootOut == std::vector<int>{1, -1});
    // Right on a root item without a submenu emits +1.
    key(f.ctx, f.win, wb::Key::Down);
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(rootOut == std::vector<int>{1, -1, 1});
    CHECK(subOut.empty());
}

TEST_CASE("a disabled command's item is disabled and skipped by arrows") {
    Fixture f;
    f.m.addCommand(f.cmd("one", "One"));
    f.m.addCommand(f.cmd("two", "Two").setEnabled(false));
    f.m.addCommand(f.cmd("three", "Three"));
    f.ctx.update(0);
    auto its = itemsOf(f.m);
    REQUIRE(its.size() == 3);
    CHECK(its[0]->enabled());
    CHECK_FALSE(its[1]->enabled());
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    CHECK(its[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(its[2]->hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(its[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Up);
    CHECK(its[2]->hasFocus());
}

TEST_CASE("a checkable command shows checked and toggles") {
    Fixture f;
    wb::Command& c = f.cmd("grid", "Grid");
    c.setCheckable(true).setChecked(true);
    wb::MenuItem& it = f.m.addCommand(c);
    CHECK(checked(it));
    f.m.showBelow(f.a);
    f.ctx.update(0);
    click(f.ctx, f.win, it.bounds().center());
    CHECK_FALSE(c.checked());
    f.m.showBelow(f.a);
    f.ctx.update(0);
    CHECK_FALSE(checked(it));
    (void)f.ctx.paintWindow(f.win);
}

TEST_CASE("radio commands in a group check one item") {
    Fixture f;
    wb::Command& x = f.cmd("x", "X");
    wb::Command& y = f.cmd("y", "Y");
    wb::Command& z = f.cmd("z", "Z");
    for (wb::Command* c : {&x, &y, &z}) c->setGroup("axis");
    x.setChecked(true);
    wb::MenuItem& ix = f.m.addCommand(x);
    wb::MenuItem& iy = f.m.addCommand(y);
    wb::MenuItem& iz = f.m.addCommand(z);
    CHECK(checked(ix));
    CHECK_FALSE(checked(iy));
    f.m.showBelow(f.a);
    f.ctx.update(0);
    (void)f.ctx.paintWindow(f.win);
    click(f.ctx, f.win, iy.bounds().center());
    CHECK(y.checked());
    CHECK_FALSE(x.checked());
    CHECK_FALSE(checked(ix));
    CHECK(checked(iy));
    CHECK_FALSE(checked(iz));
}

TEST_CASE("Down, Up, Home and End move between enabled items and wrap") {
    Fixture f;
    for (const char* t : {"A", "B", "C", "D"}) f.m.addAction(t, [] {});
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    auto its = itemsOf(f.m);
    CHECK(its[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(its[1]->hasFocus());
    key(f.ctx, f.win, wb::Key::End);
    CHECK(its[3]->hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(its[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Up);
    CHECK(its[3]->hasFocus());
    key(f.ctx, f.win, wb::Key::Home);
    CHECK(its[0]->hasFocus());
    // With the Menu itself focused (opened by the mouse), Down goes to the first item, Up to the last.
    f.m.close();
    f.m.showBelow(f.a);
    f.ctx.update(0);
    REQUIRE(f.m.hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(its[0]->hasFocus());
    f.m.close();
    f.m.showBelow(f.a);
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Up);
    CHECK(its[3]->hasFocus());
}

TEST_CASE("Right opens a submenu on its first item and Left closes it back to the parent item") {
    Fixture f;
    f.m.addAction("First", [] {});
    wb::Menu& sub = f.m.addSubmenu("&Recent");
    sub.addAction("one", [] {});
    sub.addAction("two", [] {});
    f.ctx.update(0);
    auto its = itemsOf(f.m);
    REQUIRE(its.size() == 2);
    CHECK(its[1]->submenu() == &sub);
    CHECK(sub.owner() == &f.m);
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Down);
    key(f.ctx, f.win, wb::Key::Right);
    f.ctx.update(0);
    REQUIRE(sub.isOpen());
    CHECK(itemsOf(sub)[0]->hasFocus());
    CHECK(sub.bounds().x >= its[1]->bounds().x + its[1]->bounds().w);
    key(f.ctx, f.win, wb::Key::Left);
    CHECK_FALSE(sub.isOpen());
    CHECK(f.m.isOpen());
    CHECK(its[1]->hasFocus());
    // Enter on a submenu item opens it on its first item too.
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(sub.isOpen());
    CHECK(itemsOf(sub)[0]->hasFocus());
}

TEST_CASE("hovering a submenu item opens it after 0.3 s") {
    Fixture f;
    f.m.addAction("First", [] {});
    wb::Menu& sub = f.m.addSubmenu("More");
    sub.addAction("one", [] {});
    f.m.showBelow(f.a);
    f.ctx.update(0);
    auto its = itemsOf(f.m);
    move(f.ctx, f.win, its[1]->bounds().center());
    CHECK(its[1]->hasFocus());  // hover focuses the item
    f.ctx.update(0.29);
    CHECK_FALSE(sub.isOpen());
    f.ctx.update(0.02);
    CHECK(sub.isOpen());
    CHECK(its[1]->hasFocus());
    // Hovering another item of the parent closes it at once.
    f.ctx.update(0);
    move(f.ctx, f.win, its[0]->bounds().center());
    CHECK_FALSE(sub.isOpen());
    CHECK(its[0]->hasFocus());
    // A hover that leaves before the delay opens nothing.
    move(f.ctx, f.win, its[1]->bounds().center());
    f.ctx.update(0.2);
    move(f.ctx, f.win, its[0]->bounds().center());
    f.ctx.update(0.2);
    CHECK_FALSE(sub.isOpen());
    // Closing cancels it too.
    move(f.ctx, f.win, its[1]->bounds().center());
    f.m.close();
    f.ctx.update(0.5);
    CHECK_FALSE(sub.isOpen());
}

TEST_CASE("Escape closes a submenu first, then the menu, and focus returns to the anchor") {
    Fixture f;
    wb::Menu& sub = f.m.addSubmenu("More");
    sub.addAction("one", [] {});
    f.a.focus();
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Right);
    REQUIRE(sub.isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(sub.isOpen());
    CHECK(f.m.isOpen());
    CHECK(itemsOf(f.m)[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(f.m.isOpen());
    CHECK(f.a.hasFocus());
}

TEST_CASE("a mnemonic letter activates its item, and repeated mnemonics cycle") {
    Fixture f;
    std::vector<std::string> ran;
    wb::MenuItem& save = f.m.addAction("&Save", [&] { ran.push_back("save"); });
    wb::MenuItem& select = f.m.addAction("&Select", [&] { ran.push_back("select"); });
    f.m.addAction("&Open", [&] { ran.push_back("open"); });
    CHECK(save.mnemonic() == U'S');
    f.m.showBelow(f.a);
    f.ctx.update(0);
    REQUIRE(f.m.hasFocus());
    key(f.ctx, f.win, wb::Key::S);
    CHECK(save.hasFocus());
    key(f.ctx, f.win, wb::Key::S, {.shift = true});
    CHECK(select.hasFocus());
    CHECK(f.m.isOpen());
    CHECK(ran.empty());
    key(f.ctx, f.win, wb::Key::O);
    CHECK(ran == std::vector<std::string>{"open"});
    CHECK_FALSE(f.m.isOpen());
}

TEST_CASE("&& is a literal ampersand") {
    Fixture f;
    wb::MenuItem& it = f.m.addAction("Fish && Chips", [] {});
    CHECK(it.text() == "Fish & Chips");
    CHECK(it.mnemonic() == 0);
    CHECK(f.m.addAction("&Fish && Chips", [] {}).mnemonic() == U'F');
}

TEST_CASE("mnemonics are underlined only when opened from the keyboard") {
    Fixture f;
    f.m.addAction("&Alpha", [] {});
    f.m.addAction("&Beta", [] {});
    f.m.addAction("Gamma", [] {});
    const wb::Color text = f.ctx.theme().tokens().palette.text;
    f.m.showBelow(f.a);
    f.ctx.update(0);
    CHECK_FALSE(f.m.mnemonicsShown());
    CHECK(underlines(f.ctx.paintWindow(f.win), text) == 0);
    f.m.close();
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    CHECK(f.m.mnemonicsShown());
    CHECK(underlines(f.ctx.paintWindow(f.win), text) == 2);
    f.m.close();
    f.ctx.setAppleModifiers(true);
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    CHECK_FALSE(f.m.mnemonicsShown());
    CHECK(underlines(f.ctx.paintWindow(f.win), text) == 0);
}

TEST_CASE("the updater runs before the menu opens") {
    Fixture f;
    wb::Command& undo = f.cmd("undo", "&Undo");
    undo.setUpdater([](wb::Command& c) { c.setLabel("&Undo Move"); });
    wb::MenuItem& it = f.m.addCommand(undo);
    CHECK(it.text() == "Undo");
    f.m.showBelow(f.a);
    CHECK(it.text() == "Undo Move");
}

TEST_CASE("a shortcut does not fire while a menu is open") {
    Fixture f;
    int fired = 0;
    f.cmd("save", "Save", wb::Shortcut::parse("Primary+S")).onTriggered([&] { ++fired; });
    f.m.addAction("Item", [] {});
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    REQUIRE(itemsOf(f.m)[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::S, {.ctrl = true});
    CHECK(fired == 0);
    CHECK(f.m.isOpen());
    f.m.close();
    key(f.ctx, f.win, wb::Key::S, {.ctrl = true});
    CHECK(fired == 1);
}

TEST_CASE("a menu taller than the window scrolls") {
    Fixture f({300, 200});
    for (int i = 0; i < 60; ++i) f.m.addAction("item " + std::to_string(i), [] {});
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    CHECK(f.m.bounds().h <= 200);
    auto its = itemsOf(f.m);
    CHECK(its.back()->visibleBounds().empty());
    key(f.ctx, f.win, wb::Key::End);
    f.ctx.update(0);
    CHECK(its.back()->hasFocus());
    CHECK_FALSE(its.back()->visibleBounds().empty());
    key(f.ctx, f.win, wb::Key::Home);
    f.ctx.update(0);
    CHECK(its.front()->hasFocus());
    CHECK_FALSE(its.front()->visibleBounds().empty());
    key(f.ctx, f.win, wb::Key::PageDown);
    f.ctx.update(0);
    CHECK_FALSE(its.front()->hasFocus());
    CHECK(f.m.isOpen());
}

TEST_CASE("removing a command while its item is shown is safe") {
    Fixture f;
    wb::Command& c = f.cmd("gone", "&Gone");
    wb::MenuItem& it = f.m.addCommand(c);
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    REQUIRE(it.hasFocus());
    CHECK(f.ctx.commands().remove("gone"));
    CHECK_FALSE(it.enabled());
    CHECK(f.m.hasFocus());  // focus stays in the menu, so the keys still work
    CHECK(it.command() == nullptr);
    CHECK(it.text() == "Gone");
    f.ctx.update(0);
    (void)f.ctx.paintWindow(f.win);
    f.m.close();
    f.m.showBelow(f.a, true);  // the updater pass skips the removed command
    f.ctx.update(0);
    (void)f.ctx.paintWindow(f.win);
}

TEST_CASE("removing the menu from an item's action is safe") {
    Fixture f;
    const std::size_t before = f.overlayCount();
    int ran = 0;
    f.m.addAction("Bye", [&] {
        ++ran;
        f.m.remove();
    });
    f.a.focus();
    f.m.showBelow(f.a);
    f.ctx.update(0);
    click(f.ctx, f.win, itemsOf(f.m)[0]->bounds().center());
    f.ctx.update(0);
    CHECK(ran == 1);
    CHECK(f.overlayCount() == before - 1);
    CHECK(f.a.hasFocus());
}

TEST_CASE("a submenu goes with its parent menu") {
    Fixture f;
    f.m.addSubmenu("More");
    std::size_t before = f.overlayCount();
    f.m.remove();
    CHECK(f.overlayCount() == before - 2);
    // A nested submenu goes with its own parent.
    auto& m2 = f.win.overlay().add<wb::Menu>();
    m2.addSubmenu("More").addSubmenu("Deeper");
    before = f.overlayCount();
    m2.remove();
    CHECK(f.overlayCount() == before - 3);
}

TEST_CASE("clear() removes the item's submenu") {
    Fixture f;
    f.m.addAction("one", [] {});
    f.m.addSubmenu("More");
    f.m.addSeparator();
    const std::size_t before = f.overlayCount();
    f.m.clear();
    CHECK(f.overlayCount() == before - 1);
    CHECK(itemsOf(f.m).empty());
    // The menu still works afterwards.
    f.m.addAction("again", [] {});
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    CHECK(itemsOf(f.m)[0]->hasFocus());
}

TEST_CASE("a separator is not focusable and has the Separator style") {
    Fixture f;
    f.m.addAction("one", [] {});
    wb::Separator& s = f.m.addSeparator();
    f.m.addAction("two", [] {});
    CHECK_FALSE(s.focusable());
    CHECK(s.typeName() == "Separator");
    CHECK(s.style().border == f.ctx.theme().tokens().palette.border);
    f.m.showBelow(f.a, true);
    f.ctx.update(0);
    auto its = itemsOf(f.m);
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(its[1]->hasFocus());
}

TEST_CASE("addSubmenu throws outside a window") {
    wb::Menu loose;
    CHECK_THROWS_AS(loose.addSubmenu("More"), std::logic_error);
}

TEST_CASE("a menu moved to another window takes its submenus along") {
    Fixture f;
    wb::Menu& sub = f.m.addSubmenu("More");
    sub.addAction("one", [] {});
    wb::Window& w2 = f.ctx.createWindow({.size = {300, 300}});
    auto& b2 = w2.root().add<wb::Column>().add<wb::Button>("There");
    REQUIRE(f.m.moveTo(w2.overlay()));
    CHECK(sub.window() == &w2);
    CHECK(sub.owner() == &f.m);
    f.ctx.update(0);
    f.m.showBelow(b2, true);
    f.ctx.update(0);
    key(f.ctx, w2, wb::Key::Right);
    CHECK(sub.isOpen());
    CHECK(itemsOf(sub)[0]->hasFocus());
}

TEST_CASE("Menu and MenuItem use the built-in rules") {
    Fixture f;
    f.ctx.setTheme(wb::themes::editorDark());
    wb::MenuItem& it = f.m.addAction("one", [] {});
    const wb::ThemeTokens& k = f.ctx.theme().tokens();
    f.m.showBelow(f.a, true);
    f.ctx.update(1);
    CHECK(f.m.style().background == k.palette.surfaceRaised);
    CHECK(f.m.style().radius == k.radiusMd);
    CHECK(it.style().padding == wb::Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY});
    CHECK(it.style().radius == k.radiusSm);
    wb::Color hl = k.palette.primary;
    hl.a = 0x33;
    CHECK(it.style().background == hl);  // focused
    it.setEnabled(false);
    f.ctx.update(1);
    CHECK(it.style().foreground == k.palette.textMuted);
}
