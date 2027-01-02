// PropertyGrid undo (include/widgetbox/property_grid.hpp, setUndoStack): one gesture is one
// UndoStack entry, structural edits with save and restore, history moves while an edit is open,
// and the lifetimes of the grid and the stack.
#include <doctest/doctest.h>

#include <algorithm>
#include <any>
#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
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
    int saveCalls = 0, throwSaveAt = -1;  // save call number throwSaveAt throws
    bool throwGet = false;  // Speed's getter throws
    // Host behaviour run by Speed's setter (before it writes) and by beginEdit.
    std::function<void(std::size_t object)> onSet;
    std::function<void()> onBegin;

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
        speed.get = [this, v](std::size_t o) {
            if (throwGet) throw std::runtime_error("get");
            return PropertyValue(v->at(o).speed);
        };
        speed.set = [this, v](std::size_t o, const PropertyValue& x) {
            ++sets;
            if (onSet) onSet(o);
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
        // Each element is an Object (so it expands) with one String child, the tag.
        a->element = [v](std::size_t i) {
            PropertyDesc e;
            e.type = PropertyType::Object;
            e.children = [v, i] {
                PropertyDesc text;
                text.id = "text";
                text.type = PropertyType::String;
                text.get = [v, i](std::size_t o) { return PropertyValue(v->at(o).tags.at(i)); };
                text.set = [v, i](std::size_t o, const PropertyValue& x) {
                    v->at(o).tags.at(i) = std::get<std::string>(x);
                };
                return std::vector<PropertyDesc>{text};
            };
            return e;
        };
        a->move = [v](std::size_t o, std::size_t from, std::size_t to) {
            auto& t = v->at(o).tags;
            const auto f = t.begin() + static_cast<std::ptrdiff_t>(from);
            const auto d = t.begin() + static_cast<std::ptrdiff_t>(to);
            if (from < to) std::rotate(f, f + 1, d + 1);
            else std::rotate(d, f, f + 1);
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
            a->save = [this, v](std::size_t o) {
                if (++saveCalls == throwSaveAt) throw std::runtime_error("save");
                return std::any(v->at(o).tags);
            };
            a->restore = [v](std::size_t o, const std::any& x) {
                v->at(o).tags = std::any_cast<std::vector<std::string>>(x);
            };
        }
        tags.array = a;
        s.properties.push_back(std::move(tags));
        s.beginEdit = [this](const PropertyEdit&) {
            ++begins;
            if (onBegin) onBegin();
        };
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

// Every widget under `w` (depth first) that is a T.
template <class T>
void collectAll(const wb::Widget& w, std::vector<T*>& out) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
        collectAll(*c, out);
    }
}
template <class T>
std::vector<T*> all(const wb::Widget& w) {
    std::vector<T*> out;
    collectAll(w, out);
    return out;
}

// One property ("value") of the given type, its values per object, with an undo stack.
struct ValueFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    wb::PropertyGrid& grid = win.root().add<wb::PropertyGrid>();
    wb::UndoStack stack;
    std::vector<PropertyValue> values;

    ValueFixture(PropertyType type, std::vector<PropertyValue> v, std::vector<wb::EnumItem> items = {})
        : values(std::move(v)) {
        ctx.setPlatform(&platform);
        grid.setSearchVisible(false);
        grid.setUndoStack(&stack);
        PropertyDesc d;
        d.id = "value";
        d.type = type;
        d.meta.alpha = false;
        d.meta.enumItems = std::move(items);
        d.get = [this](std::size_t o) { return values.at(o); };
        d.set = [this](std::size_t o, const PropertyValue& x) { values.at(o) = x; };
        PropertySet s;
        s.objects = values.size();
        s.properties.push_back(std::move(d));
        grid.setProperties(std::move(s));
        ctx.update(0);
    }
    ~ValueFixture() { ctx.setPlatform(nullptr); }

    wb::Widget& editor() {
        wb::PropertyRow* r = grid.rowFor(path("value"));
        REQUIRE(r != nullptr);
        REQUIRE(r->editor() != nullptr);
        return *r->editor();
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void click(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, wb::PointerType::Mouse, p, 0, 0, 0, {}});
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, wb::PointerType::Mouse, p, 0, 0, 0, {}});
        ctx.update(0);
        ctx.update(1);  // past the double-click interval
    }
};

wb::PropertyVector vec(double x, double y, double z) { return wb::PropertyVector{{x, y, z, 0}, 3}; }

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

TEST_CASE("a setter that commits its own edit leaves an entry that undoes it") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    bool once = true;
    f.onSet = [&](std::size_t) {
        if (std::exchange(once, false)) f.grid.setProperties(f.setFor(f.things));  // commits the edit
    };
    f.row("speed").context().apply(PropertyValue(5.0));
    f.ctx.update(0);
    CHECK(f.things[0].speed == 5);
    REQUIRE(f.stack.count() == 1);
    CHECK(f.stack.undoLabel() == "Edit Speed");
    f.stack.undo();
    CHECK(f.things[0].speed == 1);
}

TEST_CASE("an edit with no object both read and set pushes nothing") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    f.throwGet = true;  // no snapshot: nothing could be undone
    f.row("speed").context().apply(PropertyValue(5.0));
    CHECK(f.things[0].speed == 5);
    CHECK(f.stack.count() == 0);
}

TEST_CASE("a push that drops a one-entry redo tail keeps an open edit") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    int host = 0;
    f.stack.push("Host", [&host] { ++host; }, [&host] { --host; });
    f.stack.undo();
    REQUIRE(f.stack.index() == 0);
    REQUIRE(f.stack.count() == 1);
    f.scrub("speed", 3, false);
    REQUIRE(f.grid.editing());
    f.stack.push("Other", [&host] { host += 10; }, [&host] { host -= 10; });  // index +1, count unchanged
    CHECK(f.grid.editing());
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(f.stack.count() == 2);
    CHECK(f.stack.undoLabel() == "Edit Speed");
}

TEST_CASE("setLimit dropping entries keeps an open edit") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    int host = 0;
    for (int i = 0; i < 3; ++i) f.stack.push("Host", [&host] { ++host; }, [&host] { --host; });
    f.scrub("speed", 3, false);
    REQUIRE(f.grid.editing());
    f.stack.setLimit(1);  // drops two applied entries: the index goes down
    CHECK(f.grid.editing());
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(f.stack.undoLabel() == "Edit Speed");
}

TEST_CASE("a push from beginEdit with a one-entry redo tail keeps the edit") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    int host = 0;
    f.stack.push("Host", [&host] { ++host; }, [&host] { --host; });
    f.stack.undo();
    f.onBegin = [&] { f.stack.push("Begin", [&host] { host += 10; }, [&host] { host -= 10; }); };
    f.scrub("speed", 3);
    CHECK(f.begins == 1);
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(f.stack.count() == 2);
    CHECK(f.stack.undoLabel() == "Edit Speed");
    CHECK(f.things[0].speed > 1);
}

TEST_CASE("structural undo and redo carry the element expansion") {
    Fixture f({Thing{.tags = {"a", "b"}}});
    f.show();
    f.row("tags").setExpanded(true);
    f.ctx.update(0);
    const std::vector<std::string> e0{"tags", "0"}, e1{"tags", "1"};
    REQUIRE(f.grid.rowFor(e0) != nullptr);
    f.grid.rowFor(e0)->setExpanded(true);  // "a"
    f.ctx.update(0);
    REQUIRE(f.grid.insertElement(path("tags"), 0));
    f.ctx.update(0);
    CHECK_FALSE(f.grid.rowFor(e0)->expanded());
    CHECK(f.grid.rowFor(e1)->expanded());  // "a" moved to 1
    f.stack.undo();
    f.ctx.update(0);
    REQUIRE(f.things[0].tags == std::vector<std::string>{"a", "b"});
    CHECK(f.grid.rowFor(e0)->expanded());  // "a" is back at 0
    CHECK_FALSE(f.grid.rowFor(e1)->expanded());
    f.stack.redo();
    f.ctx.update(0);
    CHECK_FALSE(f.grid.rowFor(e0)->expanded());
    CHECK(f.grid.rowFor(e1)->expanded());
}

TEST_CASE("undo of a structural Move restores the order and the expansion") {
    Fixture f({Thing{.tags = {"a", "b", "c"}}});
    f.show();
    f.row("tags").setExpanded(true);
    f.ctx.update(0);
    const std::vector<std::string> e0{"tags", "0"}, e2{"tags", "2"};
    f.grid.rowFor(e0)->setExpanded(true);  // "a"
    f.ctx.update(0);
    REQUIRE(f.grid.moveElement(path("tags"), 0, 2));
    f.ctx.update(0);
    CHECK(f.things[0].tags == std::vector<std::string>{"b", "c", "a"});
    CHECK(f.stack.undoLabel() == "Move Tags Element");
    CHECK(f.grid.rowFor(e2)->expanded());
    f.stack.undo();
    f.ctx.update(0);
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b", "c"});
    CHECK(f.grid.rowFor(e0)->expanded());
    CHECK_FALSE(f.grid.rowFor(e2)->expanded());
    f.stack.redo();
    CHECK(f.things[0].tags == std::vector<std::string>{"b", "c", "a"});
}

TEST_CASE("a save that throws after the operations restores and pushes nothing") {
    Fixture f({Thing{.tags = {"a"}}});
    f.show();
    f.throwSaveAt = 2;  // the first save is the snapshot before, the second the one after
    CHECK_THROWS(f.grid.insertElement(path("tags"), 0));
    CHECK(f.things[0].tags == std::vector<std::string>{"a"});
    CHECK(f.ends == std::vector<bool>{false});
    CHECK(f.stack.count() == 0);
}

TEST_CASE("a setter that throws during undo writes every object and keeps the index") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 5}});
    f.show();
    f.scrub("speed", 3);
    const double reached = f.things[0].speed;
    f.onSet = [](std::size_t o) {
        if (o == 0) throw std::runtime_error("set");
    };
    CHECK_THROWS(f.stack.undo());
    CHECK(f.things[0].speed == reached);
    CHECK(f.things[1].speed == 5);  // written despite object 0's error
    CHECK(f.stack.index() == 1);
    f.ctx.update(0);
    CHECK(f.editor<wb::NumberField>("speed").mixed());  // refreshed
    f.onSet = nullptr;
    f.stack.undo();
    CHECK(f.things[0].speed == 1);
    CHECK(f.stack.index() == 0);
}

TEST_CASE("a setter that removes the grid mid-scrub still pushes the entry") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    const wb::Vec2 p0 = f.labelAt("speed"), p1 = f.labelAt("speed", 10), p2 = f.labelAt("speed", 20);
    int calls = 0;
    f.onSet = [&](std::size_t) {
        if (++calls == 2) f.grid.remove();
    };
    f.ptr(PointerAction::Down, p0);
    f.ptr(PointerAction::Move, p1);
    f.ptr(PointerAction::Move, p2);  // removes the grid (f.grid is gone afterwards)
    f.ptr(PointerAction::Up, p2);
    CHECK(f.ends.empty());  // no further hook
    REQUIRE(f.stack.count() == 1);
    const double reached = f.things[0].speed;
    CHECK(reached > 1);
    f.stack.undo();
    CHECK(f.things[0].speed == 1);
    f.stack.redo();
    CHECK(f.things[0].speed == reached);
}

TEST_CASE("a vector component edit on differing objects is one entry") {
    ValueFixture f(PropertyType::Vector, {PropertyValue(vec(1, 2, 3)), PropertyValue(vec(4, 2, 6))});
    std::vector<wb::NumberField*> fields = all<wb::NumberField>(f.editor());
    REQUIRE(fields.size() == 3);
    fields[0]->focus();
    f.type("9");
    f.key(Key::Enter);
    REQUIRE(f.stack.count() == 1);
    f.stack.undo();
    CHECK(std::get<wb::PropertyVector>(f.values[0]).v == vec(1, 2, 3).v);
    CHECK(std::get<wb::PropertyVector>(f.values[1]).v == vec(4, 2, 6).v);
    f.stack.redo();
    CHECK(std::get<wb::PropertyVector>(f.values[0]).v == vec(9, 2, 3).v);
    CHECK(std::get<wb::PropertyVector>(f.values[1]).v == vec(9, 2, 6).v);
}

TEST_CASE("a flag toggle on differing objects is one entry") {
    ValueFixture f(PropertyType::Flags, {PropertyValue(std::int64_t{0b001}), PropertyValue(std::int64_t{0b100})},
                   {{"Static", 0b001}, {"Occluder", 0b010}, {"Navigation", 0b100}});
    f.click(f.editor().bounds().center());
    std::vector<wb::Popup*> popups;
    for (wb::Popup* p : all<wb::Popup>(f.win.overlay()))
        if (p->isOpen()) popups.push_back(p);
    REQUIRE(popups.size() == 1);
    std::vector<wb::Checkbox*> boxes = all<wb::Checkbox>(*popups[0]);
    REQUIRE(boxes.size() == 3);
    f.click(boxes[1]->bounds().center());
    REQUIRE(std::get<std::int64_t>(f.values[0]) == 0b011);
    REQUIRE(f.stack.count() == 1);
    f.stack.undo();
    CHECK(std::get<std::int64_t>(f.values[0]) == 0b001);
    CHECK(std::get<std::int64_t>(f.values[1]) == 0b100);
    f.stack.redo();
    CHECK(std::get<std::int64_t>(f.values[0]) == 0b011);
    CHECK(std::get<std::int64_t>(f.values[1]) == 0b110);
}

TEST_CASE("a colour popup session is one entry") {
    ValueFixture f(PropertyType::Color, {PropertyValue(wb::ColorF{1, 0, 0, 1}), PropertyValue(wb::ColorF{0, 0, 1, 1})});
    auto& cb = dynamic_cast<wb::ColorButton&>(f.editor());
    f.click(cb.bounds().center());
    REQUIRE(cb.isOpen());
    const wb::Rect hue = cb.picker()->hueRect();
    f.click({hue.x + hue.w * 0.5f, hue.center().y});
    f.click({hue.x + hue.w * 0.25f, hue.center().y});
    f.click({590, 790});  // outside: commits
    f.ctx.update(0);
    REQUIRE_FALSE(cb.isOpen());
    CHECK(f.stack.count() == 1);
    f.stack.undo();
    CHECK(std::get<wb::ColorF>(f.values[0]) == wb::ColorF{1, 0, 0, 1});
    CHECK(std::get<wb::ColorF>(f.values[1]) == wb::ColorF{0, 0, 1, 1});
}

TEST_CASE("a typed NumberField commit is one entry") {
    ValueFixture f(PropertyType::Float, {PropertyValue(1.0), PropertyValue(2.0)});
    auto& nf = dynamic_cast<wb::NumberField&>(f.editor());
    nf.focus();
    f.type("7");
    f.key(Key::Enter);
    CHECK(std::get<double>(f.values[0]) == 7);
    REQUIRE(f.stack.count() == 1);
    CHECK(f.stack.undoLabel() == "Edit Value");
    f.stack.undo();
    CHECK(std::get<double>(f.values[0]) == 1);
    CHECK(std::get<double>(f.values[1]) == 2);
}

TEST_CASE("a structural edit whose operation removes the grid still pushes its entry") {
    Fixture f({Thing{.tags = {"a", "b"}}, Thing{.tags = {"c"}}});
    PropertySet s = f.setFor(f.things);
    auto a = std::make_shared<wb::PropertyArray>(*s.properties[2].array);
    const auto insert = a->insert;
    a->insert = [&f, insert](std::size_t o, std::size_t i) {
        insert(o, i);
        if (o == 1) f.grid.remove();  // the last object: every object changed
    };
    s.properties[2].array = a;
    f.grid.setProperties(std::move(s));
    f.ctx.update(0);
    // Appends on every object (the sizes differ).
    f.row("tags").setExpanded(true);
    f.ctx.update(0);
    wb::Button* plus = nullptr;
    for (wb::Button* b : all<wb::Button>(f.row("tags")))
        if (b->text() == "+") plus = b;
    REQUIRE(plus != nullptr);
    const wb::Vec2 at = plus->bounds().center();
    f.ptr(PointerAction::Down, at);
    f.ptr(PointerAction::Up, at);
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b", "new"});
    CHECK(f.things[1].tags == std::vector<std::string>{"c", "new"});
    CHECK(f.ends.empty());  // no further hook after the removal
    REQUIRE(f.stack.count() == 1);
    CHECK(f.stack.undoLabel() == "Add Tags Element");
    f.stack.undo();
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b"});
    CHECK(f.things[1].tags == std::vector<std::string>{"c"});
    f.stack.redo();
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b", "new"});
    CHECK(f.things[1].tags == std::vector<std::string>{"c", "new"});
}

TEST_CASE("structural undo after setProperties switched objects leaves the shown expansion alone") {
    Fixture f({Thing{.tags = {"a", "b"}}});
    std::vector<Thing> others{Thing{.tags = {"x", "y", "z"}}};
    f.show();
    f.row("tags").setExpanded(true);
    f.ctx.update(0);
    const std::vector<std::string> e0{"tags", "0"}, e1{"tags", "1"};
    f.grid.rowFor(e0)->setExpanded(true);
    f.ctx.update(0);
    REQUIRE(f.grid.insertElement({"tags"}, 0));
    f.ctx.update(0);
    REQUIRE(f.grid.rowFor(e1)->expanded());
    f.grid.setProperties(f.setFor(others));
    f.ctx.update(0);
    REQUIRE(f.grid.rowFor(e1)->expanded());
    f.stack.undo();
    f.ctx.update(0);
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b"});
    CHECK(f.grid.rowFor(e1)->expanded());  // the shown objects' elements did not move
    CHECK_FALSE(f.grid.rowFor(e0)->expanded());
    f.stack.redo();
    f.ctx.update(0);
    CHECK(f.grid.rowFor(e1)->expanded());
    CHECK_FALSE(f.grid.rowFor(e0)->expanded());
}

TEST_CASE("the element edits take braced lists of ids") {
    Fixture f({Thing{.tags = {"a", "b"}}});
    f.show();
    CHECK(f.grid.insertElement({"tags"}, 0));
    CHECK(f.grid.moveElement({"tags"}, 0, 2));
    CHECK(f.grid.removeElement({"tags"}, 0));
    CHECK(f.things[0].tags == std::vector<std::string>{"b", "new"});
    CHECK_FALSE(f.grid.insertElement({"speed"}, 0));
}

namespace {

// A grid in no window: a row that goes is deleted at once, and its context with it, for no window
// keeps them until the call is over.
struct LooseGrid : Fixture {
    std::unique_ptr<wb::PropertyGrid> loose = std::make_unique<wb::PropertyGrid>();
    std::vector<bool> ended;  // the grid's own signal
    wb::PropertyEditorContext* edit = nullptr;

    LooseGrid() : Fixture({Thing{.speed = 1, .tags = {"a"}}, Thing{.speed = 2, .tags = {"b"}}}) {
        loose->setUndoStack(&stack);
        loose->onEditEnded([this](const PropertyEdit&, bool c) { ended.push_back(c); });
        loose->setEditor("hook", {.create = [this](wb::Widget& parent, wb::PropertyEditorContext& c) -> wb::Widget& {
            edit = &c;
            return parent.add<wb::Button>("hook");
        }});
        PropertySet set = setFor(things);
        set.properties[0].editor = "hook";
        loose->setProperties(std::move(set));
        REQUIRE(edit != nullptr);
    }
    void lose(bool deleted) {
        if (deleted) loose.reset();
        else loose->setProperties({});
    }
    std::pair<double, double> speeds() const { return {things[0].speed, things[1].speed}; }
};

}  // namespace

TEST_CASE("an edit's own code may delete its property grid or replace its properties, in no window") {
    using wb::PropertyEditorContext;
    constexpr std::pair kBefore{1.0, 2.0}, kSet{5.0, 5.0};
    for (const bool deleted : {false, true}) {
        CAPTURE(deleted);
        SUBCASE("endEdit") {
            using Run = std::function<void(PropertyEditorContext&)>;
            const auto check = [&](bool committed, bool throws, const Run& run) {
                CAPTURE(committed);
                CAPTURE(throws);
                LooseGrid g;
                g.onEnd = [&](const PropertyEdit&, bool) {
                    g.lose(deleted);
                    if (throws) throw std::runtime_error("end");
                };
                if (throws) CHECK_THROWS_WITH(run(*g.edit), "end");
                else run(*g.edit);
                CHECK(g.speeds() == (committed ? kSet : kBefore));
                CHECK(g.ends == std::vector<bool>{committed});
                // The grid that is left ends the edit as it does in a window.
                CHECK(g.ended == (deleted ? std::vector<bool>{} : std::vector<bool>{committed}));
                CHECK(g.stack.canUndo() == (committed && !deleted));
                g.stack.undo();
                CHECK(g.speeds() == (committed && deleted ? kSet : kBefore));
            };
            for (const bool throws : {false, true}) {
                check(true, throws, [](PropertyEditorContext& c) {
                    c.preview(5.0);
                    c.commit();
                });
                check(true, throws, [](PropertyEditorContext& c) { c.apply(5.0); });
                check(false, throws, [](PropertyEditorContext& c) {
                    c.preview(5.0);
                    c.cancel();
                });
            }
        }
        SUBCASE("editEnded") {
            LooseGrid g;
            g.loose->onEditEnded([&](const PropertyEdit&, bool) { g.lose(deleted); });
            g.edit->apply(5.0);
            CHECK(g.speeds() == kSet);
            CHECK(g.ended == std::vector<bool>{true});
        }
        SUBCASE("a cancel's setter") {
            LooseGrid g;
            g.edit->preview(5.0);
            g.onSet = [&](std::size_t o) {
                if (o == 0) g.lose(deleted);
            };
            g.edit->cancel();
            // Only the grid's end cuts a cancel short.
            CHECK(g.speeds() == (deleted ? std::pair{1.0, 5.0} : kBefore));
            CHECK(g.ends == (deleted ? std::vector<bool>{} : std::vector<bool>{false}));
            CHECK(g.ended == (deleted ? std::vector<bool>{} : std::vector<bool>{false}));
        }
        SUBCASE("a value's function") {
            LooseGrid g;
            int asked = 0;
            g.edit->previewEach([&](const PropertyValue& v, std::size_t) {
                ++asked;
                const PropertyValue now = v;
                g.lose(deleted);
                return now;
            });
            CHECK(asked == 1);
            CHECK(g.sets == 0);
        }
        SUBCASE("a setter that throws") {
            LooseGrid g;
            g.onSet = [&](std::size_t) {
                g.lose(deleted);
                throw std::runtime_error("set");
            };
            CHECK_THROWS_WITH(g.edit->apply(5.0), "set");
            CHECK(g.speeds() == kBefore);
        }
        SUBCASE("an array edit's endEdit") {
            for (const bool button : {false, true}) {
                CAPTURE(button);
                LooseGrid g;
                g.onEnd = [&](const PropertyEdit&, bool) { g.lose(deleted); };
                if (button) {
                    wb::Button* plus = nullptr;
                    for (wb::Button* b : all<wb::Button>(*g.loose))
                        if (b->text() == "+") plus = b;
                    REQUIRE(plus != nullptr);
                    plus->clicked.emit();
                } else {
                    CHECK(g.loose->insertElement({"tags"}, 0));
                }
                CHECK(g.things[0].tags.size() == 2);
                CHECK(g.things[1].tags.size() == 2);
                CHECK(g.ends == std::vector<bool>{true});
                CHECK(g.stack.canUndo() == !deleted);
                CHECK(g.ended == (deleted ? std::vector<bool>{} : std::vector<bool>{true}));
            }
        }
    }
}

TEST_CASE("a screen reader's SetText on a text row is one entry, and undo brings the old value back") {
    for (const bool focused : {false, true}) {
        CAPTURE(focused);
        ValueFixture f(PropertyType::String, {PropertyValue(std::string("a")), PropertyValue(std::string("b"))});
        if (focused) f.editor().focus();
        REQUIRE(wb::test::readerSetsText(f.ctx, f.editor(), "new"));
        f.ctx.update(0);
        f.win.clearFocus();
        f.ctx.update(0);
        REQUIRE(f.stack.count() == 1);
        CHECK(f.stack.undoLabel() == "Edit Value");
        CHECK(std::get<std::string>(f.values[1]) == "new");
        f.stack.undo();
        CHECK(std::get<std::string>(f.values[0]) == "a");
        CHECK(std::get<std::string>(f.values[1]) == "b");
        CHECK(f.stack.count() == 1);
    }
}
