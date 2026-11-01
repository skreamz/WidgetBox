// PropertyGrid (include/widgetbox/property_grid.hpp): rows, categories, edits, the leaf editors,
// mixed values, errors, search, the name column and the row menu.
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/text_field.hpp"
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
    auto* search = dynamic_cast<wb::TextField*>(f.grid.children().at(0).get());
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
