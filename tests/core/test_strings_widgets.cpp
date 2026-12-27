// The texts of the property grid, docking, the colour picker and the game widgets, and the names and
// states that widgets speak, in another language: set before and while they show.
#include <doctest/doctest.h>

#include <algorithm>
#include <any>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/minimap.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/undo.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PluralForm;
using wb::PointerAction;
using wb::PointerType;
using wb::PropertyDesc;
using wb::PropertyType;
using wb::PropertyValue;
using wb::StringId;
using wb::Strings;

using Texts = std::vector<std::string>;

void put(Strings& s, StringId id, std::string text) { CHECK_FALSE(s.set(id, std::move(text))); }

// Every text of the library between two marks: `open` and '>'.
Strings marked(const std::string& open = "<") {
    Strings s;
    for (const StringId id : Strings::all()) {
        const std::string one = Strings().get(id, PluralForm::One);
        put(s, id, open + std::string(Strings::english(id)) + ">");
        if (one != Strings::english(id)) CHECK_FALSE(s.set(id, PluralForm::One, open + one + ">"));
    }
    return s;
}

// The mono test font draws every glyph as the same quad, so a spy records what was shaped.
struct SpyFont : wb::MonoTestFont {
    std::set<std::string>* shaped;
    explicit SpyFont(std::set<std::string>* log) : shaped(log) {}
    wb::GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        shaped->emplace(t);
        return MonoTestFont::shape(t, family, size, scale, o);
    }
};

template <class T>
void collect(const wb::Widget& w, std::vector<T*>& out) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
        collect(*c, out);
    }
}
template <class T>
std::vector<T*> all(const wb::Widget& w) {
    std::vector<T*> out;
    collect(w, out);
    return out;
}

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{900, 900}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::test::RecordingAccessBridge bridge;

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.setAppleModifiers(false);
        frame();
    }
    ~Fixture() {
        ctx.setAccessibilityBridge(nullptr);
        ctx.setPlatform(nullptr);
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    void set(Strings s) {
        ctx.setStrings(std::move(s));
        frame();
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        frame();
    }
    void type(std::string text) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(text)});
        frame();
    }
    void click(wb::Vec2 p, int button = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, button, 1, 1, {}});
        frame();
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, button, 1, 1, {}});
        frame();
    }
    // What a screen reader has: the tree's node, not a description made for the test.
    const wb::AccessInfo& node(const wb::Widget& w, std::uint32_t part = 0) {
        const wb::AccessNode* n = ctx.accessibilityTree()->node({w.serial(), part});
        REQUIRE(n != nullptr);
        return n->info;
    }
    std::string name(const wb::Widget& w, std::uint32_t part = 0) { return node(w, part).name; }
    std::string value(const wb::Widget& w, std::uint32_t part = 0) { return node(w, part).value; }
    void pointer(PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, 0, 1, 1, {}});
        frame();
    }
    void choose(std::string_view text) {
        for (const wb::MenuItem* i : all<wb::MenuItem>(openMenu()))
            if (i->text() == text) {
                REQUIRE(i->enabled());
                const wb::Rect r = i->bounds();
                click({r.x + r.w * 0.5f, r.y + r.h * 0.5f});
                return;
            }
        FAIL("no such item: " << text);
    }
    // Whether the bridge was told that w, or its part, changed.
    bool heard(const wb::Widget& w, std::uint32_t part = 0) const {
        const wb::AccessNodeId id{w.serial(), part};
        return bridge.count(wb::AccessEvent::Kind::NodeChanged, id) + bridge.count(wb::AccessEvent::Kind::ValueChanged, id) > 0;
    }
    wb::Menu& openMenu() {
        for (const auto& c : win.overlay().children())
            if (auto* m = dynamic_cast<wb::Menu*>(c.get()); m && m->isOpen()) return *m;
        FAIL("no menu is open");
        std::abort();
    }
    Texts menuTexts() {
        Texts out;
        for (const wb::MenuItem* i : all<wb::MenuItem>(openMenu())) out.push_back(i->text());
        return out;
    }
};

// Objects for the grid: a size, options, a list of names, a list of numbers and values that fail.
struct Thing {
    double size = 1;
    std::string notes = "menu";
    std::int64_t options = 0;
    std::vector<std::string> tags{};
    std::vector<double> marks{};
};

struct GridFixture : Fixture {
    std::vector<Thing> things;
    wb::UndoStack undo;
    std::optional<std::string> broken;  // what "broken"'s getter throws; a number when it is empty
    wb::PropertyGrid* grid = nullptr;

    explicit GridFixture(std::vector<Thing> t) : things(std::move(t)) {}

    template <class T>
    PropertyDesc list(std::string id, std::vector<T> Thing::* member) {
        PropertyDesc d;
        d.id = std::move(id);
        d.type = PropertyType::Array;
        auto a = std::make_shared<wb::PropertyArray>();
        a->size = [this, member](std::size_t o) { return (things.at(o).*member).size(); };
        a->element = [this, member](std::size_t k) {
            PropertyDesc e;
            e.type = std::is_same_v<T, double> ? PropertyType::Float : PropertyType::String;
            e.get = [this, member, k](std::size_t o) { return PropertyValue((things.at(o).*member).at(k)); };
            e.set = [this, member, k](std::size_t o, const PropertyValue& v) {
                (things.at(o).*member).at(k) = std::get<T>(v);
            };
            return e;
        };
        a->insert = [this, member](std::size_t o, std::size_t at) {
            auto& v = things.at(o).*member;
            v.insert(v.begin() + static_cast<std::ptrdiff_t>(at), T{});
        };
        a->remove = [this, member](std::size_t o, std::size_t at) {
            auto& v = things.at(o).*member;
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(at));
        };
        a->move = [this, member](std::size_t o, std::size_t from, std::size_t to) {
            auto& v = things.at(o).*member;
            std::swap(v.at(from), v.at(to));  // neighbours only, as the menu moves
        };
        a->save = [this, member](std::size_t o) { return std::any(things.at(o).*member); };
        a->restore = [this, member](std::size_t o, const std::any& v) {
            things.at(o).*member = std::any_cast<const std::vector<T>&>(v);
        };
        d.array = std::move(a);
        return d;
    }
    wb::PropertySet properties() {
        wb::PropertySet set;
        set.objects = things.size();
        PropertyDesc size;
        size.id = "size";
        size.type = PropertyType::Float;
        size.meta.defaultValue = PropertyValue(3.0);
        size.get = [this](std::size_t o) { return PropertyValue(things.at(o).size); };
        size.set = [this](std::size_t o, const PropertyValue& v) { things.at(o).size = std::get<double>(v); };
        set.properties.push_back(std::move(size));
        PropertyDesc options;
        options.id = "options";
        options.type = PropertyType::Flags;
        options.meta.enumItems = {{"Loud", 1}, {"Fast", 2}};
        options.get = [this](std::size_t o) { return PropertyValue(things.at(o).options); };
        options.set = [this](std::size_t o, const PropertyValue& v) { things.at(o).options = std::get<std::int64_t>(v); };
        set.properties.push_back(std::move(options));
        set.properties.push_back(list("tags", &Thing::tags));
        set.properties.push_back(list("marks", &Thing::marks));
        PropertyDesc fails;
        fails.id = "broken";
        fails.type = PropertyType::String;
        fails.get = [this](std::size_t) -> PropertyValue {
            if (!broken) throw 5;
            throw std::runtime_error(*broken);
        };
        set.properties.push_back(std::move(fails));
        PropertyDesc wrong;
        wrong.id = "wrong";
        wrong.type = PropertyType::String;
        wrong.get = [](std::size_t) { return PropertyValue(true); };
        set.properties.push_back(std::move(wrong));
        PropertyDesc notes;
        notes.id = "notes";
        notes.type = PropertyType::String;
        notes.editor = "text";
        notes.get = [this](std::size_t o) { return PropertyValue(things.at(o).notes); };
        notes.set = [this](std::size_t o, const PropertyValue& v) { things.at(o).notes = std::get<std::string>(v); };
        notes.meta.acceptDrop = [](const wb::DragEvent& e) -> std::optional<PropertyValue> {
            if (const auto t = e.data.text("test/note")) return PropertyValue(std::string(*t));
            return std::nullopt;
        };
        set.properties.push_back(std::move(notes));
        PropertyDesc odd;
        odd.id = "odd";
        odd.type = PropertyType::Custom;
        odd.editor = "curve";
        set.properties.push_back(std::move(odd));
        return set;
    }
    void addGrid() {
        grid = &col.add<wb::PropertyGrid>();
        fill(*grid);
        frame();
        frame();
    }
    void fill(wb::PropertyGrid& g) {
        g.layout().preferred = wb::Size{800, 800};
        g.setUndoStack(&undo);
        g.setProperties(properties());
    }
    // What a screen reader says of the row's value.
    std::string shown(std::initializer_list<std::string> path) {
        const wb::PropertyRow* r = grid->rowFor(path);
        REQUIRE(r != nullptr);
        return value(*r);
    }
    void rowMenu(std::initializer_list<std::string> path) {
        const wb::PropertyRow* r = grid->rowFor(path);
        REQUIRE(r != nullptr);
        const wb::Rect b = r->nameLabel()->bounds();
        click({b.x + 2, b.y + b.h * 0.5f}, 2);
    }
    bool hasText(std::string_view text) {
        for (const wb::Label* l : all<wb::Label>(*grid))
            if (l->text() == text && l->visible()) return true;
        for (const wb::Button* b : all<wb::Button>(*grid))
            if (b->text() == text && b->visible()) return true;
        return false;
    }
};

struct DockFixture : Fixture {
    wb::DockSpace& space = col.add<wb::DockSpace>();
    DockFixture() { space.layout().stretch = 1; }
};

wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

}  // namespace

TEST_CASE("the property grid is translated while open") {
    GridFixture f({{.tags = {"a"}, .marks = std::vector<double>(150)}});
    f.broken = "{no} luck";
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    g.rowFor({"tags"})->setExpanded(true);
    g.rowFor({"marks"})->setExpanded(true);
    f.frame();
    wb::TextField& search = *all<wb::TextField>(g).front();

    // English first, as it always was.
    CHECK(search.placeholder() == "Search");
    CHECK(f.name(g) == "Properties");
    CHECK(f.name(g.scrollArea()) == "Properties");
    CHECK(f.hasText("(none)"));
    CHECK(f.shown({"tags"}) == "1 element");
    CHECK(f.shown({"marks"}) == "150 elements");
    CHECK(f.shown({"broken"}) == "Error: {no} luck");
    CHECK(f.shown({"wrong"}) == "Error: the getter answered a value of another type");
    CHECK(f.shown({"odd"}) == "No editor for 'curve'");
    CHECK(f.hasText("Show 100 more"));
    CHECK(f.name(*g.rowFor({"tags", "0"})) == "Element 0");
    CHECK(f.name(*g.rowFor({"tags", "0"})->editor()) == "Element 0");

    // An edit is under way, with text typed.
    wb::PropertyRow* size = g.rowFor({"size"});
    size->editor()->focus();
    f.type("4");
    auto* field = dynamic_cast<wb::NumberField*>(size->editor());
    REQUIRE(field != nullptr);
    const std::string typed = field->text();
    f.bridge.clear();

    f.set(marked());
    CHECK(search.placeholder() == "<Search>");
    CHECK(f.name(g) == "<Properties>");
    CHECK(f.name(g.scrollArea()) == "<Properties>");
    CHECK(f.hasText("<(none)>"));
    CHECK(f.shown({"tags"}) == "<1 element>");
    CHECK(f.shown({"marks"}) == "<150 elements>");
    CHECK(f.shown({"broken"}) == "<Error: {no} luck>");
    CHECK(f.shown({"wrong"}) == "<Error: the getter answered a value of another type>");
    CHECK(f.shown({"odd"}) == "<No editor for 'curve'>");
    CHECK(f.hasText("<Show 100 more>"));
    CHECK_FALSE(f.hasText("Show 100 more"));
    CHECK(f.name(*g.rowFor({"tags", "0"})) == "<Element 0>");
    CHECK(f.name(*g.rowFor({"tags", "0"})->editor()) == "<Element 0>");
    CHECK(f.heard(g));
    CHECK(f.heard(*g.rowFor({"tags"})));
    CHECK(f.heard(*g.rowFor({"broken"})));

    // What the user had open stays.
    CHECK(g.rowFor({"size"}) == size);
    CHECK(size->editor() == field);
    CHECK(field->hasFocus());
    CHECK(field->text() == typed);
    CHECK(g.rowFor({"tags"})->expanded());
    CHECK(g.rowFor({"marks"})->expanded());
    f.key(wb::Key::Escape);

    // A value read again, and rows made in the new language.
    f.broken.reset();
    g.refresh();
    f.frame();
    CHECK(f.shown({"broken"}) == "<Error: unknown exception>");
    REQUIRE(g.insertElement({"tags"}, 1));
    f.frame();
    CHECK(f.shown({"tags"}) == "<2 elements>");
    CHECK(f.name(*g.rowFor({"tags", "1"})) == "<Element 1>");
    f.set(Strings{});
    CHECK(f.shown({"broken"}) == "Error: unknown exception");
    CHECK(f.shown({"tags"}) == "2 elements");
    CHECK(f.name(*g.rowFor({"tags", "1"})) == "Element 1");
}

TEST_CASE("a property grid's filter and its differing lists follow the language") {
    GridFixture f({{.tags = {"a"}}, {.tags = {"a", "b"}}});
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    g.rowFor({"tags"})->setExpanded(true);
    f.frame();
    CHECK(f.shown({"tags"}) == "\u2014 elements");
    CHECK(f.hasText("Arrays differ in size"));
    f.set(marked());
    CHECK(f.shown({"tags"}) == "<\u2014 elements>");
    CHECK(f.hasText("<Arrays differ in size>"));

    g.setFilterText("tag");
    f.frame();
    f.set(marked("["));
    CHECK(g.filterText() == "tag");
    CHECK(all<wb::TextField>(g).front()->text() == "tag");
    CHECK(g.rowFor({"tags"}) != nullptr);
    CHECK(g.rowFor({"size"}) == nullptr);
    CHECK(f.shown({"tags"}) == "[\u2014 elements>");
}

TEST_CASE("a property grid filled before it is in a window takes the language there") {
    GridFixture f({{.tags = {"a", "b"}}});
    f.set(marked());
    struct Holder : wb::Column {
        explicit Holder(const std::function<void(wb::PropertyGrid&)>& fill) { fill(add<wb::PropertyGrid>()); }
    };
    auto& holder = f.col.add<Holder>([&](wb::PropertyGrid& g) {
        f.fill(g);
        g.rowFor({"tags"})->setExpanded(true);
    });
    f.grid = all<wb::PropertyGrid>(holder).front();
    f.frame();
    CHECK(all<wb::TextField>(*f.grid).front()->placeholder() == "<Search>");
    CHECK(f.hasText("<(none)>"));
    CHECK(f.shown({"tags"}) == "<2 elements>");
    CHECK(f.name(*f.grid->rowFor({"tags", "0"})) == "<Element 0>");
    CHECK(f.shown({"wrong"}) == "<Error: the getter answered a value of another type>");
}

TEST_CASE("the property grid's menu is translated while open") {
    GridFixture f({{.tags = {"a", "b"}}});
    f.addGrid();
    f.grid->rowFor({"tags"})->setExpanded(true);
    f.frame();
    f.rowMenu({"size"});
    CHECK(f.menuTexts() == Texts{"Copy", "Paste", "Reset to Default"});
    f.set(marked());
    CHECK(f.menuTexts() == Texts{"<Copy>", "<Paste>", "<Reset to Default>"});
    f.key(wb::Key::Escape);
    f.rowMenu({"tags"});
    CHECK(f.menuTexts() == Texts{"<Copy>", "<Paste>", "<Add Element>"});
    f.key(wb::Key::Escape);
    f.rowMenu({"tags", "0"});
    CHECK(f.menuTexts() == Texts{"<Copy>", "<Paste>", "<Insert Element Above>", "<Remove Element>", "<Move Up>",
                                 "<Move Down>"});
    f.set(Strings{});
    CHECK(f.menuTexts() ==
          Texts{"Copy", "Paste", "Insert Element Above", "Remove Element", "Move Up", "Move Down"});
}

TEST_CASE("an app's texts in a property grid stay over a language change") {
    GridFixture f({{.tags = {"a"}}});
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    g.rowFor({"tags"})->setExpanded(true);
    f.frame();
    wb::TextField& search = *all<wb::TextField>(g).front();
    // The English words, given by the app: they are its own.
    search.setPlaceholder("Search");
    g.setAccessibleName("Properties");
    g.scrollArea().setAccessibleName("Properties");
    g.rowFor({"tags", "0"})->editor()->setAccessibleName("Element 0");
    f.set(marked());
    CHECK(search.placeholder() == "Search");
    CHECK(f.name(g) == "Properties");
    CHECK(f.name(g.scrollArea()) == "Properties");
    CHECK(f.name(*g.rowFor({"tags", "0"})->editor()) == "Element 0");
    CHECK(f.name(*g.rowFor({"tags", "0"})) == "<Element 0>");  // the row was not named
}

TEST_CASE("undo names keep the language they were made in") {
    GridFixture f({{.tags = {"a"}}});
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    const auto commit = [&](double v) {
        g.rowFor({"size"})->context().apply(PropertyValue(v));
        f.frame();
    };
    commit(2);
    CHECK(f.undo.undoLabel() == "Edit Size");
    Strings german;
    put(german, StringId::PropertyUndoEdit, "{property} \u00e4ndern");
    put(german, StringId::PropertyUndoAdd, "Element zu {property}");
    put(german, StringId::PropertyUndoRemove, "Element aus {property}");
    put(german, StringId::PropertyUndoReset, "{property}: Vorgabe");
    // An edit begun before the change ends after it.
    g.rowFor({"size"})->context().begin();
    g.rowFor({"size"})->context().preview(PropertyValue(5.0));
    f.set(german);
    CHECK(f.undo.undoLabel() == "Edit Size");
    g.rowFor({"size"})->context().commit();
    CHECK(f.undo.count() == 2);
    CHECK(f.undo.undoLabel() == "Edit Size");
    commit(7);
    CHECK(f.undo.undoLabel() == "Size \u00e4ndern");
    REQUIRE(g.insertElement({"tags"}, 0));
    CHECK(f.undo.undoLabel() == "Element zu Tags");
    REQUIRE(g.removeElement({"tags"}, 0));
    CHECK(f.undo.undoLabel() == "Element aus Tags");
    f.frame();
    f.rowMenu({"size"});
    wb::MenuItem* reset = all<wb::MenuItem>(f.openMenu()).back();
    const wb::Rect r = reset->bounds();
    f.click({r.x + r.w * 0.5f, r.y + r.h * 0.5f});
    CHECK(f.undo.undoLabel() == "Size: Vorgabe");
    // Back through all of them: each has the name it was given.
    f.set(Strings{});
    Texts names;
    while (f.undo.canUndo()) {
        names.push_back(f.undo.undoLabel());
        f.undo.undo();
    }
    CHECK(names == Texts{"Size: Vorgabe", "Element aus Tags", "Element zu Tags", "Size \u00e4ndern", "Edit Size",
                         "Edit Size"});
}

TEST_CASE("dock menus and the empty dock are translated") {
    std::set<std::string> shaped;
    DockFixture f;
    f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
    f.frame();
    CHECK(wb::DockStack::kEmptyText == "Drop panels here");
    CHECK(Strings::english(StringId::DockEmpty) == wb::DockStack::kEmptyText);
    CHECK(shaped.contains("Drop panels here"));
    f.set(marked());
    CHECK(shaped.contains("<Drop panels here>"));

    wb::DockPanel& scene = f.space.addPanel<wb::DockPanel>("scene", "Scene");
    f.frame();
    auto* stack = dynamic_cast<wb::DockStack*>(scene.parent());
    REQUIRE(stack != nullptr);
    const wb::Rect tab = stack->bar().tabRect(0);
    const wb::Vec2 at{tab.x + tab.w * 0.5f, tab.y + tab.h * 0.5f};
    f.click(at, 2);
    CHECK(f.menuTexts() == Texts{"<Maximize>", "<Float>", "<Dock Back>", "<Dock To...>", "<Close>"});
    f.set(Strings{});
    CHECK(f.menuTexts() == Texts{"Maximize", "Float", "Dock Back", "Dock To...", "Close"});
    f.key(wb::Key::Escape);
    f.space.setMaximized(&scene);
    f.set(marked());
    f.click(at, 2);
    CHECK(f.menuTexts().front() == "<Restore>");
    // The app's titles and the saved layout are not the library's texts.
    CHECK(scene.title() == "Scene");
    CHECK(f.space.saveLayout().find('<') == std::string::npos);
}

TEST_CASE("the colour picker is translated") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    picker.setHdr(true);
    picker.setSwatches({{1, 0, 0, 1}, {0, 1, 0, 1}});
    picker.setColor({1, 0.5f, 0, 1});
    f.frame();
    const auto letters = [&] {
        Texts out;
        for (const wb::DragLabel* l : all<wb::DragLabel>(picker)) out.push_back(l->text());
        return out;
    };
    const auto fields = [&] {
        Texts out;
        for (const wb::NumberField* n : all<wb::NumberField>(picker)) out.push_back(f.name(*n));
        return out;
    };
    // Name and value of the parts that are not fields, in order.
    const auto parts = [&] {
        Texts out;
        for (const wb::Widget* w : all<wb::Widget>(picker))
            if (w->typeName() == "ColorArea" || w->typeName() == "ColorStrip")
                out.push_back(f.name(*w) + "|" + f.value(*w));
        return out;
    };
    const auto named = [&](std::string_view label) {
        std::size_t n = 0;
        for (const wb::Widget* w : all<wb::Widget>(picker)) n += w->label() == label ? 1u : 0u;
        return n;
    };
    wb::Dropdown& mode = *all<wb::Dropdown>(picker).front();
    CHECK(letters() == Texts{"R", "G", "B", "A", "Intensity"});
    CHECK(fields() == Texts{"Red", "Green", "Blue", "Alpha", "Intensity"});
    CHECK(parts() == Texts{"Saturation and value|S 100%, V 100%", "Hue|30 degrees", "Alpha|100%"});
    CHECK(mode.items() == Texts{"RGB", "HSV"});

    f.set(marked());
    CHECK(letters() == Texts{"<R>", "<G>", "<B>", "<A>", "<Intensity>"});
    CHECK(fields() == Texts{"<Red>", "<Green>", "<Blue>", "<Alpha>", "<Intensity>"});
    CHECK(parts() == Texts{"<Saturation and value>|<S 100%, V 100%>", "<Hue>|<30 degrees>", "<Alpha>|<100%>"});
    CHECK(f.name(mode) == "<Color model>");
    CHECK(f.value(mode) == "<RGB>");
    CHECK(mode.selected() == 0u);
    CHECK(named("<Original>") == 1);
    CHECK(named("<Current>") == 1);
    CHECK(named("<Swatch>") == 2);
    CHECK(f.name(*all<wb::TextField>(picker).front()) == "<Hex>");

    // After a model change, in the language and after another change of it.
    mode.focus();
    f.key(wb::Key::Enter);
    REQUIRE(mode.isOpen());
    f.set(marked("["));  // while its list is open
    CHECK(mode.isOpen());
    CHECK(mode.items() == Texts{"[RGB>", "[HSV>"});
    f.key(wb::Key::Down);
    f.key(wb::Key::Enter);
    REQUIRE(mode.selected() == 1u);
    CHECK(letters() == Texts{"[H>", "[S>", "[V>", "[A>", "[Intensity>"});
    CHECK(fields() == Texts{"[Hue>", "[Saturation>", "[Value>", "[Alpha>", "[Intensity>"});
    f.set(Strings{});
    CHECK(letters() == Texts{"H", "S", "V", "A", "Intensity"});
    CHECK(f.value(mode) == "HSV");
    f.set(marked());
    picker.setSwatches({{0, 0, 1, 1}});
    f.frame();
    CHECK(named("<Swatch>") == 1);
}

TEST_CASE("an app's texts in a colour picker stay, and a ColorButton's picker opens translated") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    picker.setSwatches({{1, 0, 0, 1}, {0, 1, 0, 1}});
    f.frame();
    std::vector<wb::Widget*> swatches;
    for (wb::Widget* w : all<wb::Widget>(picker))
        if (w->label() == "Swatch") swatches.push_back(w);
    REQUIRE(swatches.size() == 2);
    swatches[0]->setLabel("Swatch");  // the app's now
    all<wb::NumberField>(picker)[0]->setAccessibleName("Red");
    all<wb::DragLabel>(picker)[1]->setText("G");
    all<wb::Dropdown>(picker)[0]->setItems({"RGB", "HSV"});
    f.set(marked());
    CHECK(swatches[0]->label() == "Swatch");
    CHECK(swatches[1]->label() == "<Swatch>");
    CHECK(f.name(*all<wb::NumberField>(picker)[0]) == "Red");
    CHECK(f.name(*all<wb::NumberField>(picker)[1]) == "<Green>");
    CHECK(all<wb::DragLabel>(picker)[1]->text() == "G");
    CHECK(all<wb::DragLabel>(picker)[0]->text() == "<R>");
    CHECK(all<wb::Dropdown>(picker)[0]->items() == Texts{"RGB", "HSV"});

    // Made before it was in the window, which is translated already.
    auto& late = f.col.add<wb::ColorPicker>();
    f.frame();
    CHECK(all<wb::DragLabel>(late)[0]->text() == "<R>");
    CHECK(f.name(*all<wb::NumberField>(late)[0]) == "<Red>");

    auto& button = f.col.add<wb::ColorButton>(wb::ColorF{1, 0, 0, 1});
    f.frame();
    button.open();
    f.frame();
    const auto popups = all<wb::Popup>(f.win.overlay());
    REQUIRE(popups.size() == 1);
    CHECK(f.name(*popups[0]) == "<Color picker>");
    CHECK(all<wb::DragLabel>(*popups[0])[0]->text() == "<R>");
}

TEST_CASE("default spoken names follow the language") {
    Fixture f;
    auto& row = f.col.add<wb::Row>();
    auto& compass = row.add<wb::Compass>();
    auto& map = row.add<wb::Minimap>();
    auto& stick = row.add<wb::VirtualStick>();
    auto& screens = f.col.add<wb::ScreenStack>();
    screens.push<wb::Column>();
    auto& tabs = f.col.add<wb::TabBar>();
    tabs.addTab({.text = "One"});
    auto& grid = f.col.add<wb::PropertyGrid>();
    auto& button = f.col.add<wb::ColorButton>();
    f.frame();
    button.open();
    f.frame();
    const auto popups = all<wb::Popup>(f.win.overlay());
    const auto open = std::ranges::find_if(popups, [](const wb::Popup* p) { return p->isOpen(); });
    REQUIRE(open != popups.end());
    wb::Widget& popup = **open;

    struct Named {
        wb::Widget* widget;
        std::string english;
    };
    const Named names[] = {{&compass, "Compass"}, {&map, "Map"},   {&stick, "Movement stick"},
                           {&screens, "Screens"}, {&tabs, "Tabs"}, {&grid, "Properties"},
                           {&popup, "Color picker"}};
    for (const Named& n : names) {
        CAPTURE(n.english);
        CHECK(f.name(*n.widget) == n.english);
    }
    f.bridge.clear();
    f.set(marked());
    for (const Named& n : names) {
        CAPTURE(n.english);
        CHECK(f.name(*n.widget) == "<" + n.english + ">");
        CHECK(f.heard(*n.widget));
    }
    // The app's names, also the library's words, stay.
    for (const Named& n : names) n.widget->setAccessibleName(n.english);
    f.set(marked("["));
    for (const Named& n : names) {
        CAPTURE(n.english);
        CHECK(f.name(*n.widget) == n.english);
    }
    // So do labels, and a menu that nothing named speaks the language too.
    auto& other = f.col.add<wb::TabBar>();
    other.setLabel("Tabs");
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Go", [] {});
    f.frame();
    CHECK(f.name(other) == "Tabs");
    CHECK(describe(menu).name == "[Menu>");
}

TEST_CASE("compass letters follow the language until the app sets its own") {
    std::set<std::string> shaped;
    Fixture f;
    f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
    auto& compass = f.col.add<wb::Compass>();
    auto& own = f.col.add<wb::Compass>();
    const std::array<std::string, 8> english{"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    own.setLabels(english);  // the app's, though they are the English ones
    f.frame();
    const std::array<std::string, 8>& held = compass.labels();
    CHECK(held == english);
    Strings german;
    put(german, StringId::CompassEast, "O");
    put(german, StringId::CompassNorthEast, "NO");
    f.set(german);
    CHECK(held[2] == "O");  // a reference taken before
    CHECK(compass.labels()[1] == "NO");
    CHECK(own.labels() == english);
    CHECK(shaped.contains("NO"));
    std::array<std::string, 8> mine = english;
    mine[0] = "Nord";
    compass.setLabels(mine);
    f.set(marked());
    CHECK(compass.labels() == mine);
    wb::Compass alone;  // in no window
    CHECK(alone.labels() == english);
}

TEST_CASE("spoken states are translated") {
    Fixture f;
    auto& row = f.col.add<wb::Row>();
    auto& compass = row.add<wb::Compass>();
    auto& map = row.add<wb::Minimap>();
    compass.setHeading(45);
    map.setView({}, 90);
    auto& busy = f.col.add<wb::ProgressBar>();
    busy.setIndeterminate(true);
    auto& half = f.col.add<wb::ProgressBar>();
    half.setValue(0.5f);
    auto& bar = f.col.add<wb::ValueBar>();
    bar.setValueImmediate(0.25f);
    auto& split = f.col.add<wb::Splitter>();
    split.layout().preferred = wb::Size{400, 100};
    split.add<wb::Panel>();
    split.add<wb::Panel>();
    split.add<wb::Panel>();
    auto& table = f.col.add<wb::TableView>();
    table.layout().preferred = wb::Size{400, 100};
    table.setColumns({{.title = "Name", .sortable = true}, {.title = "Size", .sortable = true}});
    table.setSort(0, wb::SortOrder::Ascending);
    f.frame();
    const wb::Widget& header = *all<wb::TableHeader>(table).front();
    CHECK(f.value(compass) == "heading 45 degrees");
    CHECK(f.value(map) == "heading 90 degrees");
    CHECK(f.value(busy) == "busy");
    CHECK(f.value(half) == "50%");
    CHECK(f.value(bar) == "25%");
    CHECK(f.name(split, 2) == "Splitter handle 2");
    CHECK(f.value(header, 1) == "ascending");
    CHECK(f.value(header, 2).empty());
    const std::string at = f.value(split, 1);
    f.bridge.clear();
    f.set(marked());
    CHECK(f.value(compass) == "<heading 45 degrees>");
    CHECK(f.value(map) == "<heading 90 degrees>");
    CHECK(f.value(busy) == "<busy>");
    CHECK(f.value(half) == "<50%>");
    CHECK(f.value(bar) == "<25%>");
    CHECK(f.name(split, 2) == "<Splitter handle 2>");
    CHECK(f.value(split, 1) == "<" + at + ">");
    CHECK(f.value(header, 1) == "<ascending>");
    CHECK(f.heard(busy));  // a value alone changed
    CHECK(f.heard(split, 2));
    CHECK(f.heard(header, 1));
    table.setSort(1, wb::SortOrder::Descending);
    f.frame();
    CHECK(f.value(header, 1).empty());
    CHECK(f.value(header, 2) == "<descending>");

    // The degrees are counted: a language with several forms gets the right one.
    Strings polish;
    polish.setLanguage("pl");
    CHECK_FALSE(polish.set(StringId::CompassHeading, PluralForm::Few, "kurs {degrees} stopnie"));
    CHECK_FALSE(polish.set(StringId::CompassHeading, PluralForm::Many, "kurs {degrees} stopni"));
    compass.setHeading(33);
    f.set(polish);
    CHECK(f.value(compass) == "kurs 33 stopnie");
    CHECK(f.value(map) == "kurs 90 stopni");
}

TEST_CASE("a language change matches a property grid's filtered rows again") {
    GridFixture f({{.tags = {"a", "b"}}});
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    Strings german;
    put(german, StringId::PropertyElement, "Eintrag {index}");
    g.setFilterText("eintrag");
    f.frame();
    CHECK(g.rowFor({"tags"}) == nullptr);
    f.set(german);
    CHECK(g.filterText() == "eintrag");
    REQUIRE(g.rowFor({"tags", "1"}) != nullptr);
    CHECK(f.name(*g.rowFor({"tags", "1"})) == "Eintrag 1");
    f.set(Strings{});
    CHECK(g.rowFor({"tags"}) == nullptr);

    // Filtered before it is in a window with another language.
    f.set(german);
    struct Holder : wb::Column {
        explicit Holder(const std::function<void(wb::PropertyGrid&)>& fill) { fill(add<wb::PropertyGrid>()); }
    };
    auto& holder = f.col.add<Holder>([&](wb::PropertyGrid& late) {
        f.fill(late);
        late.setFilterText("eintrag");
    });
    f.frame();
    f.frame();
    CHECK(all<wb::PropertyGrid>(holder).front()->rowFor({"tags", "0"}) != nullptr);
}

TEST_CASE("a pending edit or typed text keeps a property grid's filtered rows over a language change") {
    GridFixture f({{.tags = {"a", "b"}, .marks = {1, 2}}});
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    g.setFilterText("element");
    f.frame();
    Strings german;
    put(german, StringId::PropertyElement, "Eintrag {index}");

    SUBCASE("text typed in a string's field") {
        auto* field = dynamic_cast<wb::TextField*>(g.rowFor({"tags", "0"})->editor());
        REQUIRE(field != nullptr);
        field->focus();
        f.type("x");
        const std::string typed = field->text();
        REQUIRE(typed != "a");
        f.set(german);
        REQUIRE(g.rowFor({"tags", "0"}) != nullptr);
        CHECK(g.rowFor({"tags", "0"})->editor() == field);
        CHECK(field->hasFocus());
        CHECK(field->text() == typed);
        CHECK(f.things[0].tags[0] == "a");
        CHECK(f.name(*g.rowFor({"tags", "0"})) == "Eintrag 0");
        f.key(wb::Key::Enter);
        CHECK(f.things[0].tags[0] == typed);
    }
    SUBCASE("text typed in a number field") {
        auto* field = dynamic_cast<wb::NumberField*>(g.rowFor({"marks", "0"})->editor());
        REQUIRE(field != nullptr);
        field->focus();
        f.type("7");
        const std::string typed = field->text();
        f.set(german);
        REQUIRE(g.rowFor({"marks", "0"}) != nullptr);
        CHECK(field->text() == typed);
        CHECK(field->hasFocus());
        f.key(wb::Key::Escape);
    }
    SUBCASE("an edit begun by code") {
        wb::PropertyEditorContext& c = g.rowFor({"marks", "0"})->context();
        c.begin();
        c.preview(PropertyValue(5.0));
        f.set(german);
        REQUIRE(g.rowFor({"marks", "0"}) != nullptr);
        CHECK(g.editing());
        CHECK(f.undo.count() == 0);
        c.commit();
        CHECK(f.undo.count() == 1);
    }
    // The next change of the filter or the rows matches again.
    g.setFilterText("elemen");
    f.frame();
    CHECK(g.rowFor({"tags"}) == nullptr);
}

TEST_CASE("a language change passes over the parts an app removed from a property grid") {
    GridFixture f({{.tags = {"a", "b"}, .marks = std::vector<double>(150)},
                   {.tags = {"a"}, .marks = std::vector<double>(150)}});
    f.broken = "bad";
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    g.rowFor({"tags"})->setExpanded(true);
    g.rowFor({"marks"})->setExpanded(true);
    f.frame();
    const auto removeText = [&](std::string_view text) {
        for (wb::Widget* w : all<wb::Widget>(g)) {
            const auto* l = dynamic_cast<wb::Label*>(w);
            const auto* b = dynamic_cast<wb::Button*>(w);
            if ((l && l->text() == text) || (b && b->text() == text)) {
                w->remove(wb::Transition::Immediate);
                return;
            }
        }
        FAIL("nothing shows " << text);
    };
    SUBCASE("a row's name, editor, count, error and note") {
        g.rowFor({"size"})->nameLabel()->remove(wb::Transition::Immediate);
        g.rowFor({"options"})->editor()->remove(wb::Transition::Immediate);
        removeText("150 elements");
        removeText("+");
        removeText("Error: bad");
        removeText("No editor for 'curve'");
    }
    SUBCASE("a row, a list's row and the notes under lists") {
        g.rowFor({"size"})->remove(wb::Transition::Immediate);
        g.rowFor({"tags"})->remove(wb::Transition::Immediate);
        removeText("Arrays differ in size");
        removeText("Show 100 more");
        CHECK(g.rowFor({"size"}) == nullptr);
    }
    SUBCASE("the search field") { all<wb::TextField>(g).front()->remove(wb::Transition::Immediate); }
    SUBCASE("the scrolling area") {
        g.scrollArea().remove(wb::Transition::Immediate);
        CHECK(g.rowFor({"size"}) == nullptr);
    }
    f.set(marked());
    CHECK(f.name(g) == "<Properties>");
    g.setFilterText("t");
    f.set(marked("["));
    g.refresh();
    g.setFilterText("");
    f.frame();
    CHECK(f.name(g) == "[Properties>");
}

TEST_CASE("a removed row's handler may change a property grid's filter, in no window too") {
    GridFixture f({{.tags = {"a"}}});
    wb::PropertyGrid grid;
    f.fill(grid);
    grid.rowFor({"notes"})->destroyed.connect([&grid] { grid.setFilterText("options"); });
    grid.setFilterText("size");  // "notes" goes, and with it, by its handler, "size" that was kept
    CHECK(grid.filterText() == "options");
    CHECK(grid.rowFor({"size"}) == nullptr);
    CHECK(grid.rowFor({"notes"}) == nullptr);
    REQUIRE(grid.rowFor({"options"}) != nullptr);
    CHECK(grid.rowFor({"options"})->editor() != nullptr);
    CHECK(all<wb::PropertyRow>(grid).size() == 1);

    // The row that goes by the handler was only just made, and has no editor yet.
    grid.rowFor({"options"})->destroyed.connect([&grid] { grid.setFilterText("notes"); });
    grid.setFilterText("size");
    CHECK(grid.filterText() == "notes");
    CHECK(grid.rowFor({"size"}) == nullptr);
    REQUIRE(grid.rowFor({"notes"}) != nullptr);
    CHECK(grid.rowFor({"notes"})->editor() != nullptr);
    CHECK(all<wb::PropertyRow>(grid).size() == 1);
    grid.setFilterText("");
    CHECK(grid.rowFor({"size"}) != nullptr);
}

TEST_CASE("a removed row's handler may delete its property grid") {
    GridFixture f({{.tags = {"a"}}});
    SUBCASE("in no window") {
        auto grid = std::make_unique<wb::PropertyGrid>();
        f.fill(*grid);
        int gone = 0;
        grid->rowFor({"notes"})->destroyed.connect([&] {
            ++gone;
            grid.reset();
        });
        grid->setFilterText("size");
        CHECK(gone == 1);
        CHECK(grid == nullptr);
    }
    SUBCASE("in a window") {
        f.addGrid();
        f.frame();
        wb::PropertyGrid* grid = f.grid;
        bool deleted = false;
        grid->destroyed.connect([&] { deleted = true; });
        grid->rowFor({"notes"})->destroyed.connect([&] {
            if (!deleted) grid->remove(wb::Transition::Immediate);
        });
        grid->setFilterText("size");
        f.frame();
        CHECK(deleted);
    }
}

TEST_CASE("a language change passes over a swatch row that an app removed") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    picker.setSwatches({{1, 0, 0, 1}});
    f.frame();
    for (wb::Widget* w : all<wb::Widget>(picker))
        if (w->label() == "Swatch") {
            w->parent()->remove(wb::Transition::Immediate);
            break;
        }
    f.set(marked());
    CHECK(all<wb::DragLabel>(picker)[0]->text() == "<R>");
    picker.setSwatches({{0, 1, 0, 1}, {0, 0, 1, 1}});
    f.frame();
    CHECK(picker.swatches().size() == 2);
}

TEST_CASE("a flags property speaks its flags, and an app's text on its button stays") {
    GridFixture f({Thing{}});
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    const wb::PropertyRow& row = *g.rowFor({"options"});
    auto* button = dynamic_cast<wb::Button*>(row.editor());
    REQUIRE(button != nullptr);
    const auto choose = [&](std::int64_t v) {
        g.rowFor({"options"})->context().apply(PropertyValue(v));
        f.frame();
    };
    CHECK(f.name(*button) == "Options");
    CHECK(f.value(*button) == "(none)");
    CHECK(f.value(row) == "(none)");
    f.bridge.clear();
    f.set(marked());
    CHECK(f.value(*button) == "<(none)>");
    CHECK(f.value(row) == "<(none)>");
    CHECK(f.heard(*button));
    CHECK(f.heard(row));
    f.ctx.update(1);  // past the pause between two values spoken
    f.bridge.clear();
    choose(3);
    f.ctx.update(1);
    CHECK(f.value(*button) == "Loud, Fast");
    CHECK(f.value(row) == "Loud, Fast");
    CHECK(f.heard(*button));
    CHECK(f.heard(row));
    choose(0);
    CHECK(f.value(row) == "<(none)>");

    f.things.push_back(Thing{.options = 1});  // two objects that differ: a dash is no value to speak
    f.addGrid();
    f.frame();
    wb::PropertyRow& mixed = *f.grid->rowFor({"options"});
    REQUIRE(mixed.context().mixed());
    CHECK(dynamic_cast<wb::Button&>(*mixed.editor()).text() == "\u2014");
    CHECK(f.value(*mixed.editor()).empty());
    CHECK(f.value(mixed).empty());
    CHECK(f.node(mixed).states.mixed);

    button->setText("(none)");  // the app's, though it is the library's English
    f.set(marked("["));
    CHECK(button->text() == "(none)");
    choose(1);
    choose(0);  // the editor shows a value: its own text again
    CHECK(button->text() == "[(none)>");
}

TEST_CASE("the text editor's value items and the names of a paste, a drop and a move are translated") {
    GridFixture f({{.tags = {"a", "b"}}});
    auto& source = f.col.add<wb::Panel>();
    source.layout().minSize = {0, 30};
    source.setDragSource([](wb::DragData& data, wb::DragOptions&) {
        data.setText("test/note", "dropped");
        return true;
    });
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    g.rowFor({"tags"})->setExpanded(true);
    f.frame();
    const auto textMenu = [&] {
        const wb::Rect b = g.rowFor({"notes"})->editor()->bounds();
        f.click({b.x + b.w * 0.5f, b.y + b.h * 0.5f}, 2);
        const Texts texts = f.menuTexts();
        return Texts(texts.end() - 2, texts.end());
    };
    CHECK(textMenu() == Texts{"Copy Value", "Paste Value"});
    f.set(marked());
    const Texts now = f.menuTexts();
    CHECK(Texts(now.end() - 2, now.end()) == Texts{"<Copy Value>", "<Paste Value>"});
    f.choose("<Copy Value>");
    CHECK(f.platform.clipboard == "menu");
    f.platform.clipboard = "pasted";
    CHECK(textMenu() == Texts{"<Copy Value>", "<Paste Value>"});
    f.choose("<Paste Value>");
    CHECK(f.things[0].notes == "pasted");
    CHECK(f.undo.undoLabel() == "<Paste Notes>");

    const wb::Vec2 from{source.bounds().x + 20, source.bounds().y + 15};
    const wb::Rect to = g.rowFor({"notes"})->editor()->bounds();
    const wb::Vec2 over{to.x + to.w * 0.5f, to.y + to.h * 0.5f};
    f.pointer(PointerAction::Down, from);
    f.pointer(PointerAction::Move, {from.x + 10, from.y});
    f.pointer(PointerAction::Move, over);
    f.pointer(PointerAction::Up, over);
    CHECK(f.things[0].notes == "dropped");
    CHECK(f.undo.undoLabel() == "<Drop on Notes>");

    f.rowMenu({"tags", "0"});
    f.choose("<Move Down>");
    CHECK(f.things[0].tags == Texts{"b", "a"});
    CHECK(f.undo.undoLabel() == "<Move Tags Element>");
}

TEST_CASE("a colour drag goes on over a language change") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    picker.setColor({0.5f, 0.25f, 0.25f, 1});
    std::string session;
    picker.onEditBegun([&] { session += 'B'; }).onEditEnded([&](bool c) { session += c ? 'E' : 'e'; });
    f.frame();
    const wb::Rect a = picker.areaRect();
    f.pointer(PointerAction::Down, {a.x + a.w * 0.5f, a.y + a.h * 0.5f});
    f.pointer(PointerAction::Move, {a.x + a.w * 0.75f, a.y + a.h * 0.25f});
    const wb::ColorF held = picker.color();
    f.set(marked());
    CHECK(all<wb::DragLabel>(picker)[0]->text() == "<R>");
    CHECK(picker.color() == held);
    CHECK(picker.editing());
    CHECK(session == "B");
    const wb::Rect now = picker.areaRect();
    f.pointer(PointerAction::Move, {now.x + now.w + 30, now.y - 30});
    CHECK_FALSE(picker.color() == held);
    f.pointer(PointerAction::Up, {now.x + now.w + 30, now.y - 30});
    CHECK(session == "BE");
    CHECK_FALSE(picker.editing());
}

TEST_CASE("a number scrub goes on over a language change as one undo step") {
    GridFixture f({{.tags = {"a"}, .marks = {1, 2}}});
    f.addGrid();
    wb::PropertyGrid& g = *f.grid;
    g.setFilterText("element");  // the new language matches no row: the scrubbed one must stay
    f.frame();
    const wb::Rect l = g.rowFor({"marks", "0"})->nameLabel()->bounds();
    const wb::Vec2 at{l.x + 4, l.y + l.h * 0.5f};
    f.pointer(PointerAction::Down, at);
    f.pointer(PointerAction::Move, {at.x + 10, at.y});
    f.pointer(PointerAction::Move, {at.x + 20, at.y});
    const double held = f.things[0].marks[0];
    REQUIRE(held > 1);
    REQUIRE(g.editing());
    Strings german;
    put(german, StringId::PropertyElement, "Eintrag {index}");
    put(german, StringId::PropertyUndoEdit, "{property} \u00e4ndern");
    f.set(german);
    CHECK(g.editing());
    CHECK(f.things[0].marks[0] == held);
    REQUIRE(g.rowFor({"marks", "0"}) != nullptr);
    CHECK(f.name(*g.rowFor({"marks", "0"})) == "Eintrag 0");
    f.pointer(PointerAction::Move, {at.x + 40, at.y});
    CHECK(f.things[0].marks[0] > held);
    f.pointer(PointerAction::Up, {at.x + 40, at.y});
    CHECK_FALSE(g.editing());
    CHECK(f.undo.count() == 1);
    CHECK(f.undo.undoLabel() == "Edit Element 0");  // begun in English
    f.undo.undo();
    CHECK(f.things[0].marks[0] == 1);
}
