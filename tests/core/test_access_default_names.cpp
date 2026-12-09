#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/widgets.hpp"

// Layer 4e Task 11: the names built-in widgets give the focusable or actionable nodes an app
// cannot name itself (internal parts) or usually leaves unnamed. The example tree walk
// (WIDGETBOX_APP_A11Y_CHECK) found each of them nameless.

namespace {

wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();

    Fixture() { ctx.setPlatform(&platform); }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        frame();
    }
};

// The first descendant of w (w included) that is a T and satisfies `pred`, or null.
template <class T, class Pred>
T* findIf(wb::Widget& w, Pred pred) {
    if (auto* t = dynamic_cast<T*>(&w); t && pred(*t)) return t;
    for (const auto& c : w.children())
        if (T* found = findIf<T>(*c, pred)) return found;
    return nullptr;
}

// The name of the first descendant of w that is a T and describes itself with role `role`.
template <class T>
std::string nameOf(wb::Widget& w, wb::AccessRole role, std::size_t skip = 0) {
    std::size_t seen = 0;
    T* found = findIf<T>(w, [&](const T& t) { return describe(t).role == role && seen++ == skip; });
    REQUIRE(found != nullptr);
    return describe(*found).name;
}

}  // namespace

TEST_CASE("an unnamed TabBar is named Tabs") {
    Fixture f;
    auto& tabs = f.col.add<wb::TabBar>();
    tabs.addTab({.text = "One"});
    CHECK(describe(tabs).name == "Tabs");
    tabs.setAccessibleName("Pages");
    CHECK(describe(tabs).name == "Pages");
}

TEST_CASE("an unnamed popup takes its anchor's name") {
    Fixture f;
    auto& anchor = f.col.add<wb::Button>("Anchor");
    auto& pop = f.win.overlay().add<wb::Popup>();
    pop.open(anchor);
    f.frame();
    CHECK(describe(pop).name == "Anchor");
    pop.setLabel("Palette");
    CHECK(describe(pop).name == "Palette");

    // A Dropdown's list is named as the Dropdown.
    auto& choice = f.col.add<wb::Dropdown>(std::vector<std::string>{"A", "B"});
    choice.setAccessibleName("Quality");
    f.frame();
    choice.open();
    f.frame();
    wb::Popup* list = findIf<wb::Popup>(f.win.overlay(), [&](const wb::Popup& p) { return p.anchor() == &choice; });
    REQUIRE(list != nullptr);
    CHECK(describe(*list).name == "Quality");
}

TEST_CASE("a menu is named by what opened it") {
    Fixture f;
    auto& m = f.win.overlay().add<wb::Menu>();
    m.addAction("Open", [] {});
    wb::Menu& sub = m.addSubmenu("More");
    sub.addAction("Deep", [] {});
    CHECK(describe(m).name == "Menu");  // nothing opened it
    CHECK(describe(sub).name == "More");
    auto& anchor = f.col.add<wb::Button>("Anchor");
    f.frame();
    m.showBelow(anchor, true);
    f.frame();
    CHECK(describe(m).name == "Anchor");
}

TEST_CASE("a ScreenStack is named by its top screen") {
    Fixture f;
    auto& stack = f.col.add<wb::ScreenStack>();
    stack.push<wb::Column>();
    CHECK(describe(stack).name == "Screens");
    stack.push<wb::Button>("Options");
    CHECK(describe(stack).name == "Options");
    stack.setAccessibleName("Menus");
    CHECK(describe(stack).name == "Menus");
}

TEST_CASE("a PropertyGrid names itself and its editors after their rows") {
    Fixture f;
    struct Thing {
        std::string name;
        wb::PropertyVector pos{};
    };
    std::vector<Thing> things{{"", {}}};
    things[0].pos.size = 3;
    auto& grid = f.col.add<wb::PropertyGrid>();
    grid.layout().preferred = wb::Size{500, 300};
    wb::PropertySet s;
    s.objects = 1;
    wb::PropertyDesc name;
    name.id = "name";
    name.type = wb::PropertyType::String;
    name.get = [&](std::size_t o) -> wb::PropertyValue { return things.at(o).name; };
    name.set = [&](std::size_t o, const wb::PropertyValue& v) { things.at(o).name = std::get<std::string>(v); };
    s.properties.push_back(name);
    wb::PropertyDesc pos;
    pos.id = "position";
    pos.type = wb::PropertyType::Vector;
    pos.get = [&](std::size_t o) -> wb::PropertyValue { return things.at(o).pos; };
    pos.set = [&](std::size_t o, const wb::PropertyValue& v) { things.at(o).pos = std::get<wb::PropertyVector>(v); };
    s.properties.push_back(pos);
    grid.setProperties(std::move(s));
    f.frame();
    f.frame();

    CHECK(describe(grid).name == "Properties");
    CHECK(nameOf<wb::ScrollArea>(grid, wb::AccessRole::ScrollArea) == "Properties");
    wb::PropertyRow* nameRow = grid.rowFor({"name"});
    REQUIRE(nameRow != nullptr);
    REQUIRE(nameRow->editor() != nullptr);
    CHECK(describe(*nameRow->editor()).name == "Name");
    // The row's value is the editor's (empty) text, not the editor's name.
    CHECK(describe(*nameRow).value.empty());
    wb::PropertyRow* posRow = grid.rowFor({"position"});
    REQUIRE(posRow != nullptr);
    CHECK(nameOf<wb::Widget>(*posRow, wb::AccessRole::SpinButton, 0) == "Position X");
    CHECK(nameOf<wb::Widget>(*posRow, wb::AccessRole::SpinButton, 2) == "Position Z");
    grid.setAccessibleName("Inspector");
    CHECK(describe(grid).name == "Inspector");
}

TEST_CASE("a ColorPicker names its fields") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    f.frame();
    CHECK(nameOf<wb::Widget>(picker, wb::AccessRole::TextField) == "Hex");
    CHECK(nameOf<wb::Widget>(picker, wb::AccessRole::ComboBox) == "Color model");
    CHECK(nameOf<wb::Widget>(picker, wb::AccessRole::SpinButton, 0) == "Red");
    CHECK(nameOf<wb::Widget>(picker, wb::AccessRole::SpinButton, 3) == "Alpha");
    // HSV, from the keyboard on the mode Dropdown.
    wb::Dropdown* mode = findIf<wb::Dropdown>(picker, [](const wb::Dropdown&) { return true; });
    REQUIRE(mode != nullptr);
    mode->focus();
    f.frame();
    f.key(wb::Key::Enter);
    f.key(wb::Key::Down);
    f.key(wb::Key::Enter);
    REQUIRE(mode->selected() == 1u);
    f.frame();
    CHECK(nameOf<wb::Widget>(picker, wb::AccessRole::SpinButton, 0) == "Hue");
    CHECK(nameOf<wb::Widget>(picker, wb::AccessRole::SpinButton, 2) == "Value");
}

TEST_CASE("a ColorButton's popup is named") {
    Fixture f;
    auto& button = f.col.add<wb::ColorButton>(wb::ColorF{1, 0, 0, 1});
    f.frame();
    button.open();
    f.frame();
    wb::Popup* pop = findIf<wb::Popup>(f.win.overlay(), [](const wb::Popup& p) { return p.isOpen(); });
    REQUIRE(pop != nullptr);
    CHECK(describe(*pop).name == "Color picker");  // the button has no name
    button.setAccessibleName("Tint");
    CHECK(describe(*pop).name == "Tint");
}

TEST_CASE("a FileDialog names its fields and lists") {
    Fixture f;
    auto fs = std::make_shared<wb::MemoryFileSystem>();
    wb::FileDialogOptions o;
    o.filters = {{"Text", {"txt"}}};
    wb::FileDialog* d = wb::openFileDialog(f.win, fs, std::move(o), [](const wb::FileDialogResult&) {});
    REQUIRE(d != nullptr);
    f.frame();
    CHECK(nameOf<wb::Widget>(*d, wb::AccessRole::TextField) == "Location");
    CHECK(nameOf<wb::Widget>(*d, wb::AccessRole::List) == "Places");
    CHECK(nameOf<wb::TableBody>(*d, wb::AccessRole::Table) == "Files");
    CHECK(nameOf<wb::Widget>(*d, wb::AccessRole::ComboBox, 0) == "Name");
    CHECK(nameOf<wb::Widget>(*d, wb::AccessRole::ComboBox, 1) == "File type");
}
