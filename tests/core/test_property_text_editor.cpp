// PropertyGrid's multi-line "text" editor (include/widgetbox/property_grid.hpp): a TextEdit that
// grows to eight rows, commits on blur and Primary+Enter, restores on Escape, follows mixed
// values, read-only rows and the grid's undo stack, and keeps its own editing menu over the text.
#include <doctest/doctest.h>

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/undo.hpp"

// MonoTestFont at the theme's size 14 in a 600 x 800 window that the grid fills.

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PropertyDesc;
using wb::PropertyEdit;
using wb::PropertySet;
using wb::PropertyType;
using wb::PropertyValue;

struct Thing {
    std::string name{};
    std::string notes{};
};

constexpr wb::Modifiers kPrimary{.ctrl = true};

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    wb::PropertyGrid& grid = win.root().add<wb::PropertyGrid>();
    std::vector<Thing> things;
    std::map<std::string, int> sets;  // setter calls per property id
    std::vector<PropertyEdit> begun;  // the grid's editBegun
    std::vector<bool> ended;          // the grid's editEnded
    // Run by the Notes setter on the value it writes (a host that normalises).
    std::function<std::string(std::string)> normalize;
    bool notesReadOnly = false;

    explicit Fixture(std::vector<Thing> t) : things(std::move(t)) {
        ctx.setPlatform(&platform);
        grid.setSearchVisible(false);
        grid.onEditBegun([this](const PropertyEdit& e) { begun.push_back(e); });
        grid.onEditEnded([this](const PropertyEdit&, bool c) { ended.push_back(c); });
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    PropertyDesc field(std::string id, std::string Thing::*member) {
        PropertyDesc d;
        d.id = id;
        d.type = PropertyType::String;
        d.get = [this, member](std::size_t o) { return PropertyValue(things.at(o).*member); };
        d.set = [this, id, member](std::size_t o, const PropertyValue& v) {
            ++sets[id];
            std::string s = std::get<std::string>(v);
            if (normalize && member == &Thing::notes) s = normalize(std::move(s));
            things.at(o).*member = std::move(s);
        };
        return d;
    }
    PropertySet set() {
        PropertySet s;
        s.objects = things.size();
        s.properties.push_back(field("name", &Thing::name));
        PropertyDesc notes = field("notes", &Thing::notes);
        notes.editor = "text";
        notes.meta.readOnly = notesReadOnly;
        notes.meta.defaultValue = PropertyValue(std::string());
        s.properties.push_back(std::move(notes));
        return s;
    }
    void show() {
        grid.setProperties(set());
        ctx.update(0);
    }

    wb::PropertyRow& row(const std::string& id) {
        wb::PropertyRow* r = grid.rowFor({id});
        REQUIRE(r != nullptr);
        return *r;
    }
    wb::TextEdit& notes() {
        auto* e = dynamic_cast<wb::TextEdit*>(row("notes").editor());
        REQUIRE(e != nullptr);
        return *e;
    }
    wb::TextField& name() {
        auto* e = dynamic_cast<wb::TextField*>(row("name").editor());
        REQUIRE(e != nullptr);
        return *e;
    }

    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void click(wb::Vec2 p, int button = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, wb::PointerType::Mouse, p, button, 0, 0, {}});
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, wb::PointerType::Mouse, p, button, 0, 0, {}});
        ctx.update(0);
        ctx.update(1);  // past the double-click interval
    }
    // Focuses the Notes editor with all of its text selected.
    wb::TextEdit& editNotes() {
        wb::TextEdit& te = notes();
        te.focus();
        te.selectAll();
        ctx.update(0);
        return te;
    }

    // The open menu of the window's overlay (null: none).
    wb::Menu* openMenu() const {
        for (const auto& c : win.overlay().children())
            if (auto* m = dynamic_cast<wb::Menu*>(c.get()); m && m->isOpen()) return m;
        return nullptr;
    }
    // The item `text` of the open menu (null: none).
    wb::MenuItem* openItem(const std::string& text) const {
        wb::Menu* m = openMenu();
        if (!m) return nullptr;
        wb::MenuItem* found = nullptr;
        std::function<void(const wb::Widget&)> walk = [&](const wb::Widget& w) {
            for (const auto& c : w.children()) {
                if (auto* it = dynamic_cast<wb::MenuItem*>(c.get()); it && it->text() == text) found = it;
                walk(*c);
            }
        };
        walk(*m);
        return found;
    }
};

float rowsHigh(const wb::TextEdit& te, int rows) {
    const wb::Style& s = te.style();
    return static_cast<float>(rows) * te.lineHeight() + s.padding.top + s.padding.bottom;
}

std::string lines(int n) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        if (i) out += '\n';
        out += "line " + std::to_string(i);
    }
    return out;
}

}  // namespace

TEST_CASE("the text editor shows a multi-line value and grows to eight rows") {
    Fixture f({Thing{.name = "Ann", .notes = "one\ntwo\nthree"}});
    CHECK(f.grid.hasEditor("text"));
    f.show();
    wb::TextEdit& te = f.notes();
    CHECK(te.text() == "one\ntwo\nthree");
    CHECK(te.wrapMode() == wb::WrapMode::Viewport);
    CHECK(te.tabMovesFocus());
    CHECK_FALSE(te.readOnly());
    CHECK(te.enabled());
    CHECK(te.bounds().h == doctest::Approx(rowsHigh(te, 3)));
    CHECK(f.row("notes").bounds().h >= te.bounds().h);
    // One line: one row.
    f.things[0].notes = "short";
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(te.bounds().h == doctest::Approx(rowsHigh(te, 1)));
    // Twenty lines: eight rows, and the rest scrolls.
    f.things[0].notes = lines(20);
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(te.text() == lines(20));
    CHECK(te.bounds().h == doctest::Approx(rowsHigh(te, 8)));
    CHECK(te.scrollOffset().y == 0);
    te.focus();
    f.key(Key::End, kPrimary);
    CHECK(te.scrollOffset().y > 0);
}

TEST_CASE("blur commits the text as one edit") {
    Fixture f({Thing{.notes = "old"}, Thing{.notes = "old"}});
    f.show();
    f.editNotes();
    f.type("one");
    f.key(Key::Enter);
    f.type("two");
    CHECK(f.notes().text() == "one\ntwo");
    CHECK(f.sets["notes"] == 0);
    CHECK(f.begun.empty());
    f.name().focus();
    f.ctx.update(0);
    CHECK(f.sets["notes"] == 2);  // once per object
    CHECK(f.things[0].notes == "one\ntwo");
    CHECK(f.things[1].notes == "one\ntwo");
    REQUIRE(f.begun.size() == 1);
    CHECK(f.begun[0].label == "Edit Notes");
    CHECK(f.ended == std::vector<bool>{true});
    // Focus in and out again without a change commits nothing.
    f.notes().focus();
    f.ctx.update(0);
    f.name().focus();
    f.ctx.update(0);
    CHECK(f.sets["notes"] == 2);
    CHECK(f.begun.size() == 1);
    // A blur owed when setProperties replaces the set commits first, once.
    f.editNotes();
    f.type("owed");
    f.name().focus();
    f.grid.setProperties(f.set());
    CHECK(f.things[0].notes == "owed");
    CHECK(f.sets["notes"] == 4);
    f.ctx.update(0);
    CHECK(f.sets["notes"] == 4);
    CHECK(f.notes().text() == "owed");
}

TEST_CASE("Primary+Enter commits and Enter inserts a line break") {
    Fixture f({Thing{.notes = "a"}});
    f.show();
    wb::TextEdit& te = f.editNotes();
    f.type("x");
    f.key(Key::Enter);
    f.type("y");
    CHECK(te.text() == "x\ny");
    CHECK(f.sets["notes"] == 0);
    f.key(Key::Enter, kPrimary);
    CHECK(te.text() == "x\ny");  // consumed: no line break
    CHECK(f.sets["notes"] == 1);
    CHECK(f.things[0].notes == "x\ny");
    CHECK(f.ended == std::vector<bool>{true});
    CHECK(te.hasFocus());
    // Unchanged: consumed, nothing set; the blur after it commits nothing either.
    f.key(Key::Enter, kPrimary);
    CHECK(te.text() == "x\ny");
    CHECK(f.sets["notes"] == 1);
    f.name().focus();
    f.ctx.update(0);
    CHECK(f.sets["notes"] == 1);
    // A host that changes the value as it sets it: the editor shows the value set.
    f.normalize = [](std::string s) {
        for (char& c : s)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        return s;
    };
    f.editNotes();
    f.type("lower");
    f.key(Key::Enter, kPrimary);
    CHECK(f.things[0].notes == "LOWER");
    CHECK(te.text() == "LOWER");
    CHECK(te.hasFocus());
    f.type("!");
    CHECK(te.text().size() == 6);
}

TEST_CASE("Escape with changed text restores it and bubbles otherwise") {
    Fixture f({Thing{.notes = "keep\nthis"}});
    f.show();
    wb::TextEdit& te = f.editNotes();
    f.type("typed");
    CHECK(te.text() == "typed");
    f.key(Key::Escape);
    CHECK(te.text() == "keep\nthis");
    CHECK(te.hasFocus());
    CHECK(f.sets["notes"] == 0);
    CHECK(f.begun.empty());
    // Unchanged text: Escape is not consumed (it bubbles to the grid and the window).
    CHECK_FALSE(te.handleEvent(wb::KeyEvent{Key::Escape, true, false, {}}));
    f.type("x");
    CHECK(te.handleEvent(wb::KeyEvent{Key::Escape, true, false, {}}));
    CHECK(te.text() == "keep\nthis");
    // The find bar is part of the editor: opening it commits nothing, and its Escape closes it
    // before the next one restores the text.
    te.selectAll();
    f.type("y");
    f.key(Key::F, kPrimary);
    REQUIRE(te.findOpen());
    CHECK_FALSE(te.hasFocus());
    f.ctx.update(0);
    CHECK(f.sets["notes"] == 0);
    f.key(Key::Escape);
    CHECK_FALSE(te.findOpen());
    CHECK(te.hasFocus());
    CHECK(te.text() == "y");
    f.key(Key::Escape);
    CHECK(te.text() == "keep\nthis");
    // The blur after a restore commits nothing.
    f.name().focus();
    f.ctx.update(0);
    CHECK(f.sets["notes"] == 0);
}

TEST_CASE("Tab leaves the editor") {
    Fixture f({Thing{.name = "Ann", .notes = "n"}});
    f.show();
    wb::TextEdit& te = f.editNotes();
    f.type("tabbed");
    f.key(Key::Tab);
    CHECK_FALSE(te.hasFocus());
    CHECK(te.text() == "tabbed");  // no tab inserted
    f.ctx.update(0);
    CHECK(f.things[0].notes == "tabbed");  // and the blur committed it
    CHECK(f.sets["notes"] == 1);
    // Shift+Tab leaves it too.
    te.focus();
    f.ctx.update(0);
    f.key(Key::Tab, wb::Modifiers{.shift = true});
    CHECK_FALSE(te.hasFocus());
    CHECK(te.text() == "tabbed");
}

TEST_CASE("a mixed value shows the placeholder dash and typing sets every object") {
    Fixture f({Thing{.notes = "first"}, Thing{.notes = "second"}});
    f.show();
    wb::TextEdit& te = f.notes();
    CHECK(f.row("notes").context().mixed());
    CHECK(te.text().empty());
    CHECK(te.placeholder() == "—");
    // Focus in and out without typing sets nothing.
    te.focus();
    f.ctx.update(0);
    f.name().focus();
    f.ctx.update(0);
    CHECK(f.sets["notes"] == 0);
    te.focus();
    f.ctx.update(0);
    f.type("same");
    f.key(Key::Enter);
    f.type("for all");
    f.key(Key::Enter, kPrimary);
    CHECK(f.things[0].notes == "same\nfor all");
    CHECK(f.things[1].notes == "same\nfor all");
    CHECK(f.sets["notes"] == 2);
    CHECK_FALSE(f.row("notes").context().mixed());
    CHECK(te.placeholder().empty());
    CHECK(te.text() == "same\nfor all");
}

TEST_CASE("refresh leaves a focused editor with changed text alone") {
    Fixture f({Thing{.name = "Ann", .notes = "before"}});
    f.show();
    f.grid.setRefreshInterval(0.5);
    wb::TextEdit& te = f.editNotes();
    f.type("typed");
    f.key(Key::Enter);
    f.type("more");
    f.things[0].notes = "host";
    f.things[0].name = "Bea";
    f.ctx.update(0.6);
    CHECK(te.text() == "typed\nmore");
    CHECK(f.name().text() == "Bea");  // the other rows follow
    f.key(Key::Enter, kPrimary);
    CHECK(f.things[0].notes == "typed\nmore");
    // Focused but unchanged: the host's value shows.
    f.things[0].notes = "host\nagain";
    f.ctx.update(0.6);
    CHECK(te.text() == "host\nagain");
    // Not focused: likewise.
    f.name().focus();
    f.ctx.update(0);
    f.things[0].notes = "third";
    f.ctx.update(0.6);
    CHECK(te.text() == "third");
    CHECK(f.sets["notes"] == 1);
}

TEST_CASE("a committed text edit is one undo entry") {
    Fixture f({Thing{.notes = "orig"}, Thing{.notes = "orig"}});
    wb::UndoStack stack;
    f.grid.setUndoStack(&stack);
    f.show();
    wb::TextEdit& te = f.editNotes();
    // The editor's own Primary+Z undoes inside the text; the grid's stack is untouched.
    f.type("oops");
    f.key(Key::Z, kPrimary);
    CHECK(te.text() == "orig");
    CHECK(stack.count() == 0);
    // Several typing runs and line breaks, then one commit: one entry.
    f.editNotes();
    f.type("a");
    f.key(Key::Enter);
    f.type("b");
    f.key(Key::Left);
    f.type("c");
    f.key(Key::Enter, kPrimary);
    CHECK(f.things[0].notes == "a\ncb");
    REQUIRE(stack.count() == 1);
    CHECK(stack.undoLabel() == "Edit Notes");
    stack.undo();
    f.ctx.update(0);
    CHECK(f.things[0].notes == "orig");
    CHECK(f.things[1].notes == "orig");
    CHECK(te.text() == "orig");
    stack.redo();
    f.ctx.update(0);
    CHECK(f.things[1].notes == "a\ncb");
    CHECK(te.text() == "a\ncb");
    f.grid.setUndoStack(nullptr);
}

TEST_CASE("read-only rows make the editor read-only") {
    Fixture f({Thing{.notes = "fixed"}});
    f.notesReadOnly = true;
    f.show();
    wb::TextEdit& te = f.notes();
    CHECK_FALSE(te.enabled());
    CHECK(te.readOnly());
    CHECK(te.text() == "fixed");
    // The grid's own read-only mode, and back.
    f.notesReadOnly = false;
    f.show();
    CHECK(f.notes().enabled());
    CHECK_FALSE(f.notes().readOnly());
    f.grid.setReadOnly(true);
    f.ctx.update(0);
    CHECK_FALSE(f.notes().enabled());
    CHECK(f.notes().readOnly());
    f.grid.setReadOnly(false);
    f.ctx.update(0);
    CHECK(f.notes().enabled());
    CHECK_FALSE(f.notes().readOnly());
}

TEST_CASE("a context click on the text opens its editing menu and on the name the row menu") {
    Fixture f({Thing{.notes = "menu"}});
    f.show();
    wb::TextEdit& te = f.notes();
    f.click(te.bounds().center(), 2);
    REQUIRE(f.openMenu() != nullptr);
    CHECK(f.openItem("Select All") != nullptr);
    CHECK(f.openItem("Cut") != nullptr);
    CHECK(f.openItem("Reset to Default") == nullptr);
    f.key(Key::Escape);
    CHECK(f.openMenu() == nullptr);
    // The row's name keeps the grid's row menu.
    const wb::Rect label = f.row("notes").nameLabel()->bounds();
    f.click({label.x + 10, label.center().y}, 2);
    REQUIRE(f.openMenu() != nullptr);
    CHECK(f.openItem("Select All") == nullptr);
    wb::MenuItem* reset = f.openItem("Reset to Default");
    REQUIRE(reset != nullptr);
    f.click(reset->bounds().center());
    CHECK(f.things[0].notes.empty());
    CHECK(te.text().empty());
}
