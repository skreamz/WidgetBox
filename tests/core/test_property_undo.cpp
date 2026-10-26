// PropertyGrid undo (include/widgetbox/property_grid.hpp, setUndoStack): one gesture is one
// UndoStack entry, structural edits with save and restore, history moves while an edit is open,
// and the lifetimes of the grid and the stack.
#include <doctest/doctest.h>

#include <any>
#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/undo.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont in a 600 x 800 window that the grid fills.

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PropertyDesc;
using wb::PropertyEdit;
using wb::PropertySet;
using wb::PropertyType;
using wb::PropertyValue;

struct Thing {
    double speed = 0;
    std::string name{};
    std::vector<std::string> tags{};
};

std::vector<std::string> path(std::string id) { return {std::move(id)}; }

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    wb::PropertyGrid& grid = win.root().add<wb::PropertyGrid>();
    wb::UndoStack stack;
    std::vector<Thing> things;
    std::vector<bool> ends;  // the set's endEdit
    int begins = 0, sets = 0;
    std::vector<std::pair<PropertyEdit, bool>> gridEnded;
    std::function<void(const PropertyEdit&, bool)> onEnd;
    bool snapshots = true;  // the tags array has save and restore

    explicit Fixture(std::vector<Thing> t) : things(std::move(t)) {
        ctx.setPlatform(&platform);
        grid.setSearchVisible(false);
        grid.setUndoStack(&stack);
        grid.onEditEnded([this](const PropertyEdit& e, bool c) { gridEnded.emplace_back(e, c); });
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    // The properties of the objects in `objs` (Speed, Name and Tags).
    PropertySet setFor(std::vector<Thing>& objs) {
        std::vector<Thing>* v = &objs;
        PropertySet s;
        s.objects = objs.size();
        PropertyDesc speed;
        speed.id = "speed";
        speed.type = PropertyType::Float;
        speed.get = [v](std::size_t o) { return PropertyValue(v->at(o).speed); };
        speed.set = [this, v](std::size_t o, const PropertyValue& x) {
            ++sets;
            v->at(o).speed = std::get<double>(x);
        };
        s.properties.push_back(std::move(speed));
        PropertyDesc name;
        name.id = "name";
        name.type = PropertyType::String;
        name.get = [v](std::size_t o) { return PropertyValue(v->at(o).name); };
        name.set = [v](std::size_t o, const PropertyValue& x) { v->at(o).name = std::get<std::string>(x); };
        s.properties.push_back(std::move(name));
        PropertyDesc tags;
        tags.id = "tags";
        tags.type = PropertyType::Array;
        auto a = std::make_shared<wb::PropertyArray>();
        a->size = [v](std::size_t o) { return v->at(o).tags.size(); };
        a->element = [v](std::size_t i) {
            PropertyDesc e;
            e.type = PropertyType::String;
            e.get = [v, i](std::size_t o) { return PropertyValue(v->at(o).tags.at(i)); };
            e.set = [v, i](std::size_t o, const PropertyValue& x) { v->at(o).tags.at(i) = std::get<std::string>(x); };
            return e;
        };
        a->insert = [v](std::size_t o, std::size_t i) {
            auto& t = v->at(o).tags;
            t.insert(t.begin() + static_cast<std::ptrdiff_t>(i), "new");
        };
        a->remove = [v](std::size_t o, std::size_t i) {
            auto& t = v->at(o).tags;
            t.erase(t.begin() + static_cast<std::ptrdiff_t>(i));
        };
        if (snapshots) {
            a->save = [v](std::size_t o) { return std::any(v->at(o).tags); };
            a->restore = [v](std::size_t o, const std::any& x) {
                v->at(o).tags = std::any_cast<std::vector<std::string>>(x);
            };
        }
        tags.array = a;
        s.properties.push_back(std::move(tags));
        s.beginEdit = [this](const PropertyEdit&) { ++begins; };
        s.endEdit = [this](const PropertyEdit& e, bool c) {
            ends.push_back(c);
            if (onEnd) onEnd(e, c);
        };
        return s;
    }

    void show() {
        grid.setProperties(setFor(things));
        ctx.update(0);
    }

    wb::PropertyRow& row(const std::string& id) {
        wb::PropertyRow* r = grid.rowFor(path(id));
        REQUIRE(r != nullptr);
        return *r;
    }
    template <class T>
    T& editor(const std::string& id) {
        auto* e = dynamic_cast<T*>(row(id).editor());
        REQUIRE(e != nullptr);
        return *e;
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0, 0, {}});
        ctx.update(0);
    }
    wb::Vec2 labelAt(const std::string& id, float dx = 0) {
        const wb::Rect b = row(id).nameLabel()->bounds();
        return {b.x + 10 + dx, b.center().y};
    }
    // Scrubs the row's name label by `moves` Moves of 10 units to the right, then releases.
    void scrub(const std::string& id, int moves, bool release = true) {
        ptr(PointerAction::Down, labelAt(id));
        for (int i = 1; i <= moves; ++i) ptr(PointerAction::Move, labelAt(id, 10.f * static_cast<float>(i)));
        if (release) ptr(PointerAction::Up, labelAt(id, 10.f * static_cast<float>(moves)));
    }
};

}  // namespace

TEST_CASE("a scrub is one undo entry and Escape makes none") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 5}});
    CHECK(f.grid.undoStack() == &f.stack);
    f.show();
    f.scrub("speed", 10);
    CHECK(f.stack.count() == 1);
    CHECK(f.stack.undoLabel() == "Edit Speed");
    const double reached = f.things[0].speed;
    CHECK(reached > 1);
    CHECK(f.things[1].speed == reached);
    f.stack.undo();
    CHECK(f.things[0].speed == 1);
    CHECK(f.things[1].speed == 5);
    f.stack.redo();
    CHECK(f.things[0].speed == reached);
    CHECK(f.things[1].speed == reached);
    // A cancelled scrub adds nothing.
    f.scrub("speed", 3, false);
    f.key(Key::Escape);
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.stack.count() == 1);
    CHECK(f.stack.index() == 1);
    CHECK(f.things[0].speed == reached);
    // So does an edit in which no value was set.
    f.row("speed").context().begin();
    f.row("speed").context().commit();
    CHECK(f.stack.count() == 1);
}

TEST_CASE("undo and redo refresh the grid") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    f.scrub("speed", 4);
    const double reached = f.things[0].speed;
    f.stack.undo();
    f.ctx.update(0);
    CHECK(f.editor<wb::NumberField>("speed").value() == doctest::Approx(1));
    f.stack.redo();
    f.ctx.update(0);
    CHECK(f.editor<wb::NumberField>("speed").value() == doctest::Approx(reached));
}

TEST_CASE("undo after the grid switched objects writes the original objects") {
    Fixture f({Thing{.speed = 1}});
    std::vector<Thing> b{Thing{.speed = 7}};
    f.show();
    f.scrub("speed", 3);
    const double reached = f.things[0].speed;
    f.grid.setProperties(f.setFor(b));
    f.ctx.update(0);
    f.stack.undo();
    CHECK(f.things[0].speed == 1);
    CHECK(b[0].speed == 7);
    CHECK(f.editor<wb::NumberField>("speed").value() == doctest::Approx(7));
    f.stack.redo();
    CHECK(f.things[0].speed == reached);
    CHECK(b[0].speed == 7);
}

TEST_CASE("an undo while an edit is open ends the edit without an entry") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    f.scrub("speed", 3);
    REQUIRE(f.stack.count() == 1);
    const double first = f.things[0].speed;
    f.scrub("speed", 3, false);
    REQUIRE(f.grid.editing());
    REQUIRE(f.things[0].speed != first);
    const int begins = f.begins, sets = f.sets;
    f.stack.undo();
    CHECK_FALSE(f.grid.editing());
    REQUIRE(f.gridEnded.size() == 2);
    CHECK_FALSE(f.gridEnded[1].second);
    CHECK(f.ends == std::vector<bool>{true, false});
    CHECK(f.things[0].speed == 1);  // the earlier entry's value, not the edit's snapshot
    // The rest of the gesture is ignored: no new edit, no value, no entry.
    f.ptr(PointerAction::Move, f.labelAt("speed", 60));
    f.ptr(PointerAction::Move, f.labelAt("speed", 80));
    f.ptr(PointerAction::Up, f.labelAt("speed", 80));
    f.ctx.update(0);
    CHECK(f.begins == begins);
    CHECK(f.sets == sets + 1);  // the undo's own write
    CHECK(f.ends.size() == 2);
    CHECK(f.stack.count() == 1);
    CHECK(f.stack.index() == 0);
    CHECK(f.things[0].speed == 1);
    CHECK(f.editor<wb::NumberField>("speed").value() == doctest::Approx(1));
    // The history is intact: redo reapplies the first scrub.
    f.stack.redo();
    CHECK(f.things[0].speed == first);
}

TEST_CASE("undoing or redoing a host entry while an edit is open ends the edit") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    int host = 0;
    f.stack.push("Host", [&host] { ++host; }, [&host] { --host; });
    f.scrub("speed", 3, false);
    REQUIRE(f.grid.editing());
    const double reached = f.things[0].speed;
    f.stack.undo();
    CHECK(host == 0);
    CHECK_FALSE(f.grid.editing());
    CHECK(f.ends == std::vector<bool>{false});
    CHECK(f.things[0].speed == reached);  // not restored
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.stack.count() == 1);
    CHECK(f.stack.index() == 0);
    // Redo.
    f.scrub("speed", 2, false);
    REQUIRE(f.grid.editing());
    f.stack.redo();
    CHECK(host == 1);
    CHECK_FALSE(f.grid.editing());
    f.ptr(PointerAction::Up, f.labelAt("speed", 20));
    CHECK(f.stack.count() == 1);
    CHECK(f.ends == std::vector<bool>{false, false});
}

TEST_CASE("a host push while an edit is open keeps the edit") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    f.scrub("speed", 3, false);
    REQUIRE(f.grid.editing());
    int host = 0;
    f.stack.push("Host", [&host] { ++host; }, [&host] { --host; });
    CHECK(f.grid.editing());
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.stack.count() == 2);
    CHECK(f.stack.undoLabel() == "Edit Speed");
}

TEST_CASE("undo while typing keeps the typed text and refreshes the other rows") {
    Fixture f({Thing{.speed = 1, .name = "Ann"}});
    f.show();
    f.scrub("speed", 3);
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Typed");
    f.stack.undo();
    f.ctx.update(0);
    CHECK(tf.text() == "Typed");
    CHECK(tf.hasFocus());
    CHECK(f.editor<wb::NumberField>("speed").value() == doctest::Approx(1));
    f.key(Key::Enter);
    CHECK(f.things[0].name == "Typed");
    CHECK(f.stack.count() == 1);  // the redo tail went with the new entry
    CHECK(f.stack.undoLabel() == "Edit Name");
    f.stack.undo();
    CHECK(f.things[0].name == "Ann");
}

TEST_CASE("structural edits with save and restore undo and redo") {
    Fixture f({Thing{.tags = {"a", "b"}}, Thing{.tags = {"c", "d"}}});
    f.show();
    REQUIRE(f.grid.insertElement(path("tags"), 1));
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "new", "b"});
    CHECK(f.stack.count() == 1);
    CHECK(f.stack.undoLabel() == "Add Tags Element");
    f.stack.undo();
    CHECK(f.things[0].tags.size() == 2);
    CHECK(f.things[1].tags == std::vector<std::string>{"c", "d"});
    f.stack.redo();
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "new", "b"});
    CHECK(f.things[1].tags == std::vector<std::string>{"c", "new", "d"});
    // The rows follow: expanded, the array shows its elements after an undo.
    f.row("tags").setExpanded(true);
    f.ctx.update(0);
    CHECK(f.grid.rowFor(std::vector<std::string>{"tags", "2"}) != nullptr);
    f.stack.undo();
    f.ctx.update(0);
    CHECK(f.grid.rowFor(std::vector<std::string>{"tags", "2"}) == nullptr);
    CHECK(f.grid.rowFor(std::vector<std::string>{"tags", "1"}) != nullptr);
    REQUIRE(f.grid.removeElement(path("tags"), 0));
    CHECK(f.stack.count() == 1);
    CHECK(f.stack.undoLabel() == "Remove Tags Element");
    f.stack.undo();
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b"});
}

TEST_CASE("structural edits without save and restore push nothing") {
    Fixture f({Thing{.tags = {"a"}}});
    f.snapshots = false;
    f.show();
    REQUIRE(f.grid.insertElement(path("tags"), 0));
    CHECK(f.things[0].tags.size() == 2);
    CHECK(f.stack.count() == 0);
}

TEST_CASE("undo after the grid is destroyed still writes the values") {
    Fixture f({Thing{.speed = 1, .tags = {"a"}}});
    f.show();
    f.scrub("speed", 3);
    const double reached = f.things[0].speed;
    REQUIRE(f.grid.insertElement(path("tags"), 0));
    REQUIRE(f.stack.count() == 2);
    f.grid.remove();
    f.ctx.update(0);
    f.stack.undo();
    CHECK(f.things[0].tags.size() == 1);
    f.stack.undo();
    CHECK(f.things[0].speed == 1);
    f.stack.redo();
    CHECK(f.things[0].speed == reached);
    f.stack.redo();
    CHECK(f.things[0].tags.size() == 2);
}

TEST_CASE("a destroyed stack is dropped by the grid") {
    Fixture f({Thing{.speed = 1}});
    auto stack = std::make_unique<wb::UndoStack>();
    f.grid.setUndoStack(stack.get());
    f.show();
    stack.reset();
    CHECK(f.grid.undoStack() == nullptr);
    f.scrub("speed", 3);
    CHECK(f.things[0].speed > 1);
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(f.stack.count() == 0);
}

TEST_CASE("a grid removed mid-scrub pushes its entry") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    f.scrub("speed", 3, false);
    const double reached = f.things[0].speed;
    f.grid.remove();
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(f.stack.count() == 1);
    f.stack.undo();
    CHECK(f.things[0].speed == 1);
    f.stack.redo();
    CHECK(f.things[0].speed == reached);
}

TEST_CASE("a throwing endEdit still pushes the entry") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    f.onEnd = [](const PropertyEdit&, bool) { throw std::runtime_error("host"); };
    f.scrub("speed", 3, false);
    CHECK_THROWS(f.ptr(PointerAction::Up, f.labelAt("speed", 30)));
    CHECK(f.stack.count() == 1);
    f.onEnd = nullptr;
    f.stack.undo();
    CHECK(f.things[0].speed == 1);
}

TEST_CASE("setUndoStack with null stops recording") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    f.grid.setUndoStack(nullptr);
    CHECK(f.grid.undoStack() == nullptr);
    f.scrub("speed", 3);
    CHECK(f.stack.count() == 0);
}
