// PropertyGrid's enum, flags, colour, vector and path editors, the ComboBox form of "string",
// custom editors (setEditor) and drops onto fields (include/widgetbox/property_grid.hpp).
#include <doctest/doctest.h>

#include <any>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ColorF;
using wb::DropAction;
using wb::Key;
using wb::PointerAction;
using wb::PropertyDesc;
using wb::PropertyEdit;
using wb::PropertySet;
using wb::PropertyType;
using wb::PropertyValue;
using wb::PropertyVector;

// Every widget under `w` (depth first) that is a T.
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

// One property's values per object, the setter's calls and the edit hooks. A 600 x 800 window:
// a 40-unit drag source panel on top, the grid below.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::Panel& source = col.add<wb::Panel>();
    wb::PropertyGrid& grid = col.add<wb::PropertyGrid>();
    std::vector<PropertyValue> values;
    std::vector<std::pair<std::size_t, PropertyValue>> sets;
    std::vector<PropertyEdit> begins;
    std::vector<bool> ends;

    explicit Fixture(std::vector<PropertyValue> v) : values(std::move(v)) {
        ctx.setPlatform(&platform);
        source.layout().minSize = {0, 40};
        grid.layout().stretch = 1;
        grid.onEditBegun([this](const PropertyEdit& e) { begins.push_back(e); });
        grid.onEditEnded([this](const PropertyEdit&, bool c) { ends.push_back(c); });
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    PropertyDesc desc(std::string id, PropertyType type) {
        PropertyDesc d;
        d.id = std::move(id);
        d.type = type;
        d.get = [this](std::size_t o) { return values.at(o); };
        d.set = [this](std::size_t o, const PropertyValue& v) {
            sets.emplace_back(o, v);
            values.at(o) = v;
        };
        return d;
    }
    PropertySet set(std::vector<PropertyDesc> props) {
        PropertySet s;
        s.objects = values.size();
        s.properties = std::move(props);
        return s;
    }
    void show(PropertyDesc d) {
        grid.setProperties(set({std::move(d)}));
        ctx.update(0);
    }

    wb::PropertyRow& row(const std::string& id) {
        wb::PropertyRow* r = grid.rowFor(std::vector<std::string>{id});
        REQUIRE(r != nullptr);
        return *r;
    }
    template <class T>
    T& editor(const std::string& id) {
        auto* e = dynamic_cast<T*>(row(id).editor());
        REQUIRE(e != nullptr);
        return *e;
    }
    std::int64_t intAt(std::size_t o) const { return std::get<std::int64_t>(values.at(o)); }
    PropertyVector vecAt(std::size_t o) const { return std::get<PropertyVector>(values.at(o)); }

    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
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
    void click(wb::Vec2 p) {
        ptr(PointerAction::Down, p);
        ptr(PointerAction::Up, p);
        ctx.update(1);  // past the double-click interval
    }
};

PropertyVector vec(double x, double y, double z) { return PropertyVector{{x, y, z, 0}, 3}; }

std::vector<wb::EnumItem> layers() { return {{"Default", 0}, {"Enemy", 8}, {"Player", 9}}; }

}  // namespace

TEST_CASE("an enum shows its item names and choosing one sets its value") {
    Fixture f({PropertyValue(std::int64_t{8}), PropertyValue(std::int64_t{8})});
    PropertyDesc d = f.desc("layer", PropertyType::Enum);
    d.meta.enumItems = layers();
    f.show(std::move(d));
    auto& dd = f.editor<wb::Dropdown>("layer");
    CHECK(dd.items() == std::vector<std::string>{"Default", "Enemy", "Player"});
    CHECK(dd.selected() == 1u);
    dd.open();
    f.ctx.update(0);
    std::vector<wb::Widget*> items;
    for (wb::Widget* w : all<wb::Widget>(f.win.overlay()))
        if (w->typeName() == "DropdownItem") items.push_back(w);
    REQUIRE(items.size() == 3);
    f.click(items[2]->bounds().center());
    CHECK(f.intAt(0) == 9);
    CHECK(f.intAt(1) == 9);
    CHECK(f.begins.size() == 1);
    CHECK(f.begins.at(0).label == "Edit Layer");
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(dd.selected() == 2u);
    // Mixed: nothing selected, the em dash.
    f.values[1] = std::int64_t{0};
    f.grid.refresh();
    CHECK(dd.selected() == std::nullopt);
    CHECK(dd.placeholder() == "\u2014");
}

TEST_CASE("an enum value outside the items shows its number") {
    Fixture f({PropertyValue(std::int64_t{7})});
    PropertyDesc d = f.desc("layer", PropertyType::Enum);
    d.meta.enumItems = layers();
    f.show(d);
    auto& dd = f.editor<wb::Dropdown>("layer");
    CHECK(dd.selected() == std::nullopt);
    CHECK(dd.placeholder() == "(7)");
    // Other items on a reused row rebuild the editor.
    d.meta.enumItems = {{"Seven", 7}};
    f.grid.setProperties(f.set({d}));
    f.ctx.update(0);
    auto& again = f.editor<wb::Dropdown>("layer");
    CHECK(again.items() == std::vector<std::string>{"Seven"});
    CHECK(again.selected() == 0u);
}

TEST_CASE("a flag toggle changes only that bit on every object") {
    Fixture f({PropertyValue(std::int64_t{0b001}), PropertyValue(std::int64_t{0b100})});
    PropertyDesc d = f.desc("flags", PropertyType::Flags);
    d.meta.enumItems = {{"Static", 0b001}, {"Occluder", 0b010}, {"Navigation", 0b100}};
    f.show(std::move(d));
    auto& button = f.editor<wb::Button>("flags");
    CHECK(button.text() == "\u2014");
    f.click(button.bounds().center());
    std::vector<wb::Popup*> popups;
    for (wb::Popup* p : all<wb::Popup>(f.win.overlay()))
        if (p->isOpen()) popups.push_back(p);
    REQUIRE(popups.size() == 1);
    std::vector<wb::Checkbox*> boxes = all<wb::Checkbox>(*popups[0]);
    REQUIRE(boxes.size() == 3);
    CHECK(boxes[0]->indeterminate());
    CHECK_FALSE(boxes[1]->checked());
    CHECK_FALSE(boxes[1]->indeterminate());
    CHECK(boxes[2]->indeterminate());
    f.click(boxes[1]->bounds().center());
    CHECK(f.intAt(0) == 0b011);
    CHECK(f.intAt(1) == 0b110);
    CHECK(f.begins.size() == 1);
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(boxes[1]->checked());
    CHECK(boxes[0]->indeterminate());
    // One object: the set items' names.
    Fixture g({PropertyValue(std::int64_t{0b101})});
    PropertyDesc e = g.desc("flags", PropertyType::Flags);
    e.meta.enumItems = {{"Static", 0b001}, {"Occluder", 0b010}, {"Navigation", 0b100}};
    g.show(e);
    CHECK(g.editor<wb::Button>("flags").text() == "Static, Navigation");
    g.values[0] = std::int64_t{0};
    g.grid.refresh();
    CHECK(g.editor<wb::Button>("flags").text() == "(none)");
}

TEST_CASE("a vector edit changes only that component on every object") {
    Fixture f({PropertyValue(vec(1, 2, 3)), PropertyValue(vec(4, 2, 6))});
    PropertyDesc d = f.desc("position", PropertyType::Vector);
    f.show(d);
    std::vector<wb::NumberField*> fields = all<wb::NumberField>(*f.row("position").editor());
    REQUIRE(fields.size() == 3);
    CHECK(fields[0]->prefix() == "X");
    CHECK(fields[1]->prefix() == "Y");
    CHECK(fields[2]->prefix() == "Z");
    CHECK(fields[0]->mixed());
    CHECK_FALSE(fields[1]->mixed());
    CHECK(fields[1]->text() == "2");
    CHECK(fields[2]->mixed());
    fields[0]->focus();
    f.type("9");
    f.key(Key::Enter);
    CHECK(f.vecAt(0).v[0] == 9);
    CHECK(f.vecAt(0).v[1] == 2);
    CHECK(f.vecAt(0).v[2] == 3);
    CHECK(f.vecAt(1).v[0] == 9);
    CHECK(f.vecAt(1).v[1] == 2);
    CHECK(f.vecAt(1).v[2] == 6);
    CHECK(f.vecAt(1).size == 3);
    CHECK(f.begins.size() == 1);
    CHECK(f.ends == std::vector<bool>{true});
    CHECK_FALSE(fields[0]->mixed());
    CHECK(fields[0]->text() == "9");
    // A 2-vector on the reused row rebuilds the fields.
    f.values = {PropertyValue(PropertyVector{{5, 6, 0, 0}, 2})};
    d.meta.componentLabels = {"U", "V", "", ""};
    f.grid.setProperties(f.set({d}));
    f.ctx.update(0);
    fields = all<wb::NumberField>(*f.row("position").editor());
    REQUIRE(fields.size() == 2);
    CHECK(fields[0]->prefix() == "U");
    CHECK(fields[1]->text() == "6");
}

TEST_CASE("a colour edit through the ColorButton is one edit and Escape restores") {
    Fixture f({PropertyValue(ColorF{1, 0, 0, 1}), PropertyValue(ColorF{0, 0, 1, 1})});
    PropertyDesc d = f.desc("tint", PropertyType::Color);
    d.meta.alpha = false;
    f.show(std::move(d));
    auto& cb = f.editor<wb::ColorButton>("tint");
    CHECK(cb.mixed());
    CHECK_FALSE(cb.alphaEnabled());
    f.click(cb.bounds().center());
    REQUIRE(cb.isOpen());
    REQUIRE(cb.picker() != nullptr);
    const wb::Rect hue = cb.picker()->hueRect();
    f.click({hue.x + hue.w * 0.5f, hue.center().y});
    CHECK(f.begins.size() == 1);
    CHECK_FALSE(f.sets.empty());
    CHECK(std::get<ColorF>(f.values[0]) == std::get<ColorF>(f.values[1]));
    f.click({hue.x + hue.w * 0.25f, hue.center().y});
    CHECK(f.begins.size() == 1);
    CHECK(f.ends.empty());
    f.key(Key::Escape);
    f.ctx.update(0);
    CHECK_FALSE(cb.isOpen());
    CHECK(std::get<ColorF>(f.values[0]) == ColorF{1, 0, 0, 1});
    CHECK(std::get<ColorF>(f.values[1]) == ColorF{0, 0, 1, 1});
    CHECK(f.begins.size() == 1);
    CHECK(f.ends == std::vector<bool>{false});
    CHECK(cb.mixed());
    // A click outside commits one edit.
    f.click(cb.bounds().center());
    REQUIRE(cb.isOpen());
    f.click({hue.x + hue.w * 0.5f, hue.center().y});
    f.click({590, 790});
    f.ctx.update(0);
    CHECK_FALSE(cb.isOpen());
    CHECK(f.begins.size() == 2);
    CHECK(f.ends == std::vector<bool>{false, true});
    CHECK(std::get<ColorF>(f.values[0]) == std::get<ColorF>(f.values[1]));
    CHECK_FALSE(cb.mixed());
}

TEST_CASE("a string with suggestions uses a ComboBox and its choice commits") {
    Fixture f({PropertyValue(std::string("Idle"))});
    PropertyDesc d = f.desc("state", PropertyType::String);
    d.meta.suggestions = {"Idle", "Walk", "Run"};
    f.show(d);
    auto& combo = f.editor<wb::ComboBox>("state");
    CHECK(combo.items() == std::vector<std::string>{"Idle", "Walk", "Run"});
    CHECK(combo.text() == "Idle");
    combo.focus();
    f.ctx.update(0);
    f.key(Key::Down, wb::Modifiers{.alt = true});
    REQUIRE(combo.isOpen());
    while (combo.highlighted() != 2u) f.key(Key::Down);
    f.key(Key::Enter);
    CHECK(std::get<std::string>(f.values[0]) == "Run");
    CHECK(f.sets.size() == 1);
    CHECK(f.begins.size() == 1);
    CHECK(f.ends == std::vector<bool>{true});
    // Typed text commits on Enter too.
    combo.selectAll();
    f.type("Jump");  // matches no item: the list closes
    CHECK_FALSE(combo.isOpen());
    f.grid.refresh();
    CHECK(combo.text() == "Jump");  // being typed: kept
    f.key(Key::Enter);
    CHECK(std::get<std::string>(f.values[0]) == "Jump");
    CHECK(f.ends == std::vector<bool>{true, true});
    // Without suggestions the reused row is a TextField again.
    d.meta.suggestions.clear();
    f.grid.setProperties(f.set({d}));
    f.ctx.update(0);
    CHECK(dynamic_cast<wb::ComboBox*>(f.row("state").editor()) == nullptr);
    CHECK(f.editor<wb::TextField>("state").text() == "Jump");
}

TEST_CASE("the path editor's button opens a file dialog and the chosen path is applied") {
    Fixture f({PropertyValue(std::string("/assets/meshes/a.mesh"))});
    auto fs = std::make_shared<wb::MemoryFileSystem>();
    fs->addFile("/assets/meshes/a.mesh").addFile("/assets/meshes/b.mesh");
    f.grid.setFileSystem(fs);
    CHECK(f.grid.fileSystem() == fs);
    PropertyDesc d = f.desc("mesh", PropertyType::Path);
    d.meta.pathMode = wb::FileDialogMode::OpenMultiple;
    f.show(std::move(d));
    wb::Widget* ed = f.row("mesh").editor();
    REQUIRE(ed != nullptr);
    std::vector<wb::TextField*> texts = all<wb::TextField>(*ed);
    REQUIRE(texts.size() == 1);
    CHECK(texts[0]->text() == "/assets/meshes/a.mesh");
    CHECK(texts[0]->textDirection() == wb::TextDirection::LeftToRight);
    std::vector<wb::Button*> buttons = all<wb::Button>(*ed);
    REQUIRE(buttons.size() == 1);
    CHECK(buttons[0]->visible());
    f.click(buttons[0]->bounds().center());
    std::vector<wb::FileDialog*> dialogs = all<wb::FileDialog>(f.win.overlay());
    REQUIRE(dialogs.size() == 1);
    wb::FileDialog& dlg = *dialogs[0];
    CHECK(dlg.directory() == "/assets/meshes");
    CHECK(f.sets.empty());
    dlg.nameField().setText("b.mesh");
    dlg.acceptCurrent();
    f.ctx.update(0);
    CHECK(std::get<std::string>(f.values[0]) == "/assets/meshes/b.mesh");
    CHECK(f.sets.size() == 1);
    CHECK(f.begins.size() == 1);
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(texts[0]->text() == "/assets/meshes/b.mesh");
    // Without a file system the button is hidden.
    f.grid.setFileSystem(nullptr);
    f.ctx.update(0);
    CHECK_FALSE(buttons[0]->visible());
}

TEST_CASE("a custom editor key builds the host's widget and refresh updates it") {
    Fixture f({PropertyValue(wb::PropertyCustom{std::any(1.5)}), PropertyValue(wb::PropertyCustom{std::any(1.5)})});
    int creates = 0, refreshes = 0;
    wb::PropertyEditorContext* seen = nullptr;
    CHECK_FALSE(f.grid.hasEditor("curve"));
    f.grid.setEditor("curve", {.create = [&](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& {
                                   ++creates;
                                   seen = &ctx;
                                   return parent.add<wb::Label>("curve");
                               },
                               .refresh = [&](wb::Widget& e, wb::PropertyEditorContext& ctx) {
                                   ++refreshes;
                                   const PropertyValue v = ctx.value();
                                   const double x = std::any_cast<double>(std::get<wb::PropertyCustom>(v).value);
                                   dynamic_cast<wb::Label&>(e).setText("curve " + std::to_string(static_cast<int>(x)));
                               }});
    CHECK(f.grid.hasEditor("curve"));
    PropertyDesc d = f.desc("falloff", PropertyType::Custom);
    d.editor = "curve";
    f.show(std::move(d));
    CHECK(creates == 1);
    CHECK(refreshes == 1);
    REQUIRE(seen == &f.row("falloff").context());
    auto& label = f.editor<wb::Label>("falloff");
    CHECK(label.text() == "curve 1");
    CHECK(seen->mixed());  // no meta.equals
    f.values[0] = wb::PropertyCustom{std::any(4.0)};
    f.grid.refresh();
    CHECK(creates == 1);
    CHECK(refreshes == 2);
    CHECK(label.text() == "curve 4");
    // The editor applies through its context.
    seen->apply(wb::PropertyCustom{std::any(2.0)});
    CHECK(f.sets.size() == 2);
    CHECK(std::any_cast<double>(std::get<wb::PropertyCustom>(f.values[1]).value) == 2.0);
    CHECK(f.ends == std::vector<bool>{true});
}

TEST_CASE("setEditor replaces a built-in editor and an empty factory restores it") {
    Fixture f({PropertyValue(2.5)});
    f.show(f.desc("speed", PropertyType::Float));
    CHECK(f.grid.hasEditor("float"));
    f.editor<wb::NumberField>("speed");
    f.grid.setEditor("float", {.create = [](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& {
                                   auto& s = parent.add<wb::Slider>(0.f, 10.f);
                                   s.onChange([&ctx](float v) { ctx.apply(PropertyValue(static_cast<double>(v))); });
                                   return s;
                               },
                               .refresh = [](wb::Widget& e, wb::PropertyEditorContext& ctx) {
                                   const PropertyValue v = ctx.value();
                                   if (const auto* x = std::get_if<double>(&v))
                                       dynamic_cast<wb::Slider&>(e).setValue(static_cast<float>(*x));
                               }});
    f.grid.rebuild();
    f.ctx.update(0);
    auto& slider = f.editor<wb::Slider>("speed");
    CHECK(f.grid.scrollArea().children().size() == 1);  // the replaced row is gone
    CHECK(slider.value() == doctest::Approx(2.5));
    f.grid.setEditor("float", {});
    CHECK(f.grid.hasEditor("float"));
    f.grid.rebuild();
    f.ctx.update(0);
    CHECK(f.editor<wb::NumberField>("speed").text() == "2.5");
    // An empty factory for a custom key removes it.
    f.grid.setEditor("curve", {.create = [](wb::Widget& p, wb::PropertyEditorContext&) -> wb::Widget& {
        return p.add<wb::Label>("c");
    }});
    CHECK(f.grid.hasEditor("curve"));
    f.grid.setEditor("curve", {});
    CHECK_FALSE(f.grid.hasEditor("curve"));
}

TEST_CASE("a Custom property without a factory shows the no-editor note") {
    Fixture f({PropertyValue(wb::PropertyCustom{std::any(1)})});
    PropertyDesc d = f.desc("falloff", PropertyType::Custom);
    d.editor = "curve";
    f.show(d);
    wb::PropertyRow& r = f.row("falloff");
    CHECK(r.editor() == nullptr);
    std::vector<wb::Label*> notes;
    for (wb::Label* l : all<wb::Label>(r))
        if (l->tag() == "property-note" && l->visible()) notes.push_back(l);
    REQUIRE(notes.size() == 1);
    CHECK(notes[0]->text() == "No editor for 'curve'");
    // Registered later: a rebuild builds it.
    f.grid.setEditor("curve", {.create = [](wb::Widget& p, wb::PropertyEditorContext&) -> wb::Widget& {
        return p.add<wb::Label>("c");
    }});
    f.grid.rebuild();
    f.ctx.update(0);
    CHECK(f.editor<wb::Label>("falloff").text() == "c");
}

TEST_CASE("a drag the field accepts tags the row and dropping applies the value") {
    Fixture f({PropertyValue(std::string("/a.mesh")), PropertyValue(std::string("/b.mesh"))});
    std::string format = "editor/asset";
    std::vector<DropAction> finished;
    f.source.setDragSource([&](wb::DragData& data, wb::DragOptions& o) {
        data.setText(format, "/c.mesh");
        o.allowed = DropAction::Copy | DropAction::Move | DropAction::Link;
        o.finished = [&](const wb::DragResult& r) { finished.push_back(r.action); };
        return true;
    });
    int asks = 0;
    PropertyDesc d = f.desc("mesh", PropertyType::Path);
    d.meta.acceptDrop = [&](const wb::DragEvent& e) -> std::optional<PropertyValue> {
        ++asks;
        const auto t = e.data.text("editor/asset");
        if (!t) return std::nullopt;
        return PropertyValue(std::string(*t));
    };
    f.show(std::move(d));
    wb::PropertyRow& r = f.row("mesh");
    const wb::Vec2 from = f.source.bounds().center();
    const wb::Vec2 over = r.editor()->bounds().center();
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x + 10, from.y});
    f.ptr(PointerAction::Move, over);
    CHECK(asks > 0);
    CHECK(r.tag() == "drop");
    // Leaving clears the tag; coming back sets it.
    f.ptr(PointerAction::Move, from);
    CHECK(r.tag().empty());
    f.ptr(PointerAction::Move, over);
    CHECK(r.tag() == "drop");
    f.ptr(PointerAction::Up, over);
    CHECK(r.tag().empty());
    CHECK(finished == std::vector<DropAction>{DropAction::Link});
    CHECK(f.sets.size() == 2);
    CHECK(std::get<std::string>(f.values[0]) == "/c.mesh");
    CHECK(std::get<std::string>(f.values[1]) == "/c.mesh");
    REQUIRE(f.begins.size() == 1);
    CHECK(f.begins[0].label == "Drop on Mesh");
    CHECK(f.ends == std::vector<bool>{true});

    // A source that allows only Move is answered with Move.
    format = "editor/asset";
    f.source.setDragSource([&](wb::DragData& data, wb::DragOptions& o) {
        data.setText(format, "/d.mesh");
        o.allowed = static_cast<std::uint8_t>(DropAction::Move);
        o.finished = [&](const wb::DragResult& res) { finished.push_back(res.action); };
        return true;
    });
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x + 10, from.y});
    f.ptr(PointerAction::Move, over);
    f.ptr(PointerAction::Up, over);
    CHECK(finished.back() == DropAction::Move);
    CHECK(std::get<std::string>(f.values[0]) == "/d.mesh");

    // A drag of another format is refused and leaves no tag.
    format = "text/plain";
    const std::size_t setsBefore = f.sets.size();
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x + 10, from.y});
    f.ptr(PointerAction::Move, over);
    CHECK(r.tag().empty());
    f.ptr(PointerAction::Up, over);
    CHECK(finished.back() == DropAction::Ignore);
    CHECK(f.sets.size() == setsBefore);
    CHECK(f.begins.size() == 2);
}

TEST_CASE("removing the grid from a custom editor's create is safe") {
    Fixture f({PropertyValue(wb::PropertyCustom{std::any(1)})});
    int creates = 0, refreshes = 0;
    f.grid.setEditor("curve", {.create = [&](wb::Widget& parent, wb::PropertyEditorContext&) -> wb::Widget& {
                                   ++creates;
                                   f.grid.remove();
                                   return parent.add<wb::Label>("curve");
                               },
                               .refresh = [&](wb::Widget&, wb::PropertyEditorContext&) { ++refreshes; }});
    PropertyDesc d = f.desc("falloff", PropertyType::Custom);
    d.editor = "curve";
    PropertyDesc other = f.desc("other", PropertyType::Custom);
    other.editor = "curve";
    f.grid.setProperties(f.set({d, other}));
    f.ctx.update(0);
    CHECK(creates == 1);
    CHECK(refreshes == 0);
    REQUIRE(f.col.children().size() == 1);  // the grid is gone, the source stays
    CHECK(f.col.children()[0].get() == &f.source);
}

TEST_CASE("a throwing create shows its error in the row and propagates after the rows are built") {
    Fixture f({PropertyValue(wb::PropertyCustom{std::any(1)})});
    int creates = 0;
    f.grid.setEditor("curve", {.create = [&](wb::Widget&, wb::PropertyEditorContext&) -> wb::Widget& {
        ++creates;
        throw std::runtime_error("no curve");
    }});
    PropertyDesc d = f.desc("falloff", PropertyType::Custom);
    d.editor = "curve";
    PropertyDesc speed = f.desc("speed", PropertyType::Float);
    speed.get = [](std::size_t) { return PropertyValue(2.0); };
    CHECK_THROWS_WITH(f.grid.setProperties(f.set({d, speed})), "no curve");
    f.ctx.update(0);
    CHECK(creates == 1);
    std::vector<wb::Label*> errors;
    for (wb::Label* l : all<wb::Label>(f.row("falloff")))
        if (l->tag() == "property-error" && l->visible()) errors.push_back(l);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0]->text() == "Error: no curve");
    CHECK(f.editor<wb::NumberField>("speed").text() == "2");  // the next row was built
    // Not run again until its key's factory changes.
    f.grid.rebuild();
    CHECK(creates == 1);
}

TEST_CASE("a shape change on refresh rebuilds with the built-in editor and a new factory waits for a reconcile") {
    Fixture f({PropertyValue(vec(1, 2, 3))});
    f.show(f.desc("pos", PropertyType::Vector));
    int creates = 0, refreshes = 0;
    f.grid.setEditor("vector", {.create = [&](wb::Widget& parent, wb::PropertyEditorContext&) -> wb::Widget& {
                                    ++creates;
                                    f.grid.remove();
                                    return parent.add<wb::Label>("v");
                                },
                                .refresh = [&](wb::Widget&, wb::PropertyEditorContext&) { ++refreshes; }});
    f.values[0] = PropertyValue(PropertyVector{{5, 6, 0, 0}, 2});
    f.grid.refresh();
    f.ctx.update(0);
    CHECK(creates == 0);
    CHECK(refreshes == 0);
    std::vector<wb::NumberField*> fields = all<wb::NumberField>(*f.row("pos").editor());
    REQUIRE(fields.size() == 2);
    CHECK(fields[1]->text() == "6");
    // The next reconcile builds the host's factory, which removes the grid: nothing runs after it.
    f.grid.rebuild();
    f.ctx.update(0);
    CHECK(creates == 1);
    CHECK(refreshes == 0);
    REQUIRE(f.col.children().size() == 1);
    CHECK(f.col.children()[0].get() == &f.source);
}

TEST_CASE("a P11 rebuild moves focus to the new editor") {
    Fixture f({PropertyValue(vec(1, 2, 3))});
    f.show(f.desc("pos", PropertyType::Vector));
    all<wb::NumberField>(*f.row("pos").editor())[1]->focus();
    f.ctx.update(0);
    f.values[0] = PropertyValue(PropertyVector{{5, 6, 0, 0}, 2});
    f.grid.refresh();
    f.ctx.update(0);
    std::vector<wb::NumberField*> fields = all<wb::NumberField>(*f.row("pos").editor());
    REQUIRE(fields.size() == 2);
    CHECK(fields[0]->hasFocus());
    // A focused TextField (nothing typed) becomes a focused ComboBox when suggestions appear.
    Fixture g({PropertyValue(std::string("Idle"))});
    PropertyDesc d = g.desc("state", PropertyType::String);
    g.show(d);
    g.editor<wb::TextField>("state").focus();
    g.ctx.update(0);
    d.meta.suggestions = {"Idle", "Run"};
    g.grid.setProperties(g.set({d}));
    g.ctx.update(0);
    CHECK(g.editor<wb::ComboBox>("state").hasFocus());
}

TEST_CASE("a flags editor whose items changed is rebuilt") {
    Fixture f({PropertyValue(std::int64_t{0b11})});
    PropertyDesc d = f.desc("flags", PropertyType::Flags);
    d.meta.enumItems = {{"A", 0b01}, {"B", 0b10}};
    f.show(d);
    wb::Widget* before = f.row("flags").editor();
    CHECK(f.editor<wb::Button>("flags").text() == "A, B");
    d.meta.enumItems = {{"A", 0b01}, {"B", 0b10}, {"C", 0b100}};
    f.grid.setProperties(f.set({d}));
    f.ctx.update(0);
    CHECK(f.row("flags").editor() != before);
    auto& button = f.editor<wb::Button>("flags");
    CHECK(button.text() == "A, B");
    f.click(button.bounds().center());
    std::vector<wb::Checkbox*> boxes;
    for (wb::Popup* p : all<wb::Popup>(f.win.overlay()))
        if (p->isOpen()) boxes = all<wb::Checkbox>(*p);
    REQUIRE(boxes.size() == 3);
    CHECK(boxes[0]->checked());
    CHECK_FALSE(boxes[2]->checked());
}

TEST_CASE("a ComboBox's typed text owed by its blur commits once before setProperties") {
    Fixture f({PropertyValue(std::string("Idle"))});
    PropertyDesc s = f.desc("state", PropertyType::String);
    s.meta.suggestions = {"Idle", "Walk", "Run"};
    PropertyDesc n = f.desc("other", PropertyType::String);
    f.grid.setProperties(f.set({s, n}));
    f.ctx.update(0);
    auto& combo = f.editor<wb::ComboBox>("state");
    combo.focus();
    f.ctx.update(0);
    combo.selectAll();
    f.type("Jump");
    f.editor<wb::TextField>("other").focus();  // the blur's commit is owed until afterLayout
    f.grid.setProperties(f.set({s, n}));         // which runs it first
    CHECK(f.sets.size() == 1);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.sets.size() == 1);
    CHECK(f.ends == std::vector<bool>{true});
    CHECK(std::get<std::string>(f.values[0]) == "Jump");
    CHECK(f.editor<wb::ComboBox>("state").text() == "Jump");
}

TEST_CASE("a ComboBox's typed text commits before another row's edit begins") {
    Fixture f({PropertyValue(std::string("Idle"))});
    PropertyDesc s = f.desc("state", PropertyType::String);
    s.meta.suggestions = {"Idle", "Walk", "Run"};
    std::vector<std::string> order;
    s.set = [&](std::size_t o, const PropertyValue& v) {
        order.push_back("state=" + std::get<std::string>(v));
        f.values.at(o) = v;
    };
    double speed = 1;
    PropertyDesc n;
    n.id = "speed";
    n.type = PropertyType::Float;
    n.get = [&](std::size_t) { return PropertyValue(speed); };
    n.set = [&](std::size_t, const PropertyValue& v) {
        order.push_back("speed");
        speed = std::get<double>(v);
    };
    f.grid.setProperties(f.set({s, n}));
    f.ctx.update(0);
    auto& combo = f.editor<wb::ComboBox>("state");
    combo.focus();
    f.ctx.update(0);
    combo.selectAll();
    f.type("Jump");
    f.click(f.editor<wb::NumberField>("speed").bounds().center());
    f.type("7");
    f.key(Key::Enter);
    f.ctx.update(0);
    CHECK(order == std::vector<std::string>{"state=Jump", "speed"});
    CHECK(f.begins.size() == 2);
    CHECK(speed == 7);
}

TEST_CASE("mixed ComboBox and path editors show empty text and the em dash") {
    Fixture f({PropertyValue(std::string("a")), PropertyValue(std::string("b"))});
    PropertyDesc c = f.desc("state", PropertyType::String);
    c.meta.suggestions = {"a", "b"};
    PropertyDesc p = f.desc("mesh", PropertyType::Path);
    f.grid.setProperties(f.set({c, p}));
    f.ctx.update(0);
    auto& combo = f.editor<wb::ComboBox>("state");
    CHECK(combo.text().empty());
    CHECK(combo.placeholder() == "\u2014");
    std::vector<wb::TextField*> texts = all<wb::TextField>(*f.row("mesh").editor());
    REQUIRE(texts.size() == 1);
    CHECK(texts[0]->text().empty());
    CHECK(texts[0]->placeholder() == "\u2014");
}

TEST_CASE("a path dialog accepted after its row is gone sets nothing") {
    Fixture f({PropertyValue(std::string("/assets/a.mesh"))});
    auto fs = std::make_shared<wb::MemoryFileSystem>();
    fs->addFile("/assets/a.mesh").addFile("/assets/b.mesh");
    f.grid.setFileSystem(fs);
    f.show(f.desc("mesh", PropertyType::Path));
    std::vector<wb::Button*> buttons = all<wb::Button>(*f.row("mesh").editor());
    REQUIRE(buttons.size() == 1);
    f.click(buttons[0]->bounds().center());
    std::vector<wb::FileDialog*> dialogs = all<wb::FileDialog>(f.win.overlay());
    REQUIRE(dialogs.size() == 1);
    // Another type at the same path: the row goes (and is destroyed).
    bool gone = false;
    f.row("mesh").destroyed.connect([&] { gone = true; });
    f.grid.setProperties(f.set({f.desc("mesh", PropertyType::String)}));
    f.ctx.update(0);
    CHECK(gone);
    CHECK(f.grid.scrollArea().children().size() == 1);
    dialogs[0]->nameField().setText("b.mesh");
    dialogs[0]->acceptCurrent();
    f.ctx.update(0);
    CHECK(f.sets.empty());
    CHECK(f.begins.empty());
    CHECK(std::get<std::string>(f.values[0]) == "/assets/a.mesh");
}

TEST_CASE("a ColorButton opened and closed unchanged opens no edit") {
    Fixture f({PropertyValue(ColorF{1, 0, 0, 1})});
    f.show(f.desc("tint", PropertyType::Color));
    auto& cb = f.editor<wb::ColorButton>("tint");
    f.click(cb.bounds().center());
    REQUIRE(cb.isOpen());
    f.key(Key::Escape);
    f.ctx.update(0);
    CHECK_FALSE(cb.isOpen());
    f.click(cb.bounds().center());
    REQUIRE(cb.isOpen());
    f.click({590, 790});
    f.ctx.update(0);
    CHECK_FALSE(cb.isOpen());
    CHECK(f.begins.empty());
    CHECK(f.ends.empty());
    CHECK(f.sets.empty());
}

TEST_CASE("the drop highlight keeps the host's tag and Escape clears it") {
    Fixture f({PropertyValue(std::string("/a.mesh"))});
    f.source.setDragSource([](wb::DragData& data, wb::DragOptions&) {
        data.setText("editor/asset", "/c.mesh");
        return true;
    });
    PropertyDesc d = f.desc("mesh", PropertyType::Path);
    d.meta.acceptDrop = [](const wb::DragEvent& e) -> std::optional<PropertyValue> {
        const auto t = e.data.text("editor/asset");
        if (!t) return std::nullopt;
        return PropertyValue(std::string(*t));
    };
    f.show(std::move(d));
    wb::PropertyRow& r = f.row("mesh");
    r.setTag("important");
    const wb::Vec2 from = f.source.bounds().center();
    const wb::Vec2 over = r.editor()->bounds().center();
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x + 10, from.y});
    f.ptr(PointerAction::Move, over);
    CHECK(r.tag() == "drop");
    f.key(Key::Escape);  // cancels the drag
    CHECK(r.tag() == "important");
    f.ptr(PointerAction::Up, over);
    CHECK(f.sets.empty());
    // A drop restores it too.
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x + 10, from.y});
    f.ptr(PointerAction::Move, over);
    CHECK(r.tag() == "drop");
    f.ptr(PointerAction::Up, over);
    CHECK(r.tag() == "important");
    CHECK(f.sets.size() == 1);
}

TEST_CASE("a custom editor's one-handler gesture works again after its setter threw") {
    // Like the editor shell's curve Reverse button: begin, previewEach and commit in one click.
    Fixture f({PropertyValue(1.0)});
    f.grid.setEditor("bump", {.create = [](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& {
                                  auto& b = parent.add<wb::Button>("Bump");
                                  b.onClick([&ctx] {
                                      ctx.begin();
                                      ctx.previewEach([](const PropertyValue& before, std::size_t) {
                                          return PropertyValue(std::get<double>(before) + 1);
                                      });
                                      ctx.commit();
                                  });
                                  return b;
                              }});
    PropertyDesc d = f.desc("speed", PropertyType::Float);
    d.editor = "bump";
    bool fail = true;
    const auto set = d.set;
    d.set = [&fail, set](std::size_t o, const PropertyValue& v) {
        if (std::exchange(fail, false)) throw std::runtime_error("refused");
        set(o, v);
    };
    f.show(std::move(d));
    const auto bump = [&] { f.click(f.editor<wb::Button>("speed").bounds().center()); };
    CHECK_THROWS(bump());
    f.ctx.update(1);
    CHECK(std::get<double>(f.values[0]) == 1);
    CHECK(f.ends == std::vector<bool>{false});
    bump();
    CHECK(std::get<double>(f.values[0]) == 2);
    CHECK(f.ends == std::vector<bool>{false, true});
    CHECK_FALSE(f.grid.editing());
}

TEST_CASE("typed text in a mixed number field equal to the first object's value survives a refresh") {
    Fixture f({PropertyValue(5.0), PropertyValue(7.0)});
    f.show(f.desc("speed", PropertyType::Float));
    auto& nf = f.editor<wb::NumberField>("speed");
    REQUIRE(nf.mixed());
    nf.focus();
    f.type("5");
    REQUIRE(nf.text() == "5");
    f.grid.refresh();
    CHECK(nf.text() == "5");
    CHECK(nf.mixed());
    f.grid.setRefreshInterval(0.5);
    f.ctx.update(0.6);  // an interval refresh
    CHECK(nf.text() == "5");
    f.key(Key::Enter);
    CHECK(std::get<double>(f.values[0]) == 5);
    CHECK(std::get<double>(f.values[1]) == 5);
    CHECK_FALSE(nf.mixed());
    CHECK(f.ends == std::vector<bool>{true});
}

TEST_CASE("typed text in a mixed vector component equal to the first object's survives a refresh") {
    Fixture f({PropertyValue(vec(5, 2, 3)), PropertyValue(vec(7, 2, 6))});
    f.show(f.desc("position", PropertyType::Vector));
    std::vector<wb::NumberField*> fields = all<wb::NumberField>(*f.row("position").editor());
    REQUIRE(fields.size() == 3);
    REQUIRE(fields[0]->mixed());
    fields[0]->focus();
    f.type("5");
    f.grid.refresh();
    CHECK(fields[0]->text() == "5");
    CHECK(fields[0]->mixed());
    f.key(Key::Enter);
    CHECK(f.vecAt(0).v[0] == 5);
    CHECK(f.vecAt(1).v[0] == 5);
    CHECK(f.vecAt(1).v[2] == 6);
    CHECK(f.ends == std::vector<bool>{true});
}

TEST_CASE("a drop goes through validation: a refused value is set on no object") {
    Fixture f({PropertyValue(std::string("/a.mesh")), PropertyValue(std::string("/b.mesh"))});
    std::string dragged = "/bad.mesh";
    f.source.setDragSource([&dragged](wb::DragData& data, wb::DragOptions&) {
        data.setText("editor/asset", dragged);
        return true;
    });
    PropertyDesc d = f.desc("mesh", PropertyType::Path);
    d.meta.acceptDrop = [](const wb::DragEvent& e) -> std::optional<PropertyValue> {
        const auto t = e.data.text("editor/asset");
        if (!t) return std::nullopt;
        return PropertyValue(std::string(*t));
    };
    int asked = 0;
    d.meta.validate = [&asked](const PropertyValue& v) -> std::optional<std::string> {
        ++asked;
        if (std::get<std::string>(v).starts_with("/bad")) return std::string("Not a usable mesh");
        return std::nullopt;
    };
    f.show(std::move(d));
    wb::PropertyRow& r = f.row("mesh");
    const auto dropOnRow = [&] {
        const wb::Vec2 from = f.source.bounds().center();
        const wb::Vec2 over = r.editor()->bounds().center();
        f.ptr(PointerAction::Down, from);
        f.ptr(PointerAction::Move, {from.x + 10, from.y});
        f.ptr(PointerAction::Move, over);
        f.ptr(PointerAction::Up, over);
    };
    dropOnRow();
    CHECK(asked == 1);  // once for both objects
    CHECK(f.sets.empty());
    CHECK(f.begins.empty());
    CHECK(r.context().refusal() == std::optional<std::string>("Not a usable mesh"));
    dragged = "/good.mesh";
    dropOnRow();
    CHECK(f.sets.size() == 2);
    CHECK_FALSE(r.context().refusal().has_value());
}

TEST_CASE("a text row removed by its field's committed applies nothing afterwards") {
    for (const bool enter : {false, true})
        for (const bool whole : {false, true}) {
            CAPTURE(enter);
            CAPTURE(whole);
            Fixture f({PropertyValue(std::string("Ann"))});
            f.show(f.desc("name", PropertyType::String));
            auto& tf = f.editor<wb::TextField>("name");
            auto& other = f.col.add<wb::Button>("other");
            bool gone = false;
            int commits = 0;
            tf.destroyed.connect([&] { gone = true; });
            tf.onCommit([&](const std::string&) {
                ++commits;
                if (whole) f.grid.remove();
                else f.row("name").remove();
            });
            tf.focus();
            tf.selectAll();
            f.type("Bob");
            if (enter) {
                f.key(Key::Enter);
            } else {
                other.focus();
                f.ctx.update(0);
            }
            f.ctx.update(0);
            CHECK(gone);
            CHECK(commits == 1);
            CHECK(f.sets.empty());
            CHECK(f.begins.empty());
        }
}

TEST_CASE("a screen reader's SetText on a text row applies once, with and without the focus") {
    for (const bool combo : {false, true})
        for (const bool focused : {false, true})
            for (const bool tidies : {false, true}) {
                CAPTURE(combo);
                CAPTURE(focused);
                CAPTURE(tidies);
                Fixture f({PropertyValue(std::string("Ann"))});
                PropertyDesc d = f.desc("name", PropertyType::String);
                if (combo) d.meta.suggestions = {"Ann", "Cid"};
                f.show(d);
                auto& tf = f.editor<wb::TextField>("name");
                auto& other = f.col.add<wb::Button>("other");
                if (tidies)
                    tf.onChange([&tf](const std::string& s) {
                        if (!s.ends_with('!')) tf.setText(s + "!");
                    });
                const std::string want = tidies ? "Bob!" : "Bob";
                if (focused) tf.focus();
                f.ctx.update(0);
                REQUIRE(wb::test::readerSetsText(f.ctx, tf, "Bob"));
                REQUIRE(f.sets.size() == 1);
                CHECK(std::get<std::string>(f.values[0]) == want);
                CHECK(tf.text() == want);
                CHECK(f.ends == std::vector<bool>{true});
                // Nothing is left for Enter, Escape and the blur.
                tf.focus();
                f.key(Key::Enter);
                f.key(Key::Escape);
                other.focus();
                f.ctx.update(0);
                f.ctx.update(0);
                CHECK(f.sets.size() == 1);
                CHECK(f.begins.size() == 1);
                CHECK(tf.text() == want);
            }
}

TEST_CASE("a text that a committed handler tidies is applied once, as tidied") {
    Fixture f({PropertyValue(std::string("Ann"))});
    f.show(f.desc("name", PropertyType::String));
    auto& tf = f.editor<wb::TextField>("name");
    tf.onCommit([&tf](const std::string& s) { tf.setText(s + "!"); });
    REQUIRE(wb::test::readerSetsText(f.ctx, tf, "Bob"));
    f.ctx.update(0);
    REQUIRE(f.sets.size() == 1);
    CHECK(std::get<std::string>(f.values[0]) == "Bob!");
}

TEST_CASE("text dragged out of a text row without the focus is applied once") {
    for (const bool combo : {false, true})
        for (const bool refreshes : {false, true}) {
            CAPTURE(combo);
            CAPTURE(refreshes);
            Fixture f({PropertyValue(std::string("hello world"))});
            PropertyDesc d = f.desc("name", PropertyType::String);
            if (combo) d.meta.suggestions = {"Ann", "Cid"};
            f.show(d);
            auto& tf = f.editor<wb::TextField>("name");
            // The app reads every value again when it hears of the change.
            if (refreshes) tf.onChange([&f](const std::string&) { f.grid.refresh(); });
            f.source.setDropHandler({.over = [](const wb::DragEvent&) { return DropAction::Move; },
                                     .drop =
                                         [&f](const wb::DragEvent&, DropAction) {
                                             f.win.clearFocus();
                                             return true;
                                         }});
            tf.focus();
            tf.setSelection(0, 6);
            f.ctx.update(0);
            const wb::Vec2 from{tf.bounds().x + 8 + 8.4f * 2.5f, tf.bounds().center().y};
            f.ptr(PointerAction::Down, from);
            f.ptr(PointerAction::Move, {from.x + 30, from.y});
            f.ptr(PointerAction::Move, f.source.bounds().center());
            f.ptr(PointerAction::Up, f.source.bounds().center());
            f.ctx.update(0);
            CHECK(tf.text() == "world");
            REQUIRE(f.sets.size() == 1);
            CHECK(std::get<std::string>(f.values[0]) == "world");
            CHECK(f.ends == std::vector<bool>{true});
        }
}

TEST_CASE("a refused SetText on a text row stays with its message, and Escape shows the value") {
    for (const bool focused : {false, true}) {
        CAPTURE(focused);
        Fixture f({PropertyValue(std::string("Ann"))});
        PropertyDesc d = f.desc("name", PropertyType::String);
        int asked = 0;
        d.meta.validate = [&asked](const PropertyValue& v) -> std::optional<std::string> {
            ++asked;
            if (std::get<std::string>(v) == "Bob") return "taken";
            return std::nullopt;
        };
        f.show(d);
        auto& tf = f.editor<wb::TextField>("name");
        if (focused) tf.focus();
        REQUIRE(wb::test::readerSetsText(f.ctx, tf, "Bob"));
        CHECK(f.row("name").context().refusal() == std::optional<std::string>("taken"));
        CHECK(asked == 1);
        f.ctx.update(0);
        tf.focus();
        f.key(Key::Enter);  // asks nothing again: the text is the one refused
        CHECK(asked == 1);
        CHECK(tf.text() == "Bob");
        f.key(Key::Escape);
        CHECK(tf.text() == "Ann");
        CHECK_FALSE(f.row("name").context().refusal().has_value());
        CHECK(f.sets.empty());
    }
}

TEST_CASE("a SetText whose setter or committed handler removes the text row") {
    for (const bool combo : {false, true})
        for (const bool inSetter : {false, true})
            for (const bool whole : {false, true}) {
                CAPTURE(combo);
                CAPTURE(inSetter);
                CAPTURE(whole);
                Fixture f({PropertyValue(std::string("Ann"))});
                PropertyDesc d = f.desc("name", PropertyType::String);
                if (combo) d.meta.suggestions = {"Ann", "Cid"};
                const auto removeIt = [&f, whole] {
                    if (whole) f.grid.remove();
                    else f.row("name").remove();
                };
                int sets = 0;
                d.set = [&](std::size_t, const PropertyValue&) {
                    ++sets;
                    if (inSetter) removeIt();
                };
                f.show(d);
                auto& tf = f.editor<wb::TextField>("name");
                bool gone = false;
                tf.destroyed.connect([&gone] { gone = true; });
                if (!inSetter) tf.onCommit([&](const std::string&) { removeIt(); });
                REQUIRE(wb::test::readerSetsText(f.ctx, tf, "Bob"));
                f.ctx.update(0);
                CHECK(gone);
                // A ComboBox applies as it commits, before the app's own handlers.
                CHECK(sets == (inSetter || combo ? 1 : 0));
            }
}

TEST_CASE("a setter may remove the text row during an Enter that a host sends itself") {
    for (const bool combo : {false, true}) {
        CAPTURE(combo);
        Fixture f({PropertyValue(std::string("Ann"))});
        PropertyDesc d = f.desc("name", PropertyType::String);
        if (combo) d.meta.suggestions = {"Ann", "Cid"};
        int sets = 0;
        d.set = [&](std::size_t, const PropertyValue&) {
            ++sets;
            f.grid.remove();
        };
        f.show(d);
        auto& tf = f.editor<wb::TextField>("name");
        bool gone = false;
        tf.destroyed.connect([&gone] { gone = true; });
        tf.focus();
        tf.selectAll();
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"Bob"});
        f.ctx.update(0);
        tf.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}});
        CHECK(gone);
        CHECK(sets == 1);
    }
}
