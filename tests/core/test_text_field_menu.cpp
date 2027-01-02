// TextField's public edit commands and its edit menu: what opens it, its items, and the fields, popups and
// editors around it that must go on while it is open.
#include <doctest/doctest.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "touch_selection.hpp"
#include "widgetbox/widgetbox.hpp"

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

namespace {

using wb::AccessAction;
using wb::Key;
using wb::Menu;
using wb::PointerAction;
using wb::PointerType;
using wb::TextField;
using wb::Vec2;
using Strings = std::vector<std::string>;

const Strings kAll{"Undo", "Redo", "Cut", "Copy", "Paste", "Select All"};
constexpr wb::Modifiers kCtrl{.ctrl = true};
constexpr float kCell = 8.4f;  // MonoTestFont at the theme's size 14

// A 600 x 500 window with a column of fields above a button.
struct Rig {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 500}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::Button& other = col.add<wb::Button>("Other");

    Rig() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
    }
    ~Rig() { ctx.setPlatform(nullptr); }

    template <class W, class... A>
    W& put(A&&... args) {
        W& w = col.add<W>(std::forward<A>(args)...);
        update();
        return w;
    }
    void update() {
        ctx.update(0);
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        update();
    }
    void type(const std::string& s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{s});
        update();
    }
    void ptr(PointerAction a, Vec2 p, int button = 0, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, button, t == PointerType::Touch ? 1u : 0u});
        update();
    }
    void click(Vec2 p, int button = 0) {
        ptr(PointerAction::Down, p, button);
        ptr(PointerAction::Up, p, button);
        ctx.update(1);  // past the double-click interval
    }
    // The window point over the text of `f`, `cells` characters from its left end.
    Vec2 at(const TextField& f, float cells) const {
        const wb::Rect r = f.textInputArea()->rect;
        return f.mapToWindow({r.x + cells * kCell, r.center().y});
    }
    void rightClick(const TextField& f, float cells) { click(at(f, cells), 2); }

    // The open menu, null without one. Two are a failure.
    Menu* menu() const { return menuIn(win); }
    static Menu* menuIn(wb::Window& w) {
        Menu* found = nullptr;
        for (const auto& c : w.overlay().children())
            if (auto* m = dynamic_cast<Menu*>(c.get()); m && m->isOpen()) {
                CHECK(found == nullptr);
                found = m;
            }
        return found;
    }
    int menus() const {
        int n = 0;
        for (const auto& c : win.overlay().children()) n += dynamic_cast<Menu*>(c.get()) ? 1 : 0;
        return n;
    }
    std::vector<wb::MenuItem*> items() const {
        std::vector<wb::MenuItem*> out;
        std::function<void(const wb::Widget&)> walk = [&](const wb::Widget& w) {
            for (const auto& c : w.children()) {
                if (auto* it = dynamic_cast<wb::MenuItem*>(c.get())) out.push_back(it);
                walk(*c);
            }
        };
        if (const Menu* m = menu()) walk(*m);
        return out;
    }
    Strings texts() const {
        Strings out;
        for (const wb::MenuItem* it : items()) out.push_back(it->text());
        return out;
    }
    // The texts of the enabled items.
    Strings enabled() const {
        Strings out;
        for (const wb::MenuItem* it : items())
            if (it->enabled()) out.push_back(it->text());
        return out;
    }
    void choose(const std::string& text) {
        for (wb::MenuItem* it : items())
            if (it->text() == text) {
                REQUIRE(it->enabled());
                click(it->mapToWindow(it->bounds().center()));
                return;
            }
        FAIL("no item " << text);
    }
};

TextField* fieldIn(const wb::Widget& w) {
    for (const auto& c : w.children()) {
        if (!c->visible()) continue;
        if (auto* f = dynamic_cast<TextField*>(c.get())) return f;
        if (TextField* f = fieldIn(*c)) return f;
    }
    return nullptr;
}

}  // namespace

// ---- The commands ----

TEST_CASE("text field menu: the commands do what the keys do") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    Strings changes;
    f.onChange([&](const std::string& s) { changes.push_back(s); });
    CHECK_FALSE(f.canUndo());
    CHECK_FALSE(f.canRedo());
    f.copy();  // no selection
    f.cut();
    f.paste();  // an empty clipboard
    f.undo();
    f.redo();
    CHECK(r.platform.clipboard.empty());
    CHECK(changes.empty());

    f.setSelection(0, 2);
    f.copy();
    CHECK(r.platform.clipboard == "he");
    CHECK(changes.empty());
    f.cut();
    CHECK(f.text() == "llo");
    f.setSelection(3, 3);
    f.paste();
    CHECK(f.text() == "llohe");
    CHECK(changes == Strings{"llo", "llohe"});
    CHECK(f.canUndo());
    CHECK_FALSE(f.canRedo());
    f.undo();
    f.undo();
    CHECK(f.text() == "hello");
    CHECK(f.selectedText() == "he");
    CHECK_FALSE(f.canUndo());
    CHECK(f.canRedo());
    f.redo();
    CHECK(f.text() == "llo");
    CHECK(changes == Strings{"llo", "llohe", "llo", "hello", "llo"});
}

TEST_CASE("text field menu: the commands go through the gate") {
    Rig r;
    auto& f = r.put<TextField>("ab");
    f.setMaxLength(4);
    int rejected = 0;
    f.rejected.connect([&] { ++rejected; });
    r.platform.clipboard = "cdef";
    f.paste();
    CHECK(f.text() == "abcd");
    CHECK(rejected == 1);
    f.paste();
    CHECK(f.text() == "abcd");
    CHECK(rejected == 2);
}

TEST_CASE("text field menu: read-only, disabled and without a platform") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    f.setSelection(0, 2);
    f.cut();
    r.platform.clipboard = "zz";
    SUBCASE("read-only copies and no more") {
        f.setReadOnly(true);
        CHECK_FALSE(f.canUndo());
        f.cut();
        f.paste();
        f.undo();
        f.redo();
        CHECK(f.text() == "llo");
        f.selectAll();
        f.copy();
        CHECK(r.platform.clipboard == "llo");
    }
    SUBCASE("disabled does nothing") {
        r.col.setEnabled(false);
        CHECK_FALSE(f.canUndo());
        f.selectAll();
        f.copy();
        f.cut();
        f.paste();
        f.undo();
        CHECK(f.text() == "llo");
        CHECK(r.platform.clipboard == "zz");
    }
    SUBCASE("without a platform only undo works") {
        r.ctx.setPlatform(nullptr);
        f.selectAll();
        f.copy();
        f.cut();
        f.paste();
        CHECK(f.text() == "llo");
        f.undo();
        CHECK(f.text() == "hello");
    }
    SUBCASE("in no window") {
        TextField loose("x");
        loose.selectAll();
        loose.copy();
        loose.cut();
        loose.paste();
        loose.undo();
        CHECK(loose.text() == "x");
        CHECK(&loose.setEditMenu(false) == &loose);
        CHECK_FALSE(loose.editMenu());
    }
}

TEST_CASE("text field menu: a composition keeps the commands away, as it does the keys") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    f.focus();
    f.selectAll();
    r.type("x");
    r.ctx.queueEvent(r.win.id(), wb::TextEditingEvent{"ni"});
    r.update();
    r.platform.clipboard = "zz";
    CHECK_FALSE(f.canUndo());
    f.paste();
    f.undo();
    CHECK(f.text() == "x");
    r.key(Key::Menu);
    CHECK(r.menu() == nullptr);
    // A press ends it, and the menu opens.
    r.rightClick(f, 0);
    CHECK_FALSE(r.platform.clearedCompositions.empty());
    REQUIRE(r.menu());
    r.choose("Paste");
    CHECK(f.text() == "zzx");
}

TEST_CASE("text field menu: a password is never put on the clipboard") {
    Rig r;
    auto& f = r.put<TextField>("secret");
    f.setPassword(true);
    f.focus();
    f.selectAll();
    f.copy();
    f.cut();
    r.key(Key::C, kCtrl);
    r.key(Key::X, kCtrl);
    CHECK(r.platform.clipboard.empty());
    CHECK(f.text() == "secret");
    r.platform.clipboard = "new";
    r.rightClick(f, 1);
    CHECK(r.texts() == kAll);
    CHECK(r.enabled() == Strings{"Paste", "Select All"});
    r.choose("Paste");
    CHECK(f.text() == "new");
}

TEST_CASE("text field menu: a changed handler that removes the field during a command") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    f.setMaxLength(6);
    bool gone = false;
    f.destroyed.connect([&] { gone = true; });
    f.onChange([&](const std::string&) { f.remove(wb::Transition::Immediate); });
    r.platform.clipboard = "abcdef";  // trimmed: rejected follows changed
    f.paste();
    CHECK(gone);
}

// ---- Opening it ----

TEST_CASE("text field menu: a right-click opens it at the pointer with the items that apply") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    CHECK(f.editMenu());
    CHECK(r.menus() == 0);
    r.rightClick(f, 2);
    REQUIRE(r.menu());
    CHECK(r.texts() == kAll);
    CHECK(r.enabled() == Strings{"Select All"});
    CHECK(r.menu()->bounds().x == doctest::Approx(r.at(f, 2).x));
    CHECK(f.caret() == 2);
    CHECK(f.contextMenu() == nullptr);  // that is the app's
    r.choose("Select All");
    CHECK(r.menu() == nullptr);
    CHECK(f.hasFocus());
    CHECK(f.selectedText() == "hello");

    // Inside the selection it stays. The same menu is filled again.
    r.platform.clipboard = "x";
    r.rightClick(f, 2);
    CHECK(r.menus() == 1);
    CHECK(f.selectedText() == "hello");
    CHECK(r.enabled() == Strings{"Cut", "Copy", "Paste", "Select All"});
    r.choose("Cut");
    CHECK(f.text().empty());
    CHECK(r.platform.clipboard == "hello");
    r.rightClick(f, 0);
    CHECK(r.enabled() == Strings{"Undo", "Paste"});
    r.choose("Undo");
    CHECK(f.text() == "hello");
    r.rightClick(f, 5.5f);
    CHECK(f.caret() == 5);  // outside it
    CHECK(f.selectedText().empty());
    CHECK(r.enabled() == Strings{"Redo", "Paste", "Select All"});
    r.choose("Redo");
    CHECK(f.text().empty());
}

TEST_CASE("text field menu: read-only offers Copy and Select All") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    f.setReadOnly(true).setSelection(0, 5);
    r.platform.clipboard = "x";
    r.rightClick(f, 2);
    CHECK(r.texts() == Strings{"Copy", "Select All"});
    r.choose("Copy");
    CHECK(r.platform.clipboard == "hello");
}

TEST_CASE("text field menu: a right button pressed during a drag opens nothing and keeps the selection") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    r.ptr(PointerAction::Down, r.at(f, 0));
    r.ptr(PointerAction::Move, r.at(f, 3));
    r.ptr(PointerAction::Down, r.at(f, 3), 2);
    CHECK(r.menu() == nullptr);
    r.ptr(PointerAction::Move, r.at(f, 4));
    CHECK(f.selectedText() == "hell");
}

TEST_CASE("text field menu: the keyboard opens it at the caret") {
    for (const bool rtl : {false, true}) {
        CAPTURE(rtl);
        Rig r;
        if (rtl) r.ctx.setLayoutDirection(wb::LayoutDirection::RightToLeft);
        auto& f = r.put<TextField>("hello world, a text much longer than the field that shows it");
        f.layout().crossAlign = wb::Align::Start;
        f.layout().preferred.w = 150;
        f.setSelection(3, 3);
        SUBCASE("as it is") {}
        SUBCASE("transformed") {
            r.col.setRenderTransform(
                {.translate = {rtl ? -40.f : 40.f, 30}, .scale = {2, 2}, .origin = {rtl ? 1.f : 0.f, 0}});
        }
        SUBCASE("scrolled to its end") { f.setSelection(f.text().size(), f.text().size()); }
        f.focus();
        r.update();
        const wb::TextInputArea area = *f.textInputArea();
        const Vec2 caret = f.mapToWindow({area.rect.x + area.cursorX, area.rect.center().y});
        const Key keys[] = {Key::Menu, Key::F10};
        for (const Key k : keys) {
            r.key(k, {.shift = k == Key::F10});
            REQUIRE(r.menu());
            const wb::Rect m = r.menu()->bounds();
            CHECK((rtl ? m.x + m.w : m.x) == doctest::Approx(caret.x).epsilon(0.01));
            CHECK(m.y > caret.y);
            CHECK(m.y < caret.y + 40);
            r.key(Key::Escape);
            CHECK(r.menu() == nullptr);
            CHECK(f.hasFocus());
        }
    }
}

TEST_CASE("text field menu: the app's menu, the switch and a field without the focus") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    auto& outer = r.win.overlay().add<Menu>();
    outer.addAction("Outer", [] {});
    r.col.setContextMenu(&outer);
    r.rightClick(f, 1);
    CHECK(r.texts() == kAll);
    r.key(Key::Escape);

    SUBCASE("the field's own menu of the app wins") {
        auto& mine = r.win.overlay().add<Menu>();
        mine.addAction("Mine", [] {});
        f.setContextMenu(&mine);
        r.rightClick(f, 1);
        CHECK(r.texts() == Strings{"Mine"});
        r.key(Key::Escape);
        r.key(Key::Menu);
        CHECK(r.texts() == Strings{"Mine"});
        r.key(Key::Escape);
        f.setContextMenu(nullptr);
        r.rightClick(f, 1);
        CHECK(r.texts() == kAll);
    }
    SUBCASE("switched off") {
        CHECK(r.menus() == 2);
        CHECK(&f.setEditMenu(false) == &f);
        r.update();
        CHECK_FALSE(f.editMenu());
        CHECK(r.menus() == 1);  // its Menu is gone
        r.rightClick(f, 1);
        CHECK(r.texts() == Strings{"Outer"});
        r.key(Key::Escape);
        r.key(Key::Menu);
        CHECK(r.texts() == Strings{"Outer"});
        r.key(Key::Escape);
        f.setEditMenu(true);
        r.key(Key::Menu);
        CHECK(r.texts() == kAll);
    }
    SUBCASE("switched off while it is open") {
        r.rightClick(f, 1);
        REQUIRE(r.menu());
        f.setEditMenu(false);
        r.update();
        CHECK(r.menu() == nullptr);
        CHECK(f.hasFocus());
    }
    SUBCASE("a field that takes no focus") {
        struct Fixed : TextField {
            using TextField::TextField;
            WB_TEST_NOINLINE bool focusable() const override { return false; }
        };
        auto& fixed = r.put<Fixed>("fixed");
        r.rightClick(fixed, 1);
        CHECK(r.texts() == Strings{"Outer"});
        CHECK(fixed.caret() == 5);
    }
    SUBCASE("a disabled field") {
        // No press reaches it. Code that asks for its menu gets the ancestor's.
        f.setEnabled(false);
        r.rightClick(f, 1);
        CHECK(r.menu() == nullptr);
        struct Opener : TextField {
            using TextField::TextField;
            using Widget::showContextMenuAt;
        };
        auto& g = r.put<Opener>("other");
        g.setEnabled(false);
        CHECK(g.showContextMenuAt(r.at(g, 1)));
        r.update();
        CHECK(r.texts() == Strings{"Outer"});
    }
}

TEST_CASE("text field menu: contextMenuOpening adds items, clears it, or removes the field") {
    Rig r;
    auto* f = &r.put<TextField>("hello");
    int ran = 0;
    SUBCASE("adds") {
        std::string saw;
        f->contextMenuOpening.connect([&](Menu& m) {
            saw = std::to_string(f->caret());
            m.addAction("Look Up", [&] { ++ran; });
        });
        r.rightClick(*f, 3);
        CHECK(saw == "3");
        CHECK(r.texts().back() == "Look Up");
        r.choose("Look Up");
        CHECK(ran == 1);
        CHECK(f->hasFocus());
        r.rightClick(*f, 3);
        CHECK(r.texts().size() == 7);
    }
    SUBCASE("clears") {
        f->onContextMenuOpening([&](Menu& m) { m.clear(); });
        r.rightClick(*f, 3);
        CHECK(r.texts().empty());
        r.key(Key::Escape);
        CHECK(r.menu() == nullptr);
        CHECK(f->hasFocus());
    }
    SUBCASE("removes the field") {
        f->contextMenuOpening.connect([&](Menu&) { std::exchange(f, nullptr)->remove(wb::Transition::Immediate); });
        r.rightClick(*f, 3);
        CHECK(f == nullptr);
        CHECK(r.menus() == 0);
    }
    SUBCASE("removes the field from code outside an event") {
        f->contextMenuOpening.connect([&](Menu&) { std::exchange(f, nullptr)->remove(wb::Transition::Immediate); });
        wb::TestAccess::accessAction(*f, AccessAction::ShowMenu);
        r.update();
        CHECK(r.menus() == 0);
    }
    SUBCASE("switches the menu off") {
        f->contextMenuOpening.connect([&](Menu&) { f->setEditMenu(false); });
        r.rightClick(*f, 3);
        CHECK(r.menus() == 0);
        CHECK(f->hasFocus());
    }
}

TEST_CASE("text field menu: the field destroyed with its menu open, and by an item's handler") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    r.platform.clipboard = "x";
    SUBCASE("removed") {
        r.rightClick(f, 1);
        REQUIRE(r.menu());
        f.remove(wb::Transition::Immediate);
    }
    SUBCASE("hidden") {
        r.rightClick(f, 1);
        REQUIRE(r.menu());
        f.setVisible(false);
        r.update();
        CHECK(r.menu() == nullptr);
        f.remove(wb::Transition::Immediate);
    }
    SUBCASE("by Paste") {
        f.onChange([&](const std::string&) { f.remove(wb::Transition::Immediate); });
        r.rightClick(f, 1);
        r.choose("Paste");
    }
    r.update();
    CHECK(r.menus() == 0);
    CHECK(fieldIn(r.col) == nullptr);
}

TEST_CASE("text field menu: two fields after one another") {
    Rig r;
    auto& b = r.put<TextField>("second");
    auto& a = r.put<TextField>("first");  // below it, so that its menu doesn't cover the other
    r.platform.clipboard = "x";
    r.rightClick(a, 1);
    REQUIRE(r.menu());
    r.ptr(PointerAction::Down, r.at(b, 6), 2);  // closes the one and opens the other
    REQUIRE(r.menu());
    CHECK(b.caret() == 6);
    r.ptr(PointerAction::Up, r.at(b, 6), 2);
    r.choose("Paste");
    CHECK(a.text() == "first");
    CHECK(b.text() == "secondx");
    CHECK(b.hasFocus());
}

TEST_CASE("text field menu: it follows the field to another window") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    r.rightClick(f, 1);
    r.key(Key::Escape);
    wb::Window& w2 = r.ctx.createWindow({.size{400, 300}});
    REQUIRE(f.moveTo(w2.root().add<wb::Column>()));
    r.update();
    CHECK(r.menus() == 0);
    r.ctx.queueEvent(w2.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, r.at(f, 1), 2, 0});
    r.update();
    CHECK(Rig::menuIn(w2) != nullptr);
}

// ---- Touch and accessibility ----

TEST_CASE("text field menu: a touch hold selects, and the bar's More opens the menu instead of the bar") {
    Rig r;
    auto& f = r.put<TextField>("alpha beta");
    const auto bar = [&]() -> wb::detail::EditBar* {
        for (const auto& c : r.win.overlay().children())
            if (auto* b = dynamic_cast<wb::detail::EditBar*>(c.get()); b && b->isOpen()) return b;
        return nullptr;
    };
    r.ptr(PointerAction::Down, r.at(f, 7), 0, PointerType::Touch);
    r.ctx.update(1);
    r.ptr(PointerAction::Up, r.at(f, 7), 0, PointerType::Touch);
    CHECK(f.selectedText() == "beta");
    CHECK(r.menus() == 0);  // none made to ask whether More applies
    REQUIRE(bar());
    REQUIRE(bar()->items().back() == wb::detail::EditBar::Item::More);
    const Vec2 more = bar()->itemRect(bar()->items().size() - 1).center();
    r.ptr(PointerAction::Down, more, 0, PointerType::Touch);
    r.ptr(PointerAction::Up, more, 0, PointerType::Touch);
    REQUIRE(r.menu());
    CHECK(bar() == nullptr);
    CHECK(f.selectedText() == "beta");
    r.choose("Copy");
    CHECK(r.platform.clipboard == "beta");
}

TEST_CASE("text field menu: an empty field's bar offers More for the app's items and for Undo") {
    Rig r;
    auto& f = r.put<TextField>("");
    const auto bars = [&] {
        int n = 0;
        for (const auto& c : r.win.overlay().children())
            if (auto* b = dynamic_cast<wb::detail::EditBar*>(c.get()); b && b->isOpen())
                n += static_cast<int>(b->items().size());
        return n;
    };
    SUBCASE("the app's") {
        f.contextMenuOpening.connect([](Menu& m) { m.addAction("Look Up", [] {}); });
    }
    SUBCASE("Undo") {
        f.focus();
        r.type("a");
        r.key(Key::Backspace);
        REQUIRE(f.canUndo());
    }
    r.ptr(PointerAction::Down, r.at(f, 1), 0, PointerType::Touch);
    r.ctx.update(1);
    CHECK(bars() == 1);
}

TEST_CASE("text field menu: a mouse's menu takes the place of the touch bar") {
    Rig r;
    auto& f = r.put<TextField>("alpha beta");
    r.ptr(PointerAction::Down, r.at(f, 7), 0, PointerType::Touch);
    r.ctx.update(1);
    r.ptr(PointerAction::Up, r.at(f, 7), 0, PointerType::Touch);
    SUBCASE("a right-click, beside the handles") { r.rightClick(f, 30); }
    SUBCASE("the key") { r.key(Key::Menu); }
    REQUIRE(r.menu());
    for (const auto& c : r.win.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get())) CHECK(p->isOpen() == (p == r.menu()));
}

TEST_CASE("text field menu: a screen reader is offered the menu and opens it at the caret") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    f.setSelection(1, 3);
    wb::AccessInfo info;
    f.describeAccessibilityInto(info);
    CHECK(info.actions.has(AccessAction::ShowMenu));
    CHECK(r.menus() == 0);
    CHECK(wb::TestAccess::accessAction(f, AccessAction::ShowMenu));
    r.update();
    CHECK(r.texts() == kAll);
    CHECK(f.selectedText() == "el");
    r.key(Key::Escape);
    CHECK(f.hasFocus());
    f.setEditMenu(false);
    info = {};
    f.describeAccessibilityInto(info);
    CHECK_FALSE(info.actions.has(AccessAction::ShowMenu));
    CHECK_FALSE(wb::TestAccess::accessAction(f, AccessAction::ShowMenu));
    f.setEditMenu(true).setEnabled(false);
    info = {};
    f.describeAccessibilityInto(info);
    CHECK_FALSE(info.actions.has(AccessAction::ShowMenu));
}

// ---- Still being edited ----

TEST_CASE("text field menu: a half-typed NumberField is not committed while it is open") {
    Rig r;
    auto& n = r.put<wb::NumberField>(5.0);
    int commits = 0, errors = 0;
    n.onEditEnded([&](bool) { ++commits; });
    r.ctx.feedback.connect([&](wb::UiFeedback f, wb::Widget*) { errors += f == wb::UiFeedback::Error ? 1 : 0; });
    n.focus();
    n.selectAll();
    r.type("12+");
    r.platform.clipboard = "3";
    r.rightClick(n, 5);
    REQUIRE(r.menu());
    CHECK(n.text() == "12+");
    SUBCASE("Paste lands") {
        r.choose("Paste");
        CHECK(n.hasFocus());
        CHECK(n.text() == "12+3");
        CHECK(commits == 0);
        r.key(Key::Enter);
        CHECK(n.value() == 15);
    }
    SUBCASE("Escape") {
        r.key(Key::Escape);
        CHECK(n.hasFocus());
        CHECK(n.text() == "12+");
        r.type("1");
        r.other.focus();
        r.update();
        CHECK(n.value() == 13);
        CHECK(commits == 1);
    }
    SUBCASE("a click elsewhere") {
        r.click({590, 490});
        CHECK(r.menu() == nullptr);
        CHECK(n.hasFocus());
        CHECK(n.text() == "12+");
    }
    SUBCASE("the window losing the keyboard") {
        r.ctx.keyboardFocusLost();
        r.update();
        CHECK(n.text() == "12+");
        r.ctx.keyboardFocusGained();
        r.key(Key::Escape);
        CHECK(n.hasFocus());
        CHECK(n.text() == "12+");
    }
    SUBCASE("disabled meanwhile: what was typed is settled when the menu closes") {
        n.setEnabled(false);
        r.choose("Paste");
        CHECK(n.text() == "5");  // "12+" is no number, and nothing was pasted
        CHECK(errors == 1);
    }
    SUBCASE("hidden meanwhile") {
        n.setVisible(false);
        r.update();
        CHECK(r.menu() == nullptr);
        CHECK(n.text() == "5");
        CHECK(errors == 1);
    }
    SUBCASE("the focus goes elsewhere") {
        r.other.focus();
        r.update();
        r.key(Key::Escape);
        CHECK(n.text() == "5");
        CHECK(errors == 1);
    }
    if (n.hasFocus()) CHECK(errors == 0);
}

TEST_CASE("text field menu: a right-click in an unfocused NumberField puts the caret there") {
    Rig r;
    auto& n = r.put<wb::NumberField>(1234.0);
    r.rightClick(n, 2);
    REQUIRE(r.menu());
    CHECK(n.caret() == 2);
    CHECK(n.anchor() == 2);
    r.key(Key::Escape);
    CHECK(n.hasFocus());
}

TEST_CASE("text field menu: a ComboBox keeps its list and commits nothing") {
    Rig r;
    auto& c = r.put<wb::ComboBox>(Strings{"apple", "apricot", "banana"});
    Strings committed;
    c.onCommit([&](const std::string& s) { committed.push_back(s); });
    c.focus();
    r.type("ap");
    REQUIRE(c.isOpen());
    r.platform.clipboard = "ri";
    r.rightClick(c, 2);
    REQUIRE(r.menu());
    CHECK(c.isOpen());
    CHECK(committed.empty());
    SUBCASE("Paste filters it, as the key does") {
        r.choose("Paste");
        CHECK(c.text() == "apri");
        CHECK(c.shownItems() == std::vector<std::size_t>{1});
        CHECK(committed.empty());
        CHECK(c.hasFocus());
    }
    SUBCASE("Escape closes the menu alone") {
        r.key(Key::Escape);
        CHECK(r.menu() == nullptr);
        CHECK(c.isOpen());
        CHECK(c.hasFocus());
        r.other.focus();
        r.update();
        CHECK_FALSE(c.isOpen());
        CHECK(committed == Strings{"ap"});
    }
    SUBCASE("the focus goes elsewhere") {
        r.other.focus();
        r.key(Key::Escape);  // closes the menu, which the entry waited for
        CHECK(r.menu() == nullptr);
        CHECK_FALSE(c.isOpen());
        CHECK(committed == Strings{"ap"});
    }
}

TEST_CASE("text field menu: a command in a field without the focus commits as a blur does") {
    Rig r;
    r.platform.clipboard = "7";
    SUBCASE("NumberField") {
        auto& n = r.put<wb::NumberField>(5.0);
        n.selectAll();
        n.paste();
        r.update();
        CHECK(n.value() == 7);
    }
    SUBCASE("ComboBox") {
        auto& c = r.put<wb::ComboBox>(Strings{"7", "70"});
        int commits = 0;
        c.onCommit([&](const std::string&) { ++commits; });
        c.paste();
        r.update();
        CHECK_FALSE(c.isOpen());
        CHECK(commits == 1);
    }
    SUBCASE("DateField") {
        auto& d = r.put<wb::DateField>(wb::Date{2026, 1, 2});
        r.platform.clipboard = "2026-03-04";
        d.textField().selectAll();
        d.textField().paste();
        r.update();
        CHECK(d.date() == wb::Date{2026, 3, 4});
    }
}

TEST_CASE("text field menu: a DateField's entry waits, and its calendar still opens") {
    Rig r;
    auto& d = r.put<wb::DateField>(wb::Date{2026, 1, 2});
    TextField& t = d.textField();
    t.focus();
    t.selectAll();
    r.type("2026-03");
    r.platform.clipboard = "-04";
    r.rightClick(t, 9);
    REQUIRE(r.menu());
    CHECK(d.date() == wb::Date{2026, 1, 2});
    CHECK(t.invalidReason().empty());
    r.choose("Paste");
    CHECK(t.text() == "2026-03-04");
    CHECK(t.invalidReason().empty());
    r.key(Key::F4);
    CHECK(d.isOpen());
    CHECK(d.date() == wb::Date{2026, 3, 4});
    // A right-click in the field is outside the calendar, which closes and nothing more.
    r.rightClick(t, 1);
    CHECK_FALSE(d.isOpen());
    CHECK(r.menu() == nullptr);
    CHECK(t.hasFocus());
    r.rightClick(t, 1);
    CHECK(r.menu() != nullptr);
}

TEST_CASE("text field menu: in a dialog and in a popup") {
    Rig r;
    wb::Widget* box = nullptr;
    std::function<bool()> open;
    SUBCASE("a dialog") {
        auto& d = r.win.overlay().add<wb::Dialog>("Title");
        d.open();
        box = &d;
        open = [&d] { return d.isOpen(); };
    }
    SUBCASE("a popup") {
        auto& p = r.win.overlay().add<wb::Popup>();
        p.open(r.other);
        box = &p;
        open = [&p] { return p.isOpen(); };
    }
    auto& f = box->add<TextField>("hello");
    r.update();
    f.focus();
    r.platform.clipboard = "x";
    r.rightClick(f, 5);
    REQUIRE(r.menu());
    CHECK(open());
    r.key(Key::Escape);
    CHECK(r.menu() == nullptr);
    CHECK(open());
    CHECK(f.hasFocus());
    r.rightClick(f, 5);
    r.choose("Paste");
    CHECK(f.text() == "hellox");
    CHECK(open());
    CHECK(f.hasFocus());
    r.key(Key::Escape);
    CHECK_FALSE(open());
}

TEST_CASE("text field menu: in a table cell being edited") {
    Rig r;
    auto model = std::make_shared<wb::StringListModel>(Strings{"one", "two"});
    auto& list = r.put<wb::ListView>();
    list.layout().preferred = wb::Size{300, 160};
    list.setModel(model);
    list.setEditable(true);
    auto& viewMenu = r.win.overlay().add<Menu>();
    viewMenu.addAction("Row", [] {});
    list.setContextMenu(&viewMenu);
    r.update();
    REQUIRE(list.beginEdit(0));
    r.type("typed");
    TextField* const f = fieldIn(list);
    REQUIRE(f);
    r.platform.clipboard = "!";
    bool keyboard = false;
    SUBCASE("a right-click") {}
    SUBCASE("the key") { keyboard = true; }
    if (keyboard) r.key(Key::Menu);
    else r.rightClick(*f, 5);
    CHECK(r.texts() == kAll);
    CHECK(list.editing());
    CHECK(model->at(0) == "one");
    r.choose("Paste");
    REQUIRE(list.editing());
    CHECK(f->hasFocus());
    CHECK(f->text() == "typed!");
    r.key(Key::Enter);
    CHECK(model->at(0) == "typed!");
}

TEST_CASE("text field menu: in the find bar") {
    Rig r;
    auto& te = r.put<wb::TextEdit>("hello world");
    te.layout().preferred = wb::Size{500, 200};
    te.focus();
    te.openFind(false);
    r.update();
    REQUIRE(te.findBar());
    TextField* const f = fieldIn(*te.findBar());
    REQUIRE(f);
    r.platform.clipboard = "world";
    r.rightClick(*f, 0);
    CHECK(r.texts() == kAll);
    CHECK(te.findOpen());
    r.choose("Paste");
    CHECK(f->text() == "world");
    CHECK(f->hasFocus());
    CHECK(te.findOpen());
    CHECK(te.text() == "hello world");
}

TEST_CASE("text field menu: in a PropertyGrid row, with the row's items after its own") {
    Rig r;
    std::string name = "Ann";
    double speed = 2;
    std::string kind = "a";
    std::string dir = "/x";
    int sets = 0;
    const auto desc = [&]<class T>(std::string id, wb::PropertyType type, T& value) {
        wb::PropertyDesc d;
        d.id = std::move(id);
        d.type = type;
        d.get = [&value](std::size_t) { return wb::PropertyValue(value); };
        d.set = [&value, &sets](std::size_t, const wb::PropertyValue& v) {
            value = std::get<T>(v);
            ++sets;
        };
        return d;
    };
    wb::PropertySet set;
    set.objects = 1;
    set.properties.push_back(desc("name", wb::PropertyType::String, name));
    set.properties.back().meta.defaultValue = wb::PropertyValue(std::string("Bob"));
    set.properties.push_back(desc("speed", wb::PropertyType::Float, speed));
    set.properties.push_back(desc("kind", wb::PropertyType::String, kind));
    set.properties.back().meta.suggestions = {"a", "b"};
    set.properties.push_back(desc("dir", wb::PropertyType::String, dir));
    set.properties.back().editor = "path";
    auto& grid = r.put<wb::PropertyGrid>();
    grid.layout().preferred = wb::Size{500, 400};
    grid.setProperties(std::move(set));
    r.update();
    const auto field = [&](const std::string& id) -> TextField& {
        wb::PropertyRow* row = grid.rowFor({id});
        REQUIRE(row);
        auto* f = dynamic_cast<TextField*>(row->editor());
        if (!f) f = fieldIn(*row->editor());
        REQUIRE(f);
        return *f;
    };
    r.platform.clipboard = "x";
    for (const std::string id : {"name", "speed", "kind", "dir"}) {
        CAPTURE(id);
        TextField& f = field(id);
        f.focus();
        f.selectAll();
        r.type("4");
        r.rightClick(f, 1);
        Strings want = kAll;
        want.insert(want.end(), {"Copy Value", "Paste Value"});
        if (id == "name") want.push_back("Reset to Default");
        CHECK(r.texts() == want);
        CHECK(sets == 0);
        CHECK(f.text() == "4");
        r.key(Key::Escape);
        CHECK(f.hasFocus());
        CHECK(sets == 0);
        r.rightClick(f, 1);
        r.choose("Copy Value");  // commits first
        CHECK(r.platform.clipboard == "4");
        CHECK(sets == 1);
        sets = 0;
    }
    CHECK(name == "4");
    CHECK(speed == 4);
    CHECK(kind == "4");
    CHECK(dir == "4");
    r.rightClick(field("name"), 1);
    r.choose("Reset to Default");
    CHECK(name == "Bob");
    CHECK(field("name").text() == "Bob");
}

TEST_CASE("text field menu: a ColorPicker's hex entry waits") {
    Rig r;
    auto& p = r.put<wb::ColorPicker>();
    r.update();
    TextField* const hex = fieldIn(p);
    REQUIRE(hex);
    REQUIRE_FALSE(dynamic_cast<wb::NumberField*>(hex));
    const std::string before = hex->text();
    hex->focus();
    hex->selectAll();
    r.type("#1122");
    r.platform.clipboard = "33";
    r.rightClick(*hex, 6);
    REQUIRE(r.menu());
    CHECK(hex->text() == "#1122");
    r.choose("Paste");
    CHECK(hex->text() == "#112233");
    r.other.focus();
    r.update();
    CHECK(p.color().r == doctest::Approx(0x11 / 255.0));
}

// ---- A popup of the app's at the field ----

namespace {

// A popup with two buttons, anchored at a field, whose first button has the focus.
struct AtField {
    Rig& r;
    wb::Popup* p;
    wb::Button* first;
    wb::Button* second;
    wb::ScopedConnection gone;

    AtField(Rig& rig, wb::Widget& anchor, bool dismissible = true) : r(rig), p(&r.win.overlay().add<wb::Popup>()) {
        auto& row = p->add<wb::Row>();
        first = &row.add<wb::Button>("One");
        second = &row.add<wb::Button>("Two");
        p->setDismissible(dismissible);
        gone = p->destroyed.connect([this] { p = nullptr; });
        p->open(anchor);
        r.update();
        first->focus();
        r.update();
        REQUIRE(p->isOpen());
        REQUIRE(first->hasFocus());
    }
};

// Counts the layouts' ends the field asked for.
struct CountingNumber : wb::NumberField {
    using NumberField::NumberField;
    int layouts = 0;

protected:
    WB_TEST_NOINLINE void afterLayout() override {
        ++layouts;
        NumberField::afterLayout();
    }
};

}  // namespace

TEST_CASE("text field menu: an open menu over an entry leaves the window at rest") {
    Rig r;
    auto& n = r.put<CountingNumber>(5.0);
    n.focus();
    n.selectAll();
    r.type("12");
    r.key(Key::Menu);
    REQUIRE(r.menu());
    for (int i = 0; i < 20; ++i) r.ctx.update(0.1);
    wb::test::clearRedraw(r.ctx);
    n.layouts = 0;
    for (int i = 0; i < 5; ++i) r.ctx.update(0.1);
    CHECK(n.layouts == 0);  // the popup asks for the next one
    CHECK_FALSE(r.ctx.needsRedraw());
    CHECK_FALSE(r.ctx.timeUntilNextTimer());
}

namespace {

// Each way out of an app's popup at a NumberField or a ComboBox holding the typed "12".
void leavePopup(bool combo) {
    Rig r;
    wb::NumberField* n = nullptr;
    wb::ComboBox* c = nullptr;
    int commits = 0;
    TextField* f = nullptr;
    if (!combo) {
        n = &r.put<wb::NumberField>(5.0);
        n->onEditEnded([&](bool) { ++commits; });
        f = n;
    } else {
        c = &r.put<wb::ComboBox>(Strings{"12", "123"});
        c->onCommit([&](const std::string&) { ++commits; });
        f = c;
    }
    const auto committed = [&] { return n ? n->value() == 12 : !c->isOpen() && commits == 1; };
    f->focus();
    f->selectAll();
    r.type("12");
    const auto waits = [&](const AtField& at) {
        CHECK(at.p->isOpen());
        CHECK(commits == 0);
        if (n) CHECK(n->value() == 5);
        CHECK(f->text() == "12");
    };
    SUBCASE("Tab out of it") {
        AtField at(r, *f);
        waits(at);
        r.key(Key::Tab);
        CHECK(at.second->hasFocus());
        waits(at);
        r.key(Key::Tab);
        REQUIRE_FALSE(at.second->hasFocus());
        REQUIRE_FALSE(at.first->hasFocus());
        REQUIRE_FALSE(f->hasFocus());
        CHECK(at.p->isOpen());
        CHECK(committed());
    }
    SUBCASE("a click elsewhere, with a popup that stays") {
        AtField at(r, *f, false);
        waits(at);
        const Vec2 elsewhere = r.other.mapToWindow(r.other.bounds().center());
        if (c) {
            r.click(elsewhere);  // closes the list alone
            CHECK_FALSE(c->isOpen());
            CHECK(at.first->hasFocus());
            CHECK(commits == 0);
        }
        r.click(elsewhere);
        CHECK(r.other.hasFocus());
        CHECK(at.p->isOpen());
        CHECK(committed());
        CHECK(commits == 1);
        at.p->close();
        r.update();
        CHECK(commits == 1);
    }
    SUBCASE("the focus goes nowhere") {
        AtField at(r, *f);
        r.win.clearFocus();
        r.update();
        CHECK(at.p->isOpen());
        CHECK(committed());
        CHECK(commits == 1);
    }
    SUBCASE("it is removed while open") {
        AtField at(r, *f);
        waits(at);
        at.p->remove(wb::Transition::Immediate);
        r.update();
        CHECK(at.p == nullptr);
        if (!f->hasFocus()) CHECK(committed());
        r.other.focus();
        r.update();
        CHECK(committed());
        CHECK(commits == 1);
    }
    SUBCASE("back into the field") {
        AtField at(r, *f, false);
        f->focus();
        r.update();
        waits(at);
        r.type("3");
        r.other.focus();
        r.update();
        CHECK(f->text() == "123");
        CHECK(commits == 1);
    }
    SUBCASE("between the popups of the field") {
        AtField at(r, *f, false);
        AtField inner(r, *at.second, false);
        waits(at);
        at.first->focus();
        r.update();
        waits(at);
        inner.second->focus();
        r.update();
        waits(at);
        r.other.focus();
        r.update();
        CHECK(inner.p->isOpen());
        CHECK(committed());
        CHECK(commits == 1);
    }
    SUBCASE("it is opened at another widget") {
        AtField at(r, *f, false);
        waits(at);
        at.p->open(r.other);
        r.update();
        CHECK(at.p->isOpen());
        CHECK(at.first->hasFocus());
        CHECK(committed());
        CHECK(commits == 1);
        at.p->open(*f);  // back: nothing is owed any more
        r.update();
        r.other.focus();
        r.update();
        CHECK(commits == 1);
    }
    SUBCASE("one inside it is opened at another widget") {
        AtField at(r, *f, false);
        AtField inner(r, *at.second, false);
        waits(at);
        inner.p->open(*at.first);  // still the field's
        r.update();
        waits(at);
        inner.p->open(r.other);
        r.update();
        CHECK(committed());
        CHECK(commits == 1);
    }
    SUBCASE("a dialog opens over it") {
        AtField at(r, *f, false);
        auto& d = r.win.overlay().add<wb::Dialog>("Title");
        d.add<wb::Button>("Inside");
        d.open();
        r.update();
        CHECK(committed());
        CHECK(commits == 1);
    }
    SUBCASE("another window takes the keyboard, and the field keeps its entry") {
        AtField at(r, *f, false);
        wb::Window& w2 = r.ctx.createWindow({.size{400, 300}});
        w2.root().add<TextField>("x").focus();
        r.update();
        waits(at);  // as a focused field: its own window's focus has not moved
        r.other.focus();
        r.update();
        CHECK(committed());
        CHECK(commits == 1);
    }
}

}  // namespace

TEST_CASE("text field menu: a NumberField commits when the focus leaves an app's popup at it") { leavePopup(false); }

TEST_CASE("text field menu: a ComboBox commits when the focus leaves an app's popup at it") { leavePopup(true); }

TEST_CASE("text field menu: handlers that remove the field or the popup as the focus leaves it") {
    Rig r;
    auto& n = r.put<wb::NumberField>(5.0);
    int commits = 0;
    bool gone = false;
    n.onEditEnded([&](bool) { ++commits; });
    n.destroyed.connect([&] { gone = true; });
    n.focus();
    n.selectAll();
    r.type("12");
    AtField at(r, n, false);
    const auto drop = [](wb::Widget& w) { w.remove(wb::Transition::Immediate); };
    wb::ScopedConnection c;
    SUBCASE("focusChanged removes the field") {
        c = r.win.focusChanged.connect([&](wb::Widget*, wb::Widget*) {
            c.disconnect();
            drop(n);
        });
        r.other.focus();
        r.update();
        CHECK(gone);
        CHECK(commits == 0);  // as for a focused field that is removed
    }
    SUBCASE("focusChanged removes the popup") {
        c = r.win.focusChanged.connect([&](wb::Widget*, wb::Widget*) {
            c.disconnect();
            drop(*at.p);
        });
        r.other.focus();
        r.update();
        CHECK(at.p == nullptr);
        CHECK(n.value() == 12);
        CHECK(commits == 1);
    }
    SUBCASE("the commit removes the popup") {
        n.onValueChanged([&](double) { drop(*at.p); });
        r.other.focus();
        r.update();
        CHECK(at.p == nullptr);
        CHECK(n.value() == 12);
        CHECK(commits == 1);
    }
    SUBCASE("the commit removes the field") {
        n.onValueChanged([&](double) { drop(n); });
        r.other.focus();
        r.update();
        CHECK(gone);
        CHECK_FALSE(at.p->isOpen());  // it closes without its anchor
    }
}

TEST_CASE("text field menu: a half-typed NumberField moved to another window while it waits") {
    Rig r;
    auto& n = r.put<wb::NumberField>(5.0);
    int commits = 0;
    n.onEditEnded([&](bool) { ++commits; });
    const std::size_t listeners = r.win.focusChanged.size();
    n.focus();
    n.selectAll();
    r.type("12");
    wb::Window& w2 = r.ctx.createWindow({.size{400, 300}});
    auto& there = w2.root().add<wb::Column>();
    std::optional<AtField> at;
    SUBCASE("in its menu") {
        r.rightClick(n, 1);
        REQUIRE(r.menu());
    }
    SUBCASE("in an app's popup") { at.emplace(r, n); }
    CHECK(r.win.focusChanged.size() == listeners + 1);
    CHECK(commits == 0);
    REQUIRE(n.moveTo(there));
    r.update();
    CHECK(r.menu() == nullptr);
    CHECK(r.win.focusChanged.size() == listeners);
    CHECK(n.window() == &w2);
    CHECK_FALSE(n.hasFocus());
    CHECK(n.value() == 12);
    CHECK(commits == 1);
}

TEST_CASE("text field menu: the other fields commit when the focus leaves an app's popup") {
    Rig r;
    SUBCASE("DateField") {
        auto& d = r.put<wb::DateField>(wb::Date{2026, 1, 2});
        d.textField().focus();
        d.textField().selectAll();
        r.type("2026-03-04");
        AtField at(r, d.textField(), false);
        CHECK(d.date() == wb::Date{2026, 1, 2});
        r.other.focus();
        r.update();
        CHECK(at.p->isOpen());
        CHECK(d.date() == wb::Date{2026, 3, 4});
    }
    SUBCASE("PropertyGrid") {
        std::string text = "a", lines = "b", kind = "c";
        double number = 1;
        int sets = 0;
        wb::PropertySet set;
        set.objects = 1;
        const auto add = [&]<class T>(const char* id, wb::PropertyType type, T& value) {
            wb::PropertyDesc d;
            d.id = id;
            d.type = type;
            d.get = [&value](std::size_t) { return wb::PropertyValue(value); };
            d.set = [&value, &sets](std::size_t, const wb::PropertyValue& v) {
                value = std::get<T>(v);
                ++sets;
            };
            set.properties.push_back(std::move(d));
        };
        add("text", wb::PropertyType::String, text);
        add("number", wb::PropertyType::Float, number);
        add("kind", wb::PropertyType::String, kind);
        set.properties.back().meta.suggestions = {"c", "d"};
        add("lines", wb::PropertyType::String, lines);
        set.properties.back().editor = "text";
        auto& grid = r.put<wb::PropertyGrid>();
        grid.layout().preferred = wb::Size{500, 400};
        grid.setProperties(std::move(set));
        r.update();
        int want = 0;
        for (const std::string id : {"text", "number", "kind", "lines"}) {
            CAPTURE(id);
            wb::PropertyRow* row = grid.rowFor({id});
            REQUIRE(row);
            wb::Widget* e = row->editor();
            if (auto* te = dynamic_cast<wb::TextEdit*>(e)) te->selectAll();
            e->focus();
            if (auto* f = dynamic_cast<TextField*>(e)) f->selectAll();
            r.update();
            REQUIRE(e->hasFocus());
            r.type("4");
            AtField at(r, *e, false);
            CHECK(sets == want);
            r.other.focus();
            r.update();
            CHECK(at.p->isOpen());
            CHECK(sets == ++want);
            at.p->close();
            r.update();
            CHECK(sets == want);
        }
        CHECK(text == "4");
        CHECK(number == 4);
        CHECK(kind == "4");
        CHECK(lines == "4");
    }
    SUBCASE("ColorPicker") {
        auto& p = r.put<wb::ColorPicker>();
        r.update();
        TextField* const hex = fieldIn(p);
        REQUIRE(hex);
        hex->focus();
        hex->selectAll();
        r.type("#112233");
        const float before = p.color().r;
        AtField at(r, *hex, false);
        CHECK(p.color().r == before);
        r.other.focus();
        r.update();
        CHECK(at.p->isOpen());
        CHECK(p.color().r == doctest::Approx(0x11 / 255.0));
    }
    SUBCASE("an item view's editor") {
        auto model = std::make_shared<wb::StringListModel>(Strings{"one", "two"});
        auto& list = r.put<wb::ListView>();
        list.layout().preferred = wb::Size{300, 160};
        list.setModel(model);
        list.setEditable(true);
        int ended = 0;
        list.editEnded.connect([&](wb::ItemKey, std::size_t, bool) { ++ended; });
        r.update();
        REQUIRE(list.beginEdit(0));
        r.type("typed");
        TextField* const f = fieldIn(list);
        REQUIRE(f);
        AtField at(r, *f, false);
        CHECK(list.editing());
        CHECK(model->at(0) == "one");
        r.other.focus();
        r.update();
        CHECK_FALSE(list.editing());
        CHECK(model->at(0) == "typed");
        CHECK(ended == 1);
        CHECK(r.other.hasFocus());
    }
}

TEST_CASE("text field menu: a suggestion list closes though the grid committed its text first") {
    Rig r;
    std::string kind = "c";
    int sets = 0;
    wb::PropertySet set;
    set.objects = 1;
    wb::PropertyDesc d;
    d.id = "kind";
    d.type = wb::PropertyType::String;
    d.get = [&kind](std::size_t) { return wb::PropertyValue(kind); };
    d.set = [&kind, &sets](std::size_t, const wb::PropertyValue& v) {
        kind = std::get<std::string>(v);
        ++sets;
    };
    d.meta.suggestions = {"c", "d", "dd"};
    set.properties.push_back(std::move(d));
    auto& grid = r.put<wb::PropertyGrid>();
    grid.layout().preferred = wb::Size{500, 400};
    grid.setProperties(std::move(set));
    r.update();
    // Before the field's own: the grid commits what is owed while the focus is still moving.
    bool rebuilds = false;
    const wb::ScopedConnection c = r.win.focusChanged.connect([&](wb::Widget*, wb::Widget*) {
        if (rebuilds) grid.rebuild();
    });
    wb::PropertyRow* const row = grid.rowFor({"kind"});
    REQUIRE(row);
    auto* const combo = dynamic_cast<wb::ComboBox*>(row->editor());
    REQUIRE(combo);
    combo->focus();
    combo->selectAll();
    r.type("d");
    REQUIRE(combo->isOpen());
    AtField at(r, *combo, false);
    REQUIRE(combo->isOpen());
    CHECK(sets == 0);
    rebuilds = true;
    r.other.focus();
    r.update();
    CHECK(kind == "d");
    CHECK(sets == 1);
    CHECK_FALSE(combo->isOpen());
}

TEST_CASE("text field menu: a field that is never right-clicked makes no menu") {
    Rig r;
    auto& f = r.put<TextField>("hello");
    f.focus();
    r.type("x");
    r.click(r.at(f, 1));
    r.ptr(PointerAction::Down, r.at(f, 1), 0, PointerType::Touch);
    r.ptr(PointerAction::Up, r.at(f, 1), 0, PointerType::Touch);
    CHECK(r.menus() == 0);
}

TEST_CASE("text field menu: the edit menu is no blur") {
    Rig r;
    auto& f = r.put<TextField>();
    Strings committed;
    f.onCommit([&](const std::string& s) { committed.push_back(s); });
    f.focus();
    r.type("ab");
    r.platform.clipboard = "c";
    r.rightClick(f, 2);
    REQUIRE(r.menu());
    CHECK_FALSE(f.hasFocus());
    CHECK(committed.empty());
    SUBCASE("Paste goes on with the edit") {
        r.choose("Paste");
        CHECK(f.hasFocus());
        CHECK(committed.empty());
        r.other.focus();
        r.update();
        CHECK(committed == Strings{"abc"});
    }
    SUBCASE("the focus goes elsewhere from it") {
        r.other.focus();
        r.update();
        r.key(Key::Escape);
        CHECK(r.menu() == nullptr);
        CHECK(committed == Strings{"ab"});
    }
    SUBCASE("the field is removed") {
        f.remove();
        r.update();
        CHECK(committed.empty());
    }
}

TEST_CASE("text field menu: an app's popup at the field is no blur, and leaving it commits") {
    Rig r;
    auto& f = r.put<TextField>();
    Strings committed;
    f.onCommit([&](const std::string& s) { committed.push_back(s); });
    f.focus();
    r.type("ab");
    AtField at(r, f, false);
    CHECK_FALSE(f.hasFocus());
    CHECK(committed.empty());
    r.other.focus();
    r.update();
    CHECK(committed == Strings{"ab"});
}
