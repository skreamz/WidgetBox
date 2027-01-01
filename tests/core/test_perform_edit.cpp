// Window::performEdit and canPerformEdit: an app's Edit menu acting on the text with the caret.
#include <doctest/doctest.h>

#include <functional>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

namespace {

using wb::EditAction;
using wb::Key;
using wb::Menu;
using wb::PointerAction;
using wb::TextEdit;
using wb::TextField;
using wb::Vec2;

constexpr EditAction kActions[] = {EditAction::Undo, EditAction::Redo,  EditAction::Cut,
                                   EditAction::Copy, EditAction::Paste, EditAction::SelectAll};
constexpr wb::Modifiers kCtrl{.ctrl = true};
constexpr wb::Modifiers kAlt{.alt = true};

struct Clipboard : wb::test::FakePlatform {
    int sets = 0, reads = 0, asks = 0;
    WB_TEST_NOINLINE void setClipboardText(std::string_view t) override {
        ++sets;
        wb::test::FakePlatform::setClipboardText(t);
    }
    WB_TEST_NOINLINE std::string clipboardText() override {
        ++reads;
        return wb::test::FakePlatform::clipboardText();
    }
    WB_TEST_NOINLINE bool hasClipboardText() override {
        ++asks;
        return !wb::test::FakePlatform::clipboardText().empty();
    }
};

// What an app writes: a command per action with an updater, in a menu bar's Edit menu.
struct Rig {
    Clipboard platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{800, 600}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::MenuBar& bar = col.add<wb::MenuBar>();
    Menu& file = bar.addMenu("&File");
    Menu& edit = bar.addMenu("&Edit");
    std::vector<wb::Command*> commands;
    std::vector<bool> results;  // what performEdit returned

    Rig() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        file.addAction("New", [] {});
        command("undo", "&Undo", EditAction::Undo, {.key = Key::Z, .primary = true});
        command("redo", "&Redo", EditAction::Redo, {.key = Key::Y, .primary = true});
        command("cut", "Cu&t", EditAction::Cut, {.key = Key::X, .primary = true});
        command("copy", "&Copy", EditAction::Copy, {.key = Key::C, .primary = true});
        command("paste", "&Paste", EditAction::Paste, {.key = Key::V, .primary = true});
        command("all", "Select &All", EditAction::SelectAll, {.key = Key::A, .primary = true});
        for (wb::Command* c : commands) edit.addCommand(*c);
        update();
    }
    ~Rig() { ctx.setPlatform(nullptr); }

    void command(const char* id, const char* label, EditAction a, wb::Shortcut key) {
        wb::Command& c = ctx.commands().add(id, label, key);
        c.setUpdater([this, a](wb::Command& x) { x.setEnabled(win.canPerformEdit(a)); });
        c.onTriggered([this, a] { results.push_back(win.performEdit(a)); });
        commands.push_back(&c);
    }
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
    void click(const wb::Widget& w, int button = 0) {
        const Vec2 p = w.mapToWindow(w.bounds().center());
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, wb::PointerType::Mouse, p, button, 0});
        update();
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, wb::PointerType::Mouse, p, button, 0});
        update();
        ctx.update(1);  // past the double-click interval
    }
    wb::MenuBarItem& title(const std::string& text) {
        for (const auto& c : bar.children())
            if (auto* t = dynamic_cast<wb::MenuBarItem*>(c.get()); t && t->text() == text) return *t;
        throw std::runtime_error("no title");
    }
    static std::vector<wb::MenuItem*> items(const Menu& m) {
        std::vector<wb::MenuItem*> out;
        std::function<void(const wb::Widget&)> walk = [&](const wb::Widget& w) {
            for (const auto& c : w.children()) {
                if (auto* it = dynamic_cast<wb::MenuItem*>(c.get())) out.push_back(it);
                walk(*c);
            }
        };
        walk(m);
        return out;
    }
    static wb::MenuItem& item(const Menu& m, const std::string& text) {
        for (wb::MenuItem* it : items(m))
            if (it->text() == text) return *it;
        throw std::runtime_error("no item " + text);
    }
    // The texts of the Edit menu's enabled items.
    std::string enabled() const {
        std::string out;
        for (const wb::MenuItem* it : items(edit))
            if (it->enabled()) out += (out.empty() ? "" : ",") + it->text();
        return out;
    }
    // The same from canPerformEdit.
    std::string can(const wb::Window* w = nullptr) const {
        static const char* const names[] = {"Undo", "Redo", "Cut", "Copy", "Paste", "Select All"};
        std::string out;
        for (std::size_t i = 0; i < std::size(kActions); ++i)
            if ((w ? w : &win)->canPerformEdit(kActions[i])) out += (out.empty() ? "" : ",") + std::string(names[i]);
        return out;
    }
    // Opens the Edit menu with the mouse and clicks an item.
    void choose(const std::string& text) {
        click(title("Edit"));
        REQUIRE(edit.isOpen());
        wb::MenuItem& it = item(edit, text);
        REQUIRE(it.enabled());
        click(it);
        REQUIRE(!edit.isOpen());
    }
    // A focused field holding `text`, with [from, to) selected.
    TextField& field(const std::string& text, std::size_t from, std::size_t to) {
        TextField& f = put<TextField>(text);
        f.focus();
        f.setSelection(from, to);
        update();
        return f;
    }
};

// A custom widget that does the actions in `can`.
class Doer : public wb::Column {
public:
    std::vector<EditAction> can, done;
    std::function<void()> hook;
    bool text = false, takesFocus = false;
    wb::Role kind = wb::Role::Generic;
    WB_TEST_NOINLINE bool acceptsTextInput() const override { return text; }
    WB_TEST_NOINLINE bool focusable() const override { return takesFocus; }
    WB_TEST_NOINLINE wb::Role role() const override { return kind; }

protected:
    WB_TEST_NOINLINE bool canPerformEditAction(EditAction a) const override {
        for (EditAction x : can)
            if (x == a) return true;
        return false;
    }
    WB_TEST_NOINLINE bool performEditAction(EditAction a) override {
        done.push_back(a);
        if (hook) hook();
        return true;
    }
};

}  // namespace

// --- The text widgets ---------------------------------------------------------------------------

TEST_CASE("perform edit: a menu bar's commands act on the field with the caret") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    CHECK(r.can() == "Cut,Copy,Select All");
    r.choose("Copy");
    CHECK(r.platform.clipboard == "ell");
    CHECK(f.hasFocus());
    r.choose("Cut");
    CHECK(f.text() == "ho");
    CHECK(r.can() == "Undo,Paste,Select All");
    r.choose("Paste");
    CHECK(f.text() == "hello");
    r.choose("Undo");
    CHECK(f.text() == "ho");
    CHECK(r.can() == "Undo,Redo,Paste,Select All");
    r.choose("Redo");
    CHECK(f.text() == "hello");
    r.choose("Select All");
    CHECK(f.selectedText() == "hello");
    CHECK(r.results == std::vector<bool>(6, true));
}

TEST_CASE("perform edit: a TextEdit gets what its own menu has") {
    Rig r;
    TextEdit& e = r.put<TextEdit>("one\ntwo");
    e.layout().preferred = wb::Size{300, 100};
    e.focus();
    e.setSelection({{0, 0}, {0, 3}});
    int edited = 0;
    e.edited.connect([&] { ++edited; });
    CHECK(r.can() == "Cut,Copy,Select All");
    r.choose("Cut");
    CHECK(e.text() == "\ntwo");
    CHECK(r.platform.clipboard == "one");
    CHECK(edited == 1);
    r.choose("Undo");
    CHECK(e.text() == "one\ntwo");
    r.choose("Redo");
    CHECK(e.text() == "\ntwo");
    r.choose("Paste");
    CHECK(e.text() == "one\ntwo");
    r.choose("Select All");
    r.choose("Copy");
    CHECK(r.platform.clipboard == "one\ntwo");
    CHECK(edited == 4);
    CHECK(r.results == std::vector<bool>(6, true));
    e.setReadOnly(true);
    CHECK(r.can() == "Copy,Select All");
    e.setText("");
    CHECK(r.can() == "");
}

TEST_CASE("perform edit: a ComboBox with its list open") {
    Rig r;
    wb::ComboBox& c = r.put<wb::ComboBox>();
    c.setItems({"apple", "apricot"});
    c.focus();
    r.type("ap");
    REQUIRE(c.isOpen());
    c.setSelection(0, 1);
    CHECK(r.can() == "Undo,Cut,Copy,Select All");
    CHECK(r.win.performEdit(EditAction::Copy));
    CHECK(r.platform.clipboard == "a");
    c.setSelection(1, 2);
    r.key(Key::E, kAlt);
    REQUIRE(r.edit.isOpen());
    CHECK(r.can() == "Undo,Cut,Copy,Paste,Select All");
    r.key(Key::C);
    CHECK(r.platform.clipboard == "p");
    CHECK(c.hasFocus());
}

TEST_CASE("perform edit: a NumberField and a DateField's text") {
    Rig r;
    wb::NumberField& n = r.put<wb::NumberField>();
    n.focus();
    r.key(Key::A, kCtrl);
    r.type("12");
    CHECK(n.value() == 0);
    n.setSelection(0, 1);
    r.choose("Copy");
    CHECK(r.platform.clipboard == "1");
    CHECK(n.text() == "12");
    r.key(Key::A, kCtrl);
    r.type("1+1");
    n.setSelection(0, 2);
    CHECK(r.can() == "Undo,Cut,Copy,Paste,Select All");
    // The menu takes the focus, so the entry is committed: the actions are then for the new text.
    r.click(r.title("Edit"));
    CHECK(n.text() == "2");
    CHECK(r.can() == "Paste,Select All");
    r.click(Rig::item(r.edit, "Select All"));
    CHECK(n.selectedText() == "2");
    CHECK(r.win.performEdit(EditAction::Cut));
    CHECK(n.text() == "");
    wb::DateField& d = r.put<wb::DateField>();
    d.textField().focus();
    r.type("3");
    CHECK(r.can() == "Undo,Paste,Select All");
}

TEST_CASE("perform edit: the find bar's field keeps the document out of it") {
    Rig r;
    TextEdit& e = r.put<TextEdit>("one\ntwo");
    e.layout().preferred = wb::Size{300, 200};
    e.focus();
    r.type("x");
    REQUIRE(e.text() == "xone\ntwo");
    r.key(Key::F, kCtrl);
    auto* find = dynamic_cast<TextField*>(r.win.focusedWidget());
    REQUIRE(find);
    CHECK(find->parent() != nullptr);
    // Nothing to undo in the field: the document's own undo isn't offered.
    CHECK_FALSE(r.win.canPerformEdit(EditAction::Undo));
    CHECK_FALSE(r.win.performEdit(EditAction::Undo));
    CHECK(e.text() == "xone\ntwo");
    r.type("two");
    r.choose("Undo");
    CHECK(find->text() == "");
    CHECK(e.text() == "xone\ntwo");
    r.type("two");
    r.choose("Select All");
    r.choose("Copy");
    CHECK(r.platform.clipboard == "two");
}

TEST_CASE("perform edit: the answers are those of the field's own menu") {
    Rig r;
    const auto own = [&](const TextField& f) {
        r.click(f, 2);
        std::string out;
        for (const auto& c : r.win.overlay().children())
            if (auto* m = dynamic_cast<Menu*>(c.get()); m && m->isOpen())
                for (const wb::MenuItem* it : Rig::items(*m))
                    if (it->enabled()) out += (out.empty() ? "" : ",") + it->text();
        r.key(Key::Escape);
        return out;
    };
    TextField& f = r.field("hello", 0, 5);
    CHECK(r.can() == own(f));
    r.key(Key::A, kCtrl);
    r.type("x");
    CHECK(r.can() == own(f));
    r.platform.clipboard = "c";
    CHECK(r.can() == own(f));
    SUBCASE("read-only") {
        f.setReadOnly(true);
        r.key(Key::A, kCtrl);
        CHECK(r.can() == "Copy,Select All");
        CHECK(r.can() == own(f));
    }
    SUBCASE("password") {
        f.setPassword(true);
        r.key(Key::A, kCtrl);
        CHECK(r.can() == "Undo,Paste,Select All");
        CHECK(r.can() == own(f));
        CHECK_FALSE(r.win.performEdit(EditAction::Copy));
        CHECK_FALSE(r.win.performEdit(EditAction::Cut));
        CHECK(r.platform.clipboard == "c");
    }
}

TEST_CASE("perform edit: false when nothing was done") {
    Rig r;
    TextField& f = r.field("12", 2, 2);
    r.platform.clipboard = "abc";
    f.setInputFilter([](char32_t c) { return c >= '0' && c <= '9'; });
    CHECK(r.win.canPerformEdit(EditAction::Paste));  // the clipboard isn't read for the answer
    CHECK(r.platform.reads == 0);
    CHECK_FALSE(r.win.performEdit(EditAction::Paste));
    CHECK(f.text() == "12");
    r.platform.clipboard = "3";
    CHECK(r.win.performEdit(EditAction::Paste));
    CHECK(f.text() == "123");
    // The same text over itself moves the caret.
    f.setSelection(2, 3);
    CHECK(r.win.performEdit(EditAction::Paste));
    CHECK(f.selectedText() == "");
}

TEST_CASE("perform edit: false when a TextEdit refuses the paste") {
    Rig r;
    TextEdit& e = r.put<TextEdit>("12");
    e.setInputFilter([](char32_t c) { return c >= '0' && c <= '9'; });
    e.focus();
    r.platform.clipboard = "abc";
    CHECK(r.win.canPerformEdit(EditAction::Paste));
    CHECK_FALSE(r.win.performEdit(EditAction::Paste));
    CHECK(e.text() == "12");
}

TEST_CASE("perform edit: the items of a field's own menu, from the keyboard, take the selection alone") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    r.key(Key::Menu);
    REQUIRE(!f.hasFocus());
    r.key(Key::Enter);  // the first enabled item: Cut
    CHECK(f.text() == "ho");
    CHECK(r.platform.clipboard == "ell");
}

TEST_CASE("perform edit: nothing while an input method composes in a field") {
    Rig r;
    TextField& f = r.field("hello", 0, 5);
    r.ctx.queueEvent(r.win.id(), wb::TextEditingEvent{"ka", -1, -1});
    r.update();
    CHECK(r.can() == "");
    for (EditAction a : kActions) CHECK_FALSE(r.win.performEdit(a));
    CHECK(f.text() == "hello");
}

// --- Where the focus goes back to ---------------------------------------------------------------

TEST_CASE("perform edit: the same answer before, while and after the menu is open") {
    Rig r;
    r.field("hello", 1, 4);
    const std::string want = "Cut,Copy,Select All";
    SUBCASE("mouse") { r.click(r.title("Edit")); }
    SUBCASE("Alt and the mnemonic") { r.key(Key::E, kAlt); }
    SUBCASE("F10") {
        r.key(Key::F10);
        REQUIRE(dynamic_cast<wb::MenuBarItem*>(r.win.focusedWidget()));
        CHECK(r.can() == want);
        r.key(Key::Right);
        CHECK(r.can() == want);
        r.key(Key::Down);
    }
    SUBCASE("from the File menu") {
        r.click(r.title("File"));
        CHECK(r.can() == want);
        r.key(Key::Right);
    }
    REQUIRE(r.edit.isOpen());
    CHECK(r.can() == want);
    CHECK(r.enabled() == want);
    r.key(Key::Escape);
    CHECK(r.can() == want);
}

TEST_CASE("perform edit: a menu used from the keyboard keeps the selection") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    bool letter = false;
    SUBCASE("Alt, then the arrows and Enter") { r.key(Key::E, kAlt); }
    SUBCASE("F10") {
        r.key(Key::F10);
        r.key(Key::Right);
        r.key(Key::Down);
    }
    SUBCASE("Alt, then the letter") {
        r.key(Key::E, kAlt);
        letter = true;
    }
    REQUIRE(r.edit.isOpen());
    if (letter) {
        r.key(Key::T);
    } else {
        CHECK(Rig::item(r.edit, "Cut").hasFocus());
        r.key(Key::Enter);
    }
    CHECK(f.text() == "ho");
    CHECK(r.platform.clipboard == "ell");
    CHECK(f.caret() == 1);
}

TEST_CASE("perform edit: leaving a menu or the menu bar keeps the selection") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    SUBCASE("the bar") {
        r.key(Key::F10);
        r.key(Key::Right);
    }
    SUBCASE("the menu") {
        r.key(Key::E, kAlt);
        r.key(Key::Down);
    }
    SUBCASE("the field's own menu") {
        r.key(Key::Menu);
        r.key(Key::Down);
    }
    REQUIRE(!f.hasFocus());
    REQUIRE(r.win.focusVisible());
    r.key(Key::Escape);
    REQUIRE(f.hasFocus());
    CHECK(f.selectedText() == "ell");
}

TEST_CASE("perform edit: Tab out of a menu still selects all in the next field") {
    Rig r;
    r.field("hello", 1, 4);
    TextField& next = r.put<TextField>("next");
    r.key(Key::E, kAlt);
    r.key(Key::Tab);
    REQUIRE(next.hasFocus());
    CHECK(next.selectedText() == "next");
}

TEST_CASE("perform edit: a submenu and a context menu") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    wb::Label& label = r.put<wb::Label>("elsewhere");
    Menu& root = r.win.overlay().add<Menu>();
    Menu& sub = root.addSubmenu("Edit");
    for (wb::Command* c : r.commands) sub.addCommand(*c);
    label.setContextMenu(&root);
    r.click(label, 2);
    REQUIRE(root.isOpen());
    CHECK(r.can() == "Cut,Copy,Select All");
    r.click(Rig::item(root, "Edit"));
    REQUIRE(sub.isOpen());
    CHECK(r.can() == "Cut,Copy,Select All");
    CHECK(Rig::item(sub, "Cut").enabled());
    CHECK_FALSE(Rig::item(sub, "Undo").enabled());
    r.click(Rig::item(sub, "Cut"));
    CHECK(f.text() == "ho");
}

TEST_CASE("perform edit: done while the menu is still open") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    r.click(r.title("Edit"));
    REQUIRE(r.edit.isOpen());
    CHECK(r.win.performEdit(EditAction::Cut));
    CHECK(f.text() == "ho");
    CHECK(r.edit.isOpen());
}

TEST_CASE("perform edit: a field in an app's popup comes before the one behind it") {
    Rig r;
    TextField& behind = r.field("hello", 1, 4);
    wb::Popup& palette = r.win.overlay().add<wb::Popup>();
    TextField& query = palette.add<TextField>("find me");
    wb::Button& button = palette.add<wb::Button>("Go");
    palette.open(behind);
    r.update();
    query.focus();
    query.setSelection(0, 4);
    REQUIRE(r.win.performEdit(EditAction::Copy));
    CHECK(r.platform.clipboard == "find");
    // Nothing to undo in it, something to undo behind it.
    CHECK_FALSE(r.win.canPerformEdit(EditAction::Undo));
    // A menu over the popup goes back to the popup's field.
    r.key(Key::Menu);
    REQUIRE(!query.hasFocus());
    CHECK(r.can() == "Cut,Copy,Paste,Select All");
    CHECK(r.win.performEdit(EditAction::Cut));
    CHECK(query.text() == " me");
    CHECK(behind.text() == "hello");
    r.key(Key::Escape);
    // A button of the popup is no text: the focus returns to the field behind.
    button.focus();
    REQUIRE(button.hasFocus());
    REQUIRE(r.win.performEdit(EditAction::Copy));
    CHECK(r.platform.clipboard == "ell");
}

TEST_CASE("perform edit: popups that return the focus to each other") {
    Rig r;
    struct Ring : wb::Popup {
        wb::Widget* to = nullptr;
        WB_TEST_NOINLINE wb::Widget* focusReturnTarget() const override { return to; }
    };
    TextField& f = r.field("hello", 1, 4);
    Ring& a = r.win.overlay().add<Ring>();
    Ring& b = r.win.overlay().add<Ring>();
    wb::Button& inA = a.add<wb::Button>("a");
    wb::Button& inB = b.add<wb::Button>("b");
    a.to = &inB;
    b.to = &inA;
    a.open(f);
    b.open(f);
    r.update();
    inA.focus();
    REQUIRE(inA.hasFocus());
    CHECK(r.can() == "");  // and it ends
}

TEST_CASE("perform edit: nothing focused") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    r.win.clearFocus();
    CHECK(r.can() == "");
    for (EditAction a : kActions) CHECK_FALSE(r.win.performEdit(a));
    r.click(r.title("Edit"));
    CHECK(r.enabled() == "");
    r.key(Key::Escape);
    r.key(Key::F10);
    CHECK(r.can() == "");
    r.key(Key::Escape);
    wb::Button& b = r.put<wb::Button>("plain");
    b.focus();
    CHECK(r.can() == "");
    CHECK(f.text() == "hello");
}

TEST_CASE("perform edit: a target that can't take the focus back") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    r.click(r.title("Edit"));
    REQUIRE(r.edit.isOpen());
    SUBCASE("disabled") { f.setEnabled(false); }
    SUBCASE("hidden") { f.setVisible(false, wb::Transition::Immediate); }
    SUBCASE("removed") { f.remove(wb::Transition::Immediate); }
    CHECK(r.can() == "");
    for (EditAction a : kActions) CHECK_FALSE(r.win.performEdit(a));
    CHECK(r.platform.sets == 0);
}

// --- Modals and windows -------------------------------------------------------------------------

TEST_CASE("perform edit: a modal above the field, and a field inside it") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    wb::Dialog& d = r.win.overlay().add<wb::Dialog>("Title");
    TextField& in = d.add<TextField>("inside");
    d.open();
    r.update();
    REQUIRE(r.win.modal() == &d);
    in.focus();
    in.setSelection(0, 2);
    CHECK(r.can() == "Cut,Copy,Select All");
    r.key(Key::Menu);  // its own menu over the dialog
    REQUIRE(!in.hasFocus());
    CHECK(r.win.performEdit(EditAction::Copy));
    CHECK(r.platform.clipboard == "in");
    r.key(Key::Escape);
    r.win.clearFocus();
    CHECK(r.can() == "");
    CHECK_FALSE(r.win.performEdit(EditAction::Cut));
    CHECK(f.text() == "hello");
    // A popup of the dialog that would return the focus to the field below it.
    struct Back : wb::Popup {
        wb::Widget* to = nullptr;
        WB_TEST_NOINLINE wb::Widget* focusReturnTarget() const override { return to; }
    };
    Back& back = r.win.overlay().add<Back>();
    wb::Button& inBack = back.add<wb::Button>("back");
    back.to = &f;
    back.open(in);
    r.update();
    inBack.focus();
    REQUIRE(inBack.hasFocus());
    CHECK(r.can() == "");
}

TEST_CASE("perform edit: the search stops at a modal inside a widget that could do it") {
    Rig r;
    Doer& outer = r.put<Doer>();
    outer.can = {EditAction::Undo};
    wb::Column& sheet = outer.add<wb::Column>();
    wb::Button& b = sheet.add<wb::Button>("b");
    r.update();
    b.focus();
    CHECK(r.win.canPerformEdit(EditAction::Undo));
    r.win.pushModal(sheet);
    b.focus();
    REQUIRE(b.hasFocus());
    CHECK_FALSE(r.win.canPerformEdit(EditAction::Undo));
    CHECK_FALSE(r.win.performEdit(EditAction::Undo));
}

TEST_CASE("perform edit: each window has its own target") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    wb::Window& other = r.ctx.createWindow({.size{300, 200}});
    TextField& g = other.root().add<TextField>("other");
    r.update();
    CHECK(r.can(&other) == "");
    g.focus();
    g.setSelection(0, 2);
    CHECK(r.can(&other) == "Cut,Copy,Select All");
    CHECK(other.performEdit(EditAction::Cut));
    CHECK(g.text() == "her");
    CHECK(f.text() == "hello");
    CHECK(r.win.performEdit(EditAction::Cut));
    CHECK(f.text() == "ho");
}

// --- Keys and buttons ---------------------------------------------------------------------------

TEST_CASE("perform edit: a key does the action once, in the field or through the command") {
    Rig r;
    TextField& f = r.field("hello", 1, 4);
    int changes = 0;
    f.changed.connect([&](const std::string&) { ++changes; });
    r.key(Key::C, kCtrl);
    CHECK(r.platform.sets == 1);
    r.key(Key::X, kCtrl);
    CHECK(f.text() == "ho");
    CHECK(changes == 1);
    r.key(Key::V, kCtrl);
    CHECK(f.text() == "hello");
    CHECK(changes == 2);
    r.key(Key::Z, kCtrl);
    CHECK(f.text() == "ho");
    CHECK(changes == 3);
    CHECK(r.results.empty());  // the field's own keys: no command ran
    r.key(Key::Y, kCtrl);      // not a key of a TextField: the command's
    CHECK(f.text() == "hello");
    CHECK(changes == 4);
    CHECK(r.results == std::vector<bool>{true});
    r.key(Key::Y, kCtrl);  // nothing to redo: the updater disabled it
    CHECK(r.results.size() == 1);
    f.setReadOnly(true);
    f.setSelection(0, 5);
    r.key(Key::X, kCtrl);  // a read-only field passes it on, and the command is disabled
    CHECK(f.text() == "hello");
    CHECK(r.results.size() == 1);
}

TEST_CASE("perform edit: a key in a TextEdit does the action once") {
    Rig r;
    TextEdit& e = r.put<TextEdit>("one");
    e.focus();
    int edited = 0;
    e.edited.connect([&] { ++edited; });
    r.key(Key::A, kCtrl);
    r.key(Key::X, kCtrl);
    r.key(Key::Z, kCtrl);
    r.key(Key::Y, kCtrl);
    CHECK(edited == 3);
    CHECK(r.results.empty());
}

TEST_CASE("perform edit: a toolbar's button takes the focus unless it is not focusable") {
    Rig r;
    wb::Toolbar& bar = r.put<wb::Toolbar>();
    wb::ToolButton& cut = bar.addCommand(*r.ctx.commands().find("cut"));
    TextField& f = r.field("hello", 1, 4);
    r.update();
    bool acts = false;
    SUBCASE("as it is") {}
    SUBCASE("not focusable") {
        cut.setFocusable(false);
        acts = true;
    }
    r.click(cut);
    CHECK(f.text() == (acts ? "ho" : "hello"));
    CHECK(f.hasFocus() == acts);
}

// --- Ancestors and custom widgets ---------------------------------------------------------------

TEST_CASE("perform edit: the nearest widget that can do the action takes it") {
    Rig r;
    Doer& outer = r.put<Doer>();
    Doer& inner = outer.add<Doer>();
    wb::Button& b = inner.add<wb::Button>("b");
    outer.can = {EditAction::Undo, EditAction::Copy};
    inner.can = {EditAction::Copy};
    r.update();
    b.focus();
    CHECK(r.can() == "Undo,Copy");
    CHECK(r.win.performEdit(EditAction::Copy));
    CHECK(inner.done == std::vector{EditAction::Copy});
    CHECK(outer.done.empty());
    CHECK(r.win.performEdit(EditAction::Undo));
    CHECK(outer.done == std::vector{EditAction::Undo});
    CHECK_FALSE(r.win.performEdit(EditAction::Paste));
}

TEST_CASE("perform edit: a text widget keeps what it can't do now from its ancestors") {
    Rig r;
    Doer& outer = r.put<Doer>();
    outer.can.assign(std::begin(kActions), std::end(kActions));
    SUBCASE("a field with nothing to undo") { outer.add<TextField>().focus(); }
    SUBCASE("a read-only field") { outer.add<TextField>().setReadOnly(true).focus(); }
    SUBCASE("a read-only ComboBox") {
        auto& c = outer.add<wb::ComboBox>();
        c.setReadOnly(true);
        c.focus();
    }
    SUBCASE("an empty TextEdit") { outer.add<TextEdit>().focus(); }
    SUBCASE("a custom text widget") {
        Doer& d = outer.add<Doer>();
        d.text = d.takesFocus = true;
        d.focus();
    }
    SUBCASE("a custom read-only one, by its role") {
        Doer& d = outer.add<Doer>();
        d.takesFocus = true;
        d.kind = wb::Role::TextEdit;
        d.focus();
    }
    r.update();
    REQUIRE(r.win.focusedWidget());
    CHECK(r.can() == "");
    for (EditAction a : kActions) CHECK_FALSE(r.win.performEdit(a));
    CHECK(outer.done.empty());
}

TEST_CASE("perform edit: a custom text widget works from the Edit menu") {
    Rig r;
    Doer& d = r.put<Doer>();
    d.text = d.takesFocus = true;
    d.can = {EditAction::Paste};
    d.focus();
    r.choose("Paste");
    CHECK(d.done == std::vector{EditAction::Paste});
    CHECK(r.results == std::vector<bool>{true});
}

TEST_CASE("perform edit: a list selects all, and an edit in it is the field's") {
    Rig r;
    const auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b", "c"});
    wb::ListView& list = r.put<wb::ListView>();
    list.layout().preferred = wb::Size{300, 120};
    list.setModel(model);
    r.update();
    list.focus();
    CHECK(r.can() == "");  // Single
    list.setSelectionMode(wb::SelectionMode::Multi);
    CHECK(r.can() == "Select All");
    int changed = 0;
    list.selectionChanged.connect([&] { ++changed; });
    r.choose("Select All");
    CHECK(list.selection().count() == 3);
    CHECK(changed == 1);
    r.key(Key::A, kCtrl);
    CHECK(r.results.size() == 1);  // the list's own key
    model->setRows({});
    r.update();
    CHECK(r.can() == "");
}

TEST_CASE("perform edit: renaming a row from the list's own editor") {
    Rig r;
    struct Model : wb::StringListModel {
        using wb::StringListModel::StringListModel;
        WB_TEST_NOINLINE bool canEdit(std::size_t, std::size_t) const override { return true; }
    };
    const auto model = std::make_shared<Model>(std::vector<std::string>{"alpha", "beta"});
    wb::ListView& list = r.put<wb::ListView>();
    list.layout().preferred = wb::Size{300, 120};
    list.setSelectionMode(wb::SelectionMode::Multi).setEditable(true);
    list.setModel(model);
    r.update();
    REQUIRE(list.beginEdit(0));
    r.update();
    auto* f = dynamic_cast<TextField*>(r.win.focusedWidget());
    REQUIRE(f);
    f->setSelection(0, 2);
    CHECK(r.win.performEdit(EditAction::Cut));
    CHECK(f->text() == "pha");
    f->setText("");
    // Nothing to select in the editor: the list's rows stay as they are.
    CHECK_FALSE(r.win.performEdit(EditAction::SelectAll));
    CHECK(list.selection().count() <= 1);
    CHECK(list.editing());
}

// --- Cost and lifetime --------------------------------------------------------------------------

TEST_CASE("perform edit: only Paste asks for the clipboard, and nothing reads it") {
    Rig r;
    r.field("hello", 1, 4);
    r.platform.asks = r.platform.reads = 0;
    for (EditAction a : kActions)
        if (a != EditAction::Paste) CHECK(r.win.canPerformEdit(a) == (a != EditAction::Undo && a != EditAction::Redo));
    CHECK(r.platform.asks == 0);
    (void)r.win.canPerformEdit(EditAction::Paste);
    CHECK(r.platform.asks == 1);
    CHECK(r.platform.reads == 0);
}

TEST_CASE("perform edit: a handler may remove the widget or destroy the window") {
    Rig r;
    SUBCASE("the field") {
        TextField& f = r.field("hello", 1, 4);
        bool gone = false;
        f.destroyed.connect([&] { gone = true; });
        f.changed.connect([&](const std::string&) { f.remove(wb::Transition::Immediate); });
        CHECK(r.win.performEdit(EditAction::Cut));
        CHECK(gone);
    }
    SUBCASE("a TextEdit") {
        TextEdit& e = r.put<TextEdit>("one");
        e.focus();
        bool gone = false;
        e.destroyed.connect([&] { gone = true; });
        e.edited.connect([&] { e.remove(wb::Transition::Immediate); });
        CHECK(r.win.performEdit(EditAction::Cut));
        CHECK(gone);
    }
    SUBCASE("the window") {
        wb::Window& other = r.ctx.createWindow({.size{300, 200}});
        Doer& d = other.root().add<Doer>();
        d.takesFocus = true;
        d.can = {EditAction::Copy};
        d.hook = [&] { r.ctx.destroyWindow(other); };
        r.update();
        d.focus();
        CHECK(other.performEdit(EditAction::Copy));
        CHECK(r.ctx.windows().size() == 1);
    }
}
