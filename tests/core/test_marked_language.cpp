// No built-in text of widgetbox::core escapes translation: every widget, dialog, menu and pop-up is
// shown in a marked language, set before it is built and changed while it is open. What is checked,
// and what may stand outside a mark, is in tests/core/marked_language.hpp.
//
// A new widget needs a scenario here, or a line with the reason in kNotSeen. A new text needs a
// scenario that shows it, or a line in kNotShown.
#include <doctest/doctest.h>

#include <algorithm>
#include <any>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "marked_language.hpp"
#include "touch_selection.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using wb::GamepadButton;
using wb::InputFamily;
using wb::Key;
using wb::PropertyDesc;
using wb::PropertyType;
using wb::PropertyValue;
using wb::StringId;
using wb::test::marked::all;
using wb::test::marked::app;
using wb::test::marked::Set;
using Texts = std::vector<std::string>;

constexpr double kNone = std::numeric_limits<double>::infinity();

// A row that refuses every edit; the library says so when the message is empty.
struct RefusingModel : wb::StringListModel {
    using StringListModel::StringListModel;
    std::optional<std::string> commitEdit(std::size_t, std::size_t, std::string) override { return std::string(); }
};

struct Files : wb::MemoryFileSystem {
    std::string broken;  // the path whose listing fails, with `code` and no message
    wb::FileError code = wb::FileError::NoError;
    bool refuseFolders = false;
    void listDirectory(std::string_view p, std::function<void(wb::DirectoryListing)> done) override {
        if (p != broken) {
            MemoryFileSystem::listDirectory(p, std::move(done));
            return;
        }
        wb::DirectoryListing l;
        l.code = code;
        done(std::move(l));
    }
    bool makeDirectory(std::string_view p) override { return !refuseFolders && MemoryFileSystem::makeDirectory(p); }
};

// Names and paths are the app's; the mark in one keeps it apart.
std::string home() { return "/" + app("home"); }

std::shared_ptr<Files> files() {
    auto fs = std::make_shared<Files>();
    fs->addDirectory(home() + "/" + app("art"));
    std::uint64_t unit = 1;
    for (const char* name : {"0", "1", "2", "3", "4", "5", "6"}) {
        fs->addFile(home() + "/" + app(name), unit + unit / 2);
        unit *= 1024;  // wraps to 0 after the last
    }
    fs->setPlaces({{app("h"), home(), wb::PlaceKind::Home},
                   {app("d"), home(), wb::PlaceKind::Desktop},
                   {app("o"), home(), wb::PlaceKind::Documents},
                   {app("w"), home(), wb::PlaceKind::Downloads},
                   {app("c"), home(), wb::PlaceKind::Cache},
                   {app("own"), home(), wb::PlaceKind::Custom}});
    return fs;
}

wb::FileDialog& openFiles(wb::test::marked::Stage& s, const std::shared_ptr<Files>& fs, wb::FileDialogMode mode) {
    wb::FileDialogOptions o;
    o.mode = mode;
    o.startDirectory = home();
    o.filters = {{app("All"), {}}};
    wb::FileDialog* d = wb::openFileDialog(s.win, fs, std::move(o), {});
    REQUIRE(d != nullptr);
    s.frame();
    return *d;
}

// A property of every kind over one or more objects that all hold the same but `tags`.
struct Thing {
    double size = 1;
    std::int64_t options = 0;
    std::vector<std::string> tags{};
};
struct GridStage {
    std::vector<Thing> things;
    wb::UndoStack undo{};
    int failure = 0;  // how the "fails" getter fails

    template <class T>
    static PropertyDesc property(std::string id, PropertyType type, T value) {
        PropertyDesc d;
        d.label = app(id);
        d.id = std::move(id);
        d.type = type;
        auto held = std::make_shared<PropertyValue>(std::move(value));
        d.get = [held](std::size_t) { return *held; };
        d.set = [held](std::size_t, const PropertyValue& v) { *held = v; };
        return d;
    }
    PropertyDesc tags() {
        PropertyDesc d;
        d.id = "tags";
        d.label = app("tags");
        d.type = PropertyType::Array;
        auto a = std::make_shared<wb::PropertyArray>();
        a->size = [this](std::size_t o) { return things.at(o).tags.size(); };
        a->element = [this](std::size_t k) {
            PropertyDesc e;
            e.type = PropertyType::String;
            e.get = [this, k](std::size_t o) { return PropertyValue(things.at(o).tags.at(k)); };
            e.set = [this, k](std::size_t o, const PropertyValue& v) { things.at(o).tags.at(k) = std::get<std::string>(v); };
            return e;
        };
        a->insert = [this](std::size_t o, std::size_t at) {
            auto& v = things.at(o).tags;
            v.insert(v.begin() + static_cast<std::ptrdiff_t>(at), std::string());
        };
        a->remove = [this](std::size_t o, std::size_t at) {
            auto& v = things.at(o).tags;
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(at));
        };
        a->move = [this](std::size_t o, std::size_t from, std::size_t to) {
            auto& v = things.at(o).tags;
            std::swap(v.at(from), v.at(to));  // neighbours only, as the menu moves
        };
        a->save = [this](std::size_t o) { return std::any(things.at(o).tags); };
        a->restore = [this](std::size_t o, const std::any& v) {
            things.at(o).tags = std::any_cast<const std::vector<std::string>&>(v);
        };
        d.array = std::move(a);
        return d;
    }
    wb::PropertySet properties() {
        wb::PropertySet set;
        set.objects = things.size();
        PropertyDesc size;
        size.id = "size";
        size.label = app("size");
        size.type = PropertyType::Float;
        size.meta.category = app("Shape");
        size.meta.tooltip = app("How large");
        size.meta.defaultValue = PropertyValue(3.0);
        size.get = [this](std::size_t o) { return PropertyValue(things.at(o).size); };
        size.set = [this](std::size_t o, const PropertyValue& v) { things.at(o).size = std::get<double>(v); };
        set.properties.push_back(std::move(size));
        PropertyDesc options;
        options.id = "options";
        options.label = app("options");
        options.type = PropertyType::Flags;
        options.meta.enumItems = {{app("Loud"), 1}, {app("Fast"), 2}};
        options.get = [this](std::size_t o) { return PropertyValue(things.at(o).options); };
        options.set = [this](std::size_t o, const PropertyValue& v) { things.at(o).options = std::get<std::int64_t>(v); };
        set.properties.push_back(std::move(options));
        set.properties.push_back(tags());
        PropertyDesc many;
        many.id = "many";
        many.label = app("many");
        many.type = PropertyType::Array;
        auto a = std::make_shared<wb::PropertyArray>();
        a->size = [](std::size_t) { return std::size_t{150}; };
        a->element = [](std::size_t) { return property("n", PropertyType::Bool, true); };
        many.array = std::move(a);
        set.properties.push_back(std::move(many));
        set.properties.push_back(property("on", PropertyType::Bool, true));
        set.properties.push_back(property("count", PropertyType::Int, std::int64_t{4}));
        set.properties.push_back(property("name", PropertyType::String, app("Lamp")));
        set.properties.push_back(property("tint", PropertyType::Color, wb::ColorF{1, 0, 0, 1}));
        set.properties.push_back(property("file", PropertyType::Path, home()));
        set.properties.push_back(property("at", PropertyType::Vector, wb::PropertyVector{{1, 2, 3, 0}, 3}));
        PropertyDesc kind = property("kind", PropertyType::Enum, std::int64_t{1});
        kind.meta.enumItems = {{app("Round"), 0}, {app("Flat"), 1}};
        set.properties.push_back(std::move(kind));
        PropertyDesc notes = property("notes", PropertyType::String, app("memo"));
        notes.editor = "text";
        notes.meta.acceptDrop = [](const wb::DragEvent& e) -> std::optional<PropertyValue> {
            if (const auto t = e.data.text("test/note")) return PropertyValue(std::string(*t));
            return std::nullopt;
        };
        set.properties.push_back(std::move(notes));
        PropertyDesc fails = property("fails", PropertyType::String, std::string());
        fails.get = [this](std::size_t) -> PropertyValue {
            if (failure == 0) throw std::runtime_error(app("no luck"));
            if (failure == 1) throw 5;
            return PropertyValue(true);  // of another type
        };
        set.properties.push_back(std::move(fails));
        PropertyDesc odd;
        odd.id = "odd";
        odd.label = app("odd");
        odd.type = PropertyType::Custom;
        odd.editor = app("curve");
        set.properties.push_back(std::move(odd));
        return set;
    }
    wb::PropertyGrid& show(wb::test::marked::Stage& s) {
        auto& g = s.col.add<wb::PropertyGrid>();
        g.layout().preferred = wb::Size{800, 1100};
        g.setUndoStack(&undo);
        g.setFileSystem(files());
        g.setProperties(properties());
        s.frame();
        s.frame();
        return g;
    }
};

void allowAxes(wb::test::marked::Stage& s) {
    for (const char* axis : {"X", "Y", "Z"}) s.allow(axis, "an axis, named the same in every language");
}

}  // namespace

MARKED_CASE(basics, "labels, buttons and ranges") {
    s.col.add<wb::Label>(app("Label"));
    s.col.add<wb::Label>("").setRichText(wb::RichText::parse(app("some [b]bold[/b] text")));
    s.col.add<wb::Button>(app("Button")).setTooltip(app("What it does"));
    s.col.add<wb::Checkbox>(app("Check"));
    s.col.add<wb::Radio>(app("Radio"));
    s.col.add<wb::Switch>(app("Switch"));
    s.col.add<wb::Slider>().setAccessibleName(app("Slider"));
    s.col.add<wb::ProgressBar>().setValue(0.5f);
    s.col.add<wb::ProgressBar>().setIndeterminate(true);
    s.col.add<wb::Separator>();
    s.col.add<wb::Spacer>();
    s.col.add<wb::Image>(wb::TextureId{1}, wb::Size{8, 8});
    s.col.add<wb::Panel>().add<wb::Label>(app("in a panel"));
    s.col.add<wb::Row>().add<wb::Label>(app("in a row"));
    s.col.add<wb::Grid>().add<wb::Label>(app("in a grid"));
    s.col.add<wb::FlowGrid>().add<wb::Label>(app("in a flow grid"));
    s.col.add<wb::WrapRow>().add<wb::Label>(app("in a row that wraps"));
    s.col.add<wb::Canvas>().add<wb::Label>(app("on a canvas"));
    auto& area = s.col.add<wb::ScrollArea>();
    area.layout().preferred = wb::Size{200, 40};
    area.setPullToRefresh(true);
    area.add<wb::Label>(app("one\ntwo\nthree\nfour\nfive"));
    s.checkWithTooltips("shown", s.col);
}

MARKED_CASE(fields, "text fields, number fields and lists of choices") {
    auto& name = s.col.add<wb::TextField>();
    name.setPlaceholder(app("Name"));
    auto& bad = s.col.add<wb::TextField>(app("typed"));
    bad.setInvalidReason(app("Too short"));
    auto& number = s.col.add<wb::NumberField>(4.5);
    number.setAccessibleName(app("Weight"));
    number.setPrefix(app("kg"));
    auto& combo = s.col.add<wb::ComboBox>(Texts{app("one"), app("two")}, app("one"));
    combo.setAccessibleName(app("Combo"));
    auto& drop = s.col.add<wb::Dropdown>(Texts{app("red"), app("blue")});
    drop.setPlaceholder(app("Colour"));
    s.check("closed");
    drop.focus();
    s.key(Key::Enter);
    REQUIRE(drop.isOpen());
    s.check("the dropdown's list");
    s.key(Key::Escape);
    combo.focus();
    s.key(Key::Down, {.alt = true});
    s.check("the combo box's list");
    s.key(Key::Escape);
    number.focus();
    s.key(Key::Enter);
    s.type("4*");
    s.check("a number that is none");
}

MARKED_CASE(editing, "the edit bar and the edit menu") {
    s.platform.clipboard = "\u03b1";
    auto& field = s.col.add<wb::TextField>("\u03b1\u03b2\u03b3 \u03b4\u03b5\u03b6");
    auto& edit = s.col.add<wb::TextEdit>();
    edit.setText("\u03b1\u03b2\u03b3 \u03b4\u03b5\u03b6\n\u03b7\u03b8");
    edit.layout().stretch = 1;
    s.frame();
    const auto barOpen = [&] {
        for (const auto& c : s.win.overlay().children())
            if (auto* b = dynamic_cast<wb::detail::EditBar*>(c.get()); b && b->isOpen()) return true;
        return false;
    };
    for (const wb::Widget* w : {static_cast<const wb::Widget*>(&field), static_cast<const wb::Widget*>(&edit)}) {
        s.hold({w->bounds().x + 20, w->bounds().y + 12});
        REQUIRE(barOpen());
        s.check("the edit bar");
        s.key(Key::Escape);
    }
    edit.focus();
    s.click({edit.bounds().x + 20, edit.bounds().y + 12}, 2);
    s.openMenu();
    s.check("the edit menu");
}

MARKED_CASE(finding, "the find bar") {
    auto& edit = s.col.add<wb::TextEdit>();
    // One match, then many; past the first 20000 the count stops.
    std::string text = "\u03b1\n";
    for (int i = 0; i < 401; ++i) text += std::string(50, '1') + "\n";
    edit.setText(text);
    edit.layout().stretch = 1;
    s.frame();
    edit.focus();
    edit.openFind(true);
    const auto find = [&](std::string pattern, wb::SearchOptions o = {}) {
        edit.setSearch(std::move(pattern), o);
        s.frame(wb::TextEdit::kFindDebounceSeconds);
        for (int i = 0; i < 1000 && !edit.searchComplete(); ++i) s.frame();
    };
    REQUIRE(edit.findBar() != nullptr);
    find("\u03b1");
    s.checkWithTooltips("one result", *edit.findBar());
    edit.findNext();
    s.check("a position");
    find("2");
    s.check("no result");
    find("1");
    s.check("more results than are counted");
    edit.setSelection({{401, 0}, {401, 0}});
    edit.findNext();
    s.check("a position past them");
    find("\u03b1");
    edit.replaceAll("\u03b2");
    s.check("replaced");
    s.allow("q", "the pattern that is searched for");
    std::string deep(101, '(');
    for (const std::string& p : Texts{"3(1", "1|*", "1{1001}", "1{3,2}", deep, "1\\", "\\q", "1[2", "[2-1]", "(12345){1000}"}) {
        CAPTURE(p);
        find(p, {.regex = true});
        s.check("an error in the pattern");
    }
}

MARKED_CASE(findingStopped, "a replacement that stopped early") {
    // A plain search takes a step a byte, the cheapest there is: one long line, out of
    // view, spends the budget.
    auto& edit = s.col.add<wb::TextEdit>();
    edit.setText("1\n1\n" + std::string(100, '\n') + std::string(wb::SearchPattern::kStepBudget, '-') + "\n1");
    edit.layout().preferred = wb::Size{400, 100};
    s.frame();
    edit.openFind(true);
    edit.setSearch("1", {.caseSensitive = true});
    REQUIRE(edit.replaceAll("2") == 2);
    edit.setText("1");  // the note stays, and the check has no long text to read
    s.check("replaced");
}

MARKED_CASE(menus, "menus and the names of keys") {
    auto& commands = s.ctx.commands();
    auto& bar = s.col.add<wb::MenuBar>();
    wb::Menu& menu = bar.addMenu(app("&File"));
    int n = 0;
    for (const char* keys : {"Ctrl+Alt+Shift+Super+X", "Ctrl+Enter", "Ctrl+Escape", "Ctrl+Tab", "Ctrl+Space",
                             "Ctrl+Backspace", "Ctrl+Delete", "Ctrl+Insert", "Ctrl+Home", "Ctrl+End", "Ctrl+PageUp",
                             "Ctrl+PageDown", "Ctrl+Left", "Ctrl+Right", "Ctrl+Up", "Ctrl+Down", "Ctrl+Menu",
                             "Ctrl+Back", "Ctrl+F5", "LeftShift", "RightShift", "LeftCtrl", "RightCtrl", "LeftAlt",
                             "RightAlt", "LeftSuper", "RightSuper", "CapsLock", "Keypad5", "NumLock",
                             "NonUsBackslash", "PrintScreen", "ScrollLock", "Pause"}) {
        CAPTURE(keys);
        const auto shortcut = wb::Shortcut::parse(keys);
        REQUIRE(shortcut.has_value());
        menu.addCommand(commands.add("c" + std::to_string(++n), app("&Command"), *shortcut));
    }
    menu.addAction(app("No such key"), [] {}, wb::Shortcut{});
    menu.addSeparator();
    menu.addSubmenu(app("More")).addAction(app("Inside"), [] {});
    s.check("the menu bar");
    s.click(*all<wb::MenuBarItem>(bar).front());
    s.openMenu();
    s.check("open");
    s.key(Key::Escape);
    auto& alone = s.win.overlay().add<wb::Menu>();
    alone.addAction(app("Go"), [] {});
    alone.showAt(s.win.root(), {600, 500});
    s.frame();
    s.check("a menu that nothing names");
}

MARKED_CASE(toolbars, "toolbars") {
    auto& commands = s.ctx.commands();
    auto& tools = s.col.add<wb::Toolbar>();
    tools.layout().crossAlign = wb::Align::Start;
    tools.layout().maxSize.w = 160;
    for (const char* id : {"1", "2", "3", "4", "5", "6"})
        tools.addCommand(commands.add(id, app(id), *wb::Shortcut::parse("Ctrl+Delete")));
    s.frame();
    REQUIRE(tools.overflowButton() != nullptr);
    s.checkWithTooltips("too narrow", tools);
    s.click(*tools.overflowButton());
    s.openMenu();
    s.check("the rest of it");
}

MARKED_CASE(prompts, "button prompts") {
    for (const char* printed : {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS", "L1", "R1", "L2", "R2", "L3",
                                "R3", "L", "R", "ZL", "ZR", "PS"})
        s.allow(printed, "what is printed on the pad's button");
    auto& grid = s.col.add<wb::FlowGrid>();
    for (const InputFamily family :
         {InputFamily::Xbox, InputFamily::PlayStation, InputFamily::Nintendo, InputFamily::Gamepad})
        for (int b = 0; b <= static_cast<int>(GamepadButton::RightTrigger); ++b)
            grid.add<wb::ButtonPrompt>(static_cast<GamepadButton>(b)).setFamily(family);
    grid.add<wb::ButtonPrompt>(*wb::Shortcut::parse("Ctrl+Delete"), app("Wipe"));
    s.col.add<wb::Label>("").setRichText(wb::RichText::parse("[prompt=Ctrl+Delete] [prompt=Start]"));
    s.check("every button of every family");
}

MARKED_CASE(binding, "a button that captures a binding") {
    s.allow("A", "what is printed on the pad's button");
    auto& b = s.col.add<wb::BindingButton>(GamepadButton::A);
    s.check("a binding");
    b.focus();
    s.key(Key::Enter);
    REQUIRE(b.capturing());
    s.check("capturing");
    s.key(Key::Escape);
    b.setBinding(std::nullopt);
    s.check("no binding");
}

MARKED_CASE(keyBinding, "buttons that capture a key or the mouse") {
    using wb::InputBinding;
    using wb::MouseButton;
    using wb::WheelDirection;
    for (int i = 0; i <= static_cast<int>(MouseButton::Forward); ++i)
        s.col.add<wb::KeyBindingButton>(InputBinding{static_cast<MouseButton>(i), {.ctrl = true}});
    for (int i = 0; i <= static_cast<int>(WheelDirection::Right); ++i)
        s.col.add<wb::ButtonPrompt>(InputBinding{static_cast<WheelDirection>(i)});
    auto& b = s.col.add<wb::KeyBindingButton>(InputBinding{Key::W, {.shift = true}});
    s.check("bindings");
    b.focus();
    s.key(Key::Enter);
    REQUIRE(b.capturing());
    s.check("capturing");
    s.key(Key::Escape);
    b.setBinding(std::nullopt);
    b.setLabel(app("Run"));  // named by the app: said as its description
    s.check("no binding");
}

MARKED_CASE(dialogs, "questions and messages") {
    const std::string title = app("Title"), text = app("Text");
    const auto shown = [&](wb::Dialog& d, std::string_view state) {
        s.frame();
        s.check(state);
        d.reject();
        s.frame();
    };
    shown(wb::showMessage(s.win, title, text), "a message");
    shown(wb::confirm(s.win, title, text, {}), "a question");
    shown(wb::askText(s.win, title, text, app("typed"), {}), "a question for text");
    shown(wb::askChoice(s.win, title, text, {app("one"), app("two")}, 0, {}), "a question with choices");
    const auto number = [&](double lo, double hi, const char* typed, std::string_view state) {
        wb::Dialog& d = wb::askNumber(s.win, title, text, 5, lo, hi, {});
        s.frame();
        s.type(typed);
        shown(d, state);
    };
    number(1, 8.5, "20", "a number out of its range");
    number(1, kNone, "0", "a number that is too small");
    number(-kNone, 8, "9", "a number that is too large");
    number(1, 8, "4*", "not a number");
}

MARKED_CASE(fileDialogs, "the file dialog") {
    auto fs = files();
    wb::FileDialog& open = openFiles(s, fs, wb::FileDialogMode::Open);
    s.check("open");
    open.nameField().setText(app("none"));
    open.acceptCurrent();
    s.check("no such file");
    fs->broken = "/" + app("bad");
    for (const wb::FileError e : {wb::FileError::NotFound, wb::FileError::NoAccess, wb::FileError::Other}) {
        fs->code = e;
        open.navigate(fs->broken);
        s.frame();
        s.check("a folder that can't be listed");
    }
    open.reject();
    s.frame();
    wb::FileDialog& folder = openFiles(s, fs, wb::FileDialogMode::SelectFolder);
    s.check("select a folder");
    folder.reject();
    s.frame();

    wb::FileDialog& save = openFiles(s, fs, wb::FileDialogMode::Save);
    s.check("save");
    save.nameField().setText(app("1"));
    save.acceptCurrent();
    s.frame();
    s.check("replace a file");
    s.key(Key::Escape);
    if (s.set() == Set::Before) {  // the names are the language's when the folders are made
        for (int i = 0; i < 2; ++i) {
            s.button<wb::Button>(save, StringId::FileNewFolder).clicked.emit();
            s.frame();
        }
        s.check("new folders");
    }
    fs->refuseFolders = true;
    s.button<wb::Button>(save, StringId::FileNewFolder).clicked.emit();
    s.frame();
    s.check("a folder that can't be made");
}

MARKED_CASE(views, "lists, grids, trees and tables") {
    auto model = std::make_shared<RefusingModel>(Texts{app("one"), "", app("three")});
    auto& row = s.col.add<wb::Row>();
    const auto sized = [](wb::Widget& w) { w.layout().preferred = wb::Size{300, 200}; };
    auto& list = row.add<wb::ListView>();
    sized(list);
    list.setAccessibleName(app("List"));
    list.setModel(model);
    list.setEditable(true);
    auto& grid = row.add<wb::GridView>();
    sized(grid);
    grid.setAccessibleName(app("Grid"));
    grid.setModel(model);
    auto tree = std::make_shared<wb::TreeStore>();
    const auto parent = tree->add(wb::kRootItem, app("parent"));
    tree->add(parent, app("child"));
    auto& treeView = row.add<wb::TreeView>();
    sized(treeView);
    treeView.setAccessibleName(app("Tree"));
    treeView.setModel(tree);
    treeView.expand(parent);
    auto& table = row.add<wb::TableView>();
    sized(table);
    table.setAccessibleName(app("Table"));
    table.setColumns({{.title = app("Name")}, {.title = app("Size")}});
    table.setModel(model);
    table.setSort(0, wb::SortOrder::Ascending);
    s.check("sorted upwards");
    table.setSort(1, wb::SortOrder::Descending);
    s.check("sorted downwards");
    list.setAccessibleName("");  // the editor would be named after the list
    REQUIRE(list.beginEdit(1));
    s.check("an editor for a row without a text");
    list.setAccessibleName(app("List"));
    REQUIRE(list.beginEdit(0));
    s.type("\u03b1");
    CHECK_FALSE(list.commitEditor());
    s.frame();
    REQUIRE(s.win.tooltipAnchor() != nullptr);
    s.check("a refused edit");
}

MARKED_CASE(properties, "the property grid") {
    allowAxes(s);
    GridStage g{.things = {{.tags = {app("a")}}}};
    wb::PropertyGrid& grid = g.show(s);
    s.checkWithTooltips("collapsed", grid);
    grid.rowFor({"tags"})->setExpanded(true);
    grid.rowFor({"many"})->setExpanded(true);
    s.frame();
    s.check("expanded");
    all<wb::ScrollArea>(grid).front()->setScrollOffset({0, 1e6f});
    s.frame();
    s.check("the end of a long list");
    grid.rowFor({"many"})->setExpanded(false);
    g.failure = 1;
    grid.refresh();
    s.frame();
    s.check("an unknown error");
    g.failure = 2;
    grid.refresh();
    s.frame();
    s.check("a value of another type");
    s.click(*grid.rowFor({"options"})->editor());
    s.check("the flags of a property");
}

MARKED_CASE(propertiesDiffer, "the property grid of several objects") {
    allowAxes(s);
    GridStage g{.things = {{.tags = {app("a")}}, {.size = 2, .options = 1, .tags = {app("a"), app("b")}}}};
    wb::PropertyGrid& grid = g.show(s);
    grid.rowFor({"tags"})->setExpanded(true);
    s.frame();
    s.check("lists of other lengths");
}

MARKED_CASE(propertyMenus, "the property grid's menus and undo steps") {
    allowAxes(s);
    GridStage g{.things = {{.tags = {app("a"), app("b")}}}};
    auto& source = s.col.add<wb::Panel>();
    source.layout().minSize = {0, 30};
    source.setDragSource([](wb::DragData& data, wb::DragOptions&) {
        data.setText("test/note", app("dropped"));
        return true;
    });
    wb::PropertyGrid& grid = g.show(s);
    grid.rowFor({"tags"})->setExpanded(true);
    s.frame();
    const auto menuOf = [&](std::initializer_list<std::string> path) {
        const wb::Rect b = grid.rowFor(path)->nameLabel()->bounds();
        s.click({b.x + 2, b.y + b.h * 0.5f}, 2);
        s.openMenu();
    };
    menuOf({"size"});
    s.check("a property's menu");
    s.choose(StringId::PropertyMenuReset);
    s.given("reset", g.undo.undoLabel());
    grid.rowFor({"size"})->context().apply(PropertyValue(2.0));
    s.given("an edit", g.undo.undoLabel());
    menuOf({"tags"});
    s.check("a list's menu");
    s.choose(StringId::PropertyMenuAdd);
    s.given("an added element", g.undo.undoLabel());
    menuOf({"tags", "0"});
    s.check("an element's menu");
    s.choose(StringId::PropertyMenuMoveDown);
    s.given("a moved element", g.undo.undoLabel());
    menuOf({"tags", "0"});
    s.choose(StringId::PropertyMenuRemove);
    s.given("a removed element", g.undo.undoLabel());
    const wb::Widget& notes = *grid.rowFor({"notes"})->editor();
    s.click(notes, 2);
    s.openMenu();
    s.check("the menu of a text editor in the grid");
    s.platform.clipboard = app("pasted");
    s.choose(StringId::PropertyMenuPasteValue);
    s.given("a paste", g.undo.undoLabel());
    const wb::Vec2 from = source.bounds().center();
    s.pointer(wb::PointerAction::Down, from);
    s.pointer(wb::PointerAction::Move, {from.x + 10, from.y});
    s.pointer(wb::PointerAction::Move, notes.bounds().center());
    s.pointer(wb::PointerAction::Up, notes.bounds().center());
    s.given("a drop", g.undo.undoLabel());
}

MARKED_CASE(docking, "docking") {
    auto& space = s.col.add<wb::DockSpace>();
    space.layout().stretch = 1;
    s.check("empty");
    auto& scene = space.addPanel<wb::DockPanel>("scene", app("Scene"));
    auto& log = space.addPanel<wb::DockPanel>("log", app("Log"));
    s.frame();
    const auto tabMenu = [&](wb::DockPanel& p) {
        auto* stack = dynamic_cast<wb::DockStack*>(p.parent());
        REQUIRE(stack != nullptr);
        s.click(stack->bar().mapRectToWindow(stack->bar().tabRect(0)).center(), 2);
        s.openMenu();
    };
    tabMenu(scene);
    s.check("a tab's menu");
    s.key(Key::Escape);
    space.setMaximized(&scene);
    s.frame();
    tabMenu(scene);
    s.check("the menu of a maximized panel");
    s.key(Key::Escape);
    space.setMaximized(nullptr);
    REQUIRE(space.floatPanel(log, {700, 300, 300, 200}));
    s.frame();
    s.check("a floating panel");
}

MARKED_CASE(colors, "the colour picker") {
    auto& picker = s.col.add<wb::ColorPicker>();
    picker.setHdr(true);
    picker.setSwatches({{1, 0, 0, 1}, {0, 1, 0, 1}});
    picker.setOriginal(wb::ColorF{0, 0, 1, 1});
    picker.setColor({1, 0.5f, 0, 1});
    s.check("RGB");
    wb::Dropdown& mode = *all<wb::Dropdown>(picker).front();
    mode.focus();
    s.key(Key::Enter);
    REQUIRE(mode.isOpen());
    s.check("the colour models");
    s.key(Key::Down);
    s.key(Key::Enter);
    s.check("HSV");
    auto& button = s.col.add<wb::ColorButton>(wb::ColorF{1, 0, 0, 1});
    s.frame();
    button.open();
    s.frame();
    s.check("a colour button's picker");
}

MARKED_CASE(game, "HUD and touch controls") {
    auto& row = s.col.add<wb::Row>();
    auto& compass = row.add<wb::Compass>();
    compass.setFieldOfView(360);
    compass.layout().preferred = wb::Size{900, 40};
    row.add<wb::Minimap>().setView({}, 90);
    s.col.add<wb::ValueBar>().setValueImmediate(0.25f);
    s.col.add<wb::Counter>(12345).setSuffix(app("points"));
    s.col.add<wb::Crosshair>();
    auto& layer = s.col.add<wb::TransientLayer>();
    layer.layout().preferred = wb::Size{200, 60};
    auto& anchors = s.win.root().add<wb::WorldAnchorLayer>();
    anchors.setProjector([](wb::Vec3) { return std::optional(wb::Projection{.viewport{0.8f, 0.8f}, .distance = 1}); });
    anchors.addAnchored<wb::Label>(wb::WorldAnchor{}, app("Enemy"));
    auto& touch = s.col.add<wb::TouchControls>();
    touch.setAlwaysVisible(true);
    touch.layout().preferred = wb::Size{500, 200};
    touch.add<wb::VirtualStick>().layout().offsets = {10, 10, 110, 110};
    touch.add<wb::TouchButton>(app("Jump")).layout().offsets = {200, 10, 260, 70};
    anchors.reproject();
    s.frame();
    layer.spawnNumber(wb::Vec2{20, 40}, 250);
    layer.spawnText(wb::Vec2{80, 40}, app("Miss"));
    s.check("shown");
    compass.setHeading(180);  // the letters at the seam of the strip
    s.check("facing south");
    wb::WorldScreen screen(s.ctx, {.size{300, 200}, .title = app("Terminal")});
    screen.content().add<wb::Button>(app("Start")).layout().offsets = {20, 20, 100, 50};
    screen.setAccessibilityProjection(s.win.id(), [](wb::Rect r) { return std::optional(r); });
    s.frame();
    s.check("a screen in the world");
}

MARKED_CASE(pages, "tabs, splitters and screens") {
    auto& bar = s.col.add<wb::TabBar>();
    bar.layout().maxSize.w = 200;
    for (const char* t : {"one", "two", "three", "four", "five"})
        bar.addTab({.text = app(t), .closable = true, .tooltip = app("tip")});
    auto& view = s.col.add<wb::TabView>();
    view.layout().preferred = wb::Size{400, 100};
    view.addPage<wb::Label>({.text = app("page")}, app("on the page"));
    auto& split = s.col.add<wb::Splitter>();
    split.layout().preferred = wb::Size{400, 100};
    for (int i = 0; i < 3; ++i) split.add<wb::Panel>();
    auto& screens = s.col.add<wb::ScreenStack>();
    screens.layout().preferred = wb::Size{400, 100};
    screens.push<wb::Column>().add<wb::Label>(app("on the screen"));
    auto& popup = s.win.overlay().add<wb::Popup>();
    popup.add<wb::Label>(app("in a popup"));
    s.check("shown");
    popup.open(split);
    s.frame();
    s.check("a popup without a name");
}

MARKED_CASE(datesAndTimes, "calendars, dates and times") {
    const wb::Date day{2026, 12, 22};
    s.col.add<wb::Calendar>(day);
    auto& field = s.col.add<wb::DateField>(day);
    auto& clock = s.col.add<wb::TimeField>(wb::TimeOfDay{13, 5, 9});
    clock.setShowSeconds(true);
    clock.setTwelveHour(true);
    s.check("shown");
    clock.focus();
    for (int i = 0; i < 4; ++i) {
        clock.setCurrentSegment(i);
        s.frame();
        s.check("a part of the time");
    }
    field.setRange(wb::Date{2026, 1, 1}, wb::Date{2026, 12, 31});
    field.open();
    s.frame();
    s.check("the date's calendar");
    s.key(Key::Escape);
    wb::TextField& typed = *all<wb::TextField>(field).front();
    for (const char* text : {"1/2", "2025-12-31", "2027-01-01"}) {
        CAPTURE(text);
        typed.focus();
        typed.selectAll();
        s.type(text);
        s.key(Key::Enter);
        REQUIRE_FALSE(typed.invalidReason().empty());
        s.check("a date that is refused");
    }
    clock.setTime(std::nullopt);
    clock.focus();
    s.frame();
    s.check("an empty time");
    const auto refuse = [&](std::optional<wb::TimeOfDay> from, std::optional<wb::TimeOfDay> to) {
        clock.setRange(from, to).setTime(std::nullopt);
        s.type("7");
        s.key(Key::Enter);
        REQUIRE_FALSE(clock.invalidReason().empty());
        s.check("a time that is refused");
    };
    refuse(wb::TimeOfDay{9, 0, 0}, std::nullopt);
    refuse(std::nullopt, wb::TimeOfDay{6, 0, 0});
    refuse(wb::TimeOfDay{22, 0, 0}, wb::TimeOfDay{6, 0, 0});
}

MARKED_CASE(toasts, "toasts") {
    for (const wb::ToastKind kind :
         {wb::ToastKind::Info, wb::ToastKind::Success, wb::ToastKind::Warning, wb::ToastKind::Error})
        wb::notify(s.win, app("Saved"), {.kind = kind, .seconds = 1000, .actionText = app("Undo"), .action = [] {}});
    s.frame();
    s.check("each kind");
}

MARKED_CASE(dragging, "a drag of rows") {
    auto& list = s.col.add<wb::ListView>();
    list.layout().preferred = wb::Size{300, 200};
    list.setAccessibleName(app("List"));
    list.setModel(std::make_shared<wb::StringListModel>(Texts{app("one"), app("two"), app("three")}));
    list.setSelectionMode(wb::SelectionMode::Multi);
    list.setDragEnabled(true);
    s.frame();
    wb::ItemSelection every;
    every.add(0, 2);
    list.setSelection(every);
    s.frame();
    const wb::Vec2 at{list.bounds().x + 20, list.bounds().y + 10};
    s.pointer(wb::PointerAction::Down, at);
    s.pointer(wb::PointerAction::Move, {at.x + 20, at.y + 20});
    s.pointer(wb::PointerAction::Move, {at.x + 400, at.y + 20});
    s.check("three rows");
    CHECK(std::ranges::any_of(s.shaped, [](const std::string& t) { return t.ends_with("(+2)"); }));
    s.pointer(wb::PointerAction::Up, {at.x + 400, at.y + 20});
}

namespace {

// Widget classes that no scenario shows under their own name: what is seen instead, and why.
struct NotSeen {
    std::string_view type, seenAs, reason;
};
constexpr NotSeen kNotSeen[] = {
    {"FileDialog", "Dialog", "its typeName is Dialog's, for the theme"},
    {"BoxLayout", "Row", "the base of Row, Column and Panel"},
    {"ItemView", "ListView", "the base of the views"},
    {"Toggle", "Checkbox", "the base of Checkbox, Radio and Switch"},
    {"ViewItem", "ListRow", "its typeName says which view it is a row of"},
    {"WorldScreenRoot", "WorldScreen", "its typeName is the screen's"},
};

// Texts that no scenario shows or speaks, by the start of their keys.
struct NotShown {
    std::string_view prefix, reason;
};
constexpr NotShown kNotShown[] = {
    {"access.action.", "read by the bridges of Android, iOS and macOS: tests/native/test_access_map.cpp"},
    {"access.action_of", "read by the iOS bridge: tests/native/test_access_map.cpp"},
    {"access.invalid", "read by the iOS bridge: tests/native/test_access_map.cpp"},
    {"access.description_invalid", "read by the iOS bridge: tests/native/test_access_map.cpp"},
    {"access.name_and_description", "read by the Android bridge: tests/native/test_access_map.cpp"},
    {"access.max_length", "read by the bridges of Linux, macOS, iOS and Windows: tests/native/test_access_map.cpp"},
    {"access.type.", "read by the Windows bridge: tests/native/test_access_map_desktop.cpp"},
    {"access.role.", "read by the Linux bridge: tests/native/test_access_map_desktop.cpp and test_access_atspi.cpp"},
    {"access.linux_action.", "read by the Linux bridge: tests/native/test_access_map_desktop.cpp"},
    {"code.", "widgetbox::code: tests/code/test_marked_language_code.cpp"},
    {"code_menu.", "widgetbox::code: tests/code/test_marked_language_code.cpp"},
};

}  // namespace

TEST_CASE("marked language: every string is used and every widget is seen") {
    const wb::test::marked::Seen seen = wb::test::marked::playAll();
    std::set<std::string_view> met;
    for (const StringId id : wb::Strings::all()) {
        const std::string_view key = wb::Strings::key(id);
        CAPTURE(key);
        const NotShown* listed = nullptr;
        for (const NotShown& n : kNotShown)
            if (key.starts_with(n.prefix)) listed = &n;
        if (listed) met.insert(listed->prefix);
        if (listed) CHECK_MESSAGE(!seen.ids.contains(id), "it is shown: take it out of kNotShown");
        else CHECK_MESSAGE(seen.ids.contains(id), "no scenario shows or speaks this text");
    }
    for (const NotShown& n : kNotShown) {
        CAPTURE(n.prefix);
        CHECK_MESSAGE(met.contains(n.prefix), "no text has this key: take it out of kNotShown");
    }

    std::set<std::string> classes = wb::test::marked::widgetClasses(WB_INCLUDE_DIR);
    CHECK(classes.size() > 50);  // the headers were read
    for (const NotSeen& n : kNotSeen) {
        CAPTURE(n.type);
        CHECK_MESSAGE(classes.erase(std::string(n.type)) == 1, "no such widget: take it out of kNotSeen");
        CHECK_FALSE(seen.types.contains(std::string(n.type)));
        CHECK(seen.types.contains(std::string(n.seenAs)));
    }
    for (const std::string& type : classes) {
        CAPTURE(type);
        CHECK_MESSAGE(seen.types.contains(type), "a widget without a scenario in this file");
    }
}

TEST_CASE("marked language: what counts as a mark") {
    using wb::test::marked::read;
    const std::string cut = wb::test::marked::strings().get(StringId::EditCut);
    CHECK(read(cut).bare.empty());
    CHECK(read(cut).ids == std::set{StringId::EditCut});
    CHECK(cut.size() > std::string("Cut").size() + 9);  // longer than its marks make it
    CHECK(read(app("Cut") + " 1,234.5 (\u2014)").bare.empty());
    CHECK(read("Cut").bare == Texts{"Cut"});
    CHECK(read(cut + ": Copy").bare == Texts{"Copy"});
    CHECK(read("S" + cut).bare == Texts{"S"});
    // What fills a placeholder brings marks of its own.
    const wb::Strings marked = wb::test::marked::strings();
    const auto tip = [&](std::string_view shortcut) {
        return read(marked.format(StringId::ToolbarTip, {{"name", app("Delete")}, {"shortcut", shortcut}}));
    };
    CHECK(tip("Ctrl+Del").bare == Texts{"Ctrl", "Del"});
    CHECK(tip(marked.get(StringId::KeyCtrl) + "+" + marked.get(StringId::KeyDelete)).bare.empty());
    CHECK(tip("").ids == std::set{StringId::ToolbarTip});
    CHECK(read("12 KB").bare == Texts{"KB"});
    // A shortcut's key, and nothing longer.
    CHECK(read(cut + "+X").bare.empty());
    CHECK(read(cut + "+F12").bare.empty());
    CHECK(read(cut + "+Del").bare == Texts{"Del"});
    CHECK(read(cut + " X").bare == Texts{"X"});
    CHECK(read("#FF8000").bare.empty());
    CHECK(read("FF8000").bare == Texts{"FF8000"});
    CHECK(read("#ADD").bare == Texts{"ADD"});
}
