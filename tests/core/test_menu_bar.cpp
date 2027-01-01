#include <doctest/doctest.h>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "bidi_support.hpp"
#include "mnemonic_lines.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// Internal (src/core): detail::routedKey(), the key being routed right now.
#include "menu_detail.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void press(wb::Context& c, wb::Window& w, wb::Vec2 p, int button = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, button});
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, button});
    c.update(0);
}

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) { press(c, w, p, 0); }
void rightClick(wb::Context& c, wb::Window& w, wb::Vec2 p) { press(c, w, p, 2); }

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, p});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}

constexpr wb::Modifiers kAlt{.alt = true};
constexpr wb::Modifiers kShift{.shift = true};

std::vector<wb::MenuBarItem*> titlesOf(const wb::MenuBar& bar) {
    std::vector<wb::MenuBarItem*> out;
    for (auto& c : bar.children())
        if (auto* t = dynamic_cast<wb::MenuBarItem*>(c.get())) out.push_back(t);
    return out;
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

bool checked(const wb::Widget& w) { return w.state().has(wb::WidgetState::Checked); }

// A plain hit-test visible widget that records the pointer Downs it gets (and declines them).
struct Logger : wb::Widget {
    std::vector<std::string>* log = nullptr;
    std::string name;
    Logger(std::vector<std::string>& l, std::string n) : log(&l), name(std::move(n)) {}
    wb::Size measure(wb::Size) override { return {60, 30}; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == PointerAction::Down)
            log->push_back(name + " down " + std::to_string(p->button));
        return false;
    }
};

// A 400 x 300 window: a Column holding a MenuBar, a TextField and a Button.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::MenuBar& bar;
    wb::TextField& tf;
    wb::Button& btn;

    Fixture()
        : win(ctx.createWindow({.size = {400, 300}})),
          col(win.root().add<wb::Column>()),
          bar(col.add<wb::MenuBar>()),
          tf(col.add<wb::TextField>("text")),
          btn(col.add<wb::Button>("Button")) {
        ctx.setAppleModifiers(false);
        tf.layout().crossAlign = wb::Align::Start;
        btn.layout().crossAlign = wb::Align::Start;
    }
    // File (New, &More > Deep), Edit (Undo), View (Zoom).
    struct Menus {
        wb::Menu& file;
        wb::Menu& more;
        wb::Menu& edit;
        wb::Menu& view;
    };
    Menus standard() {
        wb::Menu& file = bar.addMenu("&File");
        file.addAction("New", [] {});
        wb::Menu& more = file.addSubmenu("&More");
        more.addAction("Deep", [] {});
        wb::Menu& edit = bar.addMenu("&Edit");
        edit.addAction("Undo", [] {});
        wb::Menu& view = bar.addMenu("&View");
        view.addAction("Zoom", [] {});
        ctx.update(0);
        return {file, more, edit, view};
    }
    std::vector<wb::MenuBarItem*> titles() const { return titlesOf(bar); }
};

}  // namespace

TEST_CASE("clicking a title opens its menu below it and clicking again closes it") {
    Fixture f;
    auto m = f.standard();
    CHECK(f.bar.typeName() == "MenuBar");
    CHECK(f.bar.role() == wb::Role::MenuBar);
    auto t = f.titles();
    REQUIRE(t.size() == 3);
    CHECK(t[0]->typeName() == "MenuBarItem");
    CHECK(t[0]->role() == wb::Role::MenuItem);
    CHECK(t[0]->text() == "File");
    CHECK(t[0]->menu() == &m.file);
    CHECK(t[1]->text() == "Edit");
    // A row with no spacing.
    CHECK(t[1]->bounds().x == doctest::Approx(t[0]->bounds().x + t[0]->bounds().w));
    CHECK(t[0]->bounds().y == t[1]->bounds().y);
    CHECK(m.file.parent() == &f.win.overlay());
    f.tf.focus();
    click(f.ctx, f.win, t[0]->bounds().center());
    f.ctx.update(0);
    REQUIRE(m.file.isOpen());
    CHECK(m.file.bounds().y == doctest::Approx(t[0]->bounds().y + t[0]->bounds().h + 4));
    CHECK(m.file.bounds().x == doctest::Approx(t[0]->bounds().x));
    CHECK(checked(*t[0]));
    CHECK_FALSE(checked(*t[1]));
    CHECK(m.file.hasFocus());  // opened by the mouse: the Menu takes focus
    click(f.ctx, f.win, t[0]->bounds().center());
    CHECK_FALSE(m.file.isOpen());
    CHECK_FALSE(checked(*t[0]));
    CHECK(f.tf.hasFocus());  // back where it was, not on the bar
    // A light dismiss elsewhere clears Checked too.
    click(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(m.file.isOpen());
    REQUIRE_FALSE(m.file.bounds().contains({390, 290}));
    click(f.ctx, f.win, {390, 290});
    CHECK_FALSE(m.file.isOpen());
    CHECK_FALSE(checked(*t[0]));
}

TEST_CASE("hovering another title while a menu is open switches menus") {
    Fixture f;
    auto m = f.standard();
    auto t = f.titles();
    f.tf.focus();
    // No menu open: hovering opens nothing.
    move(f.ctx, f.win, t[1]->bounds().center());
    CHECK_FALSE(m.edit.isOpen());
    click(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(m.file.isOpen());
    move(f.ctx, f.win, t[1]->bounds().center());
    CHECK(m.edit.isOpen());
    CHECK_FALSE(m.file.isOpen());
    CHECK(checked(*t[1]));
    CHECK_FALSE(checked(*t[0]));
    CHECK(m.edit.hasFocus());
    move(f.ctx, f.win, t[2]->bounds().center());
    CHECK(m.view.isOpen());
    CHECK_FALSE(m.edit.isOpen());
    // Focus still returns to the field, not to the bar or a menu that closed.
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(m.view.isOpen());
    CHECK(f.tf.hasFocus());
}

TEST_CASE("Right and Left in an open menu move to the next and previous title's menu, wrapping") {
    Fixture f;
    auto m = f.standard();
    auto t = f.titles();
    f.tf.focus();
    click(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(m.file.isOpen());
    key(f.ctx, f.win, wb::Key::Right);
    CHECK_FALSE(m.file.isOpen());
    REQUIRE(m.edit.isOpen());
    CHECK(itemsOf(m.edit)[0]->hasFocus());  // opened from the keyboard
    CHECK(m.edit.mnemonicsShown());
    key(f.ctx, f.win, wb::Key::Right);
    REQUIRE(m.view.isOpen());
    key(f.ctx, f.win, wb::Key::Right);  // wraps to the first
    REQUIRE(m.file.isOpen());
    CHECK_FALSE(m.view.isOpen());
    key(f.ctx, f.win, wb::Key::Left);  // wraps to the last
    REQUIRE(m.view.isOpen());
    key(f.ctx, f.win, wb::Key::Left);
    REQUIRE(m.edit.isOpen());
    key(f.ctx, f.win, wb::Key::Left);
    REQUIRE(m.file.isOpen());
    // Right on a leaf item of an open submenu goes to the next title too.
    key(f.ctx, f.win, wb::Key::Down);  // New -> More
    key(f.ctx, f.win, wb::Key::Right);
    REQUIRE(m.more.isOpen());
    key(f.ctx, f.win, wb::Key::Right);
    CHECK_FALSE(m.more.isOpen());
    CHECK_FALSE(m.file.isOpen());
    REQUIRE(m.edit.isOpen());
    CHECK(itemsOf(m.edit)[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
}

TEST_CASE("F10 focuses the first title and Escape returns focus") {
    Fixture f;
    auto m = f.standard();
    auto t = f.titles();
    f.tf.focus();
    key(f.ctx, f.win, wb::Key::F10);
    CHECK(t[0]->hasFocus());
    CHECK(f.bar.mnemonicsShown());
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(t[1]->hasFocus());
    key(f.ctx, f.win, wb::Key::Left);
    key(f.ctx, f.win, wb::Key::Left);  // wraps
    CHECK(t[2]->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
    CHECK_FALSE(f.bar.mnemonicsShown());
    // Down opens the focused title's menu on its first item; closing it returns focus to the
    // field (where it was before F10), not to the title.
    key(f.ctx, f.win, wb::Key::F10);
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::Down);
    REQUIRE(m.edit.isOpen());
    CHECK(itemsOf(m.edit)[0]->hasFocus());
    CHECK(checked(*t[1]));
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(m.edit.isOpen());
    CHECK(f.tf.hasFocus());
    // Enter opens too; F10 again leaves the bar.
    key(f.ctx, f.win, wb::Key::F10);
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(m.file.isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
    key(f.ctx, f.win, wb::Key::F10);
    REQUIRE(t[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::F10);
    CHECK(f.tf.hasFocus());
    // A plain letter on a focused title is a mnemonic.
    key(f.ctx, f.win, wb::Key::F10);
    key(f.ctx, f.win, wb::Key::V);
    CHECK(m.view.isOpen());
    CHECK(itemsOf(m.view)[0]->hasFocus());
    // Titles take focus only from the keyboard: a click on a title leaves it unfocused.
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
    CHECK_FALSE(t[0]->focusable());
}

TEST_CASE("Alt plus a mnemonic opens that menu with its first item focused") {
    SUBCASE("off Apple") {
        Fixture f;
        auto m = f.standard();
        f.tf.focus();
        key(f.ctx, f.win, wb::Key::F, kAlt);
        REQUIRE(m.file.isOpen());
        CHECK(itemsOf(m.file)[0]->hasFocus());
        CHECK(m.file.mnemonicsShown());
        CHECK(f.tf.text() == "text");
        key(f.ctx, f.win, wb::Key::Escape);
        CHECK(f.tf.hasFocus());
        key(f.ctx, f.win, wb::Key::E, kAlt);
        CHECK(m.edit.isOpen());
        key(f.ctx, f.win, wb::Key::Escape);
        // Apple mode switched on after the bar was built: the mnemonics are off.
        f.ctx.setAppleModifiers(true);
        f.btn.focus();
        key(f.ctx, f.win, wb::Key::F, kAlt);
        CHECK_FALSE(m.file.isOpen());
        f.tf.focus();
        key(f.ctx, f.win, wb::Key::F, kAlt);
        CHECK_FALSE(m.file.isOpen());
        // And back on again.
        f.ctx.setAppleModifiers(false);
        key(f.ctx, f.win, wb::Key::F, kAlt);
        CHECK(m.file.isOpen());
    }
    SUBCASE("Apple mode before the bar is built") {
        Fixture f;
        f.ctx.setAppleModifiers(true);
        auto m = f.standard();
        f.btn.focus();
        key(f.ctx, f.win, wb::Key::F, kAlt);
        CHECK_FALSE(m.file.isOpen());
        CHECK(f.btn.hasFocus());
    }
}

TEST_CASE("Alt+V opens &View with a TextField focused") {
    Fixture f;
    wb::Menu& view = f.bar.addMenu("&View");
    view.addAction("Zoom", [] {});
    f.ctx.update(0);
    f.tf.focus();
    // The field does not consume Alt with these letters (a Ctrl shortcut still is consumed).
    CHECK_FALSE(f.tf.handleEvent(wb::KeyEvent{wb::Key::V, true, false, kAlt}));
    CHECK_FALSE(f.tf.handleEvent(wb::KeyEvent{wb::Key::A, true, false, kAlt}));
    CHECK_FALSE(f.tf.handleEvent(wb::KeyEvent{wb::Key::Space, true, false, kAlt}));
    CHECK_FALSE(f.tf.handleEvent(wb::KeyEvent{wb::Key::Z, true, false, {.shift = true, .alt = true}}));
    CHECK(f.tf.handleEvent(wb::KeyEvent{wb::Key::A, true, false, {.ctrl = true}}));
    CHECK(f.tf.handleEvent(wb::KeyEvent{wb::Key::V, true, false, {}}));
    CHECK(f.tf.handleEvent(wb::KeyEvent{wb::Key::C, true, false, {.ctrl = true, .alt = true}}));  // AltGr
    key(f.ctx, f.win, wb::Key::V, kAlt);
    REQUIRE(view.isOpen());
    CHECK(itemsOf(view)[0]->hasFocus());
    CHECK(f.tf.text() == "text");
}

TEST_CASE("an application Alt+F command beats the File mnemonic") {
    Fixture f;
    auto m = f.standard();
    int fired = 0;
    f.ctx.commands().add("app.f", "App F", wb::Shortcut::parse("Alt+F")).onTriggered([&] { ++fired; });
    f.btn.focus();
    key(f.ctx, f.win, wb::Key::F, kAlt);
    CHECK(fired == 1);
    CHECK_FALSE(m.file.isOpen());
    f.tf.focus();
    key(f.ctx, f.win, wb::Key::F, kAlt);
    CHECK(fired == 2);
    CHECK_FALSE(m.file.isOpen());
    // With no such command, Alt+F opens the menu.
    REQUIRE(f.ctx.commands().remove("app.f"));
    key(f.ctx, f.win, wb::Key::F, kAlt);
    CHECK(m.file.isOpen());
    CHECK(fired == 2);
}

TEST_CASE("a click on the bar while a menu is open is delivered, not swallowed") {
    Fixture f;
    auto m = f.standard();
    std::vector<std::string> log;
    auto& extra = f.bar.add<Logger>(log, "extra");
    f.ctx.update(0);
    auto t = f.titles();
    f.tf.focus();
    click(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(m.file.isOpen());
    // Another title: the click opens it (it reached the title).
    click(f.ctx, f.win, t[1]->bounds().center());
    CHECK(m.edit.isOpen());
    CHECK_FALSE(m.file.isOpen());
    CHECK(checked(*t[1]));
    // Another widget of the bar gets its Down; the bar then closes the menu.
    click(f.ctx, f.win, extra.bounds().center());
    CHECK(log == std::vector<std::string>{"extra down 0"});
    CHECK_FALSE(m.edit.isOpen());
    CHECK(f.tf.hasFocus());
}

TEST_CASE("a MenuBar moved to another window takes its menus and bindings along") {
    Fixture f;
    auto m = f.standard();
    auto t = f.titles();
    wb::Window& w2 = f.ctx.createWindow({.size = {400, 300}});
    auto& col2 = w2.root().add<wb::Column>();
    auto& b2 = col2.add<wb::Button>("There");
    f.ctx.update(0);
    click(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(m.file.isOpen());
    REQUIRE(f.bar.moveTo(col2, 0));
    CHECK_FALSE(m.file.isOpen());
    CHECK_FALSE(checked(*t[0]));
    CHECK(m.file.window() == &w2);
    CHECK(m.file.parent() == &w2.overlay());
    CHECK(m.more.window() == &w2);
    CHECK(m.edit.window() == &w2);
    f.ctx.update(0);
    // Window 1 no longer has the mnemonics.
    f.btn.focus();
    key(f.ctx, f.win, wb::Key::F, kAlt);
    CHECK_FALSE(m.file.isOpen());
    b2.focus();
    key(f.ctx, w2, wb::Key::F, kAlt);
    REQUIRE(m.file.isOpen());
    CHECK(itemsOf(m.file)[0]->hasFocus());
    // A submenu opened in window 2 works (submenus move with their menu).
    key(f.ctx, w2, wb::Key::M);
    REQUIRE(m.more.isOpen());
    CHECK(itemsOf(m.more)[0]->hasFocus());
    key(f.ctx, w2, wb::Key::Escape);
    key(f.ctx, w2, wb::Key::Escape);
    CHECK(b2.hasFocus());
    // F10 too.
    key(f.ctx, f.win, wb::Key::F10);
    CHECK(f.btn.hasFocus());
    key(f.ctx, w2, wb::Key::F10);
    CHECK(t[0]->hasFocus());
}

TEST_CASE("addMenu outside a window throws logic_error") {
    wb::MenuBar bar;
    CHECK_THROWS_AS(bar.addMenu("&File"), std::logic_error);
    try {
        bar.addMenu("&File");
    } catch (const std::logic_error& e) {
        CHECK(std::string(e.what()) == "wb::MenuBar: add the bar to a window before adding menus");
    }
}

TEST_CASE("MenuBarItem cannot be built by user code") {
    static_assert(!std::is_constructible_v<wb::MenuBarItem, std::string, wb::Menu&>);
    static_assert(!std::is_default_constructible_v<wb::MenuBarItem::Passkey>);
    CHECK(true);
}

TEST_CASE("removing the bar while a menu is open is safe") {
    SUBCASE("from outside a dispatch") {
        Fixture f;
        auto m = f.standard();
        auto t = f.titles();
        f.tf.focus();
        const std::size_t before = f.win.overlay().children().size();
        click(f.ctx, f.win, t[0]->bounds().center());
        key(f.ctx, f.win, wb::Key::Down);  // New
        key(f.ctx, f.win, wb::Key::Down);  // More
        key(f.ctx, f.win, wb::Key::Right);
        REQUIRE(m.more.isOpen());
        f.bar.remove();
        f.ctx.update(0);
        CHECK(f.win.overlay().children().size() == before - 4);  // file, more, edit, view
        CHECK(f.tf.hasFocus());
        key(f.ctx, f.win, wb::Key::F, kAlt);
        key(f.ctx, f.win, wb::Key::F10);
        click(f.ctx, f.win, {10, 10});
        CHECK(f.tf.hasFocus());
    }
    SUBCASE("from a menu action") {
        Fixture f;
        wb::MenuBar* bar = &f.bar;
        wb::Menu& file = f.bar.addMenu("&File");
        file.addAction("&Close bar", [bar] { bar->remove(); });
        f.ctx.update(0);
        f.tf.focus();
        key(f.ctx, f.win, wb::Key::F, kAlt);
        key(f.ctx, f.win, wb::Key::C);
        f.ctx.update(0);
        CHECK(f.win.overlay().children().empty());
        CHECK(f.tf.hasFocus());
        key(f.ctx, f.win, wb::Key::F, kAlt);
    }
    SUBCASE("a menu removed by the user") {
        Fixture f;
        auto m = f.standard();
        auto t = f.titles();
        m.file.remove();
        f.ctx.update(0);
        CHECK(t[0]->menu() == nullptr);
        click(f.ctx, f.win, t[0]->bounds().center());
        key(f.ctx, f.win, wb::Key::F, kAlt);
        CHECK_FALSE(checked(*t[0]));
        // F10 skips the title without a menu.
        key(f.ctx, f.win, wb::Key::F10);
        CHECK(t[1]->hasFocus());
        key(f.ctx, f.win, wb::Key::Left);
        CHECK(t[2]->hasFocus());
    }
}

TEST_CASE("a right click opens the nearest context menu at the pointer after the Down is delivered") {
    Fixture f;
    std::vector<std::string> log;
    auto& outer = f.col.add<wb::Panel>();
    auto& inner = outer.add<Logger>(log, "inner");
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Cut", [] {});
    wb::Widget* target = nullptr;
    wb::Vec2 at{};
    cm.aboutToOpen.connect([&](wb::Widget& w, wb::Vec2 p) {
        log.push_back("aboutToOpen");
        target = &w;
        at = p;
    });
    CHECK(&outer.setContextMenu(&cm) == &outer);
    CHECK(outer.contextMenu() == &cm);
    CHECK(inner.contextMenu() == nullptr);
    f.ctx.update(0);
    f.tf.focus();
    const wb::Vec2 p = inner.bounds().center();
    rightClick(f.ctx, f.win, p);
    f.ctx.update(0);
    CHECK(log == std::vector<std::string>{"inner down 2", "aboutToOpen"});
    REQUIRE(cm.isOpen());
    CHECK(target == &inner);
    CHECK(at.x == p.x);
    CHECK(at.y == p.y);
    CHECK(cm.bounds().x == doctest::Approx(p.x));
    CHECK(cm.bounds().y == doctest::Approx(p.y));
    CHECK(cm.hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
    // A left click opens nothing.
    click(f.ctx, f.win, p);
    CHECK_FALSE(cm.isOpen());
}

TEST_CASE("the Menu key and Shift+F10 open the focused widget's context menu below it with the first item focused") {
    Fixture f;
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Cut", [] {});
    cm.addAction("Copy", [] {});
    wb::Widget* target = nullptr;
    cm.aboutToOpen.connect([&](wb::Widget& w, wb::Vec2) { target = &w; });
    f.tf.setEditMenu(false);  // the ancestor's menu is meant
    f.col.setContextMenu(&cm);  // the nearest ancestor's menu
    f.ctx.update(0);
    f.tf.focus();
    key(f.ctx, f.win, wb::Key::Menu);
    f.ctx.update(0);
    REQUIRE(cm.isOpen());
    CHECK(target == &f.tf);
    CHECK(cm.bounds().y == doctest::Approx(f.tf.bounds().y + f.tf.bounds().h + 4));
    CHECK(itemsOf(cm)[0]->hasFocus());
    CHECK(cm.mnemonicsShown());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
    key(f.ctx, f.win, wb::Key::F10, kShift);
    REQUIRE(cm.isOpen());
    CHECK(itemsOf(cm)[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
    // Plain F10 does not (no MenuBar here).
    key(f.ctx, f.win, wb::Key::F10);
    CHECK_FALSE(cm.isOpen());
}

TEST_CASE("a right click outside an open context menu opens the next one at once") {
    Fixture f;
    std::vector<std::string> log;
    auto& row = f.col.add<wb::Row>();
    auto& a = row.add<Logger>(log, "a");
    auto& b = row.add<Logger>(log, "b");
    wb::Menu& ma = f.win.overlay().add<wb::Menu>();
    ma.addAction("A", [] {});
    wb::Menu& mb = f.win.overlay().add<wb::Menu>();
    mb.addAction("B", [] {});
    a.setContextMenu(&ma);
    b.setContextMenu(&mb);
    f.ctx.update(0);
    f.tf.focus();
    rightClick(f.ctx, f.win, a.bounds().center());
    REQUIRE(ma.isOpen());
    // Another point of the same widget: the same menu opens again there.
    const wb::Vec2 p2{a.bounds().x + 2, a.bounds().y + 2};
    REQUIRE_FALSE(ma.bounds().contains(p2));
    rightClick(f.ctx, f.win, p2);
    REQUIRE(ma.isOpen());
    CHECK(ma.bounds().x == doctest::Approx(p2.x));
    CHECK(ma.bounds().y == doctest::Approx(p2.y));
    // Another widget: its menu opens at once.
    const wb::Vec2 pb{b.bounds().x + b.bounds().w - 2, b.bounds().y + 2};
    REQUIRE_FALSE(ma.bounds().contains(pb));
    rightClick(f.ctx, f.win, pb);
    CHECK_FALSE(ma.isOpen());
    REQUIRE(mb.isOpen());
    CHECK(log.back() == "b down 2");
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
    // A left click outside still only dismisses (and is swallowed).
    rightClick(f.ctx, f.win, a.bounds().center());
    REQUIRE(ma.isOpen());
    log.clear();
    click(f.ctx, f.win, pb);
    CHECK_FALSE(ma.isOpen());
    CHECK(log.empty());
}

TEST_CASE("a context menu in another window is ignored") {
    Fixture f;
    std::vector<std::string> log;
    auto& a = f.col.add<Logger>(log, "a");
    wb::Window& w2 = f.ctx.createWindow({.size = {300, 300}});
    wb::Menu& other = w2.overlay().add<wb::Menu>();
    other.addAction("X", [] {});
    a.setContextMenu(&other);
    f.tf.setContextMenu(&other);
    f.ctx.update(0);
    rightClick(f.ctx, f.win, a.bounds().center());
    CHECK(log == std::vector<std::string>{"a down 2"});
    CHECK_FALSE(other.isOpen());
    f.tf.focus();
    key(f.ctx, f.win, wb::Key::Menu);
    CHECK_FALSE(other.isOpen());
    CHECK(f.tf.hasFocus());
    // A nearer menu in another window does not hide an outer one in this window.
    wb::Menu& here = f.win.overlay().add<wb::Menu>();
    here.addAction("Y", [] {});
    f.col.setContextMenu(&here);
    key(f.ctx, f.win, wb::Key::Menu);
    CHECK(here.isOpen());
    CHECK_FALSE(other.isOpen());
}

TEST_CASE("clearing or destroying the context menu leaves the widget safe") {
    Fixture f;
    std::vector<std::string> log;
    auto& a = f.col.add<Logger>(log, "a");
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Cut", [] {});
    a.setContextMenu(&cm);
    a.setContextMenu(nullptr);
    CHECK(a.contextMenu() == nullptr);
    f.ctx.update(0);
    rightClick(f.ctx, f.win, a.bounds().center());
    CHECK_FALSE(cm.isOpen());
    a.setContextMenu(&cm);
    rightClick(f.ctx, f.win, a.bounds().center());
    REQUIRE(cm.isOpen());
    // Destroyed while open.
    cm.remove();
    f.ctx.update(0);
    CHECK(a.contextMenu() == nullptr);
    rightClick(f.ctx, f.win, a.bounds().center());
    // A context menu removed from its own aboutToOpen handler.
    wb::Menu& cm2 = f.win.overlay().add<wb::Menu>();
    cm2.addAction("Cut", [] {});
    cm2.aboutToOpen.connect([&](wb::Widget&, wb::Vec2) { cm2.remove(); });
    a.setContextMenu(&cm2);
    rightClick(f.ctx, f.win, a.bounds().center());
    f.ctx.update(0);
    CHECK(a.contextMenu() == nullptr);
    // The widget destroyed while its menu is open: the menu closes.
    wb::Menu& cm3 = f.win.overlay().add<wb::Menu>();
    cm3.addAction("Cut", [] {});
    a.setContextMenu(&cm3);
    rightClick(f.ctx, f.win, a.bounds().center());
    REQUIRE(cm3.isOpen());
    a.remove();
    f.ctx.update(0);
    CHECK_FALSE(cm3.isOpen());
    cm3.remove();
    f.ctx.update(0);
}

// Fix round 1.

TEST_CASE("F10 then Escape with nothing focused leaves nothing focused") {
    Fixture f;
    auto m = f.standard();
    auto t = f.titles();
    REQUIRE(f.win.focusedWidget() == nullptr);
    key(f.ctx, f.win, wb::Key::F10);
    REQUIRE(t[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.win.focusedWidget() == nullptr);
    key(f.ctx, f.win, wb::Key::F10);
    REQUIRE(t[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::F10);
    CHECK(f.win.focusedWidget() == nullptr);
    // Window::clearFocus moves focus nowhere, firing blurred.
    int blurred = 0;
    f.tf.blurred.connect([&] { ++blurred; });
    f.tf.focus();
    f.win.clearFocus();
    CHECK(f.win.focusedWidget() == nullptr);
    CHECK(blurred == 1);
    f.win.clearFocus();  // nothing focused: a no-op
    CHECK(blurred == 1);
    // A menu opened from bar mode returns focus nowhere too, and the earlier focus is forgotten.
    key(f.ctx, f.win, wb::Key::F10);
    key(f.ctx, f.win, wb::Key::Down);
    REQUIRE(m.file.isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.win.focusedWidget() == nullptr);
}

TEST_CASE("hiding the overlay while a bar menu is open clears the title's Checked look") {
    Fixture f;
    auto m = f.standard();
    auto t = f.titles();
    click(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(m.file.isOpen());
    REQUIRE(checked(*t[0]));
    f.win.overlay().setVisible(false);
    f.ctx.update(0);
    CHECK_FALSE(m.file.isOpen());
    CHECK_FALSE(checked(*t[0]));
    f.win.overlay().setVisible(true);
    f.ctx.update(0);
    CHECK_FALSE(checked(*t[0]));
    click(f.ctx, f.win, t[0]->bounds().center());
    CHECK(checked(*t[0]));
    // Hiding the menu itself too.
    m.file.setVisible(false);
    CHECK_FALSE(checked(*t[0]));
}

TEST_CASE("a right click on the bar while a bar menu is open leaves exactly one menu open") {
    Fixture f;
    auto m = f.standard();
    auto t = f.titles();
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Cut", [] {});
    f.tf.setEditMenu(false);  // the ancestor's menu is meant
    f.col.setContextMenu(&cm);
    f.ctx.update(0);
    f.tf.focus();
    click(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(m.file.isOpen());
    rightClick(f.ctx, f.win, t[1]->bounds().center());
    CHECK_FALSE(m.file.isOpen());
    CHECK_FALSE(m.edit.isOpen());
    REQUIRE(cm.isOpen());
    int open = 0;
    for (const auto& c : f.win.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) ++open;
    CHECK(open == 1);
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
    // A submenu chain open: a right click outside it closes the whole chain, then opens.
    key(f.ctx, f.win, wb::Key::F, kAlt);
    key(f.ctx, f.win, wb::Key::M);
    REQUIRE(m.more.isOpen());
    const wb::Vec2 q{f.tf.bounds().x + f.tf.bounds().w - 3, f.tf.bounds().y + f.tf.bounds().h - 3};
    REQUIRE_FALSE(m.file.bounds().contains(q));
    REQUIRE_FALSE(m.more.bounds().contains(q));
    rightClick(f.ctx, f.win, q);
    CHECK_FALSE(m.more.isOpen());
    CHECK_FALSE(m.file.isOpen());
    CHECK(cm.isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
}

TEST_CASE("holding F10 does not toggle bar mode on every repeat") {
    Fixture f;
    f.standard();
    auto t = f.titles();
    f.tf.focus();
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::F10, true, false});
    for (int i = 0; i < 3; ++i) f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::F10, true, true});
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::F10, false, false});
    f.ctx.update(0);
    CHECK(t[0]->hasFocus());
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::F10, true, false});
    for (int i = 0; i < 4; ++i) f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::F10, true, true});
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::F10, false, false});
    f.ctx.update(0);
    CHECK(f.tf.hasFocus());
}

TEST_CASE("the Menu key with nothing focused opens nothing") {
    Fixture f;
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Cut", [] {});
    f.col.setContextMenu(&cm);
    f.ctx.update(0);
    REQUIRE(f.win.focusedWidget() == nullptr);
    key(f.ctx, f.win, wb::Key::Menu);
    CHECK_FALSE(cm.isOpen());
    key(f.ctx, f.win, wb::Key::F10, kShift);
    CHECK_FALSE(cm.isOpen());
}

TEST_CASE("a right press while another button holds the pointer opens no context menu") {
    Fixture f;
    std::vector<std::string> log;
    auto& a = f.col.add<Logger>(log, "a");
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Cut", [] {});
    a.setContextMenu(&cm);
    f.ctx.update(0);
    const wb::Vec2 p = a.bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 2});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 2});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 0});
    f.ctx.update(0);
    CHECK(log == std::vector<std::string>{"a down 0", "a down 2"});
    CHECK_FALSE(cm.isOpen());
    // On its own, the right press opens it.
    rightClick(f.ctx, f.win, p);
    CHECK(cm.isOpen());
}

TEST_CASE("titles sharing a mnemonic take focus in turn") {
    Fixture f;
    wb::Menu& file = f.bar.addMenu("&File");
    file.addAction("New", [] {});
    wb::Menu& format = f.bar.addMenu("F&ormat");  // o: unique
    format.addAction("Bold", [] {});
    wb::Menu& find = f.bar.addMenu("&Find");
    find.addAction("Next", [] {});
    f.ctx.update(0);
    auto t = f.titles();
    f.tf.focus();
    key(f.ctx, f.win, wb::Key::F, kAlt);
    CHECK(t[0]->hasFocus());
    CHECK_FALSE(file.isOpen());
    key(f.ctx, f.win, wb::Key::F);  // a plain letter on a title cycles too
    CHECK(t[2]->hasFocus());
    key(f.ctx, f.win, wb::Key::F);
    CHECK(t[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(find.isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());  // the focus from before the bar took it
    // A unique mnemonic still opens at once.
    key(f.ctx, f.win, wb::Key::O, kAlt);
    CHECK(format.isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
    // Escape from a cycled title returns focus too.
    key(f.ctx, f.win, wb::Key::F, kAlt);
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
}

TEST_CASE("removing the bar or a title from aboutToOpen during a switch is safe") {
    for (int what = 0; what < 4; ++what) {
        CAPTURE(what);
        Fixture f;
        auto m = f.standard();
        auto t = f.titles();
        const bool removeBar = what % 2 == 0;
        const bool byHover = what < 2;
        wb::MenuBar* bar = &f.bar;
        wb::MenuBarItem* title = t[1];
        m.edit.aboutToOpen.connect([=](wb::Widget&, wb::Vec2) {
            if (removeBar) bar->remove();
            else title->remove();
        });
        f.tf.focus();
        click(f.ctx, f.win, t[0]->bounds().center());
        REQUIRE(m.file.isOpen());
        if (byHover) {
            move(f.ctx, f.win, t[1]->bounds().center());
        } else {
            key(f.ctx, f.win, wb::Key::Down);
            key(f.ctx, f.win, wb::Key::Right);  // New has no submenu: to the next title
        }
        f.ctx.update(0);
        for (const auto& c : f.win.overlay().children())
            if (auto* p = dynamic_cast<wb::Popup*>(c.get())) CHECK_FALSE(p->isOpen());
        CHECK(f.tf.hasFocus());
        key(f.ctx, f.win, wb::Key::F, kAlt);
        key(f.ctx, f.win, wb::Key::Escape);
        key(f.ctx, f.win, wb::Key::F10);
        key(f.ctx, f.win, wb::Key::Escape);
        CHECK(f.tf.hasFocus());
    }
}

namespace {
// Focusable; records detail::routedKey() on this thread and on another one while it handles a key.
struct KeyProbe : wb::Widget {
    bool seen = false;
    const wb::KeyEvent* here = nullptr;
    const wb::KeyEvent* elsewhere = reinterpret_cast<const wb::KeyEvent*>(1);
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (!std::holds_alternative<wb::KeyEvent>(e) || seen) return false;
        seen = true;
        here = wb::detail::routedKey();
        std::thread t([this] { elsewhere = wb::detail::routedKey(); });
        t.join();
        return true;
    }
};
}  // namespace

TEST_CASE("the key being routed is per thread") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 100}});
    auto& probe = win.root().add<KeyProbe>();
    ctx.update(0);
    probe.focus();
    REQUIRE(probe.hasFocus());
    ctx.queueEvent(win.id(), wb::KeyEvent{wb::Key::A, true, false, {}});
    ctx.update(0);
    REQUIRE(probe.seen);
    CHECK(probe.here != nullptr);
    CHECK(probe.elsewhere == nullptr);  // another thread (another Context's UI) sees no key
    CHECK(wb::detail::routedKey() == nullptr);
}

namespace {

// Exposes the protected Widget::showContextMenuAt.
struct MenuHost : wb::Widget {
    using Widget::showContextMenuAt;
    wb::Size measure(wb::Size) override { return {60, 30}; }
};

}  // namespace

TEST_CASE("showContextMenuAt opens the nearest context menu at the point with the first item focused") {
    Fixture f;
    auto& host = f.col.add<MenuHost>();
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Cut", [] {});
    cm.addAction("Copy", [] {});
    wb::Widget* target = nullptr;
    wb::Vec2 at{};
    cm.aboutToOpen.connect([&](wb::Widget& w, wb::Vec2 p) {
        target = &w;
        at = p;
    });
    f.col.setContextMenu(&cm);  // the nearest ancestor's menu
    // Another menu chain open: it closes first.
    wb::Menu& other = f.win.overlay().add<wb::Menu>();
    other.addAction("Other", [] {});
    f.ctx.update(0);
    f.tf.focus();
    other.showBelow(f.btn, true);
    f.ctx.update(0);
    REQUIRE(other.isOpen());
    const wb::Vec2 p{host.bounds().x + 10, host.bounds().y + 20};
    CHECK(host.showContextMenuAt(p));
    f.ctx.update(0);
    CHECK_FALSE(other.isOpen());
    REQUIRE(cm.isOpen());
    CHECK(target == &host);
    CHECK(at.x == p.x);
    CHECK(at.y == p.y);
    CHECK(cm.bounds().x == doctest::Approx(p.x));
    CHECK(cm.bounds().y == doctest::Approx(p.y));
    CHECK(itemsOf(cm)[0]->hasFocus());
    CHECK(cm.mnemonicsShown());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(cm.isOpen());
    // No menu on the widget or its ancestors: nothing opens.
    f.col.setContextMenu(nullptr);
    CHECK_FALSE(host.showContextMenuAt(p));
    CHECK_FALSE(cm.isOpen());
    // Outside a window: nothing.
    MenuHost loose;
    CHECK_FALSE(loose.showContextMenuAt(p));
}

TEST_CASE("showContextMenuAt outside the modal region opens nothing") {
    Fixture f;
    auto& host = f.col.add<MenuHost>();
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Cut", [] {});
    f.col.setContextMenu(&cm);
    wb::Column& panel = f.col.add<wb::Column>();
    panel.add<wb::Button>("in");
    f.ctx.update(0);
    f.win.pushModal(panel);
    CHECK_FALSE(host.showContextMenuAt(host.bounds().center()));
    CHECK_FALSE(cm.isOpen());
    f.win.popModal(panel);
    CHECK(host.showContextMenuAt(host.bounds().center()));
    CHECK(cm.isOpen());
}

namespace {

void down(wb::Context& c, wb::Window& w, wb::Vec2 p, int button = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, button});
    c.update(0);
}

void up(wb::Context& c, wb::Window& w, wb::Vec2 p, int button = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, button});
    c.update(0);
}

// File (Open, Save, a separator, Disabled), Edit (Undo); counts the triggers.
struct PressFixture : Fixture {
    wb::Menu& file;
    wb::Menu& edit;
    int opened = 0, saved = 0, disabled = 0, undone = 0;
    PressFixture() : file(bar.addMenu("&File")), edit(bar.addMenu("&Edit")) {
        file.addAction("Open", [this] { ++opened; });
        file.addAction("Save", [this] { ++saved; });
        file.addSeparator();
        wb::Command& d = ctx.commands().add("dis", "Disabled");
        d.onTriggered([this] { ++disabled; });
        d.setEnabled(false);
        file.addCommand(d);
        edit.addAction("Undo", [this] { ++undone; });
        ctx.update(0);
        tf.focus();
    }
    wb::MenuItem& item(wb::Menu& m, std::size_t i) { return *itemsOf(m)[i]; }
    wb::Separator& separator() {
        for (auto& c : file.children().front()->children())
            if (auto* s = dynamic_cast<wb::Separator*>(c.get())) return *s;
        throw std::logic_error("no separator");
    }
};

}  // namespace

TEST_CASE("pressing a title and releasing over an item activates it") {
    PressFixture f;
    auto t = f.titles();
    down(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(f.file.isOpen());
    CHECK(f.file.hasFocus());
    wb::MenuItem& save = f.item(f.file, 1);
    move(f.ctx, f.win, f.item(f.file, 0).bounds().center());
    CHECK(f.item(f.file, 0).hasFocus());  // hovered while the button is held
    move(f.ctx, f.win, save.bounds().center());
    CHECK(save.hasFocus());
    CHECK(f.saved == 0);
    up(f.ctx, f.win, save.bounds().center());
    CHECK(f.saved == 1);
    CHECK(f.opened == 0);
    CHECK_FALSE(f.file.isOpen());
    CHECK_FALSE(checked(*t[0]));
    CHECK(f.tf.hasFocus());
    // The capture ended with the release: a later click works as usual.
    click(f.ctx, f.win, t[0]->bounds().center());
    CHECK(f.file.isOpen());
    CHECK(f.saved == 1);
}

TEST_CASE("releasing over the title keeps the menu open") {
    PressFixture f;
    auto t = f.titles();
    down(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(f.file.isOpen());
    // Into the menu and back to the title.
    move(f.ctx, f.win, f.item(f.file, 1).bounds().center());
    move(f.ctx, f.win, t[0]->bounds().center());
    up(f.ctx, f.win, t[0]->bounds().center());
    CHECK(f.file.isOpen());
    CHECK(f.saved == 0);
    // A plain click on a title leaves it open too; the next click closes it.
    click(f.ctx, f.win, t[0]->bounds().center());
    CHECK_FALSE(f.file.isOpen());
    click(f.ctx, f.win, t[0]->bounds().center());
    CHECK(f.file.isOpen());
    // Released outside the chain: still open, and the next press there dismisses as usual.
    REQUIRE_FALSE(f.file.bounds().contains({390, 290}));
    key(f.ctx, f.win, wb::Key::Escape);
    down(f.ctx, f.win, t[0]->bounds().center());
    move(f.ctx, f.win, {390, 290});
    up(f.ctx, f.win, {390, 290});
    CHECK(f.file.isOpen());
    click(f.ctx, f.win, {390, 290});
    CHECK_FALSE(f.file.isOpen());
    CHECK(f.saved == 0);
}

TEST_CASE("a press-drag onto another title switches menus") {
    PressFixture f;
    auto t = f.titles();
    down(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(f.file.isOpen());
    move(f.ctx, f.win, t[1]->bounds().center());
    CHECK(f.edit.isOpen());
    CHECK_FALSE(f.file.isOpen());
    CHECK(checked(*t[1]));
    // Still pressed: the release over Undo activates it.
    wb::MenuItem& undo = f.item(f.edit, 0);
    move(f.ctx, f.win, undo.bounds().center());
    CHECK(undo.hasFocus());
    up(f.ctx, f.win, undo.bounds().center());
    CHECK(f.undone == 1);
    CHECK_FALSE(f.edit.isOpen());
    CHECK(f.tf.hasFocus());
    // Back and forth, then released on a title: the last menu stays open.
    down(f.ctx, f.win, t[1]->bounds().center());
    move(f.ctx, f.win, t[0]->bounds().center());
    move(f.ctx, f.win, t[1]->bounds().center());
    up(f.ctx, f.win, t[1]->bounds().center());
    CHECK(f.edit.isOpen());
    CHECK_FALSE(f.file.isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.tf.hasFocus());
}

TEST_CASE("releasing over a disabled item or a separator triggers nothing and keeps the menu open") {
    PressFixture f;
    auto t = f.titles();
    wb::MenuItem& dis = f.item(f.file, 2);
    REQUIRE_FALSE(dis.enabled());
    down(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(f.file.isOpen());
    move(f.ctx, f.win, dis.bounds().center());
    up(f.ctx, f.win, dis.bounds().center());
    CHECK(f.file.isOpen());
    CHECK(f.disabled == 0);
    key(f.ctx, f.win, wb::Key::Escape);
    REQUIRE_FALSE(f.file.isOpen());
    down(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(f.file.isOpen());
    const wb::Vec2 sep = f.separator().bounds().center();
    move(f.ctx, f.win, sep);
    up(f.ctx, f.win, sep);
    CHECK(f.file.isOpen());
    CHECK(f.saved + f.opened + f.disabled == 0);
}

TEST_CASE("Escape while a press is held closes the menu and the release does nothing") {
    PressFixture f;
    auto t = f.titles();
    down(f.ctx, f.win, t[0]->bounds().center());
    wb::MenuItem& save = f.item(f.file, 1);
    move(f.ctx, f.win, save.bounds().center());
    REQUIRE(save.hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(f.file.isOpen());
    CHECK(f.tf.hasFocus());
    up(f.ctx, f.win, save.bounds().center());
    CHECK(f.saved == 0);
    CHECK_FALSE(f.file.isOpen());
    // The next press works as usual.
    down(f.ctx, f.win, t[0]->bounds().center());
    CHECK(f.file.isOpen());
    move(f.ctx, f.win, save.bounds().center());
    up(f.ctx, f.win, save.bounds().center());
    CHECK(f.saved == 1);
}

TEST_CASE("a touch press-drag-release on a title activates the item") {
    PressFixture f;
    auto t = f.titles();
    auto touch = [&](PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0});
        f.ctx.update(0);
    };
    touch(PointerAction::Down, t[0]->bounds().center());
    REQUIRE(f.file.isOpen());
    wb::MenuItem& save = f.item(f.file, 1);
    touch(PointerAction::Move, save.bounds().center());
    CHECK(save.hasFocus());
    touch(PointerAction::Up, save.bounds().center());
    CHECK(f.saved == 1);
    CHECK_FALSE(f.file.isOpen());
    // A tap leaves the menu open.
    touch(PointerAction::Down, t[0]->bounds().center());
    touch(PointerAction::Up, t[0]->bounds().center());
    CHECK(f.file.isOpen());
    CHECK(f.saved == 1);
}

TEST_CASE("a press dragged into a submenu activates its item") {
    Fixture f;
    int deep = 0;
    wb::Menu& go = f.bar.addMenu("&Go");
    go.addAction("Near", [] {});
    wb::Menu& more = go.addSubmenu("More");
    more.addAction("Deep", [&] { ++deep; });
    f.ctx.update(0);
    f.tf.focus();
    auto t = f.titles();
    down(f.ctx, f.win, t[0]->bounds().center());
    REQUIRE(go.isOpen());
    wb::MenuItem& moreItem = *itemsOf(go)[1];
    move(f.ctx, f.win, moreItem.bounds().center());
    CHECK(moreItem.hasFocus());
    f.ctx.update(wb::Menu::kSubmenuDelay + 0.01);  // opens on hover, as usual
    f.ctx.update(0);
    REQUIRE(more.isOpen());
    wb::MenuItem& deepItem = *itemsOf(more)[0];
    move(f.ctx, f.win, deepItem.bounds().center());
    CHECK(deepItem.hasFocus());
    CHECK(more.isOpen());
    up(f.ctx, f.win, deepItem.bounds().center());
    CHECK(deep == 1);
    CHECK_FALSE(go.isOpen());
    CHECK_FALSE(more.isOpen());
    CHECK(f.tf.hasFocus());
}

TEST_CASE("a title's mnemonic is underlined where a right-to-left or mixed title shows it") {
    struct Case {
        const char* title;
        int cell;  // from the title's left edge
    };
    for (const Case& c : {Case{"&file", 0}, Case{"f&ile", 1}, Case{"&ABC", 2}, Case{"A&BC", 1}, Case{"ABC &pdf", 0},
                          Case{"&ABC pdf", 6}, Case{"ab &CDE", 5}}) {
        CAPTURE(c.title);
        Fixture f;
        f.bar.addMenu(wb::test::bidiText(c.title));
        f.ctx.update(0);
        key(f.ctx, f.win, wb::Key::F10);
        REQUIRE(f.bar.mnemonicsShown());
        const wb::MenuBarItem& title = *f.titles()[0];
        const auto lines = wb::test::mnemonicLines(f.ctx.paintWindow(f.win), title.style().foreground);
        REQUIRE(lines.size() == 1);
        const float cell = 0.6f * title.style().fontSize;
        const float left = title.bounds().x + title.style().padding.left;
        CHECK(lines[0].x == doctest::Approx(left + cell * static_cast<float>(c.cell)));
        CHECK(lines[0].w == doctest::Approx(cell));
    }
}
