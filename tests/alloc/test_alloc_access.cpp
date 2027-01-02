#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "recording_access_bridge.hpp"
#include "reference_hud.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/binding_button.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/date_field.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/minimap.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// Counts events without keeping them, so only the library's own work is measured.
struct CountingBridge : wb::AccessibilityBridge {
    int calls = 0;
    std::size_t events = 0;
    void accessibilityEvents(wb::AccessTree&, std::span<const wb::AccessEvent> batch) override {
        ++calls;
        events += batch.size();
    }
};

// A named node that counts how often it is described.
struct DescribeCounter : wb::Widget {
    mutable int describes = 0;
    wb::Size measure(wb::Size) override { return {30, 10}; }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        ++describes;
        Widget::describeAccessibility(out);
        out.role = wb::AccessRole::Status;
        out.value = "a value long enough to live outside the small-string buffer";
    }
};

}  // namespace

// The 4d reference HUD with a bridge installed but no screen reader: no tree, and the frame is
// as allocation-free as without a bridge.
TEST_CASE("the reference HUD allocates nothing with an inactive bridge installed") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    renderer.recordFrames = false;
    ctx.setRenderer(&renderer);
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    wb::test::ReferenceHud hud = wb::test::buildReferenceHud(ctx);
    auto frame = [&] {
        hud.step(1.f / 60);
        ctx.update(1.0 / 60);
        ctx.prepareFrame();
        ctx.render();
    };
    for (int i = 0; i < wb::test::ReferenceHud::kCycleFrames + wb::test::ReferenceHud::kWarmUpFrames; ++i) frame();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < wb::test::ReferenceHud::kMeasuredFrames; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(ctx.accessibilityTree() == nullptr);
    CHECK(bridge.calls == 0);
}

// Every frame requests a redraw, so every node is described and compared again; nothing
// changes, so nothing is sent and nothing allocates.
TEST_CASE("an active tree allocates nothing on frames whose descriptions do not change") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "A window title long enough to be on the heap", .size{800, 600}});
    auto& col = win.root().add<wb::Column>();
    for (int i = 0; i < 20; ++i) {
        auto& row = col.add<wb::Row>();
        auto& b = row.add<wb::Button>("Button");
        b.setAccessibleName("A button name long enough to be on the heap " + std::to_string(i));
        b.setTooltip("A tooltip long enough to be on the heap as well");
        row.add<wb::Label>("Label").setLabel("A label long enough to be on the heap " + std::to_string(i));
        row.add<wb::Spacer>();
    }
    auto& counter = col.add<DescribeCounter>();
    counter.setLabel("Counter");
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    REQUIRE(ctx.accessibilityTree() != nullptr);
    auto frame = [&] {
        ctx.requestRedraw();
        ctx.update(1.0 / 60);
        ctx.render();
    };
    for (int i = 0; i < 30; ++i) frame();
    const int describes = counter.describes;
    const std::size_t events = bridge.events;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(counter.describes - describes == 120);  // described every frame
    CHECK(bridge.events == events);               // and nothing changed
    CHECK(ctx.accessibilityTree()->root(win.id())->children.size() == 41);
}

// A NumberField puts its suffix before the rest of its description, in the reused storage.
TEST_CASE("a NumberField's long description allocates nothing on an unchanged repaint") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "Numbers", .size{800, 600}});
    auto& n = win.root().add<wb::Column>().add<wb::NumberField>(5);
    std::string described;
    const auto make = [&](const std::string& suffix, bool reason, bool app) {
        n.setSuffix(suffix);
        described = "A tooltip long enough to be on the heap as well";
        n.setTooltip(described);
        if (reason) n.setInvalidReason(described = "An invalid reason long enough to be on the heap");
        if (app) n.setAccessibleDescription(described = "A description of the app's own, on the heap");
        if (!suffix.empty()) described = suffix + ". " + described;
    };
    const std::string longSuffix = "kilograms per square metre of floor";
    SUBCASE("a tooltip") { make("", false, false); }
    SUBCASE("a suffix and a tooltip") { make("px", false, false); }
    SUBCASE("a long suffix and a tooltip") { make(longSuffix, false, false); }
    SUBCASE("a long suffix and an invalid reason") { make(longSuffix, true, false); }
    SUBCASE("a long suffix and the app's description") { make(longSuffix, true, true); }
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    auto frame = [&] {
        ctx.requestRedraw();
        ctx.update(1.0 / 60);
        ctx.render();
    };
    for (int i = 0; i < 30; ++i) frame();
    const std::size_t events = bridge.events;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 60; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(bridge.events == events);
    CHECK(ctx.accessibilityTree()->node({n.serial(), 0})->info.description == described);
    ctx.setAccessibilityBridge(nullptr);
}

// The reference HUD with a screen reader active: every frame the bars, the counter, the minimap,
// the compass and the anchors change, so the tree is described and compared again, values are
// held by the throttle and its timer wakes the host. The bridge keeps no event (it clears its
// list in each call, so the list's capacity is reused): only the library's own work is counted.
// Warm-up is one whole orbit plus 3a's warm-up, as the frame case.
TEST_CASE("the reference HUD allocates nothing with an active reader") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    renderer.recordFrames = false;
    ctx.setRenderer(&renderer);
    wb::test::RecordingAccessBridge bridge;
    std::size_t events = 0;
    bridge.onEvents = [&](wb::AccessTree&, std::span<const wb::AccessEvent>) {
        events += bridge.events.size();
        bridge.events.clear();
    };
    wb::test::ReferenceHud hud = wb::test::buildReferenceHud(ctx);
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    REQUIRE(ctx.accessibilityTree() != nullptr);
    auto frame = [&] {
        hud.step(1.f / 60);
        ctx.update(1.0 / 60);
        ctx.prepareFrame();
        ctx.render();
    };
    for (int i = 0; i < wb::test::ReferenceHud::kCycleFrames + wb::test::ReferenceHud::kWarmUpFrames; ++i) frame();
    const int renders = renderer.renderCount;
    const std::size_t eventsBefore = events;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < wb::test::ReferenceHud::kMeasuredFrames; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(renderer.renderCount - renders == wb::test::ReferenceHud::kMeasuredFrames);
    CHECK(events > eventsBefore);  // the reader was told of the changes
    CHECK(hud.transients->liveCount() >= 100);
    // The HUD's widgets are in the tree; the decorative layer is not.
    wb::AccessTree& t = *ctx.accessibilityTree();
    CHECK(t.node({hud.health->serial(), 0}) != nullptr);
    CHECK(t.node({hud.score->serial(), 0}) != nullptr);
    CHECK(t.node({hud.compass->serial(), 0}) != nullptr);
    CHECK(t.node({hud.transients->serial(), 0}) == nullptr);
    ctx.setAccessibilityBridge(nullptr);
}

// Each control's name is read from its label again on every describe, with reused storage: a
// Label's text, an accessible name, a label() and a label without a name, whose control keeps
// its own.
TEST_CASE("a flush with linked labels and no change allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "Linked labels", .size{800, 600}});
    auto& col = win.root().add<wb::Column>();
    auto& text = col.add<wb::Label>("A label text long enough to be on the heap");
    auto& named = col.add<wb::Label>("Named");
    named.setAccessibleName("An accessible name long enough to be on the heap");
    auto& labelled = col.add<wb::Label>("Labelled");
    labelled.setLabel("A widget label long enough to be on the heap");
    auto& empty = col.add<wb::Label>("");
    auto& a = col.add<wb::Slider>();
    auto& b = col.add<wb::Slider>();
    auto& c = col.add<wb::Slider>();
    auto& d = col.add<wb::Checkbox>("A text of its own long enough to be on the heap");
    a.setLabeledBy(&text);
    b.setLabeledBy(&named);
    c.setLabeledBy(&labelled);
    d.setLabeledBy(&empty);
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    auto frame = [&] {
        ctx.requestRedraw();
        ctx.update(1.0 / 60);
        ctx.render();
    };
    for (int i = 0; i < 30; ++i) frame();
    const std::size_t events = bridge.events;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 60; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(bridge.events == events);
    wb::AccessTree& t = *ctx.accessibilityTree();
    CHECK(t.node({a.serial(), 0})->info.name == text.text());
    CHECK(t.node({b.serial(), 0})->info.name == "An accessible name long enough to be on the heap");
    CHECK(t.node({c.serial(), 0})->info.name == "A widget label long enough to be on the heap");
    CHECK(t.node({d.serial(), 0})->info.name == "A text of its own long enough to be on the heap");
    ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("a binding button's long description allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& col = win.root().add<wb::Column>();
    auto& b = col.add<wb::BindingButton>(wb::GamepadButton::A);
    const std::string tip = "A tooltip long enough to need the heap for its characters";
    const std::string why = "An invalid reason long enough to need the heap for its characters";
    b.setTooltip(tip);
    ctx.update(0);
    for (const bool invalid : {false, true}) {
        CAPTURE(invalid);
        if (invalid) b.setInvalidReason(why);
        wb::AccessInfo info;
        b.describeAccessibilityInto(info);  // the strings grow once
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 10; ++i) b.describeAccessibilityInto(info);
        const std::size_t after = wb::test::allocations();
        CHECK(after - before == 0);
        CHECK(info.description == (invalid ? why : tip));
    }
}

TEST_CASE("describing a widget with no overrides allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& b = win.root().add<wb::Button>("OK");
    b.setLabel("A label long enough to need the heap for its characters");
    b.setTooltip("A tooltip long enough to need the heap for its characters");
    wb::AccessInfo info;
    b.describeAccessibilityInto(info);  // the strings grow once
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 10; ++i) b.describeAccessibilityInto(info);
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(info.name == "A label long enough to need the heap for its characters");
    CHECK(info.description == "A tooltip long enough to need the heap for its characters");
}

// A popup named after its anchor (a Dropdown's open list) and a ScreenStack named after its top
// screen: their names are derived again on every re-describe (every repaint), and the derivation
// reuses the name's capacity: no allocation once warm.
TEST_CASE("derived accessibility names allocate nothing on a repaint") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "Derived names", .size{800, 600}});
    auto& col = win.root().add<wb::Column>();
    auto& choice = col.add<wb::Dropdown>(std::vector<std::string>{"First choice", "Second choice"});
    choice.setAccessibleName("A dropdown name longer than twenty characters");
    auto& stack = col.add<wb::ScreenStack>();
    stack.layout().preferred = wb::Size{200, 100};
    stack.push<wb::Column>().setLabel("A top screen named by a label longer than twenty");
    stack.push<wb::Column>().setLabel("Another top screen named by a long label too");
    // A popup anchored to a TextEdit, unnamed: named after the editor's label, never by
    // describing (copying) the document.
    auto& edit = col.add<wb::TextEdit>(std::string(4000, 'x'));
    edit.setLabel("An editor with a long accessible label");
    auto& pop = win.overlay().add<wb::Popup>();
    pop.add<wb::Label>("Inside");
    // And one anchored to an unlabelled editor: the fallback describes it into a reused scratch.
    auto& bare = col.add<wb::TextEdit>(std::string(4000, 'y'));
    auto& barePop = win.overlay().add<wb::Popup>();
    barePop.add<wb::Label>("Inside too");
    // DateFields, whose text fields are named after them: by a link, by a name and (one without
    // either, with a tooltip to describe) by nothing; a popup is named after that last text field.
    auto& title = col.add<wb::Label>("A label text long enough to be on the heap");
    auto& linked = col.add<wb::DateField>();
    linked.setLabeledBy(&title);
    auto& named = col.add<wb::DateField>();
    named.setAccessibleName("A date name long enough to be on the heap");
    auto& unnamed = col.add<wb::DateField>();
    unnamed.setTooltip("A tooltip long enough to need the heap for its characters");
    auto& datePop = win.overlay().add<wb::Popup>();
    datePop.add<wb::Label>("Inside the third");
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    auto frame = [&] {
        ctx.requestRedraw();
        ctx.update(1.0 / 60);
        ctx.render();
    };
    frame();
    datePop.open(unnamed.textField());
    choice.open();
    pop.open(edit);
    barePop.open(bare);
    for (int i = 0; i < 30; ++i) frame();
    REQUIRE(choice.isOpen());
    REQUIRE(pop.isOpen());
    REQUIRE(barePop.isOpen());
    REQUIRE(datePop.isOpen());
    wb::Popup* list = nullptr;
    for (const auto& c : win.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->anchor() == &choice) list = p;
    REQUIRE(list != nullptr);
    wb::AccessTree& tree = *ctx.accessibilityTree();
    const wb::AccessNode* listNode = tree.node({list->serial(), 0});
    REQUIRE(listNode != nullptr);
    CHECK(listNode->info.name == "A dropdown name longer than twenty characters");
    CHECK(tree.node({stack.serial(), 0})->info.name == "Another top screen named by a long label too");
    CHECK(tree.node({pop.serial(), 0})->info.name == "An editor with a long accessible label");
    CHECK(tree.node({linked.textField().serial(), 0})->info.name == title.text());
    CHECK(tree.node({named.textField().serial(), 0})->info.name == "A date name long enough to be on the heap");
    CHECK(tree.node({datePop.serial(), 0})->info.name == "Date");
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 60; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
}

namespace {

// A two-column table model of long texts (column 1 is the second cell), answering textInto by
// assignment as the built-in models do.
struct LongTableModel : wb::ListModel {
    std::vector<std::string> names, notes;
    std::size_t rowCount() const override { return names.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        if (row >= names.size()) return {};
        return column == 0 ? names[row] : notes[row];
    }
    void textInto(std::size_t row, std::size_t column, std::string& out) const override {
        if (row >= names.size()) out.clear();
        else out.assign(column == 0 ? names[row] : notes[row]);
    }
};

}  // namespace

// FR-I1: the views' rows and a table's cells are described again on every repaint while a reader
// is active; with names of 20 bytes or more (past the small-string buffer) an unchanged frame
// allocates nothing: the models' textInto keeps the reused descriptions' capacity.
TEST_CASE("views and a table allocate nothing on an unchanged repaint") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "Views", .size{900, 700}});
    auto& col = win.root().add<wb::Column>();
    std::vector<std::string> rows;
    for (int i = 0; i < 40; ++i) rows.push_back("A list row long enough for the heap " + std::to_string(i));
    auto& list = col.add<wb::ListView>();
    list.layout().preferred = wb::Size{400, 150};
    list.setModel(std::make_shared<wb::StringListModel>(rows));
    auto tree = std::make_shared<wb::TreeStore>();
    for (int i = 0; i < 10; ++i) {
        const wb::ItemKey k = tree->add(wb::kRootItem, "A tree item long enough for the heap " + std::to_string(i));
        tree->add(k, "A child item long enough for the heap too " + std::to_string(i));
    }
    auto& treeView = col.add<wb::TreeView>();
    treeView.layout().preferred = wb::Size{400, 150};
    treeView.setModel(tree);
    auto table = std::make_shared<LongTableModel>();
    for (int i = 0; i < 30; ++i) {
        table->names.push_back("A table name long enough for the heap " + std::to_string(i));
        table->notes.push_back("A table note long enough for the heap " + std::to_string(i));
    }
    auto& tableView = col.add<wb::TableView>();
    tableView.layout().preferred = wb::Size{600, 150};
    tableView.setModel(table);
    tableView.addColumn({.title = "Name"});
    tableView.addColumn({.title = "Note"});
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    auto frame = [&] {
        ctx.requestRedraw();
        ctx.update(1.0 / 60);
        ctx.render();
    };
    for (int i = 0; i < 30; ++i) frame();
    wb::AccessTree& t = *ctx.accessibilityTree();
    const wb::AccessNode* row = t.node({list.serial(), 1});
    REQUIRE(row != nullptr);
    CHECK(row->info.name == rows[0]);
    const wb::AccessNode* item = t.node({treeView.serial(), 1});
    REQUIRE(item != nullptr);
    CHECK(item->info.name == "A tree item long enough for the heap 0");
    const wb::AccessNode* tableRow = t.node({tableView.body().serial(), 1});
    REQUIRE(tableRow != nullptr);
    CHECK(tableRow->info.name == table->names[0]);
    const wb::AccessNode* cell = t.node({tableView.body().serial(), 3});
    REQUIRE(cell != nullptr);
    CHECK(cell->info.name == table->notes[0]);
    const std::size_t events = bridge.events;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 60; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(bridge.events == events);  // nothing changed
}

// FR-I1: a PropertyGrid's rows are described again on every repaint while a reader is active,
// each describing its editor into a reused scratch: with labels and values of 20 bytes or more
// an unchanged frame adds no allocation to the frame's own. A PropertyGrid re-runs part of its
// layout on every update, reader or not (a few allocations per update, unrelated to
// accessibility), so the frames with the reader are compared with the same frames without one.
TEST_CASE("a property grid's rows add no allocation on an unchanged repaint") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "Grid", .size{600, 400}});
    std::string title = "A property value long enough for the heap";
    double speed = 2.5;
    auto& grid = win.root().add<wb::PropertyGrid>();
    wb::PropertySet set;
    set.objects = 1;
    wb::PropertyDesc text;
    text.id = "title";
    text.label = "A property label long enough for the heap";
    text.type = wb::PropertyType::String;
    text.get = [&](std::size_t) -> wb::PropertyValue { return title; };
    text.set = [&](std::size_t, const wb::PropertyValue& v) { title = std::get<std::string>(v); };
    set.properties.push_back(text);
    wb::PropertyDesc number;
    number.id = "speed";
    number.label = "Another property label long enough";
    number.type = wb::PropertyType::Float;
    number.get = [&](std::size_t) -> wb::PropertyValue { return speed; };
    number.set = [&](std::size_t, const wb::PropertyValue& v) { speed = std::get<double>(v); };
    set.properties.push_back(number);
    grid.setProperties(std::move(set));
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    auto frame = [&] {
        ctx.requestRedraw();
        ctx.update(1.0 / 60);
        ctx.render();
    };
    auto measure = [&] {
        for (int i = 0; i < 30; ++i) frame();
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 60; ++i) frame();
        return wb::test::allocations() - before;
    };
    const std::size_t without = measure();
    ctx.setScreenReaderActive(true);
    const std::size_t with = measure();
    CHECK(with == without);
    wb::AccessTree& t = *ctx.accessibilityTree();
    wb::PropertyRow* titleRow = grid.rowFor({"title"});
    REQUIRE(titleRow != nullptr);
    const wb::AccessNode* prop = t.node({titleRow->serial(), 0});
    REQUIRE(prop != nullptr);
    CHECK(prop->info.name == "A property label long enough for the heap");
    CHECK(prop->info.value == title);
    const std::size_t events = bridge.events;
    frame();
    CHECK(bridge.events == events);  // nothing changed
    ctx.setAccessibilityBridge(nullptr);
}

// The spoken words of the library in a table that an app set: read and filled in without
// allocating, as the English ones are.
TEST_CASE("describing an unchanged tree allocates nothing in a translated language") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{800, 900}});
    auto& col = win.root().add<wb::Column>();
    auto& row = col.add<wb::Row>();
    row.add<wb::Compass>().setHeading(275);
    row.add<wb::Minimap>().setView({}, 33);
    row.add<wb::VirtualStick>();
    col.add<wb::ProgressBar>().setValue(0.5f);
    col.add<wb::ValueBar>().setValueImmediate(0.25f);
    auto& split = col.add<wb::Splitter>();
    split.layout().preferred = wb::Size{300, 60};
    split.add<wb::Panel>();
    split.add<wb::Panel>();
    col.add<wb::TabBar>().addTab({.text = "One"});
    auto& table = col.add<wb::TableView>();
    table.layout().preferred = wb::Size{300, 60};
    table.setColumns({{.title = "Name"}});
    table.setSort(0, wb::SortOrder::Ascending);
    auto& picker = col.add<wb::ColorPicker>();
    picker.setColor({1, 0.5f, 0, 1});
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    const auto measure = [&] {
        const auto frame = [&] {
            ctx.requestRedraw();
            ctx.update(1.0 / 60);
            ctx.render();
        };
        for (int i = 0; i < 90; ++i) frame();  // past the throttled value changes
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 60; ++i) frame();
        return wb::test::allocations() - before;
    };
    const std::size_t english = measure();
    wb::Strings strings;
    for (const wb::StringId id : wb::Strings::all())
        CHECK_FALSE(
            strings.set(id, "A translation long enough to be on the heap: " + std::string(wb::Strings::english(id))));
    ctx.setStrings(std::move(strings));
    CHECK(measure() == english);
    CHECK(english == 0);
}

TEST_CASE("headings allocate nothing on a repaint, with a reader or without") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "Main", .size{800, 600}});
    win.root().add<wb::Column>().add<wb::Label>("A page title long enough to be on the heap").setAccessibleHeading(1);
    auto& d = win.overlay().add<wb::Dialog>("A dialog title long enough to be on the heap");
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    bool reader = false;
    SUBCASE("no reader") {}
    SUBCASE("a reader") { reader = true; }
    ctx.setScreenReaderActive(reader);
    auto frame = [&] {
        ctx.requestRedraw();
        ctx.update(1.0 / 60);
        ctx.render();
    };
    for (int i = 0; i < 30; ++i) frame();
    if (reader) {
        REQUIRE(ctx.accessibilityTree()->node({d.serial(), 1}) != nullptr);
        REQUIRE(ctx.accessibilityTree()->node({d.serial(), 1})->info.role == wb::AccessRole::Heading);
    }
    const std::size_t events = bridge.events;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(bridge.events == events);
    ctx.setAccessibilityBridge(nullptr);
}
