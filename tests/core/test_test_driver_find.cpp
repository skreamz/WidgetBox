// TestDriver::find, findByTag and exists: what a screen reader would call a thing, and what a click on it then does.
#include "widgetbox/test_driver.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

namespace {

using wb::AccessRole;
using wb::ItemKey;
using wb::Rect;
using wb::TestDriver;
using wb::TestDriverError;
using wb::TestTarget;
using wb::Vec2;

void place(wb::Widget& w, Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// A 600 x 400 window filled by a Canvas, and its driver.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    TestDriver ui;
    wb::test::RecordingAccessBridge bridge;

    Fixture() : win(ctx.createWindow({.size = {600, 400}})), canvas(win.root().add<wb::Canvas>()), ui(win) {
        ctx.setAppleModifiers(false);
        ctx.update(0);
    }
    ~Fixture() { ctx.setAccessibilityBridge(nullptr); }

    template <class T, class... Args>
    T& add(Rect r, Args&&... args) {
        T& w = canvas.add<T>(std::forward<Args>(args)...);
        place(w, r);
        return w;
    }
    wb::ListView& list(Rect r, const std::shared_ptr<wb::StringListModel>& model) {
        auto& v = add<wb::ListView>(r);
        v.setAccessibleName("Songs");
        v.setModel(model);
        ctx.update(0);
        return v;
    }
};

// "Song 0", "Song 1", ...
std::shared_ptr<wb::StringListModel> songs(int count) {
    std::vector<std::string> rows;
    for (int i = 0; i < count; ++i) rows.push_back("Song " + std::to_string(i));
    return std::make_shared<wb::StringListModel>(std::move(rows));
}

// A name and a town in each row.
struct People : wb::ListModel {
    std::vector<std::pair<std::string, std::string>> rows{{"Ada", "London"}, {"Emmy", "Erlangen"}, {"Sofia", "Moscow"}};
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        return column == 0 ? rows[row].first : rows[row].second;
    }
};

// What the call threw, or "" when it threw nothing.
std::string errorOf(const std::function<void()>& call) {
    try {
        call();
    } catch (const TestDriverError& e) {
        return e.what();
    }
    return {};
}

bool has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

// Two parts "Left" and "Right" side by side, numbered only: no target to follow them by.
struct Halves : wb::Widget {
    std::uint64_t change = 0;
    int parts = 2;
    bool rightTaken = false;  // something else of the widget lies on "Right"
    std::vector<int> presses{0, 0};
    bool rightOff = false;
    int accessibilityPartCount() const override { return parts; }
    void describeAccessibilityPart(int i, wb::AccessInfo& out) const override {
        out.role = AccessRole::Button;
        out.name = i == 0 ? "Left" : "Right";
        out.states.disabled = i == 1 && rightOff;
    }
    Rect accessibilityPartRect(int i) const override {
        const Rect b = bounds();
        return {b.x + (i == 0 ? 0 : b.w / 2), b.y, b.w / 2, b.h};
    }
    bool accessibilityPartTakesPress(int i, Vec2, wb::PointerType) const override { return i == 0 || !rightTaken; }
    std::uint64_t accessibilityPartsChange() const override { return change; }
    bool handleEvent(const wb::Event& e) override {
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        if (!p || p->action != wb::PointerAction::Down) return false;
        ++presses[p->pos.x < bounds().center().x ? 0 : 1];
        return true;
    }
};

// Puts a row on top of a model when it is described, up to `times` times.
struct Inserter : wb::Button {
    using Button::Button;
    std::shared_ptr<wb::StringListModel> model;
    mutable int times = 1;
    void describeAccessibility(wb::AccessInfo& out) const override {
        Button::describeAccessibility(out);
        if (times <= 0) return;
        --times;
        model->insert(0, "New");
    }
};

// Removes another widget when it is described.
struct Remover : wb::Button {
    using Button::Button;
    wb::Widget* other = nullptr;
    void describeAccessibility(wb::AccessInfo& out) const override {
        Button::describeAccessibility(out);
        if (other) other->remove();
    }
};

}  // namespace

TEST_CASE("test driver finds by name") {
    for (const bool reader : {false, true}) {
        CAPTURE(reader);
        Fixture f;
        if (reader) {
            f.ctx.setAccessibilityBridge(&f.bridge);
            f.ctx.setScreenReaderActive(true);
        }
        const wb::AccessTree* const tree = f.ctx.accessibilityTree();
        REQUIRE((tree != nullptr) == reader);

        int clicks = 0;
        auto& save = f.add<wb::Button>({10, 10, 80, 30}, "Save");
        save.onClick([&] { ++clicks; });
        auto& volume = f.add<wb::Slider>({200, 10, 200, 30}, 0.f, 10.f, 0.f);
        volume.setLabeledBy(&f.add<wb::Label>({110, 10, 80, 30}, "Volume"));
        auto& tabs = f.add<wb::TabBar>({10, 50, 300, 30});
        tabs.addTab({.text = "Audio"});
        tabs.addTab({.text = "Video"});
        auto& list = f.list({10, 90, 150, 200}, songs(100));
        auto& table = f.add<wb::TableView>({200, 90, 300, 200});
        table.addColumn({.title = "Name"}).addColumn({.title = "Town"});
        table.setModel(std::make_shared<People>());
        auto& menu = f.win.overlay().add<wb::Menu>();
        int renamed = 0;
        menu.addAction("Rename", [&] { ++renamed; });
        save.setContextMenu(&menu);

        SUBCASE("without an update since the change") {
            // With a reader active, its tree does not have the new button yet.
            auto& late = f.add<wb::Button>({500, 10, 80, 30}, "Late");
            CHECK(f.ui.find("Late").widget() == &late);
        }
        f.ctx.update(0);
        SUBCASE("a button by its text") {
            const TestTarget t = f.ui.find("Save");
            CHECK(t.widget() == &save);
            f.ui.click(t);
            CHECK(clicks == 1);
        }
        SUBCASE("a slider by its label") {
            f.ui.click(f.ui.find("Volume"));
            CHECK(volume.value() == doctest::Approx(5).epsilon(0.05));
        }
        SUBCASE("an item in an open menu") {
            CHECK_FALSE(f.ui.exists("Rename"));
            f.ui.rightClick(f.ui.find("Save"));
            f.ui.click(f.ui.find("Rename"));
            CHECK(renamed == 1);
            CHECK_FALSE(f.ui.exists("Rename"));
        }
        SUBCASE("a tab") {
            const TestTarget t = f.ui.find("Video");
            CHECK(t.widget() == &tabs);
            f.ui.click(t);
            CHECK(tabs.current() == std::optional<std::size_t>(1));
        }
        SUBCASE("a list row") {
            f.ui.click(f.ui.find("Song 3"));
            CHECK(list.current() == std::optional<ItemKey>(3));
            f.ui.doubleClick(f.ui.find("Song 1"));
            CHECK(list.current() == std::optional<ItemKey>(1));
        }
        SUBCASE("a table cell, its row and a column header") {
            f.ui.click(f.ui.find("Moscow"));
            CHECK(table.body().current() == std::optional<ItemKey>(2));
            f.ui.click(f.ui.find("Ada"));
            CHECK(table.body().current() == std::optional<ItemKey>(0));
            f.ui.click(f.ui.find("Emmy", AccessRole::Row));
            CHECK(table.body().current() == std::optional<ItemKey>(1));
            f.ui.click(f.ui.find("Town"));
            CHECK(table.sortColumn() == std::optional<std::size_t>(1));
        }
        CHECK(f.ctx.accessibilityTree() == tree);
        f.ctx.update(0);
        const int calls = f.bridge.calls;
        f.ctx.render();
        REQUIRE_FALSE(f.ctx.needsRedraw());
        CHECK(f.ui.exists("Song 4", AccessRole::ListItem));
        static_cast<void>(f.ui.find("Song 4"));
        CHECK_FALSE(f.ctx.needsRedraw());
        CHECK(f.ctx.accessibilityTree() == tree);
        f.ctx.update(0);
        CHECK(f.bridge.calls == calls);
    }
}

TEST_CASE("test driver prefers the control") {
    Fixture f;
    SUBCASE("a slider and its label") {
        auto& label = f.add<wb::Label>({10, 10, 80, 30}, "Volume");
        auto& slider = f.add<wb::Slider>({100, 10, 100, 30});
        slider.setLabeledBy(&label);
        f.ctx.update(0);
        CHECK(f.ui.find("Volume").widget() == &slider);
        CHECK(f.ui.find("Volume", AccessRole::Slider).widget() == &slider);
        CHECK(f.ui.find("Volume", AccessRole::Text).widget() == &label);
        CHECK(f.ui.exists("Volume"));
    }
    SUBCASE("a button and the label inside it") {
        auto& button = f.add<wb::Button>({10, 10, 80, 30}, "Send");
        button.add<wb::Label>("Send");
        f.ctx.update(0);
        CHECK(f.ui.find("Send").widget() == &button);
    }
    SUBCASE("a label alone") {
        auto& label = f.add<wb::Label>({10, 10, 80, 30}, "Ready");
        f.ctx.update(0);
        CHECK(f.ui.find("Ready").widget() == &label);
    }
    SUBCASE("a table's first cell and its row") {
        auto& table = f.add<wb::TableView>({10, 10, 300, 200});
        table.addColumn({.title = "Name"}).addColumn({.title = "Town"});
        table.setModel(std::make_shared<People>());
        // Over the middle of the rows, clear of the first column.
        f.add<wb::Panel>({140, 0, 200, 220}).setAccessibleName("Curtain");
        f.ctx.update(0);
        CHECK(errorOf([&] { f.ui.click(f.ui.find("Emmy", AccessRole::Row)); }) == "Emmy is covered by Curtain");
        f.ui.click(f.ui.find("Emmy"));
        CHECK(table.body().current() == std::optional<ItemKey>(1));
    }
    SUBCASE("a tab and the page it shows") {
        auto& view = f.add<wb::TabView>({10, 10, 300, 200});
        view.addPage<wb::Canvas>({.text = "Audio"});
        view.addPage<wb::Canvas>({.text = "Video"});
        f.ctx.update(0);
        f.ui.click(f.ui.find("Video"));
        REQUIRE(view.current() == std::optional<std::size_t>(1));
        CHECK(f.ui.find("Video", AccessRole::TabPanel).widget() == &view);
        CHECK(f.ui.find("Video").widget() == &view.bar());
        CHECK(f.ui.find("Audio").widget() == &view.bar());
    }
    SUBCASE("an open menu and its title") {
        auto& bar = f.add<wb::MenuBar>({0, 0, 600, 30});
        auto& menu = bar.addMenu("File");
        menu.addAction("Open", [] {});
        f.ctx.update(0);
        const TestTarget title = f.ui.find("File");
        f.ui.click(title);
        REQUIRE(menu.isOpen());
        CHECK(f.ui.find("File", AccessRole::Menu).widget() == &menu);
        CHECK(f.ui.find("File").widget() == title.widget());
        CHECK(title.widget() != &menu);
    }
    SUBCASE("a dialog and its button") {
        auto& d = f.win.overlay().add<wb::Dialog>("Delete");
        d.open();
        f.ctx.update(0);
        CHECK(f.ui.find("Delete").widget() == &d);  // alone
        auto& button = d.addButton("Delete", wb::Dialog::Accepted);
        f.ctx.update(0);
        CHECK(f.ui.find("Delete").widget() == &button);
        CHECK(f.ui.find("Delete", AccessRole::Dialog).widget() == &d);
        // Two controls stay an error, with the dialog in the list.
        d.addButton("Delete", wb::Dialog::Rejected);
        f.ctx.update(0);
        CHECK(errorOf([&] { static_cast<void>(f.ui.find("Delete")); }).starts_with("3 things are called \"Delete\": "));
    }
    SUBCASE("a dialog and the heading its title is") {
        auto& d = f.win.overlay().add<wb::Dialog>("Delete");
        d.open();
        f.ctx.update(0);
        CHECK(f.ui.exists("Delete", AccessRole::Heading));
        CHECK(f.ui.find("Delete", AccessRole::Heading).widget() == &d);  // a part of it
        // The title of a dialog with another name is what has that name.
        d.setAccessibleName("Delete the song");
        f.ctx.update(0);
        CHECK(f.ui.find("Delete the song").widget() == &d);
        CHECK(f.ui.find("Delete").widget() == &d);
        CHECK(errorOf([&] { static_cast<void>(f.ui.find("Delete", AccessRole::Dialog)); }).find("Heading \"Delete\"") !=
              std::string::npos);
    }
    SUBCASE("a heading and the control it names") {
        auto& heading = f.add<wb::Label>({10, 10, 80, 30}, "Volume");
        heading.setAccessibleHeading(2);
        f.ctx.update(0);
        CHECK(f.ui.find("Volume").widget() == &heading);
        auto& slider = f.add<wb::Slider>({100, 10, 100, 30});
        slider.setLabeledBy(&heading);
        f.ctx.update(0);
        CHECK(f.ui.find("Volume").widget() == &slider);
        CHECK(f.ui.find("Volume", AccessRole::Heading).widget() == &heading);
        CHECK_FALSE(f.ui.exists("Volume", AccessRole::Text));
    }
    SUBCASE("a link and a label") {
        f.add<wb::Label>({10, 10, 80, 30}, "Help");
        auto& link = f.add<wb::Button>({100, 10, 80, 30}, "Help");
        link.setAccessibleRole(AccessRole::Link);
        f.ctx.update(0);
        CHECK(f.ui.find("Help").widget() == &link);
        CHECK(f.ui.find("Help", AccessRole::Link).widget() == &link);
    }
    SUBCASE("a window, a scroll area and a button") {
        f.win.setTitle("Tools");
        f.ctx.update(0);
        CHECK(f.ui.find("Tools").widget() == &f.win.root());
        auto& area = f.add<wb::ScrollArea>({10, 10, 100, 100});
        area.setAccessibleName("Tools");
        f.ctx.update(0);
        CHECK(errorOf([&] { static_cast<void>(f.ui.find("Tools")); }).starts_with("2 things are called \"Tools\": "));
        auto& button = f.add<wb::Button>({10, 120, 80, 30}, "Tools");
        f.ctx.update(0);
        CHECK(f.ui.find("Tools").widget() == &button);
        CHECK(f.ui.find("Tools", AccessRole::ScrollArea).widget() == &area);
        CHECK(f.ui.find("Tools", AccessRole::Window).widget() == &f.win.root());
    }
    SUBCASE("a control among two labels, and labels alone") {
        f.add<wb::Label>({10, 10, 80, 30}, "Name");
        f.add<wb::Label>({10, 50, 80, 30}, "Name");
        f.ctx.update(0);
        CHECK(errorOf([&] { static_cast<void>(f.ui.find("Name")); }).starts_with("2 things are called \"Name\": "));
        auto& button = f.add<wb::Button>({10, 90, 80, 30}, "Name");
        f.ctx.update(0);
        CHECK(f.ui.find("Name").widget() == &button);
    }
}

TEST_CASE("test driver find failures") {
    Fixture f;
    const auto find = [&](std::string_view name) {
        return errorOf([&] { static_cast<void>(f.ui.find(name)); });
    };
    const auto findRole = [&](std::string_view name, AccessRole role) {
        return errorOf([&] { static_cast<void>(f.ui.find(name, role)); });
    };
    SUBCASE("no match lists the names there are") {
        CHECK(find("Save") == "nothing is called \"Save\", and nothing here has a name");
        CHECK(findRole("Save", AccessRole::Button) == find("Save"));
        f.add<wb::Button>({10, 10, 80, 30}, "Load");
        f.add<wb::Label>({10, 50, 80, 30}, "Ready");
        f.add<wb::Label>({10, 90, 80, 30}, "Ready");
        f.add<wb::Button>({10, 130, 80, 30}, "");
        f.ctx.update(0);
        CHECK(find("Save") == "nothing is called \"Save\"; what is here: Button \"Load\", Text \"Ready\"");
        CHECK(find("load").starts_with("nothing is called \"load\""));  // names match exactly
        CHECK(find("Loa").starts_with("nothing is called \"Loa\""));
    }
    SUBCASE("the list of names stays short") {
        for (int i = 0; i < 100; ++i) f.canvas.add<wb::Button>("Item " + std::to_string(i));
        f.ctx.update(0);
        const std::string error = find("Save");
        CHECK(has(error, "Button \"Item 0\", Button \"Item 1\""));
        CHECK_FALSE(has(error, "\"Item 99\""));
        CHECK(error.ends_with("Button \"Item 29\" and 70 more"));
        for (int i = 0; i < 100; ++i) f.canvas.add<wb::Button>("Save");
        f.ctx.update(0);
        CHECK(find("Save").starts_with("100 things are called \"Save\": Button \"Save\" "));
        CHECK(has(find("Save"), " and 70 more"));
    }
    SUBCASE("a long name is shortened between characters") {
        std::string text(39, 'a');
        for (int i = 0; i < 50; ++i) text += "\xC3\xA9";  // e with an acute accent
        f.add<wb::Label>({10, 10, 80, 30}, text);
        f.add<wb::Label>({10, 50, 80, 30}, "two\nlines");
        f.ctx.update(0);
        CHECK(find("Save") == "nothing is called \"Save\"; what is here: Text \"" + std::string(39, 'a') +
                                  "...\", Text \"two lines\"");
        CHECK(f.ui.exists(text));
        CHECK(f.ui.exists("two\nlines"));
    }
    SUBCASE("several are listed with their roles and places") {
        f.add<wb::Button>({10, 20, 80, 30}, "Delete");
        f.add<wb::Checkbox>({10, 60, 80, 30}, "Delete");
        f.add<wb::Button>({10, 900, 80, 30}, "Delete");
        f.ctx.update(0);
        CHECK(find("Delete") == "3 things are called \"Delete\": Button \"Delete\" at (10, 20) 80 x 30, "
                                "Checkbox \"Delete\" at (10, 60) 80 x 30, Button \"Delete\" out of view");
        CHECK(findRole("Delete", AccessRole::Button) ==
              "2 things with the role Button are called \"Delete\": Button \"Delete\" at (10, 20) 80 x 30, "
              "Button \"Delete\" out of view");
        CHECK(findRole("Delete", AccessRole::Checkbox).empty());
        CHECK(f.ui.exists("Delete"));
    }
    SUBCASE("the name with another role") {
        f.add<wb::Button>({10, 20, 80, 30}, "Delete");
        f.add<wb::Button>({10, 60, 80, 30}, "Load");
        f.ctx.update(0);
        CHECK(findRole("Delete", AccessRole::Slider) ==
              "nothing with the role Slider is called \"Delete\"; what has that name: Button \"Delete\" at (10, 20) 80 x 30");
        CHECK_FALSE(f.ui.exists("Delete", AccessRole::Slider));
        CHECK(f.ui.exists("Delete", AccessRole::Button));
    }
    SUBCASE("an empty name") {
        f.add<wb::Button>({10, 20, 80, 30}, "");
        f.ctx.update(0);
        CHECK(find("") == "find needs a name, not an empty text");
        CHECK(findRole("", AccessRole::Button) == "find needs a name, not an empty text");
        CHECK_FALSE(f.ui.exists(""));
        CHECK_FALSE(f.ui.exists("", AccessRole::Button));
    }
    SUBCASE("a window that is gone") {
        f.ctx.destroyWindow(f.win);
        CHECK(find("Save") == "the driven window is gone");
        CHECK(errorOf([&] { static_cast<void>(f.ui.exists("Save")); }) == "the driven window is gone");
        CHECK(errorOf([&] { static_cast<void>(f.ui.findByTag("save")); }) == "the driven window is gone");
    }
}

TEST_CASE("test driver finds what a reader can") {
    Fixture f;
    auto& panel = f.add<wb::Canvas>({0, 0, 300, 200});
    auto& save = panel.add<wb::Button>("Save");
    place(save, {10, 10, 80, 30});
    f.ctx.update(0);
    REQUIRE(f.ui.exists("Save"));
    SUBCASE("hidden") {
        save.setVisible(false);
        CHECK_FALSE(f.ui.exists("Save"));
        save.setVisible(true);
        panel.setVisible(false);
        CHECK_FALSE(f.ui.exists("Save"));
        CHECK(errorOf([&] { static_cast<void>(f.ui.find("Save")); }) ==
              "nothing is called \"Save\", and nothing here has a name");
    }
    SUBCASE("hidden from accessibility") {
        panel.setAccessibilityHidden(true);
        CHECK_FALSE(f.ui.exists("Save"));
        panel.setAccessibilityHidden(false);
        CHECK(f.ui.exists("Save"));
    }
    SUBCASE("behind a modal") {
        auto& d = f.win.overlay().add<wb::Dialog>("Quit");
        d.addButton("Leave", wb::Dialog::Accepted);
        d.open();
        f.ui.wait(1);
        CHECK_FALSE(f.ui.exists("Save"));
        CHECK_FALSE(has(errorOf([&] { static_cast<void>(f.ui.find("Save")); }), "Button \"Save\""));
        f.ui.click(f.ui.find("Leave"));
        f.ui.waitUntil([&] { return f.ui.exists("Save"); });
    }
    SUBCASE("removed") {
        const TestTarget t = f.ui.find("Save");
        save.remove();
        CHECK_FALSE(f.ui.exists("Save"));
        CHECK(errorOf([&] { f.ui.click(t); }) == "Save is gone: it was destroyed or removed");
    }
    SUBCASE("removed by a description") {
        auto& remover = f.add<Remover>({310, 10, 80, 30}, "Remover");
        auto& next = f.add<wb::Button>({310, 50, 80, 30}, "Next");
        const TestTarget t = next;
        remover.other = &next;
        CHECK_FALSE(f.ui.exists("Next"));
        CHECK(t.widget() == nullptr);
        remover.other = &save;  // described before it, so still there to be found
        CHECK(f.ui.find("Save").widget() == nullptr);
    }
    SUBCASE("in a WorldScreen, whose input does not come from this window") {
        wb::WorldScreen screen(f.ctx, {.size = {200, 100}, .title = "Terminal"});
        screen.content().add<wb::Button>("Airlock");
        f.ctx.update(0);
        REQUIRE(has(f.ui.tree(), "\"Airlock\""));
        CHECK_FALSE(f.ui.exists("Airlock"));
        CHECK_FALSE(has(errorOf([&] { static_cast<void>(f.ui.find("Airlock")); }), "Button \"Airlock\""));
    }
}

TEST_CASE("the driver's tree is of this moment, as find is") {
    Fixture f;
    auto& label = f.add<wb::Label>({10, 10, 100, 20}, "Before");
    f.ctx.update(0);
    f.ctx.setAccessibilityBridge(&f.bridge);
    f.ctx.setScreenReaderActive(true);
    f.ctx.update(0);
    REQUIRE(has(f.ui.tree(), "Text \"Before\""));
    label.setText("After");
    CHECK(f.ui.find("After").widget() == &label);
    CHECK(has(f.ui.tree(), "Text \"After\""));
    CHECK_FALSE(has(f.ui.tree(), "Before"));
    // The reader's own tree waits for the update.
    CHECK(has(f.ctx.dumpAccessibilityTree(f.win.id()), "Before"));
    f.bridge.clear();
    f.ctx.update(0);
    CHECK(f.bridge.count(wb::AccessEvent::Kind::NodeChanged, {label.serial(), 0}) == 1);
}

TEST_CASE("a found row follows its data") {
    Fixture f;
    const auto model = songs(100);
    SUBCASE("in a list") {
        auto& list = f.list({10, 10, 150, 200}, model);
        const TestTarget t = f.ui.find("Song 2");
        SUBCASE("rows inserted above") {
            model->insert(0, "New");
            model->insert(1, "Newer");
            f.ui.click(t);
            CHECK(list.current() == std::optional<ItemKey>(4));
            CHECK(model->at(4) == "Song 2");
        }
        SUBCASE("moved in its list") {
            model->move(2, 1, 4);
            f.ui.click(t);
            CHECK(list.current() == std::optional<ItemKey>(4));
        }
        SUBCASE("removed") {
            model->remove(2);
            CHECK(errorOf([&] { f.ui.click(t); }) == "Song 2 is gone: it was removed or is no longer shown");
            CHECK(t.widget() == nullptr);
            CHECK(errorOf([&] { f.ui.drag(Vec2{1, 1}, t); }) == "Song 2 is gone: it was removed or is no longer shown");
            CHECK_FALSE(list.current());
        }
        SUBCASE("removed by its own press") {
            list.onCurrentChanged([&](std::optional<ItemKey>) {
                if (model->rowCount() == 100) model->remove(2);
            });
            f.ui.click(t);
            CHECK(model->rowCount() == 99);
            CHECK(t.widget() == nullptr);
        }
        SUBCASE("scrolled out of view") {
            list.setScrollOffset({0, 1000});
            CHECK(errorOf([&] { f.ui.click(t); }) == "Song 2 is out of view: scroll Songs to it first");
            CHECK(t.widget() == &list);
            CHECK_FALSE(list.current());
            list.scrollToIndex(2);
            f.ui.click(t);
            CHECK(list.current() == std::optional<ItemKey>(2));
        }
        SUBCASE("scrolling to it smoothly") {
            list.setScrollOffset({0, 1000});
            f.ctx.update(0);
            list.setSmoothScrolling(true);
            list.scrollToIndex(2);
            f.ui.click(t);
            CHECK(list.current() == std::optional<ItemKey>(2));
            CHECK(f.ctx.time() > 0);
        }
        SUBCASE("its view removed") {
            list.remove();
            CHECK(errorOf([&] { f.ui.click(t); }) == "Song 2 is gone: it was destroyed or removed");
        }
        SUBCASE("covered, hidden and disabled") {
            auto& cover = f.add<wb::Panel>({0, 0, 300, 300});
            cover.setAccessibleName("Curtain");
            CHECK(errorOf([&] { f.ui.click(t); }) == "Song 2 is covered by Curtain");
            cover.setVisible(false);
            list.setEnabled(false);
            CHECK(errorOf([&] { f.ui.click(t); }) == "Song 2 is disabled, because Songs around it is disabled");
            f.ui.hover(t);
            list.setVisible(false);
            CHECK(errorOf([&] { f.ui.click(t); }) == "Song 2 is hidden, because Songs around it is hidden");
        }
    }
    SUBCASE("found while the view is behind its model") {
        // This handler hears of the new row before the view does: the rows are still as they show.
        std::optional<TestTarget> t;
        model->rowsInserted.connect([&](std::size_t, std::size_t) {
            t = f.ui.find("Song 2");
            CHECK_FALSE(f.ui.exists("New"));
        });
        auto& list = f.list({10, 10, 150, 200}, model);
        model->insert(0, "New");
        REQUIRE(t);
        f.ui.click(*t);
        CHECK(list.current() == std::optional<ItemKey>(3));
        CHECK(model->at(3) == "Song 2");
    }
    SUBCASE("found while a description changes the rows") {
        auto& list = f.list({10, 10, 150, 200}, model);
        auto& inserter = f.add<Inserter>({200, 10, 80, 30}, "Insert");
        inserter.model = model;
        inserter.times = 0;
        f.ctx.update(0);
        inserter.times = 1;
        f.ui.click(f.ui.find("Song 2"));
        REQUIRE(model->at(0) == "New");
        CHECK(list.current() == std::optional<ItemKey>(3));
        CHECK(model->at(3) == "Song 2");
        // One that never stops: no number is sure.
        inserter.times = 1000;
        CHECK(errorOf([&] { static_cast<void>(f.ui.find("Song 2")); }) ==
              "Song 2 cannot be found for certain: describing the window changes the parts of Songs each time");
        inserter.times = 0;
    }
    SUBCASE("in a list that a page around it scrolls") {
        auto& page = f.add<wb::ScrollArea>({0, 0, 300, 200});
        auto& column = page.add<wb::Column>();
        column.add<wb::Label>("Head").layout().preferred.h = 500;
        auto& list = column.add<wb::ListView>();
        list.layout().preferred.h = 4000;  // all its rows
        list.setModel(model);
        f.ctx.update(0);
        f.ui.click(f.ui.find("Song 60"));
        CHECK(list.current() == std::optional<ItemKey>(60));
        f.ui.click(f.ui.find("Song 5"));
        CHECK(list.current() == std::optional<ItemKey>(5));
    }
    SUBCASE("dragged to another") {
        auto& list = f.list({10, 10, 150, 200}, model);
        list.setDragEnabled(true);
        list.setDropEnabled(true);
        std::optional<std::size_t> at;
        list.onDropped([&](const wb::DragEvent&, const wb::DropPosition& p, wb::DropAction) { at = p.index; });
        f.ui.drag(f.ui.find("Song 1"), f.ui.find("Song 4"));
        CHECK(at.has_value());
    }
    SUBCASE("tabs") {
        auto& tabs = f.add<wb::TabBar>({10, 10, 400, 30});
        for (const char* name : {"One", "Two", "Three"}) tabs.addTab({.text = name});
        f.ctx.update(0);
        const TestTarget t = f.ui.find("Two");
        tabs.insertTab(0, {.text = "Zero"});
        f.ui.click(t);
        CHECK(tabs.current() == std::optional<std::size_t>(2));
        tabs.removeTab(2);
        CHECK(errorOf([&] { f.ui.click(t); }) == "Two is gone: it was removed or is no longer shown");
    }
    SUBCASE("a tab scrolled out of its bar") {
        auto& tabs = f.add<wb::TabBar>({10, 10, 200, 30});
        for (int i = 0; i < 12; ++i) tabs.addTab({.text = "Tab number " + std::to_string(i)});
        f.ctx.update(0);
        const auto tabName = [](std::size_t i) { return "Tab number " + std::to_string(i); };
        // Each tab is clicked, or refused: none of them opens the bar's menu of tabs.
        int clicked = 0;
        for (std::size_t i = 0; i < tabs.count(); ++i) {
            CAPTURE(i);
            const TestTarget t = f.ui.find(tabName(i));
            const std::string error = errorOf([&] { f.ui.click(t); });
            if (error.empty()) {
                ++clicked;
                CHECK(tabs.current() == std::optional<std::size_t>(i));
            } else {
                CHECK(error == tabName(i) + " is out of view: choose it from the overflow menu of Tabs, or call setCurrent");
            }
            tabs.setCurrent(0);
        }
        CHECK(clicked >= 2);
        CHECK(clicked < 12);
    }
    SUBCASE("a tab that can be closed is never closed") {
        const auto tabName = [](std::size_t i) { return "Tab " + std::to_string(i); };
        auto& tabs = f.add<wb::TabBar>({10, 10, 200, 30});
        for (std::size_t i = 0; i < 12; ++i) tabs.addTab({.text = tabName(i), .closable = true});
        int closed = 0, clicked = 0;
        tabs.onCloseRequested([&](std::size_t) { ++closed; });
        for (int width = 150; width <= 255; width += 7) {
            place(tabs, {10, 10, static_cast<float>(width), 30});
            for (std::size_t from : {std::size_t{5}, std::size_t{11}, std::size_t{0}}) {
                for (std::size_t i = 0; i < 12; ++i) {
                    CAPTURE(width);
                    CAPTURE(from);
                    CAPTURE(i);
                    tabs.setCurrent(from);
                    f.ctx.update(0);
                    const std::string error = errorOf([&] { f.ui.click(f.ui.find(tabName(i))); });
                    clicked += error.empty();
                    if (error.empty()) CHECK(tabs.current() == std::optional<std::size_t>(i));
                    else CHECK(has(error, ": choose it from the overflow menu of Tabs, or call setCurrent"));
                }
            }
        }
        CHECK(closed == 0);
        CHECK(clicked > 90);
    }
    SUBCASE("a splitter's handle") {
        auto& split = f.add<wb::Splitter>({0, 0, 400, 200});
        split.add<wb::Panel>();
        split.add<wb::Panel>();
        f.ctx.update(0);
        const float was = split.sizes()[0];
        f.ui.drag(f.ui.find("Splitter handle 1"), Vec2{300, 100});
        CHECK(split.sizes()[0] > was + 50);
    }
}

TEST_CASE("a found row is not its view's scroll bar") {
    Fixture f;
    struct Grid : wb::ListModel {
        std::size_t rowCount() const override { return 100; }
        std::string text(std::size_t row, std::size_t column) const override {
            return "r" + std::to_string(row) + "c" + std::to_string(column);
        }
    };
    auto& table = f.add<wb::TableView>({10, 10, 300, 203});
    for (int c = 0; c < 6; ++c) table.addColumn({.title = "Column " + std::to_string(c), .width = 100});
    table.setModel(std::make_shared<Grid>());
    f.ctx.update(0);
    auto& body = table.body();
    SUBCASE("a cell on the horizontal bar") {
        f.ui.click(f.ui.find("r6c0", AccessRole::Cell));
        CHECK(body.current() == std::optional<ItemKey>(6));
    }
    SUBCASE("at every offset") {
        int clicked = 0, refused = 0;
        for (int step = 0; step < 24; ++step) {
            const Vec2 at{static_cast<float>(step * 9), static_cast<float>(step * 5)};
            for (int row = 0; row < 14; ++row)
                for (int column = 0; column < 6; ++column) {
                    const std::string name = "r" + std::to_string(row) + "c" + std::to_string(column);
                    CAPTURE(step);
                    CAPTURE(name);
                    body.setScrollOffset(at);
                    body.setCurrent(50);
                    f.ctx.update(0);
                    const std::string error = f.ui.exists(name, AccessRole::Cell)
                                                  ? errorOf([&] { f.ui.click(f.ui.find(name, AccessRole::Cell)); })
                                                  : "not made";
                    CHECK(body.scrollOffset() == at);
                    CHECK(body.current() == std::optional<ItemKey>(error.empty() ? row : 50));
                    ++(error.empty() ? clicked : refused);
                }
        }
        CHECK(clicked > 500);
        CHECK(refused > 0);
    }
    SUBCASE("only the bar's lane shows of it") {
        const Rect row = body.itemRect(0);
        // The last row shows 6 units, all in the lane of the bar at the bottom.
        const float cut = body.bounds().y + body.bounds().h - 6;
        const auto index = static_cast<std::size_t>((cut - row.y) / row.h) + 1;
        body.setScrollOffset({0, row.y + static_cast<float>(index) * row.h - cut});
        f.ctx.update(0);
        REQUIRE(body.itemRect(index).intersect(body.bounds()).h == doctest::Approx(6));
        const Vec2 offset = body.scrollOffset();
        f.ui.click(f.ui.find("r" + std::to_string(index) + "c0", AccessRole::Cell));  // the gap beside the bar
        CHECK(body.scrollOffset() == offset);
        CHECK(body.current() == std::optional<ItemKey>(index));
    }
}

TEST_CASE("a found column header sorts by its column") {
    Fixture f;
    auto& table = f.add<wb::TableView>({10, 10, 300, 200});
    for (int c = 0; c < 8; ++c) table.addColumn({.title = "Column " + std::to_string(c), .width = 60});
    table.setModel(std::make_shared<People>());
    int resized = 0;
    table.columnResized.connect([&](std::size_t) { ++resized; });
    f.ctx.update(0);
    int clicked = 0, refused = 0;
    for (int step = 0; step < 120; ++step) {
        const Vec2 at{static_cast<float>(step) * 1.5f, 0};
        for (std::size_t c = 0; c < 8; ++c) {
            CAPTURE(at.x);
            CAPTURE(c);
            table.setSort(0, wb::SortOrder::Unsorted);
            table.body().setScrollOffset(at);
            f.ctx.update(0);
            const std::string error = errorOf([&] { f.ui.click(f.ui.find("Column " + std::to_string(c))); });
            if (error.empty()) CHECK(table.sortColumn() == std::optional<std::size_t>(c));
            else CHECK_FALSE(table.sortColumn());
            ++(error.empty() ? clicked : refused);
        }
    }
    CHECK(resized == 0);
    CHECK(clicked > 400);
    CHECK(refused > 0);
}

TEST_CASE("a found column header out of view names its table") {
    Fixture f;
    auto& table = f.add<wb::TableView>({10, 10, 300, 200});
    table.setAccessibleName("People");
    for (int c = 0; c < 8; ++c) table.addColumn({.title = "Column " + std::to_string(c), .width = 60});
    table.setModel(std::make_shared<People>());
    f.ctx.update(0);
    const TestTarget t = f.ui.find("Column 7");
    CHECK(errorOf([&] { f.ui.click(t); }) == "Column 7 is out of view: scroll People to it first");
    table.body().setScrollOffset({200, 0});
    f.ui.click(t);
    CHECK(table.sortColumn() == std::optional<std::size_t>(7));
}

TEST_CASE("a found tree item is not its arrow") {
    Fixture f;
    const auto store = std::make_shared<wb::TreeStore>();
    ItemKey parent = wb::kRootItem;
    std::vector<ItemKey> keys;
    for (int i = 0; i < 6; ++i) keys.push_back(parent = store->add(parent, "Level " + std::to_string(i)));
    auto& tree = f.add<wb::TreeView>({10, 10, 200, 200});
    tree.setModel(store);
    for (const ItemKey key : keys) tree.expand(key);
    f.ctx.update(0);
    // One width for each place of an arrow under the middle of the row.
    for (int width = 40; width < 200; width += 4) {
        CAPTURE(width);
        place(tree, {10, 10, static_cast<float>(width), 200});
        f.ctx.update(0);
        for (std::size_t i = 0; i < 6; ++i) {
            CAPTURE(i);
            f.ui.click(f.ui.find("Level " + std::to_string(i)));
            CHECK(tree.current() == std::optional<ItemKey>(keys[i]));
            if (i < 5) REQUIRE(tree.isExpanded(keys[i]));
        }
    }
}

TEST_CASE("a part takes a press by the pointer's type") {
    Fixture f;
    struct Rows : wb::ListView {
        using ItemView::accessibilityPartTakesPress;
    };
    struct Tabs : wb::TabBar {
        using TabBar::accessibilityPartTakesPress;
    };
    using wb::PointerType;
    auto& rows = f.add<Rows>({10, 10, 150, 200});
    rows.setModel(songs(100));
    auto& tabs = f.add<Tabs>({200, 10, 300, 30});
    tabs.addTab({.text = "One", .closable = true});
    f.ctx.update(0);
    const Rect row = rows.itemRect(2);
    const Vec2 bar{rows.bounds().x + rows.bounds().w - 4, row.center().y};
    CHECK(rows.accessibilityPartTakesPress(2, row.center(), PointerType::Mouse));
    CHECK_FALSE(rows.accessibilityPartTakesPress(2, bar, PointerType::Mouse));
    CHECK(rows.accessibilityPartTakesPress(2, bar, PointerType::Touch));  // for touch the bar only indicates
    CHECK(tabs.accessibilityPartTakesPress(0, tabs.tabRect(0).center(), PointerType::Mouse));
    const Rect tab = tabs.tabRect(0);
    const auto closes = [&](PointerType t) {
        for (float x = tab.x; x < tab.x + tab.w; ++x)
            if (!tabs.accessibilityPartTakesPress(0, {x, tab.center().y}, t)) return true;
        return false;
    };
    CHECK(closes(PointerType::Mouse));
    CHECK(closes(PointerType::Touch));
}

TEST_CASE("a found row with a control in it") {
    Fixture f;
    const auto model = songs(3);
    auto& list = f.add<wb::ListView>({10, 10, 300, 200});
    list.setAccessibleName("Songs");
    int deleted = 0;
    Rect box{120, 0, 60, 24};  // in the row, 300 wide
    const auto build = [&](bool button) {
        list.setDelegate({.create = [&, button](wb::ViewItem& item) -> wb::Widget& {
                              auto& row = item.add<wb::Canvas>();
                              if (button) {
                                  auto& b = row.add<wb::Button>("Delete");
                                  place(b, box);
                                  b.onClick([&] { ++deleted; });
                              } else {
                                  place(row.add<wb::Label>("Note"), box);
                              }
                              return row;
                          },
                          .bind = {}});
        list.setModel(model);
        f.ctx.update(0);
    };
    SUBCASE("a button in its middle") {
        build(true);
        const TestTarget t = f.ui.find("Song 1");
        const Vec2 middle = list.itemRect(1).center();
        REQUIRE(dynamic_cast<const wb::Button*>(f.win.widgetAt(middle)) != nullptr);
        f.ui.click(t);
        CHECK(deleted == 0);
        CHECK(list.current() == std::optional<ItemKey>(1));
        list.setCurrent(0);
        f.ui.doubleClick(t);
        f.ui.press(t);
        f.ui.release();
        CHECK(deleted == 0);
        CHECK(list.current() == std::optional<ItemKey>(1));
        f.ui.hover(t);  // no press: the middle will do
        CHECK(f.win.widgetAt(middle)->state().has(wb::WidgetState::Hovered));
    }
    SUBCASE("a button all over it") {
        box = {-20, -20, 340, 100};  // over the row's padding too
        model->setRows({"Song 1"});  // no other row's button reaches into it
        build(true);
        CHECK(errorOf([&] { f.ui.click(f.ui.find("Song 1")); }) ==
              "a press on Song 1 lands on Delete in it, wherever it shows");
        CHECK(deleted == 0);
        CHECK_FALSE(list.current());
    }
    SUBCASE("a button that the mouse brings up in its middle") {
        struct Reveals : wb::Canvas {
            wb::Widget* shows = nullptr;
            Reveals() { setHitTestVisible(true); }
            void hoverWithinChanged(bool inside) override { shows->setHitTestVisible(inside); }
        };
        list.setDelegate({.create = [&](wb::ViewItem& item) -> wb::Widget& {
                              auto& row = item.add<Reveals>();
                              auto& b = row.add<wb::Button>("Delete");
                              place(b, box);
                              b.onClick([&] { ++deleted; });
                              b.setHitTestVisible(false);  // as one faded out
                              row.shows = &b;
                              return row;
                          },
                          .bind = {}});
        list.setModel(model);
        f.ctx.update(0);
        f.ui.click(f.ui.find("Song 1"));
        CHECK(deleted == 0);
        CHECK(list.current() == std::optional<ItemKey>(1));
    }
    SUBCASE("a control in its middle that takes no focus") {
        // Offers Activate and has no role that says it is one.
        struct Offers : wb::Panel {
            void describeAccessibility(wb::AccessInfo& out) const override {
                Panel::describeAccessibility(out);
                out.actions.add(wb::AccessAction::Activate);
            }
        };
        wb::Widget* control = nullptr;
        const auto with = [&](const std::function<wb::Widget&(wb::Canvas&)>& add) {
            model->setRows({"Song 1"});
            list.setDelegate({.create = [&, add](wb::ViewItem& item) -> wb::Widget& {
                                  auto& row = item.add<wb::Canvas>();
                                  control = &add(row);
                                  place(*control, box);
                                  return row;
                              },
                              .bind = {}});
            list.setModel(model);
            f.ctx.update(0);
        };
        const auto keepsOff = [&] {
            const TestTarget t = f.ui.find("Song 1");
            REQUIRE(f.win.widgetAt(list.itemRect(0).center()) == control);
            f.ui.press(t);
            const bool pressed = control->state().has(wb::WidgetState::Pressed);
            f.ui.release();
            return !pressed && list.current() == std::optional<ItemKey>(0);
        };
        const auto button = [&](wb::Canvas& row) -> wb::Widget& {
            auto& b = row.add<wb::Button>("Delete");
            b.onClick([&] { ++deleted; });
            b.setFocusable(false);
            return b;
        };
        SUBCASE("a button") {
            with(button);
            CHECK(keepsOff());
            CHECK(deleted == 0);
        }
        SUBCASE("a button all over it") {
            box = {-20, -20, 340, 100};
            with(button);
            CHECK(errorOf([&] { f.ui.click(f.ui.find("Song 1")); }) ==
                  "a press on Song 1 lands on Delete in it, wherever it shows");
            CHECK(deleted == 0);
        }
        SUBCASE("a checkbox") {
            with([](wb::Canvas& row) -> wb::Widget& {
                auto& c = row.add<wb::Checkbox>("Done");
                c.setFocusable(false);
                return c;
            });
            CHECK(keepsOff());
        }
        SUBCASE("a widget of the app's that can be activated") {
            with([](wb::Canvas& row) -> wb::Widget& {
                auto& o = row.add<Offers>();
                o.setHitTestVisible(true);
                return o;
            });
            CHECK(keepsOff());
        }
        SUBCASE("a picture and a progress bar are none") {
            for (const bool picture : {true, false}) {
                CAPTURE(picture);
                with([picture](wb::Canvas& row) -> wb::Widget& {
                    wb::Widget& w = picture ? static_cast<wb::Widget&>(
                                                  row.add<wb::Image>(wb::TextureId{}, wb::Size{16, 16}))
                                            : row.add<wb::ProgressBar>();
                    w.setHitTestVisible(true);
                    return w;
                });
                const Vec2 middle = list.itemRect(0).center();
                REQUIRE(f.win.widgetAt(middle) == control);
                f.ui.press(f.ui.find("Song 1"));
                CHECK(control->state().has(wb::WidgetState::Pressed));
                f.ui.release();
            }
        }
        SUBCASE("a control whose description removes the list") {
            Remover* remover = nullptr;
            with([&](wb::Canvas& row) -> wb::Widget& {
                remover = &row.add<Remover>("Delete");
                remover->setFocusable(false);
                return *remover;
            });
            const TestTarget t = f.ui.find("Song 1");
            remover->other = &list;
            CHECK(errorOf([&] { f.ui.click(t); }) == "Song 1 is gone: it was destroyed or removed");
        }
    }
    SUBCASE("a label in its middle") {
        build(false);
        f.ui.click(f.ui.find("Song 1"));
        CHECK(list.current() == std::optional<ItemKey>(1));
        CHECK(f.ctx.time() == 0);
    }
    SUBCASE("an open editor") {
        auto& table = f.add<wb::TableView>({10, 220, 300, 150});
        table.addColumn({.title = "Name", .width = 200});
        struct Editable : People {
            bool canEdit(std::size_t, std::size_t) const override { return true; }
        };
        table.addColumn({.title = "Town", .width = 90});
        table.setModel(std::make_shared<Editable>());
        table.setEditable(true);
        f.ctx.update(0);
        REQUIRE(table.beginEdit(1, 0));
        f.ctx.update(0);
        REQUIRE(table.body().editing());
        // The row's middle is in the editor: its other cell is pressed, which ends the edit.
        f.ui.click(f.ui.find("Emmy", AccessRole::Row));
        CHECK(table.body().current() == std::optional<ItemKey>(1));
        CHECK_FALSE(table.body().editing());
        REQUIRE(table.beginEdit(1, 0));
        f.ctx.update(0);
        table.body().setCurrent(0);
        f.ui.click(f.ui.find("Emmy", AccessRole::Cell));  // the cell's edge, around the field
        CHECK(table.body().current() == std::optional<ItemKey>(1));
        CHECK_FALSE(table.body().editing());
    }
}

TEST_CASE("a found part that is only a number") {
    Fixture f;
    auto& halves = f.add<Halves>({10, 10, 100, 40});
    f.ctx.update(0);
    const TestTarget t = f.ui.find("Right");
    f.ui.click(t);
    CHECK(halves.presses == std::vector<int>{0, 1});
    SUBCASE("its widget's parts changed") {
        ++halves.change;
        CHECK(errorOf([&] { f.ui.click(t); }) == "Right is gone: it was removed or is no longer shown");
        CHECK(t.widget() == nullptr);
        f.ui.click(f.ui.find("Right"));
        CHECK(halves.presses == std::vector<int>{0, 2});
    }
    SUBCASE("there are fewer") {
        halves.parts = 1;
        CHECK(errorOf([&] { f.ui.click(t); }) == "Right is gone: it was removed or is no longer shown");
    }
    SUBCASE("disabled by itself") {
        halves.rightOff = true;
        CHECK(errorOf([&] { f.ui.click(t); }) == "Right is disabled");
        f.ui.hover(t);
        f.ui.click(f.ui.find("Left"));
        CHECK(halves.presses == std::vector<int>{1, 1});
    }
    SUBCASE("something else of its widget all over it") {
        halves.setAccessibleName("Halves");
        halves.rightTaken = true;
        const std::string error =
            "Right shows only where a press on it goes to something else of Halves: scroll Halves to it first";
        CHECK(errorOf([&] { f.ui.click(t); }) == error);
        CHECK(errorOf([&] { f.ui.hover(t); }) == error);
        CHECK(halves.presses == std::vector<int>{0, 1});
        f.ui.drag(f.ui.find("Left"), t);  // a drop presses nothing
        CHECK(halves.presses == std::vector<int>{1, 1});
    }
    SUBCASE("a widget on it") {
        auto& b = halves.add<wb::Button>("Stop");
        f.ctx.update(0);
        b.arrange({60, 10, 50, 40});
        CHECK(errorOf([&] { f.ui.hover(t); }) == "Right is covered by Stop");
        f.ui.click(f.ui.find("Left"));
        CHECK(halves.presses == std::vector<int>{1, 1});
    }
    SUBCASE("rotated") {
        halves.setRenderTransform({.rotate = 180});
        f.ui.click(t);
        CHECK(halves.presses == std::vector<int>{0, 2});
    }
}

TEST_CASE("test driver finds by tag") {
    Fixture f;
    auto& save = f.add<wb::Button>({10, 20, 80, 30}, "Save");
    save.setTag("save");
    auto& popup = f.win.overlay().add<wb::Popup>();
    auto& ok = popup.add<wb::Button>("OK");
    ok.setTag("ok");
    f.ctx.update(0);
    const auto find = [&](std::string_view tag) {
        return errorOf([&] { static_cast<void>(f.ui.findByTag(tag)); });
    };
    CHECK(&f.ui.findByTag("save") == &save);
    CHECK(&f.ui.findByTag("ok") == &ok);  // hidden, in the overlay
    CHECK(find("open") == "no widget has the tag \"open\"; the tags here: \"save\", \"ok\"");
    CHECK(find("") == "findByTag needs a tag, not an empty text");
    auto& other = f.add<wb::Checkbox>({10, 60, 80, 30}, "Saved");
    other.setTag("save");
    f.ctx.update(0);
    CHECK(find("save") ==
          "2 widgets have the tag \"save\": Button \"Save\" at (10, 20) 80 x 30, Checkbox \"Saved\" at (10, 60) 80 x 30");
    save.setTag("");
    other.remove();
    ok.setTag("");
    CHECK(find("save") == "no widget has the tag \"save\", and no widget here has one");
    f.win.root().setTag("page");
    CHECK(&f.ui.findByTag("page") == &f.win.root());
    CHECK_FALSE(f.ui.exists("save"));  // a tag is no name
}
