// PropertyGrid (include/widgetbox/property_grid.hpp): rows, categories, edits, the leaf editors,
// mixed values, errors, search, the name column and the row menu.
#include <doctest/doctest.h>

#include <any>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/date_field.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/undo.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14 (every code point advances 8.4, a line is 16.8 high), in a
// 600 x 800 window that the grid fills.

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PropertyDesc;
using wb::PropertyEdit;
using wb::PropertySet;
using wb::PropertyType;
using wb::PropertyValue;

struct Thing {
    bool active = false;
    std::int64_t count = 0;
    double speed = 0;
    std::string name{};
};

std::vector<std::string> path(std::string id) { return {std::move(id)}; }

// What the host saw: getter and setter calls per property id, and the edit hooks.
struct Log {
    std::map<std::string, int> gets;
    std::vector<std::pair<std::string, PropertyValue>> sets;
    std::vector<PropertyEdit> begins;
    std::vector<bool> ends;
    int setsOf(const std::string& id) const {
        int n = 0;
        for (const auto& s : sets) n += s.first == id;
        return n;
    }
};

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    wb::PropertyGrid& grid = win.root().add<wb::PropertyGrid>();
    std::vector<Thing> things;
    Log log;
    std::vector<PropertyEdit> gridBegun;
    std::vector<std::pair<PropertyEdit, bool>> gridEnded;
    // Optional host behaviour, run inside the hooks and accessors.
    std::function<void(const PropertyEdit&)> onBegin;
    std::function<void(const PropertyEdit&, bool)> onEnd;
    std::function<void(const std::string&)> onSet;
    std::function<void(const std::string&)> onGet;

    explicit Fixture(std::vector<Thing> t = {Thing{true, 3, 2.5, "Ann"}}) : things(std::move(t)) {
        ctx.setPlatform(&platform);
        grid.onEditBegun([this](const PropertyEdit& e) { gridBegun.push_back(e); });
        grid.onEditEnded([this](const PropertyEdit& e, bool c) { gridEnded.emplace_back(e, c); });
    }

    template <class M>
    PropertyDesc field(std::string id, PropertyType type, M Thing::*member, std::string category) {
        PropertyDesc d;
        d.id = id;
        d.type = type;
        d.meta.category = std::move(category);
        d.get = [this, id, member](std::size_t o) -> PropertyValue {
            ++log.gets[id];
            if (onGet) onGet(id);
            return things.at(o).*member;
        };
        d.set = [this, id, member](std::size_t o, const PropertyValue& v) {
            log.sets.emplace_back(id, v);
            if (onSet) onSet(id);
            things.at(o).*member = std::get<M>(v);
        };
        return d;
    }

    std::vector<PropertyDesc> descs() {
        std::vector<PropertyDesc> out;
        out.push_back(field("active", PropertyType::Bool, &Thing::active, "General"));
        PropertyDesc speed = field("speed", PropertyType::Float, &Thing::speed, "Motion");
        speed.meta.tooltip = "Units per second";
        speed.meta.defaultValue = PropertyValue(1.0);
        out.push_back(std::move(speed));
        out.push_back(field("count", PropertyType::Int, &Thing::count, "General"));
        out.push_back(field("name", PropertyType::String, &Thing::name, "General"));
        return out;
    }

    PropertySet set(std::vector<PropertyDesc> props) {
        PropertySet s;
        s.objects = things.size();
        s.properties = std::move(props);
        s.beginEdit = [this](const PropertyEdit& e) {
            log.begins.push_back(e);
            if (onBegin) onBegin(e);
        };
        s.endEdit = [this](const PropertyEdit&, bool c) {
            log.ends.push_back(c);
            if (onEnd) onEnd(PropertyEdit{}, c);
        };
        return s;
    }
    PropertySet set() { return set(descs()); }

    void show() {
        grid.setProperties(set());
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

    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, int button = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, button, 0, 0, {}});
        ctx.update(0);
    }
    void click(wb::Vec2 p, int button = 0) {
        ptr(PointerAction::Down, p, button);
        ptr(PointerAction::Up, p, button);
        ctx.update(1);  // past the double-click interval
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

    // The menu items of the open row menu, by text.
    wb::MenuItem* menuItem(const std::string& text) {
        wb::MenuItem* found = nullptr;
        std::function<void(const wb::Widget&)> walk = [&](const wb::Widget& w) {
            for (const auto& c : w.children()) {
                if (auto* it = dynamic_cast<wb::MenuItem*>(c.get()); it && it->text() == text) found = it;
                walk(*c);
            }
        };
        walk(win.overlay());
        return found;
    }
    // Opens the row menu on the row's name and clicks the item `text`.
    void menu(const std::string& id, const std::string& text) {
        click(labelAt(id), 2);
        wb::MenuItem* it = menuItem(text);
        REQUIRE(it != nullptr);
        REQUIRE(it->enabled());
        click(it->bounds().center());
    }
};

// The visible Label of the row's value column tagged `tag`, or null.
wb::Label* taggedLabel(const wb::PropertyRow& r, const std::string& tag) {
    for (const auto& c : r.children())
        if (auto* l = dynamic_cast<wb::Label*>(c.get()); l && l->tag() == tag && l->visible()) return l;
    return nullptr;
}

}  // namespace

TEST_CASE("rows show each property with its editor under its category") {
    Fixture f;
    f.show();
    CHECK(f.grid.typeName() == "PropertyGrid");
    CHECK(f.grid.role() == wb::Role::PropertyGrid);
    // General (first seen on Active) with Active, Count and Name, then Motion with Speed.
    const auto& kids = f.grid.scrollArea().children();
    REQUIRE(kids.size() == 6);
    auto* general = dynamic_cast<wb::PropertyCategory*>(kids[0].get());
    REQUIRE(general != nullptr);
    CHECK(general->name() == "General");
    CHECK(general->typeName() == "PropertyCategory");
    CHECK(general->role() == wb::Role::PropertyCategory);
    CHECK(general == f.grid.category("General"));
    CHECK(kids[1].get() == &f.row("active"));
    CHECK(kids[2].get() == &f.row("count"));
    CHECK(kids[3].get() == &f.row("name"));
    CHECK(kids[4].get() == f.grid.category("Motion"));
    CHECK(kids[5].get() == &f.row("speed"));
    CHECK(f.grid.category("Other") == nullptr);

    wb::PropertyRow& speed = f.row("speed");
    CHECK(speed.typeName() == "PropertyRow");
    CHECK(speed.role() == wb::Role::PropertyRow);
    CHECK(speed.depth() == 0);
    CHECK_FALSE(speed.expandable());
    CHECK_FALSE(speed.focusable());
    CHECK(speed.path() == path("speed"));
    CHECK(speed.desc().id == "speed");
    auto& nf = f.editor<wb::NumberField>("speed");
    CHECK(nf.text() == "2.5");
    CHECK_FALSE(nf.integer());
    auto* drag = dynamic_cast<wb::DragLabel*>(speed.nameLabel());
    REQUIRE(drag != nullptr);
    CHECK(drag->text() == "Speed");
    CHECK(drag->target() == &nf);

    auto& count = f.editor<wb::NumberField>("count");
    CHECK(count.integer());
    CHECK(count.text() == "3");
    CHECK(dynamic_cast<wb::DragLabel*>(f.row("count").nameLabel()) != nullptr);
    CHECK(f.editor<wb::Checkbox>("active").checked());
    CHECK(dynamic_cast<wb::DragLabel*>(f.row("active").nameLabel()) == nullptr);
    CHECK(f.row("active").nameLabel()->text() == "Active");
    CHECK(f.editor<wb::TextField>("name").text() == "Ann");
    // The rows sit below the search field, one under another.
    CHECK(f.row("count").bounds().y >= f.row("active").bounds().y + f.row("active").bounds().h);
}

TEST_CASE("scrubbing a float's label is one edit through begin and end") {
    Fixture f;
    f.show();
    f.scrub("speed", 3);
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.setsOf("speed") == 3);
    CHECK(f.log.ends == std::vector<bool>{true});
    REQUIRE(f.gridBegun.size() == 1);
    CHECK(f.gridBegun[0].label == "Edit Speed");
    CHECK(f.gridBegun[0].kind == PropertyEdit::Kind::Value);
    CHECK(f.gridBegun[0].path == path("speed"));
    CHECK(f.log.begins[0].label == "Edit Speed");
    REQUIRE(f.gridEnded.size() == 1);
    CHECK(f.gridEnded[0].second);
    CHECK(f.things[0].speed > 2.5);
    CHECK(f.editor<wb::NumberField>("speed").value() == doctest::Approx(f.things[0].speed));
    CHECK_FALSE(f.grid.editing());
}

TEST_CASE("Escape during a scrub restores every object and ends the edit uncommitted") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 2}});
    f.show();
    CHECK(f.editor<wb::NumberField>("speed").mixed());
    f.scrub("speed", 3, false);
    CHECK(f.grid.editing());
    CHECK(f.things[0].speed == f.things[1].speed);
    f.key(Key::Escape);
    CHECK(f.things[0].speed == 1);
    CHECK(f.things[1].speed == 2);
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.ends == std::vector<bool>{false});
    REQUIRE(f.gridEnded.size() == 1);
    CHECK_FALSE(f.gridEnded[0].second);
    CHECK_FALSE(f.grid.editing());
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.log.ends.size() == 1);
    CHECK(f.editor<wb::NumberField>("speed").mixed());
}

TEST_CASE("typing a string commits on Enter and Escape reverts") {
    Fixture f({Thing{.name = "Ann"}, Thing{.name = "Ann"}});
    f.show();
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Bob");
    CHECK(f.log.setsOf("name") == 0);
    f.key(Key::Enter);
    CHECK(f.log.setsOf("name") == 2);
    CHECK(f.things[0].name == "Bob");
    CHECK(f.things[1].name == "Bob");
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK(f.gridBegun.at(0).label == "Edit Name");
    // Escape reverts the typed text, and nothing is set.
    f.type("X");
    CHECK(tf.text() == "BobX");
    f.key(Key::Escape);
    CHECK(tf.text() == "Bob");
    CHECK(f.log.setsOf("name") == 2);
    CHECK(tf.hasFocus());
    // Blur commits (from afterLayout).
    f.type("by");
    f.editor<wb::Checkbox>("active").focus();
    f.ctx.update(0);
    CHECK(f.things[0].name == "Bobby");
    CHECK(f.log.ends == std::vector<bool>{true, true});
}

TEST_CASE("a mixed float shows the dash and typing sets every object") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 2}});
    f.show();
    auto& nf = f.editor<wb::NumberField>("speed");
    CHECK(nf.mixed());
    CHECK(nf.text().empty());
    CHECK(f.row("speed").context().mixed());
    nf.focus();
    f.type("5");
    f.key(Key::Enter);
    CHECK(f.things[0].speed == 5);
    CHECK(f.things[1].speed == 5);
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK_FALSE(nf.mixed());
    CHECK(nf.text() == "5");
    CHECK_FALSE(f.row("speed").context().mixed());
}

TEST_CASE("a mixed bool shows indeterminate and a click sets every object true") {
    Fixture f({Thing{.active = false}, Thing{.active = true}});
    f.show();
    auto& cb = f.editor<wb::Checkbox>("active");
    CHECK(cb.indeterminate());
    f.click(cb.bounds().center());
    CHECK(f.things[0].active);
    CHECK(f.things[1].active);
    CHECK(f.log.setsOf("active") == 2);
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK_FALSE(cb.indeterminate());
    CHECK(cb.checked());
}

TEST_CASE("NaN in every object is not mixed") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    {
        Fixture f({Thing{.speed = nan}, Thing{.speed = nan}});
        f.show();
        CHECK_FALSE(f.row("speed").context().mixed());
        // A NumberField holds finite values only: NaN shows the empty display with the dash.
        CHECK(f.editor<wb::NumberField>("speed").text().empty());
        CHECK(f.editor<wb::NumberField>("speed").mixed());
    }
    {
        // NaN in one object only is mixed.
        Fixture f({Thing{.speed = nan}, Thing{.speed = 1}});
        f.show();
        CHECK(f.row("speed").context().mixed());
        CHECK(f.editor<wb::NumberField>("speed").mixed());
    }
}

TEST_CASE("an empty set shows nothing and a set of zero objects shows rows read-only") {
    Fixture f;
    f.grid.setProperties(PropertySet{});
    f.ctx.update(0);
    CHECK(f.grid.scrollArea().children().empty());
    CHECK(f.grid.properties().properties.empty());

    f.things.clear();
    f.show();
    CHECK(f.log.gets.empty());
    wb::PropertyRow& speed = f.row("speed");
    CHECK(speed.context().objectCount() == 0);
    CHECK(speed.context().readOnly());
    CHECK(std::holds_alternative<std::monostate>(speed.context().value()));
    CHECK_FALSE(speed.editor()->enabled());
    CHECK(f.editor<wb::NumberField>("speed").text().empty());
    CHECK_FALSE(f.row("name").editor()->enabled());
    CHECK(f.editor<wb::TextField>("name").text().empty());
    CHECK_FALSE(f.row("active").editor()->enabled());
    CHECK_FALSE(f.editor<wb::Checkbox>("active").checked());
    // Nothing writes.
    speed.context().apply(PropertyValue(3.0));
    CHECK(f.log.begins.empty());
    CHECK(f.log.sets.empty());
}

TEST_CASE("read-only properties disable their editors") {
    Fixture f;
    std::vector<PropertyDesc> d = f.descs();
    d[0].set = nullptr;           // active: no setter
    d[1].meta.readOnly = true;    // speed
    f.grid.setProperties(f.set(std::move(d)));
    f.ctx.update(0);
    CHECK_FALSE(f.row("active").editor()->enabled());
    CHECK(f.row("active").context().readOnly());
    CHECK_FALSE(f.row("speed").editor()->enabled());
    CHECK(f.row("count").editor()->enabled());
    CHECK_FALSE(f.grid.readOnly());
    f.grid.setReadOnly(true);
    CHECK(f.grid.readOnly());
    CHECK_FALSE(f.row("count").editor()->enabled());
    CHECK_FALSE(f.row("name").editor()->enabled());
    f.grid.setReadOnly(false);
    CHECK(f.row("count").editor()->enabled());
    CHECK_FALSE(f.row("speed").editor()->enabled());
    // A disabled field does not scrub.
    f.scrub("speed", 3);
    CHECK(f.log.begins.empty());
}

TEST_CASE("the name column follows nameFraction and its divider drags") {
    Fixture f;
    f.show();
    std::vector<float> changes;
    f.grid.onNameFractionChanged([&](float v) { changes.push_back(v); });
    wb::PropertyRow& r = f.row("speed");
    const float w = r.bounds().w;
    CHECK(w == doctest::Approx(600));
    CHECK(f.grid.nameFraction() == doctest::Approx(0.4));
    CHECK(r.editor()->bounds().x - r.bounds().x == doctest::Approx(0.4 * w));
    const float y = r.bounds().center().y;
    const float edge = r.bounds().x + 0.4f * w;
    // The edge claims the pointer over the name and the field.
    f.ptr(PointerAction::Move, {edge + 2, y});
    CHECK(f.platform.cursor == wb::PlatformBackend::Cursor::ResizeH);
    f.ptr(PointerAction::Down, {edge + 2, y});
    f.ptr(PointerAction::Move, {edge + 2 + 0.1f * w, y});
    f.ptr(PointerAction::Up, {edge + 2 + 0.1f * w, y});
    CHECK(f.grid.nameFraction() == doctest::Approx(0.5));
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == doctest::Approx(0.5));
    CHECK(f.log.begins.empty());
    f.ctx.update(1);
    // Every row follows.
    CHECK(f.row("count").editor()->bounds().x - r.bounds().x == doctest::Approx(0.5 * w));

    // In a 300-wide grid a drag far left stops at 60 units.
    f.win.resize({300, 800});
    f.ctx.update(0);
    wb::PropertyRow& r2 = f.row("speed");
    const float w2 = r2.bounds().w;
    REQUIRE(w2 == doctest::Approx(300));
    const float edge2 = r2.bounds().x + 0.5f * w2;
    f.ptr(PointerAction::Down, {edge2, y});
    f.ptr(PointerAction::Move, {edge2 - 400, y});
    f.ptr(PointerAction::Up, {edge2 - 400, y});
    f.ctx.update(1);
    CHECK(r2.editor()->bounds().x - r2.bounds().x == doctest::Approx(60));
    CHECK(f.grid.nameFraction() == doctest::Approx(0.15));
    // A double click there resets 0.4.
    const float edge3 = r2.bounds().x + 60;
    f.ptr(PointerAction::Down, {edge3, y});
    f.ptr(PointerAction::Up, {edge3, y});
    f.ptr(PointerAction::Down, {edge3, y});
    f.ptr(PointerAction::Up, {edge3, y});
    CHECK(f.grid.nameFraction() == doctest::Approx(0.4));
    CHECK(changes.back() == doctest::Approx(0.4));
    f.ctx.update(0);
    CHECK(r2.editor()->bounds().x - r2.bounds().x == doctest::Approx(0.4 * w2));
    // setNameFraction clamps and emits nothing.
    const std::size_t n = changes.size();
    f.grid.setNameFraction(2);
    CHECK(f.grid.nameFraction() == doctest::Approx(0.85));
    CHECK(changes.size() == n);
}

TEST_CASE("a category collapses and remembers it across setProperties") {
    Fixture f;
    f.show();
    wb::PropertyCategory* motion = f.grid.category("Motion");
    REQUIRE(motion != nullptr);
    CHECK(motion->expanded());
    f.click(motion->bounds().center());
    CHECK_FALSE(motion->expanded());
    CHECK(f.grid.rowFor(path("speed")) == nullptr);
    CHECK(f.grid.rowFor(path("count")) != nullptr);
    f.grid.setProperties(f.set());
    f.ctx.update(0);
    REQUIRE(f.grid.category("Motion") != nullptr);
    CHECK_FALSE(f.grid.category("Motion")->expanded());
    CHECK(f.grid.rowFor(path("speed")) == nullptr);
    // Keys: Right expands, Left collapses.
    f.grid.category("Motion")->focus();
    f.key(Key::Right);
    CHECK(f.grid.category("Motion")->expanded());
    CHECK(f.grid.rowFor(path("speed")) != nullptr);
    f.key(Key::Left);
    CHECK(f.grid.rowFor(path("speed")) == nullptr);
    f.key(Key::Enter);
    CHECK(f.grid.rowFor(path("speed")) != nullptr);
    // Without categories: one flat list in declaration order.
    f.grid.setCategoriesShown(false);
    f.ctx.update(0);
    const auto& kids = f.grid.scrollArea().children();
    REQUIRE(kids.size() == 4);
    CHECK(kids[0].get() == &f.row("active"));
    CHECK(kids[1].get() == &f.row("speed"));
    CHECK(kids[2].get() == &f.row("count"));
    CHECK(kids[3].get() == &f.row("name"));
    CHECK(f.grid.category("General") == nullptr);
}

TEST_CASE("a filter shows matching rows with their ancestors and clearing it restores the expansion") {
    Fixture f;
    f.show();
    f.grid.category("Motion")->setExpanded(false);
    f.ctx.update(0);
    REQUIRE(f.grid.rowFor(path("speed")) == nullptr);
    // Typed into the search field.
    auto* search = dynamic_cast<wb::TextField*>(f.grid.children()[0].get());
    REQUIRE(search != nullptr);
    CHECK(search->placeholder() == "Search");
    search->focus();
    f.type("SPE");
    CHECK(f.grid.filterText() == "SPE");
    CHECK(f.grid.rowFor(path("speed")) != nullptr);
    CHECK(f.grid.rowFor(path("active")) == nullptr);
    CHECK(f.grid.rowFor(path("name")) == nullptr);
    CHECK(f.grid.category("General") == nullptr);
    REQUIRE(f.grid.category("Motion") != nullptr);
    CHECK_FALSE(f.grid.category("Motion")->expanded());  // the stored state
    CHECK(f.grid.scrollArea().children().size() == 2);
    // Cleared: the collapsed category is collapsed again.
    f.grid.setFilterText("");
    f.ctx.update(0);
    CHECK(search->text().empty());
    CHECK(f.grid.rowFor(path("speed")) == nullptr);
    CHECK(f.grid.rowFor(path("active")) != nullptr);
    CHECK(f.grid.category("General") != nullptr);
    // A filter matching nothing shows nothing; the search field can be hidden.
    f.grid.setFilterText("zzz");
    f.ctx.update(0);
    CHECK(f.grid.scrollArea().children().empty());
    f.grid.setSearchVisible(false);
    f.ctx.update(0);
    CHECK_FALSE(search->visible());
    CHECK(f.grid.scrollArea().bounds().y == doctest::Approx(f.grid.bounds().y));
}

TEST_CASE("setProperties for objects of the same type reuses every row") {
    Fixture f({Thing{true, 1, 1, "A"}, Thing{false, 2, 2, "B"}});
    std::vector<Thing> others{Thing{false, 7, 7, "C"}};
    // Forty more rows, so the area scrolls.
    auto withMore = [&](std::vector<Thing>* src) {
        std::vector<PropertyDesc> d = f.descs();
        for (int i = 0; i < 40; ++i) {
            PropertyDesc p;
            p.id = "p" + std::to_string(i);
            p.type = PropertyType::Float;
            p.get = [src](std::size_t o) -> PropertyValue { return (*src).at(o).speed; };
            p.set = [](std::size_t, const PropertyValue&) {};
            d.push_back(std::move(p));
        }
        PropertySet s = f.set(std::move(d));
        s.objects = src->size();
        return s;
    };
    f.grid.setProperties(withMore(&f.things));
    f.ctx.update(0);
    int destroyed = 0;
    for (const auto& c : f.grid.scrollArea().children()) {
        c->destroyed.connect([&] { ++destroyed; });
        for (const auto& cc : c->children()) cc->destroyed.connect([&] { ++destroyed; });
    }
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    f.grid.scrollArea().setScrollOffset({0, 200});
    f.ctx.update(0);
    const wb::Vec2 offset = f.grid.scrollArea().scrollOffset();
    REQUIRE(offset.y == doctest::Approx(200));
    wb::PropertyRow* speed = &f.row("speed");
    CHECK(f.editor<wb::NumberField>("speed").mixed());

    // Fixture's accessors read f.things: switch the objects the descriptors read.
    f.things = others;
    f.grid.setProperties(withMore(&f.things));
    f.ctx.update(0);
    CHECK(destroyed == 0);
    CHECK(tf.hasFocus());
    CHECK(f.grid.scrollArea().scrollOffset().y == doctest::Approx(offset.y));
    CHECK(&f.row("speed") == speed);
    CHECK_FALSE(f.editor<wb::NumberField>("speed").mixed());
    CHECK(f.editor<wb::NumberField>("speed").text() == "7");
    CHECK(f.editor<wb::NumberField>("p3").text() == "7");
    CHECK(tf.text() == "C");
    CHECK(f.row("speed").context().objectCount() == 1);

    // A changed type builds a new row.
    std::vector<PropertyDesc> d = f.descs();
    d[1].type = PropertyType::Int;
    d[1].get = [](std::size_t) -> PropertyValue { return std::int64_t{4}; };
    f.grid.setProperties(f.set(std::move(d)));
    f.ctx.update(0);
    CHECK(destroyed > 0);
    CHECK(f.editor<wb::NumberField>("speed").integer());
}

TEST_CASE("refresh skips the editor being edited") {
    Fixture f;
    f.show();
    f.grid.setRefreshInterval(0.5);
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Typed");
    f.things[0].name = "Host";
    f.things[0].speed = 9;
    const int gets = f.log.gets["name"];
    f.ctx.update(0.6);
    CHECK(f.log.gets["name"] > gets);  // it was read
    CHECK(tf.text() == "Typed");
    CHECK(f.editor<wb::NumberField>("speed").text() == "9");  // the other rows follow
    // The timer repeats.
    f.things[0].speed = 10;
    f.ctx.update(0.6);
    CHECK(f.editor<wb::NumberField>("speed").text() == "10");
    f.key(Key::Enter);
    CHECK(f.things[0].name == "Typed");
    REQUIRE(f.log.sets.size() == 1);
    CHECK(std::get<std::string>(f.log.sets[0].second) == "Typed");
    // Off.
    f.grid.setRefreshInterval(0);
    f.things[0].speed = 11;
    f.ctx.update(1);
    CHECK(f.editor<wb::NumberField>("speed").text() == "10");
}

TEST_CASE("a throwing getter shows its message and the next refresh recovers") {
    Fixture f;
    bool fail = true;
    f.onGet = [&](const std::string& id) {
        if (fail && id == "speed") throw std::runtime_error("boom");
    };
    f.show();
    wb::PropertyRow& r = f.row("speed");
    wb::Label* err = taggedLabel(r, "property-error");
    REQUIRE(err != nullptr);
    CHECK(err->text() == "Error: boom");
    CHECK_FALSE(r.editor()->visible());
    CHECK(std::holds_alternative<std::monostate>(r.context().value()));
    CHECK(f.row("count").editor()->visible());  // the other rows are fine
    // A wrong alternative is an error too.
    fail = false;
    std::vector<PropertyDesc> d = f.descs();
    d[2].get = [](std::size_t) -> PropertyValue { return std::string("three"); };
    f.grid.setProperties(f.set(std::move(d)));
    f.ctx.update(0);
    CHECK(taggedLabel(r, "property-error") == nullptr);
    CHECK(r.editor()->visible());
    CHECK(f.editor<wb::NumberField>("speed").text() == "2.5");
    REQUIRE(taggedLabel(f.row("count"), "property-error") != nullptr);
    CHECK(taggedLabel(f.row("count"), "property-error")->text().starts_with("Error: "));
    // Fixed, then refreshed.
    fail = true;
    f.grid.refresh();
    f.ctx.update(0);
    REQUIRE(taggedLabel(r, "property-error") != nullptr);
    fail = false;
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(taggedLabel(r, "property-error") == nullptr);
    CHECK(r.editor()->visible());
}

TEST_CASE("a setter that throws mid-scrub cancels the edit and rethrows") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 2}});
    f.show();
    int calls = 0;
    f.onSet = [&](const std::string&) {
        if (++calls == 4) throw std::runtime_error("refused");  // the second Move's second object
    };
    f.ptr(PointerAction::Down, f.labelAt("speed"));
    f.ptr(PointerAction::Move, f.labelAt("speed", 10));
    CHECK_THROWS(f.ptr(PointerAction::Move, f.labelAt("speed", 20)));
    CHECK(f.things[0].speed == 1);
    CHECK(f.things[1].speed == 2);
    CHECK(f.log.ends == std::vector<bool>{false});
    REQUIRE(f.gridEnded.size() == 1);
    CHECK_FALSE(f.gridEnded[0].second);
    CHECK_FALSE(f.grid.editing());
    // The rest of the gesture does nothing: no new edit, no set.
    const std::size_t sets = f.log.sets.size();
    f.ptr(PointerAction::Move, f.labelAt("speed", 30));
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.ends.size() == 1);
    CHECK(f.log.sets.size() == sets);
    CHECK(f.editor<wb::NumberField>("speed").mixed());
    // The grid is usable after.
    f.onSet = nullptr;
    f.ctx.update(1);
    f.scrub("speed", 2);
    CHECK(f.log.begins.size() == 2);
    CHECK(f.log.ends == std::vector<bool>{false, true});
    CHECK(f.things[0].speed == f.things[1].speed);
}

TEST_CASE("setProperties from beginEdit commits the open edit and rebuilds") {
    Fixture f;
    f.show();
    bool once = true;
    f.onBegin = [&](const PropertyEdit&) {
        if (!once) return;
        once = false;
        std::vector<PropertyDesc> d = f.descs();
        PropertyDesc extra = f.field("extra", PropertyType::Float, &Thing::speed, "");
        d.push_back(std::move(extra));
        f.grid.setProperties(f.set(std::move(d)));
    };
    f.ptr(PointerAction::Down, f.labelAt("speed"));
    f.ptr(PointerAction::Move, f.labelAt("speed", 10));
    // The edit being begun was committed by the rebuild: beginEdit once, endEdit(true) once, no
    // editBegun (the edit never got that far), nothing set.
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK(f.gridBegun.empty());
    CHECK(f.gridEnded.empty());
    CHECK(f.log.setsOf("speed") == 0);
    CHECK(f.grid.rowFor(path("extra")) != nullptr);
    CHECK_FALSE(f.grid.editing());
    // The rest of the gesture is a second edit.
    f.ptr(PointerAction::Move, f.labelAt("speed", 20));
    CHECK(f.log.begins.size() == 2);
    CHECK(f.log.setsOf("speed") == 1);
    f.ptr(PointerAction::Up, f.labelAt("speed", 20));
    CHECK(f.log.ends == std::vector<bool>{true, true});
    CHECK(f.gridBegun.size() == 1);
    CHECK(f.gridEnded.size() == 1);
}

TEST_CASE("a setter that calls setProperties without its property ends the edit once") {
    Fixture f;
    f.show();
    f.onSet = [&](const std::string&) {
        std::vector<PropertyDesc> d = f.descs();
        d.erase(d.begin() + 1);  // speed
        f.grid.setProperties(f.set(std::move(d)));
    };
    f.ptr(PointerAction::Down, f.labelAt("speed"));
    const wb::Vec2 at = f.labelAt("speed", 10);
    f.ptr(PointerAction::Move, at);
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK(f.grid.rowFor(path("speed")) == nullptr);
    CHECK_FALSE(f.grid.editing());
    f.onSet = nullptr;
    f.ptr(PointerAction::Move, {at.x + 10, at.y});
    f.ptr(PointerAction::Up, {at.x + 10, at.y});
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.ends.size() == 1);
    CHECK(f.grid.rowFor(path("count")) != nullptr);
}

TEST_CASE("removing the grid from endEdit is safe") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    auto& holder = win.root().add<wb::Column>();
    auto& grid = holder.add<wb::PropertyGrid>();
    double speed = 1;
    int ends = 0, gridEnded = 0, gets = 0;
    PropertySet s;
    s.objects = 1;
    PropertyDesc d;
    d.id = "speed";
    d.type = PropertyType::Float;
    d.get = [&](std::size_t) -> PropertyValue { ++gets; return speed; };
    d.set = [&](std::size_t, const PropertyValue& v) { speed = std::get<double>(v); };
    s.properties.push_back(d);
    s.endEdit = [&](const PropertyEdit&, bool) {
        ++ends;
        grid.remove();
    };
    grid.setProperties(std::move(s));
    grid.onEditEnded([&](const PropertyEdit&, bool) { ++gridEnded; });
    ctx.update(0);
    wb::PropertyRow* r = grid.rowFor(path("speed"));
    REQUIRE(r != nullptr);
    auto& nf = dynamic_cast<wb::NumberField&>(*r->editor());
    nf.focus();
    nf.selectAll();
    ctx.queueEvent(win.id(), wb::TextInputEvent{"5"});
    ctx.update(0);
    const int getsBefore = gets;
    ctx.queueEvent(win.id(), wb::KeyEvent{Key::Enter, true, false, {}});
    ctx.update(0);
    CHECK(speed == 5);
    CHECK(ends == 1);
    CHECK(gridEnded == 0);
    CHECK(gets == getsBefore + 1);  // the snapshot only: no refresh after the removal
    ctx.update(0);
    CHECK(holder.children().empty());
}

TEST_CASE("Copy and Paste in the row menu use the text forms") {
    Fixture f;
    std::vector<PropertyDesc> d = f.descs();
    wb::PropertyVector pos;
    pos.v = {1, 2, 3, 0};
    pos.size = 3;
    PropertyDesc vec;
    vec.id = "pos";
    vec.type = PropertyType::Vector;
    vec.get = [&](std::size_t) -> PropertyValue { return pos; };
    vec.set = [&](std::size_t, const PropertyValue& v) { pos = std::get<wb::PropertyVector>(v); };
    d.push_back(vec);
    f.grid.setProperties(f.set(std::move(d)));
    f.ctx.update(0);

    f.menu("speed", "Copy");
    CHECK(f.platform.clipboard == "2.5");
    f.platform.clipboard = " 7\n";
    f.menu("speed", "Paste");
    CHECK(f.things[0].speed == 7);
    REQUIRE(f.log.begins.size() == 1);
    CHECK(f.log.begins[0].label == "Paste Speed");
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK(f.editor<wb::NumberField>("speed").text() == "7");
    f.menu("speed", "Reset to Default");
    CHECK(f.things[0].speed == 1);
    CHECK(f.log.begins.at(1).label == "Reset Speed");
    // Text that does not read disables Paste.
    f.platform.clipboard = "fast";
    f.click(f.labelAt("speed"), 2);
    REQUIRE(f.menuItem("Paste") != nullptr);
    CHECK_FALSE(f.menuItem("Paste")->enabled());
    f.key(Key::Escape);
    // Without a default there is no Reset to Default.
    f.click(f.labelAt("count"), 2);
    CHECK(f.menuItem("Copy") != nullptr);
    CHECK(f.menuItem("Reset to Default") == nullptr);
    f.key(Key::Escape);
    // A vector's Paste refuses another component count.
    REQUIRE(f.row("pos").editor() != nullptr);  // the "vector" editor
    f.platform.clipboard = "(1, 2)";
    f.click(f.labelAt("pos"), 2);
    CHECK_FALSE(f.menuItem("Paste")->enabled());
    f.key(Key::Escape);
    f.platform.clipboard = "(4, 5, 6)";
    f.menu("pos", "Paste");
    CHECK(pos.size == 3);
    CHECK(pos.v[0] == 4);
    CHECK(pos.v[2] == 6);
    f.menu("pos", "Copy");
    CHECK(f.platform.clipboard == "(4, 5, 6)");
}

TEST_CASE("a row's tooltip is the meta tooltip") {
    Fixture f;
    f.show();
    CHECK(f.row("speed").tooltip() == "Units per second");
    CHECK(f.row("count").tooltip().empty());
}

TEST_CASE("five hundred properties build and refresh with a bounded number of getter calls") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 1}});
    std::vector<int> gets(500, 0);
    std::vector<PropertyDesc> d;
    for (int i = 0; i < 500; ++i) {
        PropertyDesc p;
        p.id = "p" + std::to_string(i);
        p.type = i % 2 ? PropertyType::Float : PropertyType::Int;
        p.meta.category = "C" + std::to_string(i % 5);
        p.get = [&gets, i](std::size_t) -> PropertyValue {
            ++gets[static_cast<std::size_t>(i)];
            if (i % 2) return 1.5;
            return std::int64_t{2};
        };
        p.set = [](std::size_t, const PropertyValue&) {};
        d.push_back(std::move(p));
    }
    f.grid.setProperties(f.set(std::move(d)));
    f.ctx.update(0);
    for (int g : gets) CHECK(g <= 4);  // at most twice per object
    for (int& g : gets) g = 0;
    f.grid.refresh();
    for (int g : gets) CHECK(g == 2);  // once per object
    CHECK(f.grid.scrollArea().children().size() == 505);
    // Collapsed categories' rows are not shown, and not read.
    f.grid.category("C0")->setExpanded(false);
    for (int& g : gets) g = 0;
    f.grid.refresh();
    CHECK(gets[0] == 0);
    CHECK(gets[1] == 2);
}

TEST_CASE("a thousand objects show mixed and an edit sets every one") {
    std::vector<Thing> many(1000);
    for (std::size_t i = 0; i < many.size(); ++i) many[i].speed = i == 999 ? 2 : 1;
    Fixture f(std::move(many));
    f.show();
    CHECK(f.log.gets["speed"] == 1000);  // once per object
    CHECK(f.editor<wb::NumberField>("speed").mixed());
    CHECK_FALSE(f.editor<wb::NumberField>("count").mixed());
    f.row("speed").context().apply(PropertyValue(4.0));
    CHECK(f.log.setsOf("speed") == 1000);
    bool all = true;
    for (const Thing& t : f.things) all = all && t.speed == 4;
    CHECK(all);
    CHECK_FALSE(f.editor<wb::NumberField>("speed").mixed());
    CHECK(f.log.ends == std::vector<bool>{true});
}

TEST_CASE("a blur commit owed when an interval refresh runs in the same update is kept") {
    Fixture f;
    f.show();
    f.grid.setRefreshInterval(0.5);
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Typed");
    f.editor<wb::Checkbox>("active").focus();  // the blur: its commit waits for afterLayout
    f.ctx.update(0.6);                          // the timer's refresh runs first
    CHECK(f.things[0].name == "Typed");
    CHECK(f.log.setsOf("name") == 1);
    CHECK(tf.text() == "Typed");
}

TEST_CASE("a blur then another row's press and release in the same update sets the typed text once") {
    Fixture f;
    f.show();
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Typed");
    const wb::Vec2 at = f.editor<wb::Checkbox>("active").bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, wb::PointerType::Mouse, at, 0, 0, 0, {}});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, wb::PointerType::Mouse, at, 0, 0, 0, {}});
    f.ctx.update(0);
    CHECK(f.things[0].name == "Typed");
    CHECK_FALSE(f.things[0].active);
    CHECK(f.log.setsOf("name") == 1);
    CHECK(f.log.setsOf("active") == 1);
    // The text edit ran first, as its own edit.
    REQUIRE(f.log.begins.size() == 2);
    CHECK(f.log.begins[0].label == "Edit Name");
    CHECK(f.log.begins[1].label == "Edit Active");
    f.ctx.update(0);
    CHECK(f.log.setsOf("name") == 1);
}

TEST_CASE("typed text survives a setProperties that reuses the row") {
    Fixture f;
    f.show();
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Typed");
    f.things[0].name = "Other";
    f.grid.setProperties(f.set());
    f.ctx.update(0);
    CHECK(&f.editor<wb::TextField>("name") == &tf);
    CHECK(tf.text() == "Typed");
    CHECK(f.log.sets.empty());
    f.key(Key::Enter);
    CHECK(f.things[0].name == "Typed");
}

TEST_CASE("a throwing endEdit still emits editEnded and refreshes") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 2}});
    f.show();
    f.onEnd = [](const PropertyEdit&, bool) { throw std::runtime_error("host"); };
    f.scrub("speed", 2, false);
    CHECK_THROWS(f.key(Key::Escape));
    CHECK(f.things[0].speed == 1);
    CHECK(f.things[1].speed == 2);
    REQUIRE(f.gridEnded.size() == 1);
    CHECK_FALSE(f.gridEnded[0].second);
    CHECK_FALSE(f.grid.editing());
    CHECK(f.editor<wb::NumberField>("speed").mixed());  // refreshed after the restore
    f.ptr(PointerAction::Up, f.labelAt("speed", 20));
    CHECK(f.log.ends.size() == 1);
}

TEST_CASE("a throwing beginEdit throws once per gesture") {
    Fixture f;
    f.show();
    f.onBegin = [](const PropertyEdit&) { throw std::runtime_error("busy"); };
    f.ptr(PointerAction::Down, f.labelAt("speed"));
    CHECK_THROWS(f.ptr(PointerAction::Move, f.labelAt("speed", 10)));
    CHECK_NOTHROW(f.ptr(PointerAction::Move, f.labelAt("speed", 20)));
    CHECK_NOTHROW(f.ptr(PointerAction::Move, f.labelAt("speed", 30)));
    CHECK_NOTHROW(f.ptr(PointerAction::Up, f.labelAt("speed", 30)));
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.sets.empty());
    CHECK(f.log.ends.empty());
    CHECK(f.gridBegun.empty());
    CHECK_FALSE(f.grid.editing());
    CHECK(f.things[0].speed == 2.5);
    CHECK(f.editor<wb::NumberField>("speed").text() == "2.5");
    // The next gesture tries again.
    f.onBegin = nullptr;
    f.ctx.update(1);
    f.scrub("speed", 2);
    CHECK(f.log.ends == std::vector<bool>{true});
}

TEST_CASE("a getter that calls setProperties does not mix the old and new sets") {
    Fixture f;
    double other = 5;
    int otherSets = 0;
    bool swap = false;
    // The second set: one Float "speed" over `other`.
    const auto second = [&] {
        PropertySet s;
        s.objects = 1;
        PropertyDesc d;
        d.id = "speed";
        d.type = PropertyType::Float;
        d.get = [&](std::size_t) -> PropertyValue { return other; };
        d.set = [&](std::size_t, const PropertyValue& v) {
            ++otherSets;
            other = std::get<double>(v);
        };
        s.properties.push_back(d);
        return s;
    };
    f.onGet = [&](const std::string& id) {
        if (id == "speed" && std::exchange(swap, false)) f.grid.setProperties(second());
    };
    f.show();
    // A refresh: the reused row shows the new set's value, not the stale read.
    swap = true;
    f.grid.refresh();
    CHECK(f.editor<wb::NumberField>("speed").text() == "5");
    // A snapshot: the old set's value is never restored into the new set's object.
    f.show();
    swap = true;
    f.scrub("speed", 2, false);
    CHECK(other != 5);
    f.key(Key::Escape);
    CHECK(other == 5);
    CHECK(f.things[0].speed == 2.5);
}

TEST_CASE("a grid removed mid-scrub ends the edit with endEdit once") {
    Fixture f({Thing{.speed = 1}});
    f.show();
    f.scrub("speed", 2, false);
    REQUIRE(f.grid.editing());
    const double reached = f.things[0].speed;
    f.grid.remove();
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK(f.gridEnded.empty());
    CHECK(f.things[0].speed == reached);  // nothing restored
    f.ptr(PointerAction::Up, {300, 100});
    f.ctx.update(1);
    CHECK(f.log.ends.size() == 1);
}

TEST_CASE("a grid removed from its own beginEdit runs no further hook") {
    Fixture f;
    f.show();
    f.onBegin = [&](const PropertyEdit&) { f.grid.remove(); };
    f.ptr(PointerAction::Down, f.labelAt("speed"));
    f.ptr(PointerAction::Move, f.labelAt("speed", 10));
    f.ctx.update(0);
    CHECK(f.win.root().children().empty());
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.ends.empty());
    CHECK(f.log.sets.empty());
}

TEST_CASE("an int field sets at most 2^53") {
    Fixture f;
    f.show();
    auto& nf = f.editor<wb::NumberField>("count");
    nf.focus();
    nf.selectAll();
    f.type("1e300");
    f.key(Key::Enter);
    CHECK(f.things[0].count == std::int64_t{9007199254740992});
    nf.selectAll();
    f.type("-1e300");
    f.key(Key::Enter);
    CHECK(f.things[0].count == -std::int64_t{9007199254740992});
}

TEST_CASE("a filter over an object that contains itself reads children a bounded number of times") {
    Fixture f;
    int calls = 0;
    // Each node: a Float "speed" and two nodes like itself, "a" and "b".
    std::function<std::vector<PropertyDesc>()> kids;
    const auto node = [&](std::string id) {
        PropertyDesc d;
        d.id = std::move(id);
        d.type = PropertyType::Object;
        d.children = [&] { return kids(); };
        return d;
    };
    kids = [&] {
        ++calls;
        PropertyDesc speed;
        speed.id = "speed";
        speed.type = PropertyType::Float;
        speed.get = [](std::size_t) -> PropertyValue { return 1.0; };
        return std::vector<PropertyDesc>{speed, node("a"), node("b")};
    };
    PropertySet s;
    s.objects = 1;
    s.properties.push_back(node("root"));
    f.grid.setProperties(std::move(s));
    f.ctx.update(0);
    CHECK(calls == 0);  // collapsed: not read
    f.grid.setFilterText("zzz");
    CHECK(calls > 0);
    CHECK(calls <= 4096);
    CHECK(f.grid.scrollArea().children().empty());
    // The next keystroke reads nothing new: the children are cached for the search.
    const int first = calls;
    f.grid.setFilterText("zzzz");
    CHECK(calls == first);
    // A match within the budget shows, with its ancestors.
    f.grid.setFilterText("spe");
    f.ctx.update(0);
    const std::vector<std::string> p{"root", "speed"};
    CHECK(f.grid.rowFor(p) != nullptr);
    CHECK(f.grid.rowFor(path("root")) != nullptr);
    CHECK(calls == first);
    // Clearing ends the search session.
    f.grid.setFilterText("");
    f.grid.setFilterText("zzz");
    CHECK(calls > first);
    CHECK(calls - first <= 4096);
}

TEST_CASE("the refresh timer is cancelled with the grid and armed once the grid has a window") {
    // An interval set before the grid has a window (in a subclass's constructor).
    struct Early : wb::PropertyGrid {
        Early() { setRefreshInterval(0.5); }
    };
    Fixture f;
    auto& early = f.win.root().add<Early>();
    int gets = 0;
    PropertySet s;
    s.objects = 1;
    PropertyDesc d;
    d.id = "speed";
    d.type = PropertyType::Float;
    d.get = [&](std::size_t) -> PropertyValue { ++gets; return 1.0; };
    s.properties.push_back(d);
    early.setProperties(s);
    f.ctx.update(0);
    const int built = gets;
    f.ctx.update(0.6);
    CHECK(gets == built + 1);  // refreshed by the timer
    // Destroyed: the timer does not fire.
    early.remove();
    f.ctx.update(0.6);
    f.ctx.update(0.6);
    CHECK(gets == built + 1);
    f.grid.setProperties(s);
    f.grid.setRefreshInterval(0.5);
    f.ctx.update(0);
    const int before = gets;
    f.grid.remove();
    f.ctx.update(1);
    CHECK(gets == before);
}

TEST_CASE("an endEdit run at teardown finds no rows and changes nothing") {
    Fixture f;
    f.show();
    bool ran = false;
    f.onEnd = [&](const PropertyEdit&, bool committed) {
        ran = true;
        CHECK(committed);
        f.grid.setReadOnly(true);
        f.grid.setNameFraction(0.7f);
        f.grid.setSearchVisible(false);
        f.grid.setRefreshInterval(1);
        f.grid.setFilterText("x");
        f.grid.refresh();
        CHECK(f.grid.rowFor(path("name")) == nullptr);
        CHECK(f.grid.rowFor(path("speed")) == nullptr);
        CHECK(f.grid.category("General") == nullptr);
    };
    f.scrub("speed", 2, false);
    f.grid.remove();
    CHECK(ran);
    f.ctx.update(2);
}

TEST_CASE("past the search budget top-level properties still match") {
    Fixture f;
    std::function<std::vector<PropertyDesc>()> kids;
    const auto node = [&](std::string id) {
        PropertyDesc d;
        d.id = std::move(id);
        d.type = PropertyType::Object;
        d.children = [&] { return kids(); };
        return d;
    };
    kids = [&] { return std::vector<PropertyDesc>{node("a"), node("b")}; };
    std::vector<PropertyDesc> d;
    d.push_back(node("deep"));  // spends the budget, matching nothing
    std::vector<PropertyDesc> rest = f.descs();
    d.insert(d.end(), rest.begin(), rest.end());
    f.grid.setProperties(f.set(std::move(d)));
    f.grid.setFilterText("spe");
    f.ctx.update(0);
    CHECK(f.grid.rowFor(path("speed")) != nullptr);
    CHECK(f.grid.rowFor(path("deep")) == nullptr);
    f.grid.setFilterText("dee");
    CHECK(f.grid.rowFor(path("deep")) != nullptr);
}

// ---- Seams between the edit paths (final review) ----

TEST_CASE("typed text owed by a blur commits before a category tap collapses its row in one update") {
    Fixture f;
    f.show();
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Typed");
    const wb::Vec2 at = f.grid.category("General")->bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, wb::PointerType::Touch, at, 0, 1, 0, {}});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, wb::PointerType::Touch, at, 0, 1, 0, {}});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK_FALSE(f.grid.category("General")->expanded());
    CHECK(f.grid.rowFor(path("name")) == nullptr);
    CHECK(f.things[0].name == "Typed");
    CHECK(f.log.setsOf("name") == 1);
}

TEST_CASE("typed text owed by a blur commits before a collapse or a filter drops its row") {
    Fixture f;
    PropertyDesc obj;
    obj.id = "obj";
    obj.type = PropertyType::Object;
    obj.meta.category = "General";
    obj.children = [&f] { return std::vector<PropertyDesc>{f.field("name", PropertyType::String, &Thing::name, "")}; };
    std::vector<PropertyDesc> d = f.descs();
    d.push_back(obj);
    f.grid.setProperties(f.set(std::move(d)));
    f.ctx.update(0);
    f.row("obj").setExpanded(true);
    f.ctx.update(0);
    const std::vector<std::string> child{"obj", "name"};
    const auto typeInChild = [&](const std::string& text) {
        wb::PropertyRow* r = f.grid.rowFor(child);
        REQUIRE(r != nullptr);
        auto* tf = dynamic_cast<wb::TextField*>(r->editor());
        REQUIRE(tf != nullptr);
        tf->focus();
        tf->selectAll();
        f.type(text);
        f.editor<wb::Checkbox>("active").focus();  // the blur: its commit is owed
    };
    SUBCASE("a collapse") {
        typeInChild("Collapsed");
        f.row("obj").setExpanded(false);
        CHECK(f.grid.rowFor(child) == nullptr);
        f.ctx.update(0);
        CHECK(f.things[0].name == "Collapsed");
    }
    SUBCASE("a filter") {
        typeInChild("Filtered");
        f.grid.setFilterText("speed");
        CHECK(f.grid.rowFor(child) == nullptr);
        f.ctx.update(0);
        CHECK(f.things[0].name == "Filtered");
    }
    SUBCASE("hiding the categories") {
        typeInChild("Flat");
        f.grid.setCategoriesShown(false);
        f.ctx.update(0);
        CHECK(f.things[0].name == "Flat");
    }
    CHECK(f.log.setsOf("name") == 1);
}

TEST_CASE("a cancel whose restoring setter drops the row restores every object and ends once") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 2}});
    f.show();
    wb::PropertyEditorContext& c = f.row("speed").context();
    c.begin();
    c.preview(PropertyValue(5.0));
    bool restoring = false, once = false;
    f.onSet = [&](const std::string& id) {
        if (id != "speed" || !restoring || std::exchange(once, true)) return;
        std::vector<PropertyDesc> d = f.descs();
        d.erase(d.begin() + 1);  // without speed
        f.grid.setProperties(f.set(std::move(d)));
    };
    restoring = true;
    c.cancel();
    CHECK(once);
    CHECK(f.things[0].speed == 1);
    CHECK(f.things[1].speed == 2);
    CHECK(f.log.begins.size() == 1);
    CHECK(f.log.ends == std::vector<bool>{false});
    REQUIRE(f.gridEnded.size() == 1);
    CHECK_FALSE(f.gridEnded[0].second);
    CHECK_FALSE(f.grid.editing());
    f.ctx.update(0);
    CHECK(f.grid.rowFor(path("speed")) == nullptr);
    CHECK(f.log.ends.size() == 1);
}

TEST_CASE("rowFor takes a braced list of ids") {
    Fixture f;
    f.show();
    CHECK(f.grid.rowFor({"speed"}) == &f.row("speed"));
    CHECK(f.grid.rowFor({"speed", "x"}) == nullptr);
    CHECK(f.grid.rowFor({}) == nullptr);
}

TEST_CASE("an editor shown again after an error does not replay on-appear") {
    Fixture f;
    auto pop = std::make_shared<wb::Animation>();
    pop->name = "pop";
    pop->tracks.push_back({.property = wb::AnimProperty::Opacity, .duration = 1,
                           .keys = {wb::AnimationKey{.at = 0, .value = 0}, wb::AnimationKey{.at = 1, .value = 1}}});
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"NumberField"}, {.onAppear = pop});
    theme->rule({"Label", "property-error"}, {.onAppear = pop});
    f.ctx.setTheme(theme);
    bool fail = false;
    f.onGet = [&](const std::string& id) {
        if (fail && id == "speed") throw std::runtime_error("boom");
    };
    f.show();
    f.ctx.update(5);  // the first appearances are done
    REQUIRE(f.ctx.animator().running() == 0);
    wb::PropertyRow& r = f.row("speed");
    for (int i = 0; i < 2; ++i) {
        fail = true;
        f.grid.refresh();
        f.ctx.update(0);
        REQUIRE_FALSE(r.editor()->visible());
        fail = false;
        f.grid.refresh();
        f.ctx.update(0);
        REQUIRE(r.editor()->visible());
    }
    const auto started = f.ctx.animator().stats().instancesStarted;
    fail = true;
    f.grid.refresh();
    f.ctx.update(0);  // the error label is shown again
    fail = false;
    f.grid.refresh();
    f.ctx.update(0);  // the editor is shown again
    CHECK(f.ctx.animator().stats().instancesStarted == started);
    CHECK(r.editor()->opacity() == 1);
}

// ---- Per-property editors (PropertyDesc::editorFactory) and validation (PropertyMeta::validate) ----

namespace {

using wb::PropertyEditorContext;
using wb::PropertyEditorFactory;
using Factory = std::shared_ptr<const PropertyEditorFactory>;

// A factory whose editor is a Button reading `text`; its refresh counts its calls.
Factory buttonFactory(std::string text, int* refreshes = nullptr) {
    auto f = std::make_shared<PropertyEditorFactory>();
    f->create = [text](wb::Widget& parent, PropertyEditorContext&) -> wb::Widget& {
        return parent.add<wb::Button>(text);
    };
    f->refresh = [refreshes](wb::Widget&, PropertyEditorContext&) {
        if (refreshes) ++*refreshes;
    };
    return f;
}

// A factory whose editor is a plain TextField tagged "own": Enter applies its text, a refresh
// shows the value unless it has focus.
Factory ownTextFactory() {
    auto f = std::make_shared<PropertyEditorFactory>();
    f->create = [](wb::Widget& parent, PropertyEditorContext& ctx) -> wb::Widget& {
        auto& tf = parent.add<wb::TextField>();
        tf.setTag("own");
        tf.onSubmit([&ctx](const std::string& t) { ctx.apply(PropertyValue(t)); });
        return tf;
    };
    f->refresh = [](wb::Widget& editor, PropertyEditorContext& ctx) {
        auto* tf = dynamic_cast<wb::TextField*>(&editor);
        const PropertyValue v = ctx.value();
        const auto* s = std::get_if<std::string>(&v);
        if (tf && s && !tf->hasFocus()) tf->setText(*s);
    };
    return f;
}

// A property kept in `store`, of type `type`.
PropertyDesc stored(std::string id, PropertyType type, PropertyValue& store) {
    PropertyDesc d;
    d.id = std::move(id);
    d.type = type;
    d.get = [&store](std::size_t) { return store; };
    d.set = [&store](std::size_t, const PropertyValue& v) { store = v; };
    return d;
}

std::string description(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info.description;
}

// Every widget under `w` (w included) that is a T.
template <class T>
std::vector<T*> allOf(wb::Widget& w) {
    std::vector<T*> out;
    std::function<void(wb::Widget&)> walk = [&](wb::Widget& x) {
        if (auto* t = dynamic_cast<T*>(&x)) out.push_back(t);
        for (const auto& c : x.children()) walk(*c);
    };
    walk(w);
    return out;
}

std::optional<std::string> refuseEmpty(const PropertyValue& v) {
    if (std::get<std::string>(v).empty()) return std::string("A name is required");
    return std::nullopt;
}

}  // namespace

TEST_CASE("a per-property editorFactory overrides the editor key and the type's editor") {
    Fixture f;
    f.grid.setEditor("custom", {.create = [](wb::Widget& parent, PropertyEditorContext&) -> wb::Widget& {
                                    return parent.add<wb::Button>("From key");
                                }});
    int refreshes = 0;
    std::vector<PropertyDesc> props = f.descs();
    REQUIRE(props[2].id == "count");
    props[2].editor = "custom";  // both: the factory wins
    props[2].editorFactory = buttonFactory("Own", &refreshes);
    props[0].editorFactory = buttonFactory("Bool");  // over the type's Checkbox
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK(f.editor<wb::Button>("count").text() == "Own");
    CHECK(f.editor<wb::Button>("active").text() == "Bool");
    CHECK(dynamic_cast<wb::NumberField*>(f.row("speed").editor()) != nullptr);
    CHECK(refreshes >= 1);
    // The same factory across setProperties keeps the editor; another one builds it again.
    wb::Widget* before = f.row("count").editor();
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK(f.row("count").editor() == before);
    props[2].editorFactory = buttonFactory("Other");
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK(f.editor<wb::Button>("count").text() == "Other");
    // Without it the key's editor returns, and so does the type's.
    props[2].editorFactory = nullptr;
    props[0].editorFactory = nullptr;
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK(f.editor<wb::Button>("count").text() == "From key");
    CHECK(dynamic_cast<wb::Checkbox*>(f.row("active").editor()) != nullptr);
    // An Object row takes one too (its value column, as an editor key does).
    PropertyDesc obj;
    obj.id = "light";
    obj.type = PropertyType::Object;
    obj.children = [] { return std::vector<PropertyDesc>{}; };
    obj.editorFactory = buttonFactory("Object");
    f.grid.setProperties(f.set({obj}));
    f.ctx.update(0);
    CHECK(f.editor<wb::Button>("light").text() == "Object");
}

TEST_CASE("a validator refuses a value: set is not called, the message shows and a corrected value commits") {
    Fixture f({Thing{.name = "Ann"}, Thing{.name = "Ann"}});
    std::vector<PropertyDesc> props = f.descs();
    REQUIRE(props[3].id == "name");
    int calls = 0;
    props[3].meta.validate = [&calls](const PropertyValue& v) {
        ++calls;
        return refuseEmpty(v);
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.key(Key::Backspace);
    f.key(Key::Enter);
    CHECK(calls == 1);  // once for the value, not once per object
    CHECK(f.log.setsOf("name") == 0);
    CHECK(f.log.begins.empty());  // no edit begins for a refused value
    CHECK(f.things[0].name == "Ann");
    CHECK(f.things[1].name == "Ann");
    // The edit stays open: the text and focus stay, the field is :invalid and says why.
    CHECK(tf.text().empty());
    CHECK(tf.hasFocus());
    CHECK(tf.invalidReason() == "A name is required");
    CHECK(tf.state().has(wb::WidgetState::Invalid));
    CHECK(description(tf) == "A name is required");
    CHECK(f.row("name").context().refusal() == std::optional<std::string>("A name is required"));
    // The message shows under the row's editor, the row grown to hold it.
    wb::Label* note = taggedLabel(f.row("name"), "property-error");
    REQUIRE(note != nullptr);
    CHECK(note->text() == "A name is required");
    CHECK(note->bounds().y >= tf.bounds().y + tf.bounds().h);
    CHECK(note->bounds().y + note->bounds().h <= f.row("name").bounds().y + f.row("name").bounds().h + 0.01f);
    // A refresh (or a blur) keeps the refused text.
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(tf.text().empty());
    CHECK(tf.invalidReason() == "A name is required");
    // A corrected value commits and clears it all.
    f.type("Zed");
    f.key(Key::Enter);
    CHECK(calls == 2);
    CHECK(f.log.setsOf("name") == 2);
    CHECK(f.things[0].name == "Zed");
    CHECK(f.things[1].name == "Zed");
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK(tf.invalidReason().empty());
    CHECK_FALSE(tf.state().has(wb::WidgetState::Invalid));
    CHECK(description(tf).empty());
    CHECK(taggedLabel(f.row("name"), "property-error") == nullptr);
    CHECK_FALSE(f.row("name").context().refusal().has_value());
    // A refusal ends with setProperties (another selection): the value shows again.
    tf.selectAll();
    f.key(Key::Backspace);
    f.key(Key::Enter);
    REQUIRE(f.row("name").context().refusal().has_value());
    f.editor<wb::Checkbox>("active").focus();
    f.ctx.update(0);
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK_FALSE(f.row("name").context().refusal().has_value());
    CHECK(tf.text() == "Zed");
    CHECK(tf.invalidReason().empty());
    CHECK(taggedLabel(f.row("name"), "property-error") == nullptr);
}

TEST_CASE("Escape reverts a refused edit to the property's value") {
    Fixture f;
    std::vector<PropertyDesc> props = f.descs();
    REQUIRE(props[0].id == "active");
    REQUIRE(props[2].id == "count");
    props[2].meta.validate = [](const PropertyValue& v) -> std::optional<std::string> {
        if (std::get<std::int64_t>(v) < 0) return std::string("Must be 0 or more");
        return std::nullopt;
    };
    props[0].meta.validate = [](const PropertyValue& v) -> std::optional<std::string> {
        if (!std::get<bool>(v)) return std::string("Must stay active");
        return std::nullopt;
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    // A typed number: its gesture ends uncommitted, the typed value stays shown.
    auto& nf = f.editor<wb::NumberField>("count");
    nf.focus();
    nf.selectAll();
    f.type("-4");
    f.key(Key::Enter);
    CHECK(f.log.setsOf("count") == 0);
    CHECK(f.things[0].count == 3);
    CHECK(f.log.ends == std::vector<bool>{false});
    CHECK(nf.text() == "-4");
    CHECK(nf.hasFocus());
    CHECK(nf.invalidReason() == "Must be 0 or more");
    f.key(Key::Escape);
    CHECK(nf.text() == "3");
    CHECK(nf.invalidReason().empty());
    CHECK(nf.hasFocus());
    CHECK(taggedLabel(f.row("count"), "property-error") == nullptr);
    CHECK_FALSE(f.row("count").context().refusal().has_value());
    // A checkbox: the toggle is refused, the box stays as clicked and :invalid until Escape.
    auto& cb = f.editor<wb::Checkbox>("active");
    f.click(cb.bounds().center());
    cb.focus();
    CHECK(f.log.setsOf("active") == 0);
    CHECK(f.things[0].active);
    CHECK_FALSE(cb.checked());
    CHECK(cb.state().has(wb::WidgetState::Invalid));
    CHECK(description(cb) == "Must stay active");
    REQUIRE(taggedLabel(f.row("active"), "property-error") != nullptr);
    f.key(Key::Escape);
    CHECK(cb.checked());
    CHECK_FALSE(cb.state().has(wb::WidgetState::Invalid));
    CHECK(description(cb).empty());
    CHECK(taggedLabel(f.row("active"), "property-error") == nullptr);
    CHECK(f.log.setsOf("active") == 0);
}

TEST_CASE("a scrub's refused values are not set and an accepted value clears the refusal") {
    Fixture f;  // speed 2.5
    std::vector<PropertyDesc> props = f.descs();
    REQUIRE(props[1].id == "speed");
    props[1].meta.dragSpeed = 0.1;  // 1 per 10 units
    props[1].meta.validate = [](const PropertyValue& v) -> std::optional<std::string> {
        if (std::get<double>(v) > 4) return std::string("At most 4");
        return std::nullopt;
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& nf = f.editor<wb::NumberField>("speed");
    f.scrub("speed", 3, false);  // 3.5 (set), 4.5 and 5.5 (refused)
    CHECK(f.log.setsOf("speed") == 1);
    CHECK(f.things[0].speed == doctest::Approx(3.5));
    CHECK(f.grid.editing());
    CHECK(nf.invalidReason() == "At most 4");
    CHECK(taggedLabel(f.row("speed"), "property-error") != nullptr);
    // The release commits the accepted value; the refused one stays shown.
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK(f.things[0].speed == doctest::Approx(3.5));
    CHECK(nf.value() == doctest::Approx(5.5));
    CHECK(nf.invalidReason() == "At most 4");
    // A scrub back to an accepted value sets it and clears the refusal.
    f.ctx.update(1);
    f.ptr(PointerAction::Down, f.labelAt("speed"));
    f.ptr(PointerAction::Move, f.labelAt("speed", -10));  // 4.5: refused
    CHECK(f.log.setsOf("speed") == 1);
    f.ptr(PointerAction::Move, f.labelAt("speed", -20));  // 3.5
    CHECK(f.log.setsOf("speed") == 2);
    CHECK(nf.invalidReason().empty());
    CHECK(taggedLabel(f.row("speed"), "property-error") == nullptr);
    // Escape during a scrub restores and clears a refusal shown meanwhile.
    f.ptr(PointerAction::Move, f.labelAt("speed", 10));  // 6.5: refused
    CHECK(nf.invalidReason() == "At most 4");
    f.key(Key::Escape);
    CHECK(nf.invalidReason().empty());
    CHECK(f.things[0].speed == doctest::Approx(3.5));
    f.ptr(PointerAction::Up, f.labelAt("speed", 10));
    CHECK(nf.value() == doctest::Approx(3.5));
}

TEST_CASE("a throwing setter still cancels with a validator, and a throwing validator cancels the same way") {
    Fixture f({Thing{.speed = 1}, Thing{.speed = 2}});
    std::vector<PropertyDesc> props = f.descs();
    REQUIRE(props[1].id == "speed");
    int validations = 0;
    int throwAt = 0;
    props[1].meta.validate = [&](const PropertyValue&) -> std::optional<std::string> {
        if (++validations == throwAt) throw std::runtime_error("validator failed");
        return std::nullopt;
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    // The setter throws on the second Move's second object: restored, ended uncommitted.
    int calls = 0;
    f.onSet = [&](const std::string&) {
        if (++calls == 4) throw std::runtime_error("refused");
    };
    f.ptr(PointerAction::Down, f.labelAt("speed"));
    f.ptr(PointerAction::Move, f.labelAt("speed", 10));
    CHECK_THROWS(f.ptr(PointerAction::Move, f.labelAt("speed", 20)));
    CHECK(validations == 2);  // once per value
    CHECK(f.things[0].speed == 1);
    CHECK(f.things[1].speed == 2);
    CHECK(f.log.ends == std::vector<bool>{false});
    CHECK_FALSE(f.grid.editing());
    f.ptr(PointerAction::Up, f.labelAt("speed", 20));
    f.onSet = nullptr;
    f.ctx.update(1);
    // The validator throws on the second Move: no set for that value, the edit cancelled
    // (every object restored) and the rest of the gesture ignored.
    validations = 0;
    throwAt = 2;
    const std::size_t sets = f.log.sets.size();
    f.ptr(PointerAction::Down, f.labelAt("speed"));
    f.ptr(PointerAction::Move, f.labelAt("speed", 10));
    CHECK(f.log.sets.size() == sets + 2);
    CHECK_THROWS(f.ptr(PointerAction::Move, f.labelAt("speed", 20)));
    CHECK(f.log.sets.size() == sets + 4);  // the two restores only
    CHECK(f.things[0].speed == 1);
    CHECK(f.things[1].speed == 2);
    CHECK(f.log.ends == std::vector<bool>{false, false});
    CHECK_FALSE(f.grid.editing());
    f.ptr(PointerAction::Move, f.labelAt("speed", 30));
    f.ptr(PointerAction::Up, f.labelAt("speed", 30));
    CHECK(f.log.sets.size() == sets + 4);
    CHECK(f.log.begins.size() == 2);
    CHECK_FALSE(f.row("speed").context().refusal().has_value());
}

TEST_CASE("array elements and object children honour editorFactory and validate") {
    Fixture f;
    std::vector<std::string> tags{"a", "b"};
    double intensity = 1;
    PropertyValue caption = std::string("Lamp");
    const Factory own = ownTextFactory();
    PropertyDesc arr;
    arr.id = "tags";
    arr.type = PropertyType::Array;
    arr.array = std::make_shared<wb::PropertyArray>(wb::PropertyArray{
        .size = [&tags](std::size_t) { return tags.size(); },
        .element =
            [&tags, own](std::size_t i) {
                PropertyDesc e;
                e.type = PropertyType::String;
                e.get = [&tags, i](std::size_t) { return PropertyValue(tags.at(i)); };
                e.set = [&tags, i](std::size_t, const PropertyValue& v) { tags.at(i) = std::get<std::string>(v); };
                e.editorFactory = own;
                e.meta.validate = refuseEmpty;
                return e;
            },
    });
    PropertyDesc light;
    light.id = "light";
    light.type = PropertyType::Object;
    light.children = [&intensity, &caption, own] {
        PropertyDesc k;
        k.id = "intensity";
        k.type = PropertyType::Float;
        k.get = [&intensity](std::size_t) { return PropertyValue(intensity); };
        k.set = [&intensity](std::size_t, const PropertyValue& v) { intensity = std::get<double>(v); };
        k.meta.validate = [](const PropertyValue& v) -> std::optional<std::string> {
            if (std::get<double>(v) > 10) return std::string("At most 10");
            return std::nullopt;
        };
        PropertyDesc c = stored("caption", PropertyType::String, caption);
        c.editorFactory = own;
        return std::vector<PropertyDesc>{k, c};
    };
    f.grid.setProperties(f.set({arr, light}));
    f.ctx.update(0);
    f.row("tags").setExpanded(true);
    f.row("light").setExpanded(true);
    f.ctx.update(0);

    // An element: its factory's editor, refusing an empty tag, then taking a corrected one.
    wb::PropertyRow* el = f.grid.rowFor({"tags", "0"});
    REQUIRE(el != nullptr);
    auto* tf = dynamic_cast<wb::TextField*>(el->editor());
    REQUIRE(tf != nullptr);
    CHECK(tf->tag() == "own");
    CHECK(tf->text() == "a");
    tf->focus();
    tf->selectAll();
    f.key(Key::Backspace);
    f.key(Key::Enter);
    CHECK(tags[0] == "a");
    CHECK(tf->invalidReason() == "A name is required");
    CHECK(taggedLabel(*el, "property-error") != nullptr);
    f.type("z");
    f.key(Key::Enter);
    CHECK(tags[0] == "z");
    CHECK(tf->invalidReason().empty());
    CHECK(taggedLabel(*el, "property-error") == nullptr);

    // Children: a validated built-in editor and a factory's editor.
    wb::PropertyRow* in = f.grid.rowFor({"light", "intensity"});
    REQUIRE(in != nullptr);
    auto* nf = dynamic_cast<wb::NumberField*>(in->editor());
    REQUIRE(nf != nullptr);
    nf->focus();
    nf->selectAll();
    f.type("20");
    f.key(Key::Enter);
    CHECK(intensity == 1);
    CHECK(nf->invalidReason() == "At most 10");
    f.key(Key::Escape);
    CHECK(nf->text() == "1");
    CHECK(nf->invalidReason().empty());
    nf->selectAll();
    f.type("7");
    f.key(Key::Enter);
    CHECK(intensity == 7);
    wb::PropertyRow* cap = f.grid.rowFor({"light", "caption"});
    REQUIRE(cap != nullptr);
    REQUIRE(cap->editor() != nullptr);
    CHECK(cap->editor()->tag() == "own");
}

TEST_CASE("an editorFactory's editor on an acceptDrop row takes no text drops, also when built again") {
    Fixture f;
    const auto rowFactory = [] {
        auto fac = std::make_shared<PropertyEditorFactory>();
        fac->create = [](wb::Widget& parent, PropertyEditorContext&) -> wb::Widget& {
            auto& r = parent.add<wb::Row>();
            r.add<wb::TextField>();
            r.add<wb::TextEdit>();
            return r;
        };
        return Factory(fac);
    };
    std::vector<PropertyDesc> props = f.descs();
    REQUIRE(props[3].id == "name");
    props[3].editorFactory = rowFactory();
    props[3].meta.acceptDrop = [](const wb::DragEvent&) -> std::optional<PropertyValue> { return std::nullopt; };
    const auto dropsOff = [&f] {
        wb::Widget* e = f.row("name").editor();
        REQUIRE(e != nullptr);
        const std::vector<wb::TextField*> fields = allOf<wb::TextField>(*e);
        const std::vector<wb::TextEdit*> edits = allOf<wb::TextEdit>(*e);
        REQUIRE(fields.size() == 1);
        REQUIRE(edits.size() == 1);
        return !fields[0]->dropEnabled() && !edits[0]->dropEnabled();
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK(dropsOff());
    wb::Widget* first = f.row("name").editor();
    props[3].editorFactory = rowFactory();  // another factory: the editor is built again
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK(f.row("name").editor() != first);
    CHECK(dropsOff());
    // Without acceptDrop the fields take text drops as usual.
    props[3].meta.acceptDrop = nullptr;
    props[3].editorFactory = rowFactory();
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK_FALSE(dropsOff());
}

TEST_CASE("a kept editor follows acceptDrop turned on or off by setProperties") {
    Fixture f;
    std::vector<PropertyDesc> props = f.descs();
    REQUIRE(props[3].id == "name");
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& tf = f.editor<wb::TextField>("name");
    CHECK(tf.dropEnabled());
    props[3].meta.acceptDrop = [](const wb::DragEvent&) -> std::optional<PropertyValue> { return std::nullopt; };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    REQUIRE(&f.editor<wb::TextField>("name") == &tf);  // the row and its editor are kept
    CHECK_FALSE(tf.dropEnabled());
    // Another acceptDrop: still off.
    props[3].meta.acceptDrop = [](const wb::DragEvent&) -> std::optional<PropertyValue> { return PropertyValue(std::string("x")); };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    CHECK_FALSE(tf.dropEnabled());
    props[3].meta.acceptDrop = nullptr;
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    REQUIRE(&f.editor<wb::TextField>("name") == &tf);
    CHECK(tf.dropEnabled());
}

TEST_CASE("a refused edit marks each built-in editor kind :invalid, which every built-in theme styles") {
    using S = wb::WidgetState;
    for (const auto& theme : {wb::themes::dark(), wb::themes::light(), wb::themes::editorDark(),
                              wb::themes::editorLight()}) {
        const wb::Color danger = theme->tokens().palette.danger;
        for (const char* type : {"Button", "Dropdown", "ColorButton", "TextEdit", "TextField", "NumberField", "ComboBox"}) {
            CAPTURE(type);
            CHECK(theme->resolve(type, "", S::Invalid).border == danger);
            CHECK(theme->resolve(type, "", S::Invalid | S::Focused | S::Hovered).border == danger);
            CHECK(theme->resolve(type, "", {}).border != danger);
        }
        CHECK(theme->resolve("Button", "", S::Invalid | S::Checked).border == danger);
        CHECK(theme->resolve("Checkbox", "", S::Invalid, "indicator").border == danger);
        CHECK(theme->resolve("Checkbox", "", S::Invalid | S::Hovered | S::Checked, "indicator").border == danger);
        CHECK(theme->resolve("Checkbox", "", {}, "indicator").border != danger);
    }

    Fixture f;
    PropertyValue on = true, kind = std::int64_t{1}, bits = std::int64_t{1}, tint = wb::ColorF{1, 0, 0, 1};
    PropertyValue pos = wb::PropertyVector{{1, 2, 3, 0}, 3}, file = std::string("/a.txt"), notes = std::string("hi");
    PropertyValue word = std::string("x");
    std::vector<PropertyDesc> props;
    props.push_back(stored("on", PropertyType::Bool, on));
    props.push_back(stored("kind", PropertyType::Enum, kind));
    props.back().meta.enumItems = {{"One", 1}, {"Two", 2}};
    props.push_back(stored("bits", PropertyType::Flags, bits));
    props.back().meta.enumItems = {{"A", 1}, {"B", 2}};
    props.push_back(stored("tint", PropertyType::Color, tint));
    props.push_back(stored("pos", PropertyType::Vector, pos));
    props.push_back(stored("file", PropertyType::Path, file));
    props.push_back(stored("notes", PropertyType::String, notes));
    props.back().editor = "text";
    props.push_back(stored("word", PropertyType::String, word));
    props.back().meta.suggestions = {"x", "y"};
    for (PropertyDesc& d : props)
        d.meta.validate = [](const PropertyValue&) { return std::optional<std::string>("No"); };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    // Each refused through its context (as its editor's gesture would).
    f.row("on").context().apply(PropertyValue(false));
    f.row("kind").context().apply(PropertyValue(std::int64_t{2}));
    f.row("bits").context().apply(PropertyValue(std::int64_t{3}));
    f.row("tint").context().apply(PropertyValue(wb::ColorF{0, 1, 0, 1}));
    f.row("pos").context().apply(PropertyValue(wb::PropertyVector{{4, 5, 6, 0}, 3}));
    f.row("file").context().apply(PropertyValue(std::string("/b.txt")));
    f.row("notes").context().apply(PropertyValue(std::string("ho")));
    f.row("word").context().apply(PropertyValue(std::string("y")));
    f.ctx.update(0);
    CHECK(f.log.sets.empty());
    CHECK(std::get<bool>(on));
    // The widgets that show a state of their own: the editor itself, described by the message.
    for (const char* id : {"on", "kind", "bits", "tint", "notes"}) {
        CAPTURE(id);
        wb::Widget* e = f.row(id).editor();
        REQUIRE(e != nullptr);
        CHECK(e->state().has(S::Invalid));
        CHECK(description(*e) == "No");
        REQUIRE(taggedLabel(f.row(id), "property-error") != nullptr);
    }
    CHECK(f.row("kind").editor()->typeName() == "Dropdown");
    CHECK(f.row("bits").editor()->typeName() == "Button");
    CHECK(f.row("tint").editor()->typeName() == "ColorButton");
    CHECK(f.row("notes").editor()->typeName() == "TextEdit");
    // The text fields inside the others (every vector component, the path's field, the combo).
    for (const char* id : {"pos", "file", "word"}) {
        CAPTURE(id);
        const std::vector<wb::TextField*> fields = allOf<wb::TextField>(*f.row(id).editor());
        REQUIRE_FALSE(fields.empty());
        for (wb::TextField* tf : fields) {
            CHECK(tf->invalidReason() == "No");
            CHECK(tf->state().has(S::Invalid));
        }
        REQUIRE(taggedLabel(f.row(id), "property-error") != nullptr);
    }
    CHECK(allOf<wb::TextField>(*f.row("pos").editor()).size() == 3);
    CHECK(f.row("kind").editor()->invalidReason() == "No");
    // cancel() ends a refusal; a description the host set wins over the reason.
    f.row("kind").context().cancel();
    CHECK(description(*f.row("kind").editor()).empty());
    CHECK(f.row("kind").editor()->invalidReason().empty());
    f.row("kind").editor()->setAccessibleDescription("Pick one");
    f.row("kind").context().apply(PropertyValue(std::int64_t{2}));
    CHECK(f.row("kind").editor()->state().has(S::Invalid));
    CHECK(f.row("kind").editor()->invalidReason() == "No");
    CHECK(description(*f.row("kind").editor()) == "Pick one");
    f.row("kind").context().cancel();
    CHECK(description(*f.row("kind").editor()) == "Pick one");
    CHECK_FALSE(f.row("kind").editor()->state().has(S::Invalid));
}

TEST_CASE("an undo or redo that writes a refused row ends its refusal and shows the value") {
    Fixture f;  // name "Ann"
    wb::UndoStack stack;
    f.grid.setUndoStack(&stack);
    std::vector<PropertyDesc> props = f.descs();
    props[3].meta.validate = refuseEmpty;
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Zed");
    f.key(Key::Enter);
    REQUIRE(f.things[0].name == "Zed");
    tf.selectAll();
    f.key(Key::Backspace);
    f.key(Key::Enter);
    REQUIRE(f.row("name").context().refusal().has_value());
    stack.undo();  // from outside the grid
    f.ctx.update(0);
    CHECK(f.things[0].name == "Ann");
    CHECK(tf.text() == "Ann");
    CHECK_FALSE(f.row("name").context().refusal().has_value());
    CHECK(tf.invalidReason().empty());
    CHECK(taggedLabel(f.row("name"), "property-error") == nullptr);
    // Redo too.
    tf.selectAll();
    f.key(Key::Backspace);
    f.key(Key::Enter);
    REQUIRE(f.row("name").context().refusal().has_value());
    stack.redo();
    f.ctx.update(0);
    CHECK(tf.text() == "Zed");
    CHECK_FALSE(f.row("name").context().refusal().has_value());
}

TEST_CASE("Escape reverts a refusal at once even over text typed since") {
    Fixture f;
    std::vector<PropertyDesc> props = f.descs();
    props[3].meta.validate = refuseEmpty;
    props[2].meta.validate = [](const PropertyValue& v) -> std::optional<std::string> {
        if (std::get<std::int64_t>(v) < 0) return std::string("Must be 0 or more");
        return std::nullopt;
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.key(Key::Backspace);
    f.key(Key::Enter);
    REQUIRE(f.row("name").context().refusal().has_value());
    f.type("abc");
    f.key(Key::Escape);
    CHECK(tf.text() == "Ann");
    CHECK(tf.invalidReason().empty());
    CHECK(tf.hasFocus());
    CHECK(f.log.setsOf("name") == 0);
    auto& nf = f.editor<wb::NumberField>("count");
    nf.focus();
    nf.selectAll();
    f.type("-4");
    f.key(Key::Enter);
    REQUIRE(f.row("count").context().refusal().has_value());
    f.type("7");
    f.key(Key::Escape);
    CHECK(nf.text() == "3");
    CHECK(nf.invalidReason().empty());
    CHECK(f.log.setsOf("count") == 0);
}

TEST_CASE("previewEach asks about each distinct value, and one refusal sets nothing") {
    Fixture f({Thing{.count = 1}, Thing{.count = 2}, Thing{.count = 1}});
    std::vector<PropertyDesc> props = f.descs();
    std::vector<std::int64_t> asked;
    props[2].meta.validate = [&asked](const PropertyValue& v) -> std::optional<std::string> {
        asked.push_back(std::get<std::int64_t>(v));
        if (std::get<std::int64_t>(v) > 15) return std::string("At most 15");
        return std::nullopt;
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    PropertyEditorContext& c = f.row("count").context();
    const auto times = [](std::int64_t k) {
        return [k](const PropertyValue& before, std::size_t) { return PropertyValue(std::get<std::int64_t>(before) * k); };
    };
    c.begin();
    c.previewEach(times(5));  // 5, 10, 5: two values
    CHECK(asked == std::vector<std::int64_t>{5, 10});
    CHECK(f.log.setsOf("count") == 3);
    asked.clear();
    c.previewEach(times(10));  // 10, 20, 10: 20 is refused, so no object is set
    CHECK(asked == std::vector<std::int64_t>{10, 20});
    CHECK(f.log.setsOf("count") == 3);
    CHECK(c.refusal() == std::optional<std::string>("At most 15"));
    c.commit();  // the accepted values commit
    CHECK(f.log.ends == std::vector<bool>{true});
    CHECK(f.things[0].count == 5);
    CHECK(f.things[1].count == 10);
    CHECK(f.things[2].count == 5);
}

TEST_CASE("a throwing validator in apply begins no edit, propagates, and ends a refusal shown") {
    Fixture f;
    std::vector<PropertyDesc> props = f.descs();
    bool boom = false;
    props[3].meta.validate = [&boom](const PropertyValue& v) -> std::optional<std::string> {
        if (boom) throw std::runtime_error("validator failed");
        return refuseEmpty(v);
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    PropertyEditorContext& c = f.row("name").context();
    c.apply(PropertyValue(std::string()));
    REQUIRE(c.refusal().has_value());
    boom = true;
    CHECK_THROWS_AS(c.apply(PropertyValue(std::string("Bob"))), std::runtime_error);
    CHECK(f.log.begins.empty());
    CHECK(f.log.setsOf("name") == 0);
    CHECK_FALSE(c.refusal().has_value());
    CHECK(f.editor<wb::TextField>("name").invalidReason().empty());
    CHECK_FALSE(f.grid.editing());
    // The next apply works.
    boom = false;
    c.apply(PropertyValue(std::string("Bob")));
    CHECK(f.things[0].name == "Bob");
    CHECK(f.log.ends == std::vector<bool>{true});
}

TEST_CASE("a validator that calls setProperties leaves the grid consistent") {
    Fixture f;
    std::vector<PropertyDesc> props = f.descs();
    int calls = 0;
    props[3].meta.validate = [&](const PropertyValue& v) -> std::optional<std::string> {
        if (++calls == 1) f.grid.setProperties(f.set(props));
        return refuseEmpty(v);
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& tf = f.editor<wb::TextField>("name");
    tf.focus();
    tf.selectAll();
    f.type("Zed");
    f.key(Key::Enter);
    CHECK(calls == 1);
    CHECK_FALSE(f.grid.editing());
    CHECK(f.log.begins.size() == f.log.ends.size());
    // The validator's setProperties keeps the row (the same descriptors), so its context lives
    // on and the accepted value commits as one edit.
    CHECK(f.log.setsOf("name") == 1);
    CHECK(f.things[0].name == "Zed");
    CHECK(f.log.ends == std::vector<bool>{true});
    // The grid works after.
    tf.selectAll();
    f.type("Kim");
    f.key(Key::Enter);
    CHECK(f.things[0].name == "Kim");
    CHECK_FALSE(f.row("name").context().refusal().has_value());
}

namespace {

// A factory whose editor is a DateField applying each committed date (a PropertyCustom holding
// std::optional<wb::Date>); a refresh shows the value unless the text field has focus.
Factory dateFactory() {
    auto f = std::make_shared<PropertyEditorFactory>();
    f->create = [](wb::Widget& parent, PropertyEditorContext& ctx) -> wb::Widget& {
        auto& df = parent.add<wb::DateField>();
        df.onDateChanged([&ctx](std::optional<wb::Date> d) { ctx.apply(PropertyValue(wb::PropertyCustom{std::any(d)})); });
        return df;
    };
    f->refresh = [](wb::Widget& editor, PropertyEditorContext& ctx) {
        auto* df = dynamic_cast<wb::DateField*>(&editor);
        if (!df || df->textField().hasFocus()) return;
        const PropertyValue v = ctx.value();
        const auto* c = std::get_if<wb::PropertyCustom>(&v);
        const auto* d = c ? std::any_cast<std::optional<wb::Date>>(&c->value) : nullptr;
        df->setDate(d ? *d : std::nullopt);
    };
    return f;
}

// Refuses the weekend of 2026-12-26 and 27 with one message.
std::optional<std::string> refuseWeekend(const PropertyValue& v) {
    const auto* d = std::any_cast<std::optional<wb::Date>>(&std::get<wb::PropertyCustom>(v).value);
    if (d && *d && (**d == wb::Date{2026, 12, 26} || **d == wb::Date{2026, 12, 27}))
        return std::string("Not on a weekend");
    return std::nullopt;
}

}  // namespace

TEST_CASE("a refusal and a DateField's own invalid reason on one text field leave each other alone") {
    Fixture f;
    PropertyValue store(wb::PropertyCustom{std::any(std::optional<wb::Date>(wb::Date{2026, 12, 22}))});
    PropertyDesc when = stored("when", PropertyType::Custom, store);
    when.editorFactory = dateFactory();
    when.meta.validate = refuseWeekend;
    std::vector<PropertyDesc> props{when};
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& df = f.editor<wb::DateField>("when");
    wb::TextField& tf = df.textField();
    const auto retype = [&](const std::string& t) {
        tf.selectAll();
        f.key(Key::Backspace);
        if (!t.empty()) f.type(t);
        f.key(Key::Enter);
    };
    tf.focus();
    f.ctx.update(0);

    // Saturday is refused, then Sunday with the same message: the DateField's successful commit
    // of Sunday does not take the refusal off the field.
    retype("2026-12-26");
    REQUIRE(f.row("when").context().refusal() == std::optional<std::string>("Not on a weekend"));
    CHECK(tf.invalidReason() == "Not on a weekend");
    retype("2026-12-27");
    REQUIRE(f.row("when").context().refusal() == std::optional<std::string>("Not on a weekend"));
    CHECK(tf.invalidReason() == "Not on a weekend");
    CHECK(tf.state().has(wb::WidgetState::Invalid));
    CHECK(description(tf) == "Not on a weekend");

    // Text that is not a date takes the field over; the refusal ending leaves that reason.
    retype("2026-02-30");
    const std::string notADate = tf.invalidReason();
    CHECK(notADate.rfind("Not a date", 0) == 0);
    f.grid.setProperties(f.set(props));  // another selection: the refusal ends
    f.ctx.update(0);
    REQUIRE_FALSE(f.row("when").context().refusal().has_value());
    CHECK(tf.invalidReason() == notADate);
    CHECK(tf.state().has(wb::WidgetState::Invalid));
    CHECK(df.invalidReason() == notADate);

    // A Monday commits and clears it all.
    retype("2026-12-28");
    CHECK(tf.invalidReason().empty());
    CHECK_FALSE(tf.state().has(wb::WidgetState::Invalid));
    const auto* got = std::any_cast<std::optional<wb::Date>>(&std::get<wb::PropertyCustom>(store).value);
    REQUIRE(got != nullptr);
    CHECK(*got == wb::Date{2026, 12, 28});
}

TEST_CASE("a DateField editor and its text field are read with the row's name") {
    Fixture f;
    PropertyValue store(wb::PropertyCustom{std::any(std::optional<wb::Date>(wb::Date{2026, 12, 22}))});
    PropertyDesc when = stored("when", PropertyType::Custom, store);
    when.editorFactory = dateFactory();
    std::vector<PropertyDesc> props{when};
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& df = f.editor<wb::DateField>("when");
    wb::AccessInfo row, editor, text;
    f.row("when").describeAccessibilityInto(row);
    df.describeAccessibilityInto(editor);
    df.textField().describeAccessibilityInto(text);
    REQUIRE_FALSE(row.name.empty());
    CHECK(editor.name == row.name);
    CHECK(text.name == row.name);
}

TEST_CASE("a refused apply over a DateField showing text that is not a date keeps its own reason") {
    // Paste, Reset to Default and a drop all apply through the editor's context, as here.
    Fixture f;
    PropertyValue store(wb::PropertyCustom{std::any(std::optional<wb::Date>(wb::Date{2026, 12, 22}))});
    PropertyDesc when = stored("when", PropertyType::Custom, store);
    when.editorFactory = dateFactory();
    when.meta.validate = refuseWeekend;
    std::vector<PropertyDesc> props{when};
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    auto& df = f.editor<wb::DateField>("when");
    wb::TextField& tf = df.textField();
    tf.focus();
    f.ctx.update(0);
    tf.selectAll();
    f.key(Key::Backspace);
    f.type("2026-02-30");
    f.key(Key::Enter);
    const std::string notADate = tf.invalidReason();
    REQUIRE(notADate.rfind("Not a date", 0) == 0);
    // A refused value: the refusal shows on the row, and the field keeps the DateField's reason.
    f.row("when").context().apply(
        PropertyValue(wb::PropertyCustom{std::any(std::optional<wb::Date>(wb::Date{2026, 12, 26}))}));
    f.ctx.update(0);
    REQUIRE(f.row("when").context().refusal() == std::optional<std::string>("Not on a weekend"));
    CHECK(tf.invalidReason() == notADate);
    CHECK(df.invalidReason() == notADate);
    // The refusal ends while the field still holds the bad text (it has focus: no refresh).
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    REQUIRE_FALSE(f.row("when").context().refusal().has_value());
    CHECK(tf.text() == "2026-02-30");
    CHECK(tf.invalidReason() == notADate);
    CHECK(tf.state().has(wb::WidgetState::Invalid));
    CHECK(df.invalidReason() == notADate);
}

TEST_CASE("Paste and Reset to Default go through validation") {
    Fixture f;  // speed 2.5, default 1
    std::vector<PropertyDesc> props = f.descs();
    REQUIRE(props[1].id == "speed");
    props[1].meta.validate = [](const PropertyValue& v) -> std::optional<std::string> {
        if (std::get<double>(v) < 2) return std::string("At least 2");
        return std::nullopt;
    };
    f.grid.setProperties(f.set(props));
    f.ctx.update(0);
    f.platform.clipboard = "1.5";
    f.menu("speed", "Paste");
    CHECK(f.log.setsOf("speed") == 0);
    CHECK(f.log.begins.empty());
    CHECK(f.row("speed").context().refusal() == std::optional<std::string>("At least 2"));
    CHECK(f.editor<wb::NumberField>("speed").invalidReason() == "At least 2");
    f.platform.clipboard = "3";
    f.menu("speed", "Paste");
    CHECK(f.things[0].speed == 3);
    CHECK_FALSE(f.row("speed").context().refusal().has_value());
    f.menu("speed", "Reset to Default");  // 1: refused
    CHECK(f.things[0].speed == 3);
    CHECK(f.log.setsOf("speed") == 1);
    CHECK(f.row("speed").context().refusal() == std::optional<std::string>("At least 2"));
}

// A custom editor of fields, each with its own DragLabel: the label's name alone does not say
// which row it is in, so the field is named by the row and its component, as without a DragLabel.
// A field with a label() of its own keeps the DragLabel's, and one the app linked to another label
// keeps that.
TEST_CASE("a custom editor's fields with DragLabels are named after the row") {
    wb::Context ctx;
    auto& grid = ctx.createWindow({.size{500, 300}}).root().add<wb::PropertyGrid>();
    wb::PropertySet set;
    set.objects = 1;
    wb::PropertyDesc d;
    d.id = "position";
    d.type = wb::PropertyType::Vector;
    d.meta.componentLabels = {"X", "Y", "Z", "W"};
    d.get = [](std::size_t) -> PropertyValue {
        wb::PropertyVector v;
        v.size = 2;
        return v;
    };
    d.set = [](std::size_t, const PropertyValue&) {};
    std::vector<wb::NumberField*> fields;
    auto editor = std::make_shared<PropertyEditorFactory>();
    editor->create = [&fields](wb::Widget& parent, PropertyEditorContext&) -> wb::Widget& {
        auto& row = parent.add<wb::Row>();
        auto& title = row.add<wb::Label>("Depth");
        for (const char* letter : {"X", "Y", "Z", "W"}) {
            auto& drag = row.add<wb::DragLabel>(letter);
            auto& field = row.add<wb::NumberField>();
            if (fields.size() == 2) field.setLabeledBy(&title);
            if (fields.size() == 3) field.setLabel("Own");
            drag.setTarget(&field);
            fields.push_back(&field);
        }
        return row;
    };
    d.editorFactory = editor;
    set.properties.push_back(d);
    grid.setProperties(std::move(set));
    ctx.update(0);
    REQUIRE(fields.size() == 4);
    const auto nameOf = [](const wb::Widget& w) {
        wb::AccessInfo info;
        w.describeAccessibilityInto(info);
        return info.name;
    };
    CHECK(nameOf(*fields[0]) == "Position X");
    CHECK(nameOf(*fields[1]) == "Position Y");
    CHECK(nameOf(*fields[2]) == "Depth");
    CHECK(nameOf(*fields[3]) == "W");  // the link wins over the field's own label()
    CHECK(fields[3]->labeledBy() != nullptr);
}

TEST_CASE("another finger's lost release leaves a row's divider drag alone") {
    Fixture f;
    f.show();
    wb::PropertyRow& r = f.row("speed");
    const auto touch = [&](PointerAction a, wb::Vec2 p, std::uint64_t id) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, wb::PointerType::Touch, p, 0, id});
        f.ctx.update(0);
    };
    const wb::Rect b = r.bounds();
    const float y = b.center().y, edge = b.x + 0.4f * b.w;
    const wb::Vec2 name{b.x + 2, y};
    REQUIRE(f.win.widgetAt(name, wb::PointerType::Touch) == &r);
    touch(PointerAction::Down, {edge, y}, 1);
    touch(PointerAction::Down, name, 2);
    touch(PointerAction::Down, name, 2);  // finger 2's release never came
    touch(PointerAction::Move, {edge + 0.1f * b.w, y}, 1);
    CHECK(f.grid.nameFraction() == doctest::Approx(0.5));
    touch(PointerAction::Up, {edge + 0.1f * b.w, y}, 1);
}
