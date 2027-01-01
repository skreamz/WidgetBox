// Window::performEdit and canPerformEdit: an app's Edit menu acting on the text with the caret.
#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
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
    void click(const wb::Widget& w, int button = 0) { clickAt(w, w.bounds().center(), button); }
    void clickAt(const wb::Widget& w, Vec2 at, int button = 0) {
        const Vec2 p = w.mapToWindow(at);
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
    CHECK(r.enabled() == "Paste,Select All");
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
    // A right click on the text's start: inside a selection it keeps it.
    const auto own = [&](const TextField& f) {
        r.clickAt(f, {f.bounds().x + 12, f.bounds().center().y}, 2);
        std::string out;
        for (const auto& c : r.win.overlay().children())
            if (auto* m = dynamic_cast<Menu*>(c.get()); m && m->isOpen())
                for (const wb::MenuItem* it : Rig::items(*m))
                    if (it->enabled()) out += (out.empty() ? "" : ",") + it->text();
        r.key(Key::Escape);
        return out;
    };
    const auto same = [&](const TextField& f) {
        const std::string edit = r.can();  // first: a compiler may take a comparison's sides in any order
        CHECK(own(f) == edit);
        CHECK(r.can() == edit);  // the click changed nothing that counts
    };
    TextField& f = r.field("hello", 0, 5);
    same(f);
    r.key(Key::A, kCtrl);
    r.type("x");
    same(f);
    r.platform.clipboard = "c";
    same(f);
    SUBCASE("read-only") {
        f.setReadOnly(true);
        r.key(Key::A, kCtrl);
        CHECK(r.can() == "Copy,Select All");
        same(f);
    }
    SUBCASE("password") {
        f.setPassword(true);
        r.key(Key::A, kCtrl);
        CHECK(r.can() == "Undo,Paste,Select All");
        same(f);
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
    SUBCASE("moved to another window") {
        wb::Window& other = r.ctx.createWindow({.size{300, 200}});
        f.moveTo(other.root());
        CHECK(r.can(&other) == "");
    }
    SUBCASE("disabled") { f.setEnabled(false); }
    SUBCASE("hidden") { f.setVisible(false, wb::Transition::Immediate); }
    SUBCASE("removed") { f.remove(wb::Transition::Immediate); }
    CHECK(r.can() == "");
    for (EditAction a : kActions) CHECK_FALSE(r.win.performEdit(a));
    CHECK(r.platform.sets == 0);
}

// --- What opening a menu changes ----------------------------------------------------------------

namespace {

// A widget with an entry that its lost focus commits `rounds` layouts later, as a view does that must
// first catch up with its model. With the entry open it can undo; committed, it can copy.
class Late : public wb::Column {
public:
    int rounds = 1;
    bool open = true;
    bool slow = false;  // still not committed when the menu asks for the first time
    WB_TEST_NOINLINE bool focusable() const override { return true; }

protected:
    WB_TEST_NOINLINE void focusChanged(bool gained) override {
        if (!gained) requestAfterLayout();
    }
    WB_TEST_NOINLINE void afterLayout() override {
        if (--rounds > 0) requestAfterLayout();
        else open = false;
    }
    WB_TEST_NOINLINE bool canPerformEditAction(EditAction a) const override {
        return a == (open ? EditAction::Undo : EditAction::Copy);
    }
};

// A menu that can be in the list of what runs after the layout before it opens.
struct EarlyMenu : Menu {
    using Menu::requestAfterLayout;
};

}  // namespace

TEST_CASE("perform edit: an open menu shows what its own opening changed") {
    Rig r;
    r.platform.clipboard = "c";
    wb::Widget* entry = nullptr;
    std::string after = "Paste,Select All";
    const auto number = [&] {
        auto& n = r.put<wb::NumberField>();
        n.focus();
        r.key(Key::A, kCtrl);
        r.type("1+1");
        n.setSelection(0, 2);
        entry = &n;
    };
    bool keyboard = false;
    SUBCASE("a NumberField, by mouse") { number(); }
    SUBCASE("a NumberField, by Alt+E") {
        number();
        keyboard = true;
    }
    SUBCASE("a ComboBox of fixed texts") {
        auto& c = r.put<wb::ComboBox>();
        c.setItems({"apple", "apricot"});
        c.setCustomTextAllowed(false);
        c.setText("apple");
        c.focus();
        r.key(Key::A, kCtrl);
        r.type("zz");
        c.setSelection(0, 1);
        entry = &c;
        keyboard = true;
    }
    SUBCASE("a DateField's text") {
        auto& d = r.put<wb::DateField>();
        d.setFormat("D/M/YYYY");
        d.textField().focus();
        r.type("07/03/2026");  // committed as 7/3/2026
        d.textField().setSelection(0, 1);
        entry = &d;
    }
    REQUIRE(entry);
    const std::string open = r.can();
    REQUIRE(open.starts_with("Undo,Cut,Copy"));
    if (keyboard) r.key(Key::E, kAlt);
    else r.click(r.title("Edit"));
    REQUIRE(r.edit.isOpen());
    CHECK(r.can() == after);
    CHECK(r.enabled() == after);
    // From the keyboard the first item that is enabled has the focus.
    if (keyboard) CHECK(Rig::item(r.edit, "Paste").hasFocus());
    else CHECK(r.edit.hasFocus());
}

TEST_CASE("perform edit: a row's editor that the menu closes takes its items with it") {
    Rig r;
    struct Model : wb::StringListModel {
        using wb::StringListModel::StringListModel;
        WB_TEST_NOINLINE bool canEdit(std::size_t, std::size_t) const override { return true; }
    };
    const auto model = std::make_shared<Model>(std::vector<std::string>{"alpha", "beta"});
    wb::ListView& list = r.put<wb::ListView>();
    list.layout().preferred = wb::Size{300, 120};
    list.setEditable(true);
    list.setModel(model);
    r.update();
    REQUIRE(list.beginEdit(0));
    r.update();
    r.type("x");
    r.key(Key::A, kCtrl);
    REQUIRE(r.can() == "Undo,Cut,Copy,Select All");
    SUBCASE("by mouse") { r.click(r.title("Edit")); }
    SUBCASE("by Alt+E") { r.key(Key::E, kAlt); }
    REQUIRE(r.edit.isOpen());
    CHECK_FALSE(list.editing());
    CHECK(r.can() == "");
    CHECK(r.enabled() == "");
    CHECK(r.edit.hasFocus());  // no item to focus
}

TEST_CASE("perform edit: a menu opened over a composition") {
    Rig r;
    struct Field : TextField {
        using TextField::TextField;
        using TextField::showContextMenuAt;
    };
    r.platform.clipboard = "c";
    Field& f = r.put<Field>("hello");
    f.focus();
    f.setSelection(1, 4);
    r.ctx.queueEvent(r.win.id(), wb::TextEditingEvent{"ka", -1, -1});
    r.update();
    REQUIRE(r.can() == "");
    SUBCASE("the app's") {
        r.click(r.title("Edit"));
        REQUIRE(r.edit.isOpen());
        CHECK(r.can() == "Cut,Copy,Paste,Select All");
        CHECK(r.enabled() == r.can());
        r.click(Rig::item(r.edit, "Cut"));
        CHECK(f.text() == "ho");
    }
    SUBCASE("the field's own, opened by code") {
        REQUIRE(f.showContextMenuAt(f.mapToWindow(f.bounds().center())));
        r.update();
        std::string out;
        for (const auto& c : r.win.overlay().children())
            if (auto* m = dynamic_cast<Menu*>(c.get()); m && m->isOpen())
                for (const wb::MenuItem* it : Rig::items(*m))
                    if (it->enabled()) out += it->text() + ",";
        CHECK(out == "Cut,Copy,Paste,Select All,");
    }
}

TEST_CASE("perform edit: a menu waits for an entry whose commit takes more layouts") {
    Rig r;
    Late& w = r.put<Late>();
    EarlyMenu& m = r.win.overlay().add<EarlyMenu>();
    for (wb::Command* c : r.commands) m.addCommand(*c);
    SUBCASE("one") { w.rounds = 1; }
    SUBCASE("two") { w.rounds = 2; }
    SUBCASE("three") {
        w.rounds = 3;
        w.slow = true;
    }
    bool early = false;
    SUBCASE("one, the menu asking first") { early = true; }
    SUBCASE("two, the menu asking first") {
        w.rounds = 2;
        w.slow = true;
        early = true;
    }
    int asked = 0;
    wb::Command& count = r.ctx.commands().add("count", "Count");
    count.setUpdater([&](wb::Command&) { ++asked; });
    m.addCommand(count);
    if (early) m.onAboutToOpen([&](wb::Widget&, Vec2) { m.requestAfterLayout(); });
    w.focus();
    r.update();
    REQUIRE(r.can() == "Undo");
    m.showBelow(r.bar, true);
    REQUIRE(Rig::item(m, "Undo").hasFocus());
    r.update();
    CHECK_FALSE(w.open);
    CHECK_FALSE(Rig::item(m, "Undo").enabled());
    CHECK(Rig::item(m, "Copy").enabled());
    CHECK(Rig::item(m, "Copy").hasFocus());
    CHECK(asked == (w.slow ? 3 : 2));  // as it opens and after the commit, once more for a slow one
}

TEST_CASE("perform edit: a context menu and a submenu ask again too") {
    Rig r;
    Late& w = r.put<Late>();
    wb::Label& label = r.put<wb::Label>("elsewhere");
    Menu& root = r.win.overlay().add<Menu>();
    Menu& sub = root.addSubmenu("&Edit");
    for (wb::Command* c : r.commands) {
        root.addCommand(*c);
        sub.addCommand(*c);
    }
    label.setContextMenu(&root);
    w.focus();
    r.update();
    SUBCASE("a right-click") {
        r.click(label, 2);
        REQUIRE(root.isOpen());
        CHECK_FALSE(Rig::item(root, "Undo").enabled());
        CHECK(Rig::item(root, "Copy").enabled());
    }
    SUBCASE("a submenu opened before the next layout") {
        root.showBelow(label, true);
        r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::Right, true});
        r.ctx.update(0);
        REQUIRE(sub.isOpen());
        CHECK_FALSE(Rig::item(sub, "Undo").enabled());
        CHECK(Rig::item(sub, "Copy").hasFocus());
        CHECK_FALSE(Rig::item(root, "Undo").enabled());
        CHECK(Rig::item(root, "Edit").enabled());
    }
}

TEST_CASE("perform edit: a field's own menu leaves its entry open") {
    Rig r;
    auto& n = r.put<wb::NumberField>();
    n.focus();
    r.key(Key::A, kCtrl);
    r.type("1+1");
    n.setSelection(0, 2);
    r.key(Key::Menu);
    REQUIRE(!n.hasFocus());
    CHECK(n.text() == "1+1");
    for (const auto& c : r.win.overlay().children())
        if (auto* m = dynamic_cast<Menu*>(c.get()); m && m->isOpen()) {
            CHECK(Rig::item(*m, "Undo").enabled());
            CHECK(Rig::item(*m, "Undo").hasFocus());
            CHECK(Rig::item(*m, "Cut").enabled());
        }
    r.key(Key::Enter);
    CHECK(n.text() == "0");
}

TEST_CASE("perform edit: the focus of a menu whose items change as it opens") {
    std::vector<wb::Widget*> seen;  // before r: the focus also moves as its window goes
    Rig r;
    Late& w = r.put<Late>();
    Menu& m = r.win.overlay().add<Menu>();
    // Enabled before the commit, after it, or both.
    const auto add = [&](const char* text, bool before, bool then) -> wb::MenuItem& {
        wb::Command& c = r.ctx.commands().add(text, text);
        c.setUpdater([&w, before, then](wb::Command& x) { x.setEnabled(w.open ? before : then); });
        return m.addCommand(c);
    };
    const auto open = [&] {
        w.focus();
        r.update();
        m.showBelow(r.bar, true);
    };
    SUBCASE("the focused item goes off, and the next too") {
        add("a", true, false);
        add("b", true, false);
        wb::MenuItem& c = add("c", true, true);
        open();
        r.win.focusChanged.connect([&](wb::Widget*, wb::Widget* to) { seen.push_back(to); });
        r.update();
        CHECK(c.hasFocus());
        CHECK(std::ranges::count(seen, &c) == 1);
        CHECK(seen == std::vector<wb::Widget*>{nullptr, &m, &c});  // never b
    }
    SUBCASE("the user moved on") {
        add("a", true, false);
        add("b", true, true);
        wb::MenuItem& c = add("c", true, true);
        open();
        c.focus();
        r.update();
        CHECK(c.hasFocus());
    }
    SUBCASE("the user moved on, to an item that goes off") {
        add("a", true, true);
        wb::MenuItem& b = add("b", true, false);
        open();
        b.focus();
        r.update();
        CHECK_FALSE(b.enabled());
        CHECK(m.hasFocus());  // as for any item that is disabled: the arrows go on
    }
    SUBCASE("an item above the focused one comes on") {
        add("a", false, true);
        wb::MenuItem& b = add("b", true, true);
        open();
        REQUIRE(b.hasFocus());
        r.update();
        CHECK(b.hasFocus());
    }
    SUBCASE("none was enabled") {
        add("a", false, false);
        wb::MenuItem& b = add("b", false, true);
        open();
        REQUIRE(m.hasFocus());
        r.update();
        CHECK(b.hasFocus());
    }
    SUBCASE("none is left") {
        add("a", true, false);
        open();
        r.update();
        CHECK(m.hasFocus());
    }
    SUBCASE("opened by the mouse") {
        add("a", true, false);
        add("b", true, true);
        w.focus();
        r.update();
        m.showBelow(r.bar);
        r.update();
        CHECK(m.hasFocus());
    }
    CHECK(m.isOpen());
}

TEST_CASE("perform edit: an item asks its command again before it runs") {
    Rig r;
    bool allowed = true;
    int runs = 0;
    wb::Command& c = r.ctx.commands().add("late", "&Late");
    c.setUpdater([&](wb::Command& x) { x.setEnabled(allowed); });
    c.onTriggered([&] { ++runs; });
    r.file.addCommand(c);
    r.click(r.title("File"));
    REQUIRE(r.file.isOpen());
    SUBCASE("still allowed") {
        r.click(Rig::item(r.file, "Late"));
        CHECK(runs == 1);
    }
    SUBCASE("no longer") {
        allowed = false;
        r.click(Rig::item(r.file, "Late"));
        CHECK(runs == 0);
    }
    SUBCASE("removed by its updater") {
        c.setUpdater([&](wb::Command& x) { r.ctx.commands().remove(x.id()); });
        r.click(Rig::item(r.file, "Late"));
        CHECK(runs <= 1);
    }
    CHECK_FALSE(r.file.isOpen());
}

TEST_CASE("perform edit: a letter typed right after Alt+E acts on the entry as it is") {
    Rig r;
    auto& n = r.put<wb::NumberField>();
    n.focus();
    r.key(Key::A, kCtrl);
    r.type("1+1");
    // Both in one update: the menu has not been drawn, and the entry is not committed.
    r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::E, true, false, kAlt});
    r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::U, true});
    r.update();
    CHECK(r.results == std::vector<bool>{true});
    CHECK(n.text() == "0");
    CHECK(n.hasFocus());
}

TEST_CASE("perform edit: a menu asks twice as it opens and then never") {
    Rig r;
    int asked = 0, opening = 0;
    wb::Command& c = r.ctx.commands().add("count", "Count");
    c.setUpdater([&](wb::Command&) { ++asked; });
    r.file.addCommand(c);
    r.file.onAboutToOpen([&](wb::Widget&, Vec2) { ++opening; });
    r.field("hello", 1, 4);
    r.click(r.title("File"));
    CHECK(asked == 2);
    CHECK(opening == 1);
    for (int i = 0; i < 20; ++i) r.ctx.update(0.1);
    CHECK(asked == 2);
    r.key(Key::Escape);
    for (int i = 0; i < 5; ++i) r.ctx.update(0.1);
    CHECK(asked == 2);
    // Closed before the layout: nothing is asked.
    r.file.showBelow(r.bar);
    r.file.close();
    r.update();
    CHECK(asked == 3);
}

TEST_CASE("perform edit: an updater that closes or destroys the menu when it is asked again") {
    bool gone = false;  // before r: a menu that is still there goes with its window
    Rig r;
    Menu* m = &r.win.overlay().add<Menu>();
    int asked = 0;
    std::function<void()> second;
    wb::Command& a = r.ctx.commands().add("first", "First");
    a.setUpdater([&](wb::Command& x) {
        if (++asked != 2) return;
        second();
        x.setEnabled(false);  // the item with the focus
    });
    wb::Command& b = r.ctx.commands().add("second", "Second");
    TextField& f = r.field("hello", 1, 4);
    m->addCommand(a);
    m->addCommand(b);
    m->destroyed.connect([&] { gone = true; });
    SUBCASE("closes") { second = [&] { m->close(); }; }
    SUBCASE("removes") { second = [&] { m->remove(wb::Transition::Immediate); }; }
    SUBCASE("clears") { second = [&] { m->clear(); }; }
    SUBCASE("removes the command") { second = [&] { r.ctx.commands().remove("second"); }; }
    SUBCASE("destroys the window") {
        wb::Window& other = r.ctx.createWindow({.size{300, 200}});
        m = &other.overlay().add<Menu>();
        m->addCommand(a);
        m->destroyed.connect([&] { gone = true; });
        second = [&] { r.ctx.destroyWindow(other); };
        m->showBelow(other.root().add<wb::Label>("x"), true);
        r.update();
        CHECK(asked == 2);
        CHECK(gone);
        return;
    }
    m->showBelow(r.bar, true);
    r.update();
    CHECK(asked == 2);
    if (gone) CHECK(!r.win.focusedWidget());  // removing an open menu returns no focus
    else if (!m->isOpen()) CHECK(f.hasFocus());
    else CHECK(m->hasFocus());
    r.update();
    CHECK(asked == 2);
}

TEST_CASE("perform edit: accessibility hears of the items that changed") {
    Rig r;
    wb::test::RecordingAccessBridge bridge;
    r.ctx.setAccessibilityBridge(&bridge);
    r.ctx.setScreenReaderActive(true);
    Late& w = r.put<Late>();
    w.rounds = 3;  // committed in the second update
    w.focus();
    r.update();
    r.edit.showBelow(r.bar);
    r.ctx.update(0);
    const wb::AccessNodeId undo{Rig::item(r.edit, "Undo").serial(), 0}, copy{Rig::item(r.edit, "Copy").serial(), 0};
    const auto states = [&] {
        wb::AccessTree* tree = r.ctx.accessibilityTree();
        REQUIRE(tree);
        std::string out;
        for (const wb::AccessNodeId id : {undo, copy}) {
            const wb::AccessNode* node = tree->node(id);
            REQUIRE(node);
            out += node->info.states.disabled ? "off " : "on ";
        }
        return out;
    };
    CHECK(states() == "on off ");
    bridge.clear();
    r.update();
    CHECK(states() == "off on ");
    CHECK(bridge.count(wb::AccessEvent::Kind::NodeChanged, undo) == 1);
    CHECK(bridge.count(wb::AccessEvent::Kind::NodeChanged, copy) == 1);
    r.key(Key::Escape);
    r.ctx.setAccessibilityBridge(nullptr);
}

// --- What keeps the selection -------------------------------------------------------------------

TEST_CASE("perform edit: a popup gives the selection back only to a field that had the focus") {
    Rig r;
    wb::DateField& d = r.put<wb::DateField>();
    d.setDate(wb::Date{2026, 5, 4});
    TextField& f = d.textField();
    const auto button = [&]() -> wb::Widget& {
        for (const auto& c : d.children())
            if (c.get() != &f) return *c;
        throw std::runtime_error("no button");
    };
    r.update();
    std::string want = f.text();
    SUBCASE("opened from its button") { r.click(button()); }
    SUBCASE("opened in the field") {
        f.focus();
        f.setSelection(0, 2);
        want = f.text().substr(0, 2);
        r.key(Key::Down, kAlt);
    }
    REQUIRE(d.isOpen());
    REQUIRE(!f.hasFocus());
    r.key(Key::Right);
    r.key(Key::Escape);
    REQUIRE(!d.isOpen());
    REQUIRE(f.hasFocus());
    CHECK(f.selectedText() == want);
}

TEST_CASE("perform edit: a dialog gives the field it took the focus from its selection back") {
    for (const bool menu : {true, false})
        for (const Key closes : {Key::Enter, Key::Escape})
            for (const bool second : {false, true}) {
                CAPTURE(menu);
                CAPTURE(closes == Key::Enter);
                CAPTURE(second);
                Rig r;
                wb::Dialog& d = r.win.overlay().add<wb::Dialog>("Title");
                wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
                TextField& f = r.field("hello", 1, 4);
                TextField& other = r.put<TextField>("other");
                if (menu) {
                    wb::Command& c = r.ctx.commands().add("ask", "&Ask");
                    c.onTriggered([&d] { d.open(); });
                    r.file.addCommand(c);
                    r.key(Key::F, kAlt);
                    r.key(Key::A);
                } else {
                    d.open();
                    r.update();
                }
                REQUIRE(d.isOpen());
                REQUIRE(ok.hasFocus());
                if (second) {  // another dialog over it
                    wb::Dialog& above = r.win.overlay().add<wb::Dialog>("Above");
                    above.addButton("OK", wb::Dialog::Accepted, true);
                    above.open();
                    r.update();
                    r.key(closes);
                    REQUIRE(!above.isOpen());
                    REQUIRE(ok.hasFocus());
                }
                r.key(closes);
                REQUIRE(!d.isOpen());
                REQUIRE(f.hasFocus());
                CHECK(f.selectedText() == "ell");
                r.key(Key::Tab);
                CHECK(other.selectedText() == "other");  // Tab still selects all
            }
}

TEST_CASE("perform edit: a field in a dialog keeps its selection when one above closes") {
    Rig r;
    wb::Dialog& d = r.win.overlay().add<wb::Dialog>("Title");
    TextField& in = d.add<TextField>("inside");
    d.open();
    r.key(Key::Tab);  // the focus is visible: a field that is focused selects all
    in.focus();
    in.setSelection(0, 2);
    wb::Dialog& above = r.win.overlay().add<wb::Dialog>("Above");
    above.open();
    r.update();
    r.key(Key::Escape);
    REQUIRE(in.hasFocus());
    CHECK(in.selectedText() == "in");
}

// --- A subclass that overrides ------------------------------------------------------------------

TEST_CASE("perform edit: the items of a field's own menu ask again") {
    Rig r;
    struct Mine : TextField {
        using TextField::TextField;
        bool allowed = true;
        int done = 0;
        WB_TEST_NOINLINE bool canPerformEditAction(EditAction a) const override {
            return allowed && TextField::canPerformEditAction(a);
        }
        WB_TEST_NOINLINE bool performEditAction(EditAction a) override {
            ++done;
            return TextField::performEditAction(a);
        }
    };
    struct MyText : TextEdit {
        using TextEdit::TextEdit;
        bool allowed = true;
        int done = 0;
        WB_TEST_NOINLINE bool canPerformEditAction(EditAction a) const override {
            return allowed && TextEdit::canPerformEditAction(a);
        }
        WB_TEST_NOINLINE bool performEditAction(EditAction a) override {
            ++done;
            return TextEdit::performEditAction(a);
        }
    };
    const auto run = [&](auto& w, bool allowed) {
        w.focus();
        r.key(Key::A, kCtrl);
        r.key(Key::Menu);
        w.allowed = allowed;
        r.key(Key::C);
        CHECK(w.done == (allowed ? 1 : 0));
        CHECK(r.platform.sets == (allowed ? 1 : 0));
    };
    SUBCASE("a TextField") { run(r.put<Mine>("hello"), false); }
    SUBCASE("a TextField, allowed") { run(r.put<Mine>("hello"), true); }
    SUBCASE("a TextEdit") { run(r.put<MyText>("hello"), false); }
    SUBCASE("a TextEdit, allowed") { run(r.put<MyText>("hello"), true); }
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
