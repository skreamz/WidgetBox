// PropertyGrid (include/widgetbox/property_grid.hpp): nested objects and arrays: expansion, add,
// remove, reorder (the row menu and the element grip), paging, the depth limit and errors from
// children(), size and element.
#include <doctest/doctest.h>

#include <algorithm>
#include <any>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// A 600 x 800 window: a 40-unit drag source panel on top, the grid below.

namespace {

using wb::DropAction;
using wb::Key;
using wb::PointerAction;
using wb::PropertyDesc;
using wb::PropertyEdit;
using wb::PropertySet;
using wb::PropertyType;
using wb::PropertyValue;

using Path = std::vector<std::string>;

template <class... S>
Path path(S... s) {
    return Path{std::string(s)...};
}

struct Light {
    double intensity = 1;
    wb::ColorF color{1, 1, 1, 1};
};

struct Thing {
    std::vector<std::string> tags{};
    std::vector<std::string> aliases{};
    Light light{};
    std::vector<Light> lights{};
    double scale = 1;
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

// Whether `w` and its ancestors up to `root` are visible.
bool shown(const wb::Widget& w, const wb::Widget& root) {
    for (const wb::Widget* p = &w; p && p != &root; p = p->parent())
        if (!p->visible()) return false;
    return true;
}
// The shown Label under `w` tagged `tag`, or null.
wb::Label* taggedLabel(const wb::Widget& w, const std::string& tag) {
    for (wb::Label* l : all<wb::Label>(w))
        if (l->tag() == tag && shown(*l, w)) return l;
    return nullptr;
}
// The shown Button under `w` showing `text`, or null.
wb::Button* button(const wb::Widget& w, const std::string& text) {
    for (wb::Button* b : all<wb::Button>(w))
        if (b->text() == text && shown(*b, w)) return b;
    return nullptr;
}

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::Panel& source = col.add<wb::Panel>();
    wb::PropertyGrid& grid = col.add<wb::PropertyGrid>();
    std::vector<Thing> things;

    // What the host saw.
    int childrenCalls = 0, sizeCalls = 0, elementCalls = 0;
    std::vector<std::pair<std::size_t, std::size_t>> inserts, removes;
    std::vector<std::tuple<std::size_t, std::size_t, std::size_t>> moves;
    std::vector<PropertyEdit> begins;
    std::vector<bool> ends;
    std::vector<std::pair<PropertyEdit, bool>> gridEnded;
    // Host behaviour.
    bool fixedSize = false;
    std::function<void()> onEnd;
    // Arrays with save and restore (and a save that throws), an operation hook that may throw,
    // and element rows whose acceptDrop counts its asks (refusing every drag).
    bool snapshots = false, throwSave = false, askDrops = false;
    std::function<void(std::size_t object)> onOp;
    int restores = 0, acceptAsks = 0;

    explicit Fixture(std::vector<Thing> t) : things(std::move(t)) {
        ctx.setPlatform(&platform);
        source.layout().minSize = {0, 40};
        grid.layout().stretch = 1;
        grid.setSearchVisible(false);
        grid.onEditEnded([this](const PropertyEdit& e, bool c) { gridEnded.emplace_back(e, c); });
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    // A Light's children, for the light at(o).
    std::vector<PropertyDesc> lightChildren(const std::function<Light&(std::size_t)>& at) {
        std::vector<PropertyDesc> out;
        PropertyDesc intensity;
        intensity.id = "intensity";
        intensity.type = PropertyType::Float;
        intensity.get = [at](std::size_t o) { return PropertyValue(at(o).intensity); };
        intensity.set = [at](std::size_t o, const PropertyValue& v) { at(o).intensity = std::get<double>(v); };
        out.push_back(std::move(intensity));
        PropertyDesc color;
        color.id = "color";
        color.type = PropertyType::Color;
        color.get = [at](std::size_t o) { return PropertyValue(at(o).color); };
        color.set = [at](std::size_t o, const PropertyValue& v) { at(o).color = std::get<wb::ColorF>(v); };
        out.push_back(std::move(color));
        return out;
    }
    PropertyDesc lightDesc(std::string id, std::function<Light&(std::size_t)> at) {
        PropertyDesc d;
        d.id = std::move(id);
        d.type = PropertyType::Object;
        d.children = [this, at] {
            ++childrenCalls;
            return lightChildren(at);
        };
        return d;
    }

    // The structural operations of a vector member, logged.
    template <class E>
    void operations(wb::PropertyArray& a, std::vector<E> Thing::*member) {
        a.size = [this, member](std::size_t o) {
            ++sizeCalls;
            return (things.at(o).*member).size();
        };
        if (fixedSize) return;
        if (snapshots) {
            a.save = [this, member](std::size_t o) {
                if (throwSave) throw std::runtime_error("no save");
                return std::any(things.at(o).*member);
            };
            a.restore = [this, member](std::size_t o, const std::any& v) {
                ++restores;
                things.at(o).*member = std::any_cast<std::vector<E>>(v);
            };
        }
        a.insert = [this, member](std::size_t o, std::size_t i) {
            if (onOp) onOp(o);
            inserts.emplace_back(o, i);
            auto& v = things.at(o).*member;
            v.insert(v.begin() + static_cast<std::ptrdiff_t>(i), E{});
        };
        a.remove = [this, member](std::size_t o, std::size_t i) {
            if (onOp) onOp(o);
            removes.emplace_back(o, i);
            auto& v = things.at(o).*member;
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
        };
        a.move = [this, member](std::size_t o, std::size_t from, std::size_t to) {
            if (onOp) onOp(o);
            moves.emplace_back(o, from, to);
            auto& v = things.at(o).*member;
            const auto b = v.begin();
            if (from < to)
                std::rotate(b + static_cast<std::ptrdiff_t>(from), b + static_cast<std::ptrdiff_t>(from) + 1,
                            b + static_cast<std::ptrdiff_t>(to) + 1);
            else
                std::rotate(b + static_cast<std::ptrdiff_t>(to), b + static_cast<std::ptrdiff_t>(from),
                            b + static_cast<std::ptrdiff_t>(from) + 1);
        };
    }

    PropertyDesc stringArray(std::string id, std::vector<std::string> Thing::*member) {
        auto a = std::make_shared<wb::PropertyArray>();
        operations(*a, member);
        a->element = [this, member](std::size_t i) {
            ++elementCalls;
            PropertyDesc d;
            d.id = "ignored";
            d.type = PropertyType::String;
            d.get = [this, i, member](std::size_t o) { return PropertyValue((things.at(o).*member).at(i)); };
            d.set = [this, i, member](std::size_t o, const PropertyValue& v) {
                (things.at(o).*member).at(i) = std::get<std::string>(v);
            };
            if (askDrops)
                d.meta.acceptDrop = [this](const wb::DragEvent&) -> std::optional<PropertyValue> {
                    ++acceptAsks;
                    return std::nullopt;
                };
            return d;
        };
        PropertyDesc d;
        d.id = std::move(id);
        d.type = PropertyType::Array;
        d.array = a;
        return d;
    }
    PropertyDesc tagsDesc() { return stringArray("tags", &Thing::tags); }
    PropertyDesc lightsDesc() {
        auto a = std::make_shared<wb::PropertyArray>();
        operations(*a, &Thing::lights);
        a->element = [this](std::size_t i) {
            ++elementCalls;
            PropertyDesc d = lightDesc("x", [this, i](std::size_t o) -> Light& { return things.at(o).lights.at(i); });
            d.label = "Light " + std::to_string(i);
            return d;
        };
        PropertyDesc d;
        d.id = "lights";
        d.type = PropertyType::Array;
        d.array = a;
        return d;
    }
    PropertyDesc scaleDesc() {
        PropertyDesc d;
        d.id = "scale";
        d.type = PropertyType::Float;
        d.get = [this](std::size_t o) { return PropertyValue(things.at(o).scale); };
        d.set = [this](std::size_t o, const PropertyValue& v) {
            things.at(o).scale = std::get<double>(v);
            things.at(o).tags.push_back("grown");  // a setter that also resizes the array
        };
        return d;
    }
    std::vector<PropertyDesc> descs() {
        std::vector<PropertyDesc> out;
        out.push_back(tagsDesc());
        out.push_back(lightDesc("light", [this](std::size_t o) -> Light& { return things.at(o).light; }));
        out.push_back(lightsDesc());
        out.push_back(scaleDesc());
        return out;
    }
    PropertySet set(std::vector<PropertyDesc> props) {
        PropertySet s;
        s.objects = things.size();
        s.properties = std::move(props);
        s.beginEdit = [this](const PropertyEdit& e) { begins.push_back(e); };
        s.endEdit = [this](const PropertyEdit&, bool c) {
            ends.push_back(c);
            if (onEnd) onEnd();
        };
        return s;
    }
    void show(std::vector<PropertyDesc> props) {
        grid.setProperties(set(std::move(props)));
        ctx.update(0);
    }
    void show() { show(descs()); }

    wb::PropertyRow& row(const Path& p) {
        wb::PropertyRow* r = grid.rowFor(p);
        REQUIRE(r != nullptr);
        return *r;
    }
    void expand(const Path& p) {
        row(p).setExpanded(true);
        ctx.update(0);
    }

    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, int b = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, b, 0, 0, {}});
        ctx.update(0);
    }
    void click(wb::Vec2 p, int b = 0) {
        ptr(PointerAction::Down, p, b);
        ptr(PointerAction::Up, p, b);
        ctx.update(1);  // past the double-click interval
    }
    wb::Vec2 labelAt(const Path& p) {
        const wb::Rect b = row(p).nameLabel()->bounds();
        return {b.x + 10, b.center().y};
    }

    wb::MenuItem* menuItem(const std::string& text) {
        wb::MenuItem* found = nullptr;
        for (wb::MenuItem* it : all<wb::MenuItem>(win.overlay()))
            if (it->text() == text) found = it;
        return found;
    }
    // Opens the row menu on the row's name.
    void openMenu(const Path& p) { click(labelAt(p), 2); }
    // Opens the row menu on the row's name and clicks the item `text`.
    void menu(const Path& p, const std::string& text) {
        openMenu(p);
        wb::MenuItem* it = menuItem(text);
        REQUIRE(it != nullptr);
        REQUIRE(it->enabled());
        click(it->bounds().center());
    }
    // The count label of an array row ("N elements").
    std::string count(const Path& p) {
        wb::Label* l = taggedLabel(row(p), "property-note");
        REQUIRE(l != nullptr);
        return l->text();
    }
};

Thing tagged(std::vector<std::string> tags) {
    Thing t;
    t.tags = std::move(tags);
    return t;
}
Thing lit(std::size_t lights) {
    Thing t;
    for (std::size_t i = 0; i < lights; ++i) t.lights.push_back(Light{static_cast<double>(i), {}});
    return t;
}

}  // namespace

TEST_CASE("an object row expands to its children and reads them only then") {
    Fixture f({Thing{}});
    f.show();
    wb::PropertyRow& light = f.row(path("light"));
    CHECK(light.expandable());
    CHECK(light.focusable());
    CHECK_FALSE(light.expanded());
    CHECK(f.childrenCalls == 0);
    CHECK(f.grid.rowFor(path("light", "intensity")) == nullptr);
    f.grid.refresh();
    CHECK(f.childrenCalls == 0);

    f.expand(path("light"));
    CHECK(f.childrenCalls == 1);
    wb::PropertyRow& intensity = f.row(path("light", "intensity"));
    CHECK(intensity.depth() == 1);
    CHECK(intensity.nameLabel()->text() == "Intensity");
    auto* nf = dynamic_cast<wb::NumberField*>(intensity.editor());
    REQUIRE(nf != nullptr);
    CHECK(nf->value() == 1);
    // Indented below its parent.
    CHECK(intensity.nameLabel()->bounds().x >= light.nameLabel()->bounds().x);
    CHECK(intensity.bounds().y > light.bounds().y);
    // Editing a child writes the nested member.
    intensity.context().apply(PropertyValue(4.0));
    CHECK(f.things[0].light.intensity == 4);
    f.grid.refresh();
    CHECK(f.childrenCalls == 1);

    // Collapsing hides the children.
    light.setExpanded(false);
    f.ctx.update(0);
    CHECK(f.grid.rowFor(path("light", "intensity")) == nullptr);
}

TEST_CASE("an array shows its size and elements and + appends to every object") {
    Fixture f({tagged({"a", "b"}), tagged({"c", "d"})});
    f.show();
    CHECK(f.count(path("tags")) == "2 elements");
    CHECK(f.elementCalls == 0);  // elements are read only when expanded
    f.expand(path("tags"));
    CHECK(f.elementCalls == 2);
    wb::PropertyRow& e0 = f.row(path("tags", "0"));
    CHECK(e0.depth() == 1);
    CHECK(e0.desc().id == "0");
    CHECK(e0.nameLabel()->text() == "Element 0");
    CHECK(f.row(path("tags", "1")).nameLabel()->text() == "Element 1");
    auto* tf = dynamic_cast<wb::TextField*>(e0.editor());
    REQUIRE(tf != nullptr);
    CHECK(tf->text().empty());  // "a" and "c": mixed
    CHECK(e0.context().mixed());
    CHECK(f.grid.rowFor(path("tags", "2")) == nullptr);

    wb::Button* plus = button(f.row(path("tags")), "+");
    REQUIRE(plus != nullptr);
    f.click(plus->bounds().center());
    using P = std::pair<std::size_t, std::size_t>;
    CHECK(f.inserts == std::vector<P>{{0, 2}, {1, 2}});
    REQUIRE(f.begins.size() == 1);
    CHECK(f.begins[0].kind == PropertyEdit::Kind::Insert);
    CHECK(f.begins[0].label == "Add Tags Element");
    CHECK(f.begins[0].path == path("tags"));
    CHECK(f.ends == std::vector<bool>{true});
    REQUIRE(f.gridEnded.size() == 1);
    CHECK(f.gridEnded[0].first.kind == PropertyEdit::Kind::Insert);
    CHECK(f.gridEnded[0].second);
    CHECK(f.count(path("tags")) == "3 elements");
    CHECK(f.things[0].tags.size() == 3);
    CHECK(f.things[1].tags.size() == 3);
    CHECK(f.grid.rowFor(path("tags", "2")) != nullptr);

    // The public calls refuse what is out of range.
    CHECK_FALSE(f.grid.insertElement(path("tags"), 4));
    CHECK_FALSE(f.grid.removeElement(path("tags"), 3));
    CHECK_FALSE(f.grid.moveElement(path("tags"), 0, 3));
    CHECK_FALSE(f.grid.insertElement(path("nothing"), 0));
    CHECK_FALSE(f.grid.insertElement(path("scale"), 0));
    CHECK(f.begins.size() == 1);
    CHECK(f.grid.insertElement(path("tags"), 3));
    CHECK(f.count(path("tags")) == "4 elements");
}

TEST_CASE("the element menu inserts, removes and moves") {
    Fixture f({tagged({"a", "b", "c"}), tagged({"d", "e", "f"})});
    f.show();
    f.expand(path("tags"));
    using P = std::pair<std::size_t, std::size_t>;
    using M = std::tuple<std::size_t, std::size_t, std::size_t>;

    f.openMenu(path("tags", "0"));
    REQUIRE(f.menuItem("Insert Element Above") != nullptr);
    REQUIRE(f.menuItem("Remove Element") != nullptr);
    REQUIRE(f.menuItem("Move Up") != nullptr);
    REQUIRE(f.menuItem("Move Down") != nullptr);
    CHECK_FALSE(f.menuItem("Move Up")->enabled());  // the first element
    CHECK(f.menuItem("Move Down")->enabled());
    CHECK(f.menuItem("Add Element") == nullptr);
    f.key(Key::Escape);

    f.menu(path("tags", "0"), "Remove Element");
    CHECK(f.removes == std::vector<P>{{0, 0}, {1, 0}});
    REQUIRE(f.begins.size() == 1);
    CHECK(f.begins[0].kind == PropertyEdit::Kind::Remove);
    CHECK(f.begins[0].label == "Remove Tags Element");
    CHECK(f.things[0].tags == std::vector<std::string>{"b", "c"});
    CHECK(f.count(path("tags")) == "2 elements");
    CHECK(f.grid.rowFor(path("tags", "2")) == nullptr);

    f.menu(path("tags", "0"), "Move Down");
    CHECK(f.moves == std::vector<M>{{0, 0, 1}, {1, 0, 1}});
    REQUIRE(f.begins.size() == 2);
    CHECK(f.begins[1].kind == PropertyEdit::Kind::Move);
    CHECK(f.begins[1].label == "Move Tags Element");
    CHECK(f.things[0].tags == std::vector<std::string>{"c", "b"});
    CHECK(f.things[1].tags == std::vector<std::string>{"f", "e"});

    f.openMenu(path("tags", "1"));
    REQUIRE(f.menuItem("Move Down") != nullptr);
    CHECK_FALSE(f.menuItem("Move Down")->enabled());  // the last element
    f.key(Key::Escape);
    f.menu(path("tags", "1"), "Move Up");
    CHECK(f.moves.back() == M{1, 1, 0});
    CHECK(f.things[0].tags == std::vector<std::string>{"b", "c"});

    f.menu(path("tags", "1"), "Insert Element Above");
    CHECK(f.inserts == std::vector<P>{{0, 1}, {1, 1}});
    CHECK(f.things[0].tags == std::vector<std::string>{"b", "", "c"});
    CHECK(f.begins.back().label == "Add Tags Element");

    f.menu(path("tags"), "Add Element");
    CHECK(f.inserts.back() == P{1, 3});
    CHECK(f.count(path("tags")) == "4 elements");
    CHECK(f.ends == std::vector<bool>(f.begins.size(), true));
}

TEST_CASE("dragging an element's grip reorders it") {
    CHECK(wb::kPropertyElementFormat == "widgetbox/property-element");
    Fixture f({tagged({"a", "b", "c"}), tagged({"d", "e", "f"})});
    f.show();
    f.expand(path("tags"));
    const std::optional<wb::Rect> grip = f.row(path("tags", "2")).grip();
    REQUIRE(grip.has_value());
    CHECK_FALSE(f.row(path("tags")).grip().has_value());  // the array row itself has none
    const wb::Vec2 from = grip->center();
    const wb::Rect target = f.row(path("tags", "0")).bounds();
    const wb::Vec2 above{target.x + target.w * 0.5f, target.y + 2};  // the upper half of element 0
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x, from.y - 10});
    CHECK(f.ctx.dragActive());
    f.ptr(PointerAction::Move, above);
    f.ptr(PointerAction::Up, above);
    CHECK_FALSE(f.ctx.dragActive());
    using M = std::tuple<std::size_t, std::size_t, std::size_t>;
    CHECK(f.moves == std::vector<M>{{0, 2, 0}, {1, 2, 0}});
    REQUIRE(f.begins.size() == 1);
    CHECK(f.begins[0].kind == PropertyEdit::Kind::Move);
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(f.things[0].tags == std::vector<std::string>{"c", "a", "b"});
    CHECK(f.things[1].tags == std::vector<std::string>{"f", "d", "e"});

    // Dropped below the last element: element 0 goes to the end.
    const wb::Vec2 from0 = f.row(path("tags", "0")).grip()->center();
    const wb::Rect last = f.row(path("tags", "2")).bounds();
    const wb::Vec2 below{last.x + last.w * 0.5f, last.y + last.h - 2};
    f.ptr(PointerAction::Down, from0);
    f.ptr(PointerAction::Move, {from0.x, from0.y + 10});
    f.ptr(PointerAction::Move, below);
    f.ptr(PointerAction::Up, below);
    CHECK(f.moves.back() == M{1, 0, 2});
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b", "c"});

    // A drop where the element already is moves nothing.
    const std::size_t before = f.moves.size();
    const wb::Vec2 from1 = f.row(path("tags", "1")).grip()->center();
    f.ptr(PointerAction::Down, from1);
    f.ptr(PointerAction::Move, {from1.x, from1.y + 6});
    CHECK(f.ctx.dragActive());
    f.ptr(PointerAction::Up, {from1.x, from1.y + 6});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.moves.size() == before);
    CHECK(f.begins.size() == 2);
}

TEST_CASE("arrays of different sizes show their size as mixed and hide the elements") {
    Fixture f({tagged({"a", "b"}), tagged({"c", "d", "e"})});
    f.show();
    CHECK(f.count(path("tags")) == "\u2014 elements");
    CHECK(f.row(path("tags")).context().mixed());
    f.expand(path("tags"));
    CHECK(f.elementCalls == 0);
    CHECK(f.grid.rowFor(path("tags", "0")) == nullptr);
    wb::Label* note = nullptr;
    for (wb::Label* l : all<wb::Label>(f.grid.scrollArea()))
        if (l->text() == "Arrays differ in size") note = l;
    REQUIRE(note != nullptr);
    CHECK(note->tag() == "property-note");
    CHECK(note->bounds().y > f.row(path("tags")).bounds().y);
    // The public calls refuse arrays of different sizes.
    CHECK_FALSE(f.grid.insertElement(path("tags"), 0));
    CHECK_FALSE(f.grid.removeElement(path("tags"), 0));
    CHECK_FALSE(f.grid.moveElement(path("tags"), 0, 1));

    wb::Button* plus = button(f.row(path("tags")), "+");
    REQUIRE(plus != nullptr);
    f.click(plus->bounds().center());
    using P = std::pair<std::size_t, std::size_t>;
    CHECK(f.inserts == std::vector<P>{{0, 2}, {1, 3}});
    CHECK(f.things[0].tags.size() == 3);
    CHECK(f.things[1].tags.size() == 4);
    CHECK(f.count(path("tags")) == "\u2014 elements");

    // Once they agree the elements show and the note goes.
    f.things[1].tags.pop_back();
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(f.count(path("tags")) == "3 elements");
    CHECK(f.grid.rowFor(path("tags", "2")) != nullptr);
    for (wb::Label* l : all<wb::Label>(f.grid.scrollArea())) CHECK(l->text() != "Arrays differ in size");
}

TEST_CASE("element expansion follows elements through insert, remove and move") {
    Fixture f({lit(2)});
    f.show();
    f.expand(path("lights"));
    CHECK(f.row(path("lights", "0")).nameLabel()->text() == "Light 0");
    f.expand(path("lights", "1"));
    CHECK(f.grid.rowFor(path("lights", "1", "intensity")) != nullptr);

    REQUIRE(f.grid.insertElement(path("lights"), 0));
    f.ctx.update(0);
    CHECK_FALSE(f.row(path("lights", "0")).expanded());
    CHECK_FALSE(f.row(path("lights", "1")).expanded());
    CHECK(f.row(path("lights", "2")).expanded());  // the old element 1
    auto* nf = dynamic_cast<wb::NumberField*>(f.row(path("lights", "2", "intensity")).editor());
    REQUIRE(nf != nullptr);
    CHECK(nf->value() == 1);  // its intensity, read through the new index
    CHECK(f.grid.rowFor(path("lights", "1", "intensity")) == nullptr);

    REQUIRE(f.grid.moveElement(path("lights"), 2, 0));
    f.ctx.update(0);
    CHECK(f.row(path("lights", "0")).expanded());
    CHECK_FALSE(f.row(path("lights", "2")).expanded());
    CHECK(f.things[0].lights[0].intensity == 1);

    f.expand(path("lights", "2"));
    REQUIRE(f.grid.removeElement(path("lights"), 1));
    f.ctx.update(0);
    CHECK(f.row(path("lights", "0")).expanded());
    CHECK(f.row(path("lights", "1")).expanded());  // the old element 2
    CHECK(f.grid.rowFor(path("lights", "2")) == nullptr);
    REQUIRE(f.grid.removeElement(path("lights"), 0));
    f.ctx.update(0);
    CHECK(f.row(path("lights", "0")).expanded());
    // Collapsing and expanding the array keeps the elements' expansion.
    f.row(path("lights")).setExpanded(false);
    f.ctx.update(0);
    f.expand(path("lights"));
    CHECK(f.row(path("lights", "0")).expanded());
}

TEST_CASE("an array of 100000 elements shows its first page and reads no more") {
    Fixture f({Thing{}});
    int sizes = 0;
    auto a = std::make_shared<wb::PropertyArray>();
    a->size = [&](std::size_t) {
        ++sizes;
        return std::size_t{100000};
    };
    a->element = [&](std::size_t i) {
        ++f.elementCalls;
        PropertyDesc d;
        d.type = PropertyType::Int;
        d.get = [i](std::size_t) { return PropertyValue(static_cast<std::int64_t>(i)); };
        return d;
    };
    PropertyDesc big;
    big.id = "big";
    big.type = PropertyType::Array;
    big.array = a;
    f.show({big});
    CHECK(f.count(path("big")) == "100000 elements");
    f.expand(path("big"));
    CHECK(f.elementCalls <= static_cast<int>(wb::PropertyGrid::kArrayPage));
    CHECK(f.grid.rowFor(path("big", "99")) != nullptr);
    CHECK(f.grid.rowFor(path("big", "100")) == nullptr);
    f.grid.refresh();
    CHECK(f.elementCalls <= 100);
    wb::Button* more = button(f.grid.scrollArea(), "Show 100 more");
    REQUIRE(more != nullptr);
    f.grid.scrollArea().scrollToChild(*more);
    f.ctx.update(0);
    f.click(more->bounds().center());
    CHECK(f.elementCalls <= 200);
    CHECK(f.grid.rowFor(path("big", "199")) != nullptr);
    CHECK(f.grid.rowFor(path("big", "200")) == nullptr);
    CHECK(f.grid.scrollArea().children().size() == 1 + 200 + 1);  // the array, its rows, the button
    CHECK(sizes < 10);
}

TEST_CASE("an object that contains itself stops at the depth limit") {
    Fixture f({Thing{}});
    std::function<PropertyDesc()> node = [&] {
        PropertyDesc d;
        d.id = "next";
        d.type = PropertyType::Object;
        d.children = [&] {
            ++f.childrenCalls;
            return std::vector<PropertyDesc>{node()};
        };
        return d;
    };
    f.show({node()});
    Path p = path("next");
    for (int level = 0; level < 40; ++level) {
        wb::PropertyRow* r = f.grid.rowFor(p);
        if (!r) break;
        r->setExpanded(true);
        f.ctx.update(0);
        p.push_back("next");
    }
    // Depths 0 .. 31: 32 levels; the deepest is not expandable and shows the ellipsis.
    CHECK(f.childrenCalls == wb::PropertyGrid::kMaxDepth - 1);
    Path deepest(static_cast<std::size_t>(wb::PropertyGrid::kMaxDepth), "next");
    wb::PropertyRow& last = f.row(deepest);
    CHECK(last.depth() == static_cast<std::size_t>(wb::PropertyGrid::kMaxDepth - 1));
    CHECK_FALSE(last.expandable());
    CHECK_FALSE(last.focusable());
    wb::Label* dots = taggedLabel(last, "property-note");
    REQUIRE(dots != nullptr);
    CHECK(dots->text() == "\u2026");
    deepest.push_back("next");
    CHECK(f.grid.rowFor(deepest) == nullptr);
    f.grid.rebuild();
    CHECK(f.childrenCalls == 2 * (wb::PropertyGrid::kMaxDepth - 1));
}

TEST_CASE("a setter that resizes an array rebuilds its rows") {
    Fixture f({tagged({"a", "b"})});
    f.show();
    f.expand(path("tags"));
    CHECK(f.grid.rowFor(path("tags", "2")) == nullptr);
    f.row(path("scale")).context().apply(PropertyValue(2.0));
    f.ctx.update(0);
    CHECK(f.things[0].tags.size() == 3);
    CHECK(f.count(path("tags")) == "3 elements");
    wb::PropertyRow& grown = f.row(path("tags", "2"));
    auto* tf = dynamic_cast<wb::TextField*>(grown.editor());
    REQUIRE(tf != nullptr);
    CHECK(tf->text() == "grown");
    // Collapsed, the count still follows.
    f.row(path("tags")).setExpanded(false);
    f.ctx.update(0);
    f.row(path("scale")).context().apply(PropertyValue(3.0));
    CHECK(f.count(path("tags")) == "4 elements");
}

TEST_CASE("a fixed-size array offers no add, remove or move") {
    Fixture f({tagged({"a", "b"})});
    f.fixedSize = true;
    f.show();
    CHECK(button(f.row(path("tags")), "+") == nullptr);
    CHECK(f.count(path("tags")) == "2 elements");
    f.openMenu(path("tags"));
    CHECK(f.menuItem("Add Element") == nullptr);
    f.key(Key::Escape);
    f.expand(path("tags"));
    CHECK_FALSE(f.row(path("tags", "0")).grip().has_value());
    f.openMenu(path("tags", "0"));
    CHECK(f.menuItem("Copy") != nullptr);
    CHECK(f.menuItem("Insert Element Above") == nullptr);
    CHECK(f.menuItem("Remove Element") == nullptr);
    CHECK(f.menuItem("Move Up") == nullptr);
    CHECK(f.menuItem("Move Down") == nullptr);
    f.key(Key::Escape);
    CHECK_FALSE(f.grid.insertElement(path("tags"), 0));
    CHECK_FALSE(f.grid.removeElement(path("tags"), 0));
    CHECK_FALSE(f.grid.moveElement(path("tags"), 0, 1));
    CHECK(f.begins.empty());
    // The elements still edit.
    f.row(path("tags", "1")).context().apply(PropertyValue(std::string("z")));
    CHECK(f.things[0].tags[1] == "z");
}

TEST_CASE("a read-only grid offers no structural edit") {
    Fixture f({tagged({"a", "b"})});
    f.show();
    f.grid.setReadOnly(true);
    f.expand(path("tags"));
    wb::Button* plus = button(f.row(path("tags")), "+");
    REQUIRE(plus != nullptr);
    CHECK_FALSE(plus->enabled());
    CHECK_FALSE(f.row(path("tags", "0")).grip().has_value());
    CHECK_FALSE(f.grid.insertElement(path("tags"), 0));
    f.openMenu(path("tags", "0"));
    REQUIRE(f.menuItem("Remove Element") != nullptr);
    CHECK_FALSE(f.menuItem("Remove Element")->enabled());
    f.key(Key::Escape);
    CHECK(f.begins.empty());
}

TEST_CASE("a structural edit commits the open edit first") {
    Fixture f({tagged({"a", "b"})});
    f.show();
    f.expand(path("tags"));
    wb::PropertyEditorContext& c = f.row(path("tags", "0")).context();
    c.begin();
    c.preview(PropertyValue(std::string("x")));
    CHECK(f.grid.editing());
    REQUIRE(f.grid.insertElement(path("tags"), 0));
    CHECK_FALSE(f.grid.editing());
    REQUIRE(f.begins.size() == 2);
    CHECK(f.begins[0].kind == PropertyEdit::Kind::Value);
    CHECK(f.begins[1].kind == PropertyEdit::Kind::Insert);
    CHECK(f.ends == std::vector<bool>{true, true});
    CHECK(f.things[0].tags == std::vector<std::string>{"", "x", "b"});
}

TEST_CASE("a throwing children, size or element shows its error in the row") {
    Fixture f({tagged({"a"})});
    PropertyDesc obj;
    obj.id = "broken";
    obj.type = PropertyType::Object;
    obj.children = []() -> std::vector<PropertyDesc> { throw std::runtime_error("no kids"); };
    bool sizeThrows = true;
    auto sized = std::make_shared<wb::PropertyArray>();
    sized->size = [&](std::size_t) -> std::size_t {
        if (sizeThrows) throw std::runtime_error("no size");
        return 1;
    };
    sized->element = [](std::size_t) {
        PropertyDesc d;
        d.type = PropertyType::Int;
        d.get = [](std::size_t) { return PropertyValue(7); };
        return d;
    };
    PropertyDesc arr;
    arr.id = "sized";
    arr.type = PropertyType::Array;
    arr.array = sized;
    auto elems = std::make_shared<wb::PropertyArray>();
    elems->size = [](std::size_t) { return std::size_t{2}; };
    elems->element = [](std::size_t) -> PropertyDesc { throw std::runtime_error("no element"); };
    PropertyDesc arr2;
    arr2.id = "elems";
    arr2.type = PropertyType::Array;
    arr2.array = elems;
    f.show({obj, arr, arr2});

    // size: shown at once (the count reads it).
    wb::Label* e = taggedLabel(f.row(path("sized")), "property-error");
    REQUIRE(e != nullptr);
    CHECK(e->text() == "Error: no size");
    f.expand(path("sized"));
    CHECK(f.grid.rowFor(path("sized", "0")) == nullptr);
    sizeThrows = false;
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(taggedLabel(f.row(path("sized")), "property-error") == nullptr);
    CHECK(f.count(path("sized")) == "1 element");
    CHECK(f.grid.rowFor(path("sized", "0")) != nullptr);

    // children(): when expanded.
    CHECK(taggedLabel(f.row(path("broken")), "property-error") == nullptr);
    f.expand(path("broken"));
    e = taggedLabel(f.row(path("broken")), "property-error");
    REQUIRE(e != nullptr);
    CHECK(e->text() == "Error: no kids");
    CHECK(f.grid.scrollArea().children()[1].get() == f.grid.rowFor(path("sized")));

    // element(): when expanded, no element rows.
    f.expand(path("elems"));
    e = taggedLabel(f.row(path("elems")), "property-error");
    REQUIRE(e != nullptr);
    CHECK(e->text() == "Error: no element");
    CHECK(f.grid.rowFor(path("elems", "0")) == nullptr);
    CHECK(taggedLabel(f.row(path("elems")), "property-note") == nullptr);
}

TEST_CASE("a filter searches an array's first page") {
    Fixture f({lit(2)});
    f.show();
    f.grid.setFilterText("intens");
    f.ctx.update(0);
    // The arrays and objects that hold a match show expanded for the filter only.
    CHECK(f.grid.rowFor(path("light", "intensity")) != nullptr);
    CHECK(f.grid.rowFor(path("lights", "0", "intensity")) != nullptr);
    CHECK(f.grid.rowFor(path("lights", "1", "intensity")) != nullptr);
    CHECK(f.grid.rowFor(path("lights", "0", "color")) == nullptr);
    CHECK(f.grid.rowFor(path("tags")) == nullptr);
    CHECK_FALSE(f.row(path("lights")).expanded());
    f.grid.setFilterText("");
    f.ctx.update(0);
    CHECK(f.grid.rowFor(path("lights", "0")) == nullptr);

    // Only the first page of a large array is searched.
    auto a = std::make_shared<wb::PropertyArray>();
    a->size = [](std::size_t) { return std::size_t{100000}; };
    a->element = [&](std::size_t i) {
        ++f.elementCalls;
        PropertyDesc d;
        d.type = PropertyType::Int;
        d.get = [i](std::size_t) { return PropertyValue(static_cast<std::int64_t>(i)); };
        return d;
    };
    PropertyDesc big;
    big.id = "big";
    big.type = PropertyType::Array;
    big.array = a;
    f.show({big});
    f.elementCalls = 0;
    f.grid.setFilterText("Element 5");
    f.ctx.update(0);
    CHECK(f.grid.rowFor(path("big", "5")) != nullptr);
    CHECK(f.grid.rowFor(path("big", "50")) != nullptr);
    CHECK(f.grid.rowFor(path("big", "500")) == nullptr);
    CHECK(f.elementCalls <= 100);
    CHECK(button(f.grid.scrollArea(), "Show 100 more") == nullptr);
}

TEST_CASE("removing the grid from a structural edit's endEdit is safe") {
    Fixture f({tagged({"a", "b"})});
    f.show();
    f.expand(path("tags"));
    f.source.remove();
    f.ctx.update(0);
    REQUIRE(f.col.children().size() == 1);
    f.onEnd = [&] { f.grid.remove(); };
    const int sizes = f.sizeCalls;
    wb::Button* plus = button(f.row(path("tags")), "+");
    REQUIRE(plus != nullptr);
    f.click(plus->bounds().center());
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(f.gridEnded.empty());              // no editEnded after the grid went
    CHECK(f.sizeCalls == sizes + 1);         // the edit's own read, then nothing
    CHECK(f.inserts.size() == 1);
    f.ctx.update(0);
    CHECK(f.col.children().empty());
}

TEST_CASE("the drop highlight leaves a tag the host set meanwhile") {
    Fixture f({Thing{}});
    f.source.setDragSource([](wb::DragData& data, wb::DragOptions&) {
        data.setText("editor/asset", "/c.mesh");
        return true;
    });
    PropertyDesc d;
    d.id = "mesh";
    d.type = PropertyType::Path;
    std::string mesh = "/a.mesh";
    d.get = [&](std::size_t) { return PropertyValue(mesh); };
    d.set = [&](std::size_t, const PropertyValue& v) { mesh = std::get<std::string>(v); };
    d.meta.acceptDrop = [](const wb::DragEvent& e) -> std::optional<PropertyValue> {
        const auto t = e.data.text("editor/asset");
        if (!t) return std::nullopt;
        return PropertyValue(std::string(*t));
    };
    f.show({d});
    wb::PropertyRow& r = f.row(path("mesh"));
    const wb::Vec2 from = f.source.bounds().center();
    const wb::Vec2 over = r.editor()->bounds().center();
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x + 10, from.y});
    f.ptr(PointerAction::Move, over);
    CHECK(r.tag() == "drop");
    r.setTag("other");
    f.ptr(PointerAction::Move, from);  // leaves the row
    CHECK(r.tag() == "other");
    f.key(Key::Escape);
    CHECK(r.tag() == "other");
    f.ptr(PointerAction::Up, from);
    CHECK(mesh == "/a.mesh");
}

TEST_CASE("an element drag goes to its own array and other arrays leave it to their fields") {
    Fixture f({tagged({"a", "b"})});
    f.things[0].aliases = {"x", "y"};
    f.askDrops = true;
    std::vector<PropertyDesc> props = f.descs();
    props.push_back(f.stringArray("aliases", &Thing::aliases));
    f.show(std::move(props));
    f.expand(path("tags"));
    f.expand(path("aliases"));
    const auto drag = [&](const Path& from, const Path& onto) {
        const wb::Vec2 g = f.row(from).grip()->center();
        const wb::Rect r = f.row(onto).bounds();
        const wb::Vec2 over{r.x + r.w * 0.5f, r.y + 2};
        f.ptr(PointerAction::Down, g);
        f.ptr(PointerAction::Move, {g.x, g.y + 10});
        REQUIRE(f.ctx.dragActive());
        f.ptr(PointerAction::Move, over);
        f.ptr(PointerAction::Up, over);
    };
    // Within its array the element logic takes it: the field is never asked.
    drag(path("tags", "1"), path("tags", "0"));
    using M = std::tuple<std::size_t, std::size_t, std::size_t>;
    CHECK(f.moves == std::vector<M>{{0, 1, 0}});
    CHECK(f.acceptAsks == 0);
    // Over another array's element the field's acceptDrop is asked (and refuses): no move.
    drag(path("tags", "1"), path("aliases", "0"));
    CHECK(f.acceptAsks > 0);
    CHECK(f.moves.size() == 1);
    CHECK(f.begins.size() == 1);
    CHECK(f.things[0].aliases == std::vector<std::string>{"x", "y"});
    // Over a non-element row: nothing.
    drag(path("tags", "1"), path("scale"));
    CHECK(f.moves.size() == 1);
}

TEST_CASE("Escape during an element drag moves nothing") {
    Fixture f({tagged({"a", "b", "c"})});
    f.show();
    f.expand(path("tags"));
    const wb::Vec2 g = f.row(path("tags", "2")).grip()->center();
    const wb::Rect r = f.row(path("tags", "0")).bounds();
    const wb::Vec2 over{r.x + r.w * 0.5f, r.y + 2};
    f.ptr(PointerAction::Down, g);
    f.ptr(PointerAction::Move, {g.x, g.y - 10});
    f.ptr(PointerAction::Move, over);
    REQUIRE(f.ctx.dragActive());
    f.key(Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(PointerAction::Up, over);
    CHECK(f.moves.empty());
    CHECK(f.begins.empty());
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b", "c"});
}

TEST_CASE("an element dragged onto another grid is refused") {
    Fixture f({tagged({"a", "b", "c"})});
    wb::PropertyGrid& other = f.col.add<wb::PropertyGrid>();
    other.layout().stretch = 1;
    other.setSearchVisible(false);
    f.show();
    other.setProperties(f.set(f.descs()));
    f.ctx.update(0);
    f.expand(path("tags"));
    other.rowFor(path("tags"))->setExpanded(true);
    f.ctx.update(0);
    wb::PropertyRow* target = other.rowFor(path("tags", "0"));
    REQUIRE(target != nullptr);
    const wb::Vec2 g = f.row(path("tags", "2")).grip()->center();
    const wb::Rect r = target->bounds();
    const wb::Vec2 over{r.x + r.w * 0.5f, r.y + 2};
    f.ptr(PointerAction::Down, g);
    f.ptr(PointerAction::Move, {g.x, g.y + 10});
    REQUIRE(f.ctx.dragActive());
    f.ptr(PointerAction::Move, over);
    f.ptr(PointerAction::Up, over);
    CHECK(f.moves.empty());
    CHECK(f.begins.empty());
}

TEST_CASE("a throwing operation restores every object, ends the edit uncommitted and rethrows") {
    Fixture f({tagged({"a", "b"}), tagged({"c", "d"})});
    f.snapshots = true;
    f.onOp = [](std::size_t o) {
        if (o == 1) throw std::runtime_error("full");
    };
    f.show();
    f.expand(path("tags"));
    CHECK_THROWS_WITH(f.grid.insertElement(path("tags"), 0), "full");
    CHECK(f.inserts.size() == 1);  // object 0 changed, then restored
    CHECK(f.restores == 2);
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b"});
    CHECK(f.things[1].tags == std::vector<std::string>{"c", "d"});
    CHECK(f.ends == std::vector<bool>{false});
    REQUIRE(f.gridEnded.size() == 1);
    CHECK_FALSE(f.gridEnded[0].second);
    CHECK(f.count(path("tags")) == "2 elements");
    CHECK(f.grid.rowFor(path("tags", "2")) == nullptr);
    // The next edit works.
    f.onOp = nullptr;
    CHECK(f.grid.insertElement(path("tags"), 0));
    CHECK(f.ends == std::vector<bool>{false, true});
    CHECK(f.count(path("tags")) == "3 elements");
}

TEST_CASE("a throwing save ends the edit uncommitted before any operation") {
    Fixture f({tagged({"a", "b"}), tagged({"c", "d"})});
    f.snapshots = true;
    f.throwSave = true;
    f.show();
    f.expand(path("tags"));
    CHECK_THROWS_WITH(f.grid.removeElement(path("tags"), 0), "no save");
    CHECK(f.removes.empty());
    CHECK(f.restores == 0);
    CHECK(f.begins.size() == 1);
    CHECK(f.ends == std::vector<bool>{false});
    REQUIRE(f.gridEnded.size() == 1);
    CHECK_FALSE(f.gridEnded[0].second);
    CHECK(f.things[0].tags.size() == 2);
    f.throwSave = false;
    CHECK(f.grid.removeElement(path("tags"), 0));
    CHECK(f.ends == std::vector<bool>{false, true});
    CHECK(f.things[1].tags == std::vector<std::string>{"d"});
}

TEST_CASE("a throwing element is read again only on rebuild, a re-expand or a size change") {
    Fixture f({Thing{}});
    std::size_t size = 10;
    auto a = std::make_shared<wb::PropertyArray>();
    a->size = [&](std::size_t) { return size; };
    a->element = [&](std::size_t i) {
        ++f.elementCalls;
        if (i == 3) throw std::runtime_error("bad element");
        PropertyDesc d;
        d.type = PropertyType::Int;
        d.get = [i](std::size_t) { return PropertyValue(static_cast<std::int64_t>(i)); };
        return d;
    };
    PropertyDesc arr;
    arr.id = "arr";
    arr.type = PropertyType::Array;
    arr.array = a;
    f.show({arr});
    f.expand(path("arr"));
    CHECK(f.elementCalls == 4);
    REQUIRE(taggedLabel(f.row(path("arr")), "property-error") != nullptr);
    for (int i = 0; i < 10; ++i) f.grid.refresh();
    f.ctx.update(0);
    CHECK(f.elementCalls == 4);
    CHECK(taggedLabel(f.row(path("arr")), "property-error") != nullptr);
    f.grid.rebuild();
    CHECK(f.elementCalls == 8);
    f.row(path("arr")).setExpanded(false);
    f.ctx.update(0);
    f.expand(path("arr"));
    CHECK(f.elementCalls == 12);
    size = 2;  // the failing element is gone
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(f.elementCalls == 14);
    CHECK(taggedLabel(f.row(path("arr")), "property-error") == nullptr);
    CHECK(f.grid.rowFor(path("arr", "1")) != nullptr);
}

TEST_CASE("the pages shown shrink with the array") {
    Fixture f({Thing{}});
    std::size_t size = 1000;
    auto a = std::make_shared<wb::PropertyArray>();
    a->size = [&](std::size_t) { return size; };
    a->element = [](std::size_t i) {
        PropertyDesc d;
        d.type = PropertyType::Int;
        d.get = [i](std::size_t) { return PropertyValue(static_cast<std::int64_t>(i)); };
        return d;
    };
    PropertyDesc arr;
    arr.id = "arr";
    arr.type = PropertyType::Array;
    arr.array = a;
    f.show({arr});
    f.expand(path("arr"));
    wb::Button* more = button(f.grid.scrollArea(), "Show 100 more");
    REQUIRE(more != nullptr);
    f.grid.scrollArea().scrollToChild(*more);
    f.ctx.update(0);
    f.click(more->bounds().center());
    REQUIRE(f.grid.rowFor(path("arr", "199")) != nullptr);
    size = 50;
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(f.grid.rowFor(path("arr", "49")) != nullptr);
    CHECK(f.grid.rowFor(path("arr", "50")) == nullptr);
    CHECK(button(f.grid.scrollArea(), "Show 100 more") == nullptr);
    size = 1000;
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(f.grid.rowFor(path("arr", "99")) != nullptr);
    CHECK(f.grid.rowFor(path("arr", "100")) == nullptr);
    CHECK(button(f.grid.scrollArea(), "Show 100 more") != nullptr);
}

TEST_CASE("an array's size is read once per object per rebuild") {
    Fixture f({tagged({"a", "b"}), tagged({"c", "d"})});
    f.show();
    f.expand(path("tags"));
    // Two arrays (tags expanded, lights collapsed) of two objects: four reads.
    int before = f.sizeCalls;
    f.grid.rebuild();
    CHECK(f.sizeCalls == before + 4);
    before = f.sizeCalls;
    f.grid.setProperties(f.set(f.descs()));
    CHECK(f.sizeCalls == before + 4);
    // A refresh that finds a new size rebuilds the rows without reading it again.
    f.things[0].tags.push_back("e");
    f.things[1].tags.push_back("f");
    before = f.sizeCalls;
    f.grid.refresh();
    CHECK(f.sizeCalls == before + 4);
    CHECK(f.grid.rowFor(path("tags", "2")) != nullptr);
}

TEST_CASE("the insertion line shows where the element lands") {
    Fixture f({lit(3)});
    wb::test::RecordingRenderer rr;
    f.ctx.setRenderer(&rr);
    auto theme = std::make_shared<wb::Theme>(f.ctx.theme());
    const wb::Color magenta{0xFF, 0x00, 0xFF, 0xFF};
    theme->rule({"PropertyRow", "", {}, "insert"}, {.background = magenta});
    f.ctx.setTheme(theme);
    f.show();
    f.expand(path("lights"));
    f.expand(path("lights", "0"));
    // The y range of the magenta pixels of the last frame (none: nullopt).
    const auto line = [&]() -> std::optional<std::pair<float, float>> {
        f.ctx.update(0);
        f.ctx.render();
        std::optional<std::pair<float, float>> out;
        REQUIRE_FALSE(rr.renderCalls.empty());
        for (const auto& frame : rr.renderCalls.back())
            for (const wb::Vertex& v : frame.drawList.vertices)
                if (v.color == magenta.packABGR()) {
                    if (!out) out = std::pair{v.pos.y, v.pos.y};
                    out->first = std::min(out->first, v.pos.y);
                    out->second = std::max(out->second, v.pos.y);
                }
        return out;
    };
    const wb::Vec2 g = f.row(path("lights", "2")).grip()->center();
    f.ptr(PointerAction::Down, g);
    f.ptr(PointerAction::Move, {g.x, g.y - 10});
    REQUIRE(f.ctx.dragActive());
    // Over the dragged row itself: no line.
    const wb::Rect self = f.row(path("lights", "2")).bounds();
    f.ptr(PointerAction::Move, {self.x + self.w * 0.5f, self.y + 2});
    CHECK_FALSE(line().has_value());
    // Below expanded element 0: after its children, where the element lands.
    const wb::Rect e0 = f.row(path("lights", "0")).bounds();
    const wb::Rect lastChild = f.row(path("lights", "0", "color")).bounds();
    const wb::Vec2 below{e0.x + e0.w * 0.5f, e0.y + e0.h - 2};
    f.ptr(PointerAction::Move, below);
    std::optional<std::pair<float, float>> l = line();
    REQUIRE(l.has_value());
    CHECK(l->first >= lastChild.y + lastChild.h - 2.5f);
    CHECK(l->second <= lastChild.y + lastChild.h + 0.5f);
    // Above element 0: at its top.
    f.ptr(PointerAction::Move, {e0.x + e0.w * 0.5f, e0.y + 2});
    l = line();
    REQUIRE(l.has_value());
    CHECK(l->first >= e0.y - 0.5f);
    CHECK(l->second <= e0.y + 2.5f);
    f.ptr(PointerAction::Up, below);
    using M = std::tuple<std::size_t, std::size_t, std::size_t>;
    CHECK(f.moves == std::vector<M>{{0, 2, 1}});
    CHECK_FALSE(line().has_value());
    f.ctx.setRenderer(nullptr);
}

TEST_CASE("an element drag is refused by another array and by other rows") {
    Fixture f({tagged({"a", "b"})});
    f.things[0].lights = {Light{}, Light{}};
    f.show();
    f.expand(path("tags"));
    f.expand(path("lights"));
    const wb::Vec2 from = f.row(path("tags", "1")).grip()->center();
    const wb::Rect other = f.row(path("lights", "0")).bounds();
    const wb::Vec2 over{other.x + other.w * 0.5f, other.y + 2};
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x, from.y + 10});
    f.ptr(PointerAction::Move, over);
    f.ptr(PointerAction::Up, over);
    CHECK(f.moves.empty());
    CHECK(f.begins.empty());
    CHECK(f.things[0].tags == std::vector<std::string>{"a", "b"});
}
