#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/access_binding.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

// Task 6 of Layer 4e: the virtualised views (list, tree, grid, table) expose every row as an
// accessibility part, identified by its absolute row index, without creating widgets for them.
// Each action is compared with the key or click it stands for.

namespace {

using wb::AccessAction;
using wb::AccessNodeId;
using wb::AccessRole;
using wb::ItemKey;

wb::AccessNodeId idOf(const wb::Widget& w, std::uint32_t part = 0) { return {w.serial(), part}; }

// Rows named "Row <i>"; counts the text calls.
struct RowsModel : wb::ListModel {
    std::size_t rows = 0;
    mutable int textCalls = 0;
    explicit RowsModel(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t column) const override {
        ++textCalls;
        return (column == 0 ? "Row " : "Cell ") + std::to_string(row);
    }
};

// A 300 x 200 window with a recording bridge.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{300, 200}});
    wb::test::RecordingAccessBridge bridge;

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);
    }
    ~Fixture() {
        ctx.setAccessibilityBridge(nullptr);
        ctx.setPlatform(nullptr);
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    void activate() {
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        frame();
        frame();
        bridge.clear();
    }
    // Reads the node first, as a bridge does (an off-screen row is described on demand), then
    // requests the action and runs the update that performs it.
    bool act(AccessNodeId id, AccessAction a, const std::string& text = {}) {
        if (!tree().node(id)) return false;
        if (!ctx.requestAccessibilityAction(id, a, {text, 0, 0})) return false;
        frame();
        frame();
        return true;
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        frame();
        frame();
    }
    void click(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
        frame();
        frame();
    }
    wb::AccessTree& tree() {
        REQUIRE(ctx.accessibilityTree() != nullptr);
        return *ctx.accessibilityTree();
    }
    const wb::AccessNode& node(AccessNodeId id) {
        const wb::AccessNode* n = tree().node(id);
        REQUIRE(n != nullptr);
        return *n;
    }
};

// The rows bound to a ViewItem now.
std::size_t boundRows(const wb::ItemView& v, std::size_t from, std::size_t to) {
    std::size_t n = 0;
    for (std::size_t i = from; i < to && i < v.count(); ++i)
        if (v.itemAt(i)) ++n;
    return n;
}

std::size_t childWidgets(const wb::Widget& w) { return w.children().size(); }

}  // namespace

TEST_CASE("a list exposes its full row count without binding more rows") {
    Fixture f;
    auto model = std::make_shared<RowsModel>(100000);
    auto& list = f.win.root().add<wb::ListView>();
    list.setRowHeight(20);
    list.setModel(model);
    f.frame();
    f.frame();
    const std::size_t widgets = childWidgets(list);
    const std::size_t bound = boundRows(list, 0, 100);
    REQUIRE(bound > 0);
    REQUIRE(bound < 100);

    f.activate();
    const wb::AccessNode& view = f.node(idOf(list));
    CHECK(view.info.role == AccessRole::List);
    CHECK(view.info.rowCount == 100000);
    // The realised rows are the children, by their absolute row index (part = row + 1).
    REQUIRE(view.children.size() == bound);
    for (std::size_t i = 0; i < bound; ++i) CHECK(view.children[i] == idOf(list, static_cast<std::uint32_t>(i + 1)));
    // A far row is described from the model, and nothing more is bound.
    const wb::AccessNode& far = f.node(idOf(list, 50001));
    CHECK(far.info.role == AccessRole::ListItem);
    CHECK(far.info.name == "Row 50000");
    CHECK(far.info.rowIndex == 50000);
    CHECK(f.node(idOf(list, 100000)).info.name == "Row 99999");
    CHECK(f.tree().node(idOf(list, 100001)) == nullptr);
    f.frame();
    CHECK(childWidgets(list) == widgets);
    CHECK(boundRows(list, 0, 100) == bound);
    CHECK(list.itemAt(50000) == nullptr);
}

TEST_CASE("an off-screen row is described on demand from the model") {
    Fixture f;
    auto model = std::make_shared<RowsModel>(1000);
    auto& list = f.win.root().add<wb::ListView>();
    list.setRowHeight(20).setSelectionMode(wb::SelectionMode::Multi);
    list.setModel(model);
    wb::ItemSelection s;
    s.add(500, 500);
    list.setSelection(s);
    REQUIRE(list.setCurrent(500));
    f.activate();
    REQUIRE(list.itemAt(500) == nullptr);
    const int calls = model->textCalls;
    const wb::AccessNode& row = f.node(idOf(list, 501));
    CHECK(model->textCalls == calls + 1);
    CHECK(row.parent == idOf(list));
    CHECK(row.info.role == AccessRole::ListItem);
    CHECK(row.info.name == "Row 500");
    CHECK(row.info.rowIndex == 500);
    CHECK(row.info.states.selectable);
    CHECK(row.info.states.selected);
    CHECK(row.info.states.focused);  // the current row
    CHECK(row.info.actions.has(AccessAction::Activate));
    CHECK(row.info.actions.has(AccessAction::Focus));
    // No scroll of its own, in view or not: the reader's scroll gesture reaches the view.
    CHECK_FALSE(row.info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(row.info.actions.has(AccessAction::ScrollBackward));
    CHECK(row.rect.w * row.rect.h == 0);  // off screen: clipped to nothing
    const wb::AccessNode& other = f.node(idOf(list, 502));
    CHECK_FALSE(other.info.states.selected);
    CHECK_FALSE(other.info.states.focused);
    // A row in view: its rect is the row's.
    const wb::AccessNode& top = f.node(idOf(list, 1));
    CHECK(top.rect == list.itemRect(0));
    CHECK_FALSE(top.info.actions.has(AccessAction::ScrollForward));
    // NoSelection rows are not selectable.
    list.setSelectionMode(wb::SelectionMode::NoSelection);
    f.frame();
    CHECK_FALSE(f.node(idOf(list, 1)).info.states.selectable);
    CHECK(list.itemAt(500) == nullptr);
}

TEST_CASE("Activate on a row emits activated once") {
    Fixture f;
    auto model = std::make_shared<RowsModel>(50);
    auto& list = f.win.root().add<wb::ListView>();
    list.setRowHeight(20);
    list.setModel(model);
    std::vector<ItemKey> activated;
    int currents = 0, selections = 0;
    list.onActivated([&](ItemKey k) { activated.push_back(k); });
    list.onCurrentChanged([&](std::optional<ItemKey>) { ++currents; });
    list.onSelectionChanged([&] { ++selections; });
    f.activate();
    // By hand: Enter on the current row.
    list.focus();
    REQUIRE(list.setCurrent(2));
    currents = 0;
    f.key(wb::Key::Enter);
    REQUIRE(activated.size() == 1);
    CHECK(activated[0] == 2);
    // The action: one activated for that row, no selection or current change.
    REQUIRE(f.act(idOf(list, 4), AccessAction::Activate));
    REQUIRE(activated.size() == 2);
    CHECK(activated[1] == 3);
    CHECK(currents == 0);
    CHECK(selections == 0);
    // An off-screen row too.
    REQUIRE(f.act(idOf(list, 41), AccessAction::Activate));
    REQUIRE(activated.size() == 3);
    CHECK(activated[2] == 40);
    // Focus makes the row current, as setCurrent does: one currentChanged, no selection change.
    REQUIRE(f.act(idOf(list, 6), AccessAction::Focus));
    CHECK(list.currentIndex() == std::optional<std::size_t>{5});
    CHECK(currents == 1);
    CHECK(selections == 0);
    CHECK(f.node(idOf(list, 6)).info.states.focused);
    CHECK_FALSE(f.node(idOf(list, 3)).info.states.focused);
    // Disabled: no row action is offered, and a request does nothing.
    list.setEnabled(false);
    f.frame();
    CHECK_FALSE(f.node(idOf(list, 4)).info.actions.has(AccessAction::Activate));
    CHECK_FALSE(f.ctx.requestAccessibilityAction(idOf(list, 4), AccessAction::Activate));
    CHECK(activated.size() == 3);
}

TEST_CASE("a tree row reports level and expansion and Expand expands it") {
    Fixture f;
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey A = store->add(wb::kRootItem, "A");
    const ItemKey A1 = store->add(A, "A1");
    store->add(A1, "A1a");
    store->add(A, "A2");
    const ItemKey B = store->add(wb::kRootItem, "B");
    const ItemKey C = store->add(wb::kRootItem, "C");
    store->add(C, "C1");
    auto& tree = f.win.root().add<wb::TreeView>();
    tree.setRowHeight(20);
    tree.setModel(store);
    std::vector<std::string> log;
    tree.onExpanding([&](ItemKey k) { log.push_back("expanding " + store->text(k, 0)); })
        .onExpanded([&](ItemKey k) { log.push_back("expanded " + store->text(k, 0)); })
        .onCollapsed([&](ItemKey k) { log.push_back("collapsed " + store->text(k, 0)); });
    f.activate();

    const wb::AccessNode& view = f.node(idOf(tree));
    CHECK(view.info.role == AccessRole::Tree);
    CHECK(view.info.rowCount == 3);
    REQUIRE(view.children.size() == 3);
    const wb::AccessNode& a = f.node(idOf(tree, 1));
    CHECK(a.info.role == AccessRole::TreeItem);
    CHECK(a.info.name == "A");
    CHECK(a.info.level == 1);
    CHECK(a.info.states.expandable);
    CHECK_FALSE(a.info.states.expanded);
    CHECK(a.info.actions.has(AccessAction::Expand));
    CHECK_FALSE(a.info.actions.has(AccessAction::Collapse));
    const wb::AccessNode& b = f.node(idOf(tree, 2));
    CHECK(b.info.name == "B");
    CHECK_FALSE(b.info.states.expandable);
    CHECK_FALSE(b.info.actions.has(AccessAction::Expand));

    // By hand: Right on C expands it, Left collapses it.
    tree.focus();
    REQUIRE(tree.setCurrent(C));
    f.key(wb::Key::Right);
    REQUIRE(tree.isExpanded(C));
    const std::vector<std::string> byHand = log;
    f.key(wb::Key::Left);
    REQUIRE_FALSE(tree.isExpanded(C));
    const std::size_t handCollapse = log.size() - byHand.size();
    log.clear();

    // The action on A: the same signals, the same number of times.
    REQUIRE(f.act(idOf(tree, 1), AccessAction::Expand));
    CHECK(tree.isExpanded(A));
    REQUIRE(log.size() == byHand.size());
    for (std::size_t i = 0; i < log.size(); ++i)
        CHECK(log[i].substr(0, log[i].find(' ')) == byHand[i].substr(0, byHand[i].find(' ')));
    const wb::AccessNode& opened = f.node(idOf(tree, 1));
    CHECK(opened.info.states.expanded);
    CHECK(opened.info.actions.has(AccessAction::Collapse));
    CHECK_FALSE(opened.info.actions.has(AccessAction::Expand));
    CHECK(f.node(idOf(tree)).info.rowCount == 5);
    const wb::AccessNode& a1 = f.node(idOf(tree, 2));
    CHECK(a1.info.name == "A1");
    CHECK(a1.info.level == 2);
    CHECK(a1.info.states.expandable);  // A1a under it
    CHECK(a1.info.rowIndex == 1);
    // Collapse, as Left does.
    log.clear();
    REQUIRE(f.act(idOf(tree, 1), AccessAction::Collapse));
    CHECK_FALSE(tree.isExpanded(A));
    CHECK(log.size() == handCollapse);
    CHECK(f.node(idOf(tree)).info.rowCount == 3);
    // A leaf refuses both.
    CHECK_FALSE(f.ctx.requestAccessibilityAction(idOf(tree, 2), AccessAction::Expand));
    (void)B;
}

TEST_CASE("a table row exposes cells and the header exposes sort state") {
    Fixture f;
    auto model = std::make_shared<RowsModel>(30);
    auto& table = f.win.root().add<wb::TableView>();
    wb::TableColumn first;
    first.title = "Name";
    first.width = 100;
    wb::TableColumn second;
    second.title = "Value";
    second.width = 100;
    wb::TableColumn hidden;
    hidden.title = "Hidden";
    hidden.visible = false;
    wb::TableColumn fixed;
    fixed.title = "Fixed";
    fixed.width = 60;
    fixed.sortable = false;
    fixed.modelColumn = 1;
    table.setStretchLastColumn(false);
    table.setColumns({first, second, hidden, fixed});
    table.setModel(model);
    table.body().setRowHeight(20);
    std::vector<std::pair<std::size_t, wb::SortOrder>> sorts;
    table.onSortChanged([&](std::size_t c, wb::SortOrder o) { sorts.emplace_back(c, o); });
    f.activate();

    wb::TableBody& body = table.body();
    // The body is the table: rows of cells, three visible columns (four parts per row).
    const wb::AccessNode& view = f.node(idOf(body));
    CHECK(view.info.role == AccessRole::Table);
    CHECK(view.info.rowCount == 30);
    CHECK(view.info.columnCount == 3);
    REQUIRE_FALSE(view.children.empty());
    CHECK(view.children[0] == idOf(body, 1));
    CHECK(view.children[1] == idOf(body, 5));
    const wb::AccessNode& row = f.node(idOf(body, 5));  // row 1
    CHECK(row.info.role == AccessRole::Row);
    CHECK(row.info.name == "Row 1");
    CHECK(row.info.rowIndex == 1);
    REQUIRE(row.children.size() == 3);
    const char* const names[] = {"Row 1", "Cell 1", "Cell 1"};
    for (std::size_t c = 0; c < 3; ++c) {
        CHECK(row.children[c] == idOf(body, static_cast<std::uint32_t>(6 + c)));
        const wb::AccessNode& cell = f.node(row.children[c]);
        CHECK(cell.info.role == AccessRole::Cell);
        CHECK(cell.info.name == names[c]);
        CHECK(cell.info.columnIndex == static_cast<int>(c));
        CHECK(cell.info.rowIndex == 1);
        CHECK(cell.parent == idOf(body, 5));
        CHECK(cell.rect.h == row.rect.h);
    }
    CHECK(f.node(row.children[0]).rect.w == 100);
    CHECK(f.node(row.children[2]).rect.w == 60);
    // An off-screen row's cell, on demand, under its row.
    const wb::AccessNode& farCell = f.node(idOf(body, 25 * 4 + 3));  // row 25, column 1
    CHECK(farCell.info.role == AccessRole::Cell);
    CHECK(farCell.info.name == "Cell 25");
    CHECK(farCell.parent == idOf(body, 25 * 4 + 1));

    // The header: one ColumnHeader per visible column; no sort yet.
    wb::TableHeader& header = table.header();
    const wb::AccessNode& head = f.node(idOf(header));
    REQUIRE(head.children.size() == 3);
    const wb::AccessNode& h0 = f.node(idOf(header, 1));
    CHECK(h0.info.role == AccessRole::ColumnHeader);
    CHECK(h0.info.name == "Name");
    CHECK(h0.info.columnIndex == 0);
    CHECK(h0.info.value.empty());
    CHECK(h0.info.actions.has(AccessAction::Activate));
    CHECK(h0.rect == header.sectionRect(0));
    const wb::AccessNode& h2 = f.node(idOf(header, 3));
    CHECK(h2.info.name == "Fixed");
    CHECK(h2.info.columnIndex == 2);
    CHECK_FALSE(h2.info.actions.has(AccessAction::Activate));  // not sortable

    // By hand: a click on "Name" sorts it ascending.
    const wb::Rect r = header.sectionRect(0);
    f.click({r.x + r.w * 0.5f, r.y + r.h * 0.5f});
    REQUIRE(sorts.size() == 1);
    CHECK(sorts[0] == std::pair<std::size_t, wb::SortOrder>{0, wb::SortOrder::Ascending});
    CHECK(f.node(idOf(header, 1)).info.value == "ascending");
    // Activate on "Value": the same, once; again: descending.
    REQUIRE(f.act(idOf(header, 2), AccessAction::Activate));
    REQUIRE(sorts.size() == 2);
    CHECK(sorts[1] == std::pair<std::size_t, wb::SortOrder>{1, wb::SortOrder::Ascending});
    CHECK(f.node(idOf(header, 1)).info.value.empty());
    CHECK(f.node(idOf(header, 2)).info.value == "ascending");
    REQUIRE(f.act(idOf(header, 2), AccessAction::Activate));
    REQUIRE(sorts.size() == 3);
    CHECK(sorts[2] == std::pair<std::size_t, wb::SortOrder>{1, wb::SortOrder::Descending});
    CHECK(f.node(idOf(header, 2)).info.value == "descending");
    CHECK_FALSE(f.ctx.requestAccessibilityAction(idOf(header, 3), AccessAction::Activate));
    CHECK(sorts.size() == 3);
}

TEST_CASE("ScrollForward reveals the next page") {
    Fixture f;
    auto model = std::make_shared<RowsModel>(100);
    auto& list = f.win.root().add<wb::ListView>();
    list.setRowHeight(20);
    list.setModel(model);
    int scrolls = 0;
    list.onScrolled([&](wb::Vec2) { ++scrolls; });
    f.activate();
    const wb::AccessNode& view = f.node(idOf(list));
    CHECK(view.info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(view.info.actions.has(AccessAction::ScrollBackward));
    REQUIRE_FALSE(view.children.empty());
    CHECK(view.children.front() == idOf(list, 1));
    CHECK(f.node(idOf(list, 1)).rect.h > 0);
    REQUIRE(list.itemAt(30) == nullptr);

    // The view's ScrollForward pages it, as PageDown's scroll does: the realised rows move on
    // and keep their ids.
    REQUIRE(f.act(idOf(list), AccessAction::ScrollForward));
    CHECK(scrolls == 1);
    const wb::AccessNode& paged = f.node(idOf(list));
    REQUIRE_FALSE(paged.children.empty());
    CHECK(paged.children.front().part > 1);
    CHECK(paged.info.actions.has(AccessAction::ScrollBackward));
    CHECK(f.node(idOf(list, 1)).rect.h == 0);  // row 0 is out of view now
    for (const AccessNodeId& c : paged.children) {
        const wb::AccessNode& n = f.node(c);
        CHECK(n.info.rowIndex == static_cast<int>(c.part) - 1);
        CHECK(list.itemAt(static_cast<std::size_t>(n.info.rowIndex)) != nullptr);
    }

    // A row lists no scroll, so a scroll asked of it (an off-screen row, partly shown or not)
    // is refused: the reader's scroll gesture goes to the view instead, which pages.
    REQUIRE(list.itemAt(80) == nullptr);
    CHECK_FALSE(f.node(idOf(list, 81)).info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(f.act(idOf(list, 81), AccessAction::ScrollForward));
    CHECK(list.itemAt(80) == nullptr);
    REQUIRE(f.act(idOf(list), AccessAction::ScrollForward));
    CHECK(scrolls == 2);
}

TEST_CASE("ViewItem widgets do not appear twice") {
    Fixture f;
    auto model = std::make_shared<RowsModel>(20);
    auto& grid = f.win.root().add<wb::GridView>();
    grid.setCellSize({80, 40}).setCellSpacing(0);
    grid.setModel(model);
    f.activate();
    REQUIRE(grid.itemAt(0) != nullptr);
    // The bound items are not nodes; the rows are the view's parts, and nothing else is under it.
    CHECK(f.tree().node(idOf(*grid.itemAt(0))) == nullptr);
    const wb::AccessNode& view = f.node(idOf(grid));
    CHECK(view.info.role == AccessRole::Grid);
    // A grid of columns() columns: rowCount counts its rows, and each item sits at a row and a
    // column.
    const std::size_t cols = grid.columns();
    REQUIRE(cols == 3);  // 300 wide, 80-unit cells
    CHECK(view.info.rowCount == 7);  // ceil(20 / 3)
    CHECK(view.info.columnCount == 3);
    const wb::AccessNode& item7 = f.node(idOf(grid, 8));
    CHECK(item7.info.rowIndex == 2);
    CHECK(item7.info.columnIndex == 1);
    CHECK(f.node(idOf(grid, 20)).info.rowIndex == 6);  // item 19, off screen
    CHECK(f.node(idOf(grid, 20)).info.columnIndex == 1);
    REQUIRE_FALSE(view.children.empty());
    std::size_t bound = 0;
    for (std::size_t i = 0; i < grid.count(); ++i)
        if (grid.itemAt(i)) ++bound;
    CHECK(view.children.size() == bound);
    for (const AccessNodeId& c : view.children) {
        CHECK(c.widget == grid.serial());
        const wb::AccessNode& n = f.node(c);
        CHECK(n.info.role == AccessRole::ListItem);
        CHECK(n.children.empty());
    }
    CHECK(f.node(idOf(grid, 3)).info.name == "Row 2");
    // Each row's name appears once in the dump.
    const std::string dump = f.tree().dump(f.win.id());
    const std::size_t at = dump.find("\"Row 1\"");
    REQUIRE(at != std::string::npos);
    CHECK(dump.find("\"Row 1\"", at + 1) == std::string::npos);
}

TEST_CASE("delegate widgets stay reachable under their row or cell") {
    Fixture f;
    auto model = std::make_shared<RowsModel>(30);
    auto& table = f.win.root().add<wb::TableView>();
    wb::TableColumn name;
    name.title = "Name";
    name.width = 100;
    wb::TableColumn done;
    done.title = "Done";
    done.width = 60;
    done.delegate.create = [](wb::ViewItem& item) -> wb::Widget& { return item.add<wb::Checkbox>(""); };
    table.setStretchLastColumn(false);
    table.setColumns({name, done});
    table.setModel(model);
    table.body().setRowHeight(20);
    f.activate();

    wb::TableBody& body = table.body();
    wb::ViewItem* row1 = body.itemAt(1);
    REQUIRE(row1 != nullptr);
    REQUIRE(row1->cells().size() == 2);
    auto* box = dynamic_cast<wb::Checkbox*>(row1->cells()[1].widget);
    REQUIRE(box != nullptr);
    int toggles = 0;
    box->toggled.connect([&](bool) { ++toggles; });
    // Row 1 is part 3 (three parts per row); its "Done" cell is part 5, and the checkbox is that
    // cell's child, with its own description.
    const wb::AccessNode& cell = f.node(idOf(body, 6));
    CHECK(cell.info.role == AccessRole::Cell);
    REQUIRE(cell.children.size() == 1);
    CHECK(cell.children[0] == idOf(*box));
    const wb::AccessNode& boxNode = f.node(idOf(*box));
    CHECK(boxNode.parent == idOf(body, 6));
    CHECK(boxNode.info.role == AccessRole::Checkbox);
    CHECK(boxNode.info.actions.has(AccessAction::Activate));
    CHECK(f.tree().node(idOf(*row1)) == nullptr);  // the row widget is not a node
    // Activate ticks it, as a click does (one toggled).
    REQUIRE_FALSE(box->checked());
    REQUIRE(f.act(idOf(*box), AccessAction::Activate));
    CHECK(box->checked());
    CHECK(toggles == 1);
    // Parked rows' widgets are not nodes: every Checkbox node is under a realised row's cell.
    std::size_t boxes = 0;
    for (const auto& c : body.children()) {
        auto* it = dynamic_cast<wb::ViewItem*>(c.get());
        if (!it || it->cells().size() < 2 || !it->cells()[1].widget) continue;
        const wb::AccessNode* n = f.tree().node(idOf(*it->cells()[1].widget));
        if (!it->visible()) CHECK(n == nullptr);
        else if (n) ++boxes;
    }
    CHECK(boxes == f.node(idOf(body)).children.size());
}

TEST_CASE("a row delegate's content is under its row") {
    Fixture f;
    auto model = std::make_shared<RowsModel>(10);
    auto& list = f.win.root().add<wb::ListView>();
    list.setRowHeight(24);
    list.setDelegate({.create = [](wb::ViewItem& item) -> wb::Widget& { return item.add<wb::Button>("Open"); },
                      .bind = {}});
    list.setModel(model);
    f.activate();
    wb::ViewItem* row2 = list.itemAt(2);
    REQUIRE(row2 != nullptr);
    REQUIRE(row2->content() != nullptr);
    const wb::AccessNode& row = f.node(idOf(list, 3));
    CHECK(row.info.name == "Row 2");
    REQUIRE(row.children.size() == 1);
    CHECK(row.children[0] == idOf(*row2->content()));
    CHECK(f.node(idOf(*row2->content())).info.role == AccessRole::Button);
}

// ---- SetText on rows and cells ----

namespace {

// Texts by row and column. Column 0 cannot be edited, and an empty text is refused.
struct EditCells : wb::ListModel {
    std::vector<std::vector<std::string>> rows{{"a", "1", "x"}, {"b", "2", "y"}, {"c", "3", "z"}};
    std::vector<std::string> commits;
    std::function<void()> inCommit;
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t column) const override { return rows.at(row).at(column); }
    bool canEdit(std::size_t, std::size_t column) const override { return column != 0; }
    std::optional<std::string> commitEdit(std::size_t row, std::size_t column, std::string text) override {
        commits.push_back(text);
        if (inCommit) inCommit();
        if (text.empty()) return "Give it a text";
        rows.at(row).at(column) = std::move(text);
        rowsChanged.emit(row, 1);
        return std::nullopt;
    }
};

// What the tree cannot tell: the answer of an action.
struct BodyActions : wb::TableBody {
    static bool setText(wb::TableBody& b, int part, const std::string& text) {
        return (b.*(&BodyActions::performAccessibilityPartAction))(part, AccessAction::SetText, {text, 0, 0});
    }
};
struct ListActions : wb::ListView {
    using wb::ListView::performAccessibilityPartAction;
    bool setText(int part, const std::string& text) {
        return performAccessibilityPartAction(part, AccessAction::SetText, {text, 0, 0});
    }
};

struct TableFixture : Fixture {
    wb::TableView& table = win.root().add<wb::TableView>();
    wb::TableBody& body = table.body();
    std::shared_ptr<EditCells> model = std::make_shared<EditCells>();
    int started = 0;
    std::vector<bool> ended;
    TableFixture() {
        table.setColumns({{.title = "A", .width = 60}, {.title = "B", .width = 60}, {.title = "C", .width = 60}});
        table.setModel(model);
        table.setEditable(true);
        table.editStarted.connect([this](ItemKey, std::size_t, wb::TextField&) { ++started; });
        table.editEnded.connect([this](ItemKey, std::size_t, bool ok) { ended.push_back(ok); });
        activate();
    }
    // The part of a cell: four parts per row.
    static int part(std::size_t row, std::size_t cell) { return static_cast<int>(row * 4 + 1 + cell); }
    AccessNodeId id(std::size_t row, std::size_t cell) const {
        return idOf(body, static_cast<std::uint32_t>(part(row, cell) + 1));
    }
    bool offers(std::size_t row, std::size_t cell) { return node(id(row, cell)).info.actions.has(AccessAction::SetText); }
    bool hasField() const {
        for (const auto& c : body.children())
            if (dynamic_cast<const wb::TextField*>(c.get())) return true;
        return false;
    }
};

}  // namespace

TEST_CASE("SetText edits a cell without an editor") {
    TableFixture f;
    CHECK_FALSE(f.offers(1, 0));
    CHECK(f.offers(1, 1));
    CHECK_FALSE(f.node(idOf(f.body, 5)).info.actions.has(AccessAction::SetText));  // the row
    REQUIRE(f.act(f.id(1, 1), AccessAction::SetText, "22"));
    CHECK(f.model->rows[1][1] == "22");
    CHECK(f.node(f.id(1, 1)).info.name == "22");
    // Refused, and not editable.
    CHECK_FALSE(BodyActions::setText(f.body, TableFixture::part(1, 1), ""));
    CHECK(f.model->rows[1][1] == "22");
    CHECK(f.model->commits == std::vector<std::string>{"22", ""});
    CHECK_FALSE(BodyActions::setText(f.body, TableFixture::part(1, 0), "q"));
    CHECK_FALSE(BodyActions::setText(f.body, 4, "q"));  // a row
    CHECK_FALSE(f.act(f.id(1, 0), AccessAction::SetText, "q"));
    CHECK(f.model->commits.size() == 2);
    CHECK_FALSE(f.hasField());
    CHECK(f.started == 0);
    CHECK(f.ended.empty());
    // In a sorted table with moved columns it is the cell that is shown there.
    f.table.setSort(0, wb::SortOrder::Descending);
    f.table.moveColumn(2, 0);
    f.frame();
    f.frame();
    CHECK(BodyActions::setText(f.body, TableFixture::part(0, 0), "zz"));
    CHECK(f.model->rows[2][2] == "zz");
    // Neither a disabled table nor one that is not editable offers it.
    f.table.setEnabled(false);
    f.frame();
    CHECK_FALSE(f.offers(0, 0));
    CHECK_FALSE(BodyActions::setText(f.body, TableFixture::part(0, 0), "q"));
    f.table.setEnabled(true);
    f.table.setEditable(false);
    f.table.body().notifyAccessibilityChanged();
    f.frame();
    CHECK_FALSE(f.offers(0, 0));
    CHECK_FALSE(BodyActions::setText(f.body, TableFixture::part(0, 0), "q"));
}

TEST_CASE("SetText on a cell that is open in the editor") {
    TableFixture f;
    REQUIRE(f.table.beginEdit(1, 1));
    f.frame();
    // The editor is under its cell.
    const wb::AccessNode& cell = f.node(f.id(1, 1));
    REQUIRE(cell.children.size() == 1);
    CHECK(f.node(cell.children[0]).info.role == AccessRole::TextField);
    // Refused: it stays open. Another cell: it stays open too.
    CHECK_FALSE(BodyActions::setText(f.body, TableFixture::part(1, 1), ""));
    CHECK(f.table.editing());
    CHECK(BodyActions::setText(f.body, TableFixture::part(1, 2), "other"));
    CHECK(BodyActions::setText(f.body, TableFixture::part(0, 1), "other"));
    CHECK(f.table.editing());
    CHECK(f.ended.empty());
    // Accepted: it is cancelled.
    CHECK(BodyActions::setText(f.body, TableFixture::part(1, 1), "new"));
    CHECK_FALSE(f.table.editing());
    CHECK(f.ended == std::vector<bool>{false});
    CHECK(f.model->rows[1][1] == "new");
    CHECK(f.started == 1);
}

TEST_CASE("SetText while the table is behind its model or another edit is being written") {
    auto model = std::make_shared<EditCells>();
    std::function<void()> handler;
    const wb::ScopedConnection c = model->rowsRemoved.connect([&](std::size_t, std::size_t) {
        if (handler) handler();
    });
    TableFixture f;
    f.table.setModel(model);
    f.frame();
    f.frame();
    bool ran = false;
    handler = [&] {
        ran = true;
        CHECK_FALSE(BodyActions::setText(f.body, TableFixture::part(1, 1), "q"));
        CHECK(model->commits.empty());
    };
    model->rows.erase(model->rows.begin());
    model->rowsRemoved.emit(0, 1);
    CHECK(ran);
    f.frame();
    CHECK(BodyActions::setText(f.body, TableFixture::part(1, 1), "33"));
    CHECK(model->rows[1][1] == "33");
    // From inside commitEdit: neither SetText nor an edit.
    model->inCommit = [&] {
        const auto run = std::exchange(model->inCommit, nullptr);
        CHECK_FALSE(BodyActions::setText(f.body, TableFixture::part(0, 1), "nested"));
        CHECK_FALSE(f.table.beginEdit(0, 1));
        CHECK(run);
    };
    CHECK(BodyActions::setText(f.body, TableFixture::part(1, 1), "44"));
    CHECK(model->commits == std::vector<std::string>{"33", "44"});
    CHECK(f.table.beginEdit(0, 1));
    // A commitEdit that removes the table.
    model->inCommit = [&] { f.table.remove(wb::Transition::Immediate); };
    CHECK(BodyActions::setText(f.body, TableFixture::part(1, 1), "55"));
    CHECK(model->rows[1][1] == "55");
}

TEST_CASE("SetText edits a list's or a tree's row") {
    Fixture f;
    auto names = std::make_shared<wb::StringListModel>(std::vector<std::string>{"one", "two"});
    auto& list = f.win.root().add<ListActions>();
    list.layout().preferred = wb::Size{300, 60};
    list.setModel(names);
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey a = store->add(wb::kRootItem, "a"), b = store->add(wb::kRootItem, "b");
    auto& tree = f.win.root().add<wb::TreeView>();
    tree.layout().preferred = wb::Size{300, 60};
    tree.setModel(store);
    f.activate();
    CHECK_FALSE(f.node(idOf(list, 2)).info.actions.has(AccessAction::SetText));  // not editable yet
    CHECK_FALSE(list.setText(1, "q"));
    list.setEditable(true);
    tree.setEditable(true);
    int ended = 0;
    list.editEnded.connect([&](ItemKey, std::size_t, bool) { ++ended; });
    list.notifyAccessibilityChanged();
    f.frame();
    CHECK(f.act(idOf(list, 2), AccessAction::SetText, "zwei"));
    CHECK(names->at(1) == "zwei");
    CHECK(f.act(idOf(tree, 2), AccessAction::SetText, "B"));
    CHECK(store->text(b, 0) == "B");
    CHECK(store->text(a, 0) == "a");
    CHECK(ended == 0);
    CHECK_FALSE(list.editing());
    REQUIRE(list.beginEdit(1));
    CHECK(list.setText(1, "drei"));
    CHECK_FALSE(list.editing());
    CHECK(ended == 1);
    CHECK(names->at(1) == "drei");
    // A row with a delegate's content is edited there.
    list.setDelegate({.create = [](wb::ViewItem& item) -> wb::Widget& { return item.add<wb::Label>("x"); }, .bind = {}});
    CHECK_FALSE(list.setText(1, "q"));
}

// ---- An action stays on the row it was asked for ----

namespace {

// A request, as a bridge makes it: the node is read first. The next frame runs it.
bool ask(Fixture& f, AccessNodeId id, AccessAction a, const std::string& text = {}) {
    f.tree().node(id);
    return f.ctx.requestAccessibilityAction(id, a, {text, 0, 0});
}

void insertRow(EditCells& m, std::size_t at, const std::string& name) {
    m.rows.insert(m.rows.begin() + static_cast<std::ptrdiff_t>(at), {name, name + "1", name + "2"});
    m.rowsInserted.emit(at, 1);
}
void removeRow(EditCells& m, std::size_t at) {
    m.rows.erase(m.rows.begin() + static_cast<std::ptrdiff_t>(at));
    m.rowsRemoved.emit(at, 1);
}

using Rows = std::vector<std::vector<std::string>>;

// A list or a grid of three names, editable.
template <class View>
struct NamesFixture : Fixture {
    std::shared_ptr<wb::StringListModel> names =
        std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b", "c"});
    View& view = win.root().template add<View>();
    std::vector<ItemKey> activated;
    NamesFixture() {
        view.setModel(names);
        view.setEditable(true);
        view.activated.connect([this](ItemKey k) { activated.push_back(k); });
        activate();
    }
    AccessNodeId id(std::uint32_t row) const { return idOf(view, row + 1); }
    std::vector<std::string> all() const {
        std::vector<std::string> out;
        for (std::size_t i = 0; i < names->rowCount(); ++i) out.push_back(names->at(i));
        return out;
    }
};

using Names = std::vector<std::string>;

template <class View>
void checkNamesView() {
    {
        // An insert, a move and a removal after the requests.
        NamesFixture<View> f;
        REQUIRE(ask(f, f.id(1), AccessAction::SetText, "B"));
        REQUIRE(ask(f, f.id(2), AccessAction::Activate));
        REQUIRE(ask(f, f.id(2), AccessAction::Focus));
        f.names->insert(0, "0");
        f.names->move(3, 1, 1);  // c before a
        f.frame();
        CHECK(f.all() == Names{"0", "c", "a", "B"});
        CHECK(f.activated == std::vector<ItemKey>{1});
        CHECK(f.view.current() == std::optional<ItemKey>{1});
        f.names->remove(0);
        f.frame();
        REQUIRE(ask(f, f.id(2), AccessAction::SetText, "BB"));
        f.names->remove(0);
        f.frame();
        CHECK(f.all() == Names{"a", "BB"});
    }
    {
        // Its row went, and another took its place.
        NamesFixture<View> f;
        REQUIRE(ask(f, f.id(1), AccessAction::SetText, "B"));
        REQUIRE(ask(f, f.id(1), AccessAction::Activate));
        f.names->remove(1);
        f.names->insert(1, "new");
        f.frame();
        CHECK(f.all() == Names{"a", "new", "c"});
        CHECK(f.activated.empty());
    }
    {
        // The rows were reset, or another model came.
        NamesFixture<View> f;
        REQUIRE(ask(f, f.id(1), AccessAction::SetText, "B"));
        f.names->setRows({"x", "y", "z"});
        f.frame();
        CHECK(f.all() == Names{"x", "y", "z"});
        REQUIRE(ask(f, f.id(1), AccessAction::SetText, "B"));
        const auto old = f.names;
        f.names = std::make_shared<wb::StringListModel>(Names{"p", "q", "r"});
        f.view.setModel(f.names);
        f.frame();
        CHECK(f.all() == Names{"p", "q", "r"});
        CHECK(old->at(1) == "y");
    }
    {
        // A handler that runs before the view's inserts again: the view hears that change first.
        auto names = std::make_shared<wb::StringListModel>(Names{"a", "b", "c"});
        bool nested = false;
        const wb::ScopedConnection c = names->rowsInserted.connect([&](std::size_t, std::size_t) {
            if (!std::exchange(nested, true)) names->insert(0, "00");
        });
        NamesFixture<View> f;
        f.names = names;
        f.view.setModel(names);
        f.frame();
        f.frame();
        REQUIRE(ask(f, f.id(1), AccessAction::SetText, "B"));
        names->insert(2, "0");
        f.frame();
        CHECK(f.all() == Names{"00", "a", "B", "0", "c"});
    }
    {
        // A signal that never reached the view: nothing says where its row went.
        auto names = std::make_shared<wb::StringListModel>(Names{"a", "b", "c"});
        bool fail = false;
        const wb::ScopedConnection c = names->rowsInserted.connect([&](std::size_t, std::size_t) {
            if (std::exchange(fail, false)) throw 1;
        });
        NamesFixture<View> f;
        f.names = names;
        f.view.setModel(names);
        f.frame();
        f.frame();
        REQUIRE(ask(f, f.id(1), AccessAction::SetText, "B"));
        REQUIRE(ask(f, f.id(1), AccessAction::Activate));
        fail = true;
        CHECK_THROWS(names->insert(0, "0"));
        f.frame();
        f.frame();
        CHECK(f.all() == Names{"0", "a", "b", "c"});
        CHECK(f.activated.empty());
        REQUIRE(ask(f, f.id(2), AccessAction::SetText, "B"));
        f.frame();
        CHECK(f.all() == Names{"0", "a", "B", "c"});
    }
    {
        // Refused until the tree has described the change, on screen or not.
        NamesFixture<View> f;
        f.names->insert(0, "0");
        CHECK_FALSE(ask(f, f.id(1), AccessAction::SetText, "B"));
        CHECK_FALSE(ask(f, f.id(3), AccessAction::Activate));
        CHECK(ask(f, idOf(f.view), AccessAction::Focus));  // the view itself is no row
        f.frame();
        CHECK(f.all() == Names{"0", "a", "b", "c"});
        CHECK(ask(f, f.id(2), AccessAction::SetText, "B"));
        f.names->set(0, "00");  // a text says nothing about where rows are
        CHECK(ask(f, f.id(3), AccessAction::SetText, "C"));
        f.frame();
        CHECK(f.all() == Names{"00", "a", "B", "C"});
    }
    {
        // The view went.
        NamesFixture<View> f;
        REQUIRE(ask(f, f.id(1), AccessAction::SetText, "B"));
        f.view.remove(wb::Transition::Immediate);
        f.frame();
        CHECK(f.all() == Names{"a", "b", "c"});
    }
}

}  // namespace

TEST_CASE("an accessibility action stays on the list row it was asked for") { checkNamesView<wb::ListView>(); }

TEST_CASE("an accessibility action stays on the grid item it was asked for") { checkNamesView<wb::GridView>(); }

TEST_CASE("an accessibility action stays on the tree row it was asked for") {
    Fixture f;
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey a = store->add(wb::kRootItem, "a");
    const ItemKey a1 = store->add(a, "a1");
    const ItemKey b = store->add(wb::kRootItem, "b");
    const ItemKey b1 = store->add(b, "b1");
    const ItemKey c = store->add(wb::kRootItem, "c");
    auto& tree = f.win.root().add<wb::TreeView>();
    tree.setModel(store);
    tree.setEditable(true);
    std::vector<ItemKey> activated;
    tree.activated.connect([&](ItemKey k) { activated.push_back(k); });
    f.activate();
    // Rows a, b, c. An item moves in front of them.
    REQUIRE(ask(f, idOf(tree, 2), AccessAction::SetText, "B"));
    REQUIRE(ask(f, idOf(tree, 2), AccessAction::Expand));
    REQUIRE(ask(f, idOf(tree, 2), AccessAction::Activate));
    store->move(c, wb::kRootItem, 0);
    f.frame();
    CHECK(store->text(b, 0) == "B");
    CHECK(store->text(a, 0) == "a");
    CHECK(tree.isExpanded(b));
    CHECK_FALSE(tree.isExpanded(a));
    CHECK(activated == std::vector<ItemKey>{b});
    f.frame();
    // Rows c, a, b, b1. The first of two requests in one update opens a row above the second.
    REQUIRE(ask(f, idOf(tree, 2), AccessAction::Expand));
    REQUIRE(ask(f, idOf(tree, 3), AccessAction::Collapse));
    REQUIRE(ask(f, idOf(tree, 1), AccessAction::SetText, "C"));
    f.frame();
    CHECK(tree.isExpanded(a));
    CHECK_FALSE(tree.isExpanded(b));
    CHECK(store->text(c, 0) == "C");
    f.frame();
    // Rows c, a, a1, b. Refused before the tree has described a change.
    tree.expand(b);
    CHECK_FALSE(ask(f, idOf(tree, 3), AccessAction::SetText, "no"));
    f.frame();
    f.frame();
    // Its row is hidden, and then its item removed.
    REQUIRE(ask(f, idOf(tree, 3), AccessAction::SetText, "no"));
    tree.collapse(a);
    f.frame();
    CHECK(store->text(a1, 0) == "a1");
    f.frame();
    REQUIRE(ask(f, idOf(tree, 4), AccessAction::SetText, "no"));  // b1
    store->remove(b1);
    f.frame();
    CHECK(store->text(b, 0) == "B");
    f.frame();
    // Another model with the same ids.
    REQUIRE(ask(f, idOf(tree, 1), AccessAction::SetText, "no"));
    auto other = std::make_shared<wb::TreeStore>();
    for (const char* name : {"p", "q", "r", "s", "t"}) other->add(wb::kRootItem, name);
    tree.setModel(other);
    f.frame();
    CHECK(other->text(c, 0) == "t");
    CHECK(store->text(c, 0) == "C");
    f.frame();
    REQUIRE(ask(f, idOf(tree, 1), AccessAction::SetText, "no"));
    tree.remove(wb::Transition::Immediate);
    f.frame();
    CHECK(other->text(a, 0) == "p");
}

TEST_CASE("SetText stays on the table cell it was asked for") {
    SUBCASE("a row is inserted") {
        TableFixture f;
        REQUIRE(ask(f, f.id(1, 1), AccessAction::SetText, "FOR-B"));
        insertRow(*f.model, 0, "0");
        f.frame();
        CHECK(f.model->rows == Rows{{"0", "01", "02"}, {"a", "1", "x"}, {"b", "FOR-B", "y"}, {"c", "3", "z"}});
    }
    SUBCASE("two in one update, the first of which sorts the rows") {
        TableFixture f;
        f.table.setSort(1, wb::SortOrder::Ascending);
        f.frame();
        f.frame();
        REQUIRE(ask(f, f.id(0, 1), AccessAction::SetText, "9"));
        REQUIRE(ask(f, f.id(1, 2), AccessAction::SetText, "FOR-B"));
        f.frame();
        CHECK(f.model->rows == Rows{{"a", "9", "x"}, {"b", "2", "FOR-B"}, {"c", "3", "z"}});
    }
    SUBCASE("the sort is reversed, and rows come and go in a sorted table") {
        TableFixture f;
        f.table.setSort(1, wb::SortOrder::Ascending);
        f.frame();
        f.frame();
        REQUIRE(ask(f, f.id(0, 2), AccessAction::SetText, "FOR-A"));
        f.table.setSort(1, wb::SortOrder::Descending);
        insertRow(*f.model, 0, "0");
        removeRow(*f.model, 2);
        f.frame();
        CHECK(f.model->rows == Rows{{"0", "01", "02"}, {"a", "1", "FOR-A"}, {"c", "3", "z"}});
    }
    SUBCASE("its column moves, and others are hidden") {
        TableFixture f;
        REQUIRE(ask(f, f.id(1, 1), AccessAction::SetText, "FOR-B"));
        f.table.moveColumn(1, 2);
        f.table.setColumnVisible(0, false);
        f.frame();
        CHECK(f.model->rows == Rows{{"a", "1", "x"}, {"b", "FOR-B", "y"}, {"c", "3", "z"}});
        f.frame();
        // Two cells in a row now, C and B.
        const AccessNodeId second = idOf(f.body, 3 + 3);
        REQUIRE(f.node(second).info.name == "FOR-B");
        REQUIRE(ask(f, second, AccessAction::SetText, "2"));
        f.table.setColumnVisible(0, true);
        f.frame();
        CHECK(f.model->rows == Rows{{"a", "1", "x"}, {"b", "2", "y"}, {"c", "3", "z"}});
    }
    SUBCASE("its column, its row, the model or the table goes") {
        const Rows before{{"a", "1", "x"}, {"b", "2", "y"}, {"c", "3", "z"}};
        TableFixture f;
        REQUIRE(ask(f, f.id(1, 1), AccessAction::SetText, "no"));
        f.table.setColumnVisible(1, false);
        f.frame();
        CHECK(f.model->rows == before);
        f.table.setColumnVisible(1, true);
        f.frame();
        f.frame();
        REQUIRE(ask(f, f.id(1, 1), AccessAction::SetText, "no"));
        f.table.setColumns({{.title = "A", .width = 60}, {.title = "B", .width = 60}, {.title = "C", .width = 60}});
        f.frame();
        CHECK(f.model->rows == before);
        f.frame();
        REQUIRE(ask(f, f.id(1, 1), AccessAction::SetText, "no"));
        const auto old = f.model;
        f.model = std::make_shared<EditCells>();
        f.table.setModel(f.model);
        f.frame();
        CHECK(f.model->rows == before);
        CHECK(old->rows == before);
        f.frame();
        REQUIRE(ask(f, f.id(1, 1), AccessAction::SetText, "no"));
        removeRow(*f.model, 1);
        f.frame();
        CHECK(f.model->rows == Rows{before[0], before[2]});
        f.frame();
        REQUIRE(ask(f, f.id(1, 1), AccessAction::SetText, "no"));
        f.table.remove(wb::Transition::Immediate);
        f.frame();
        CHECK(f.model->rows == Rows{before[0], before[2]});
    }
    SUBCASE("refused until the change is described") {
        TableFixture f;
        const auto refused = [&] {
            const bool no = !ask(f, f.id(1, 1), AccessAction::SetText, "no");
            f.frame();
            f.frame();
            return no;
        };
        insertRow(*f.model, 0, "0");
        CHECK(refused());
        f.table.moveColumn(1, 2);
        CHECK(refused());
        f.table.moveColumn(2, 1);
        f.frame();
        f.table.setSort(0, wb::SortOrder::Descending);
        CHECK(refused());
        f.table.setColumnVisible(0, false);
        f.table.setColumnVisible(0, true);
        CHECK(refused());
        REQUIRE(ask(f, f.id(1, 1), AccessAction::SetText, "yes"));  // c, b, a, 0
        f.frame();
        CHECK(f.model->rows[2] == std::vector<std::string>{"b", "yes", "y"});
        CHECK(f.model->commits == std::vector<std::string>{"yes"});
    }
}

TEST_CASE("Activate and Focus stay on the table row they were asked for") {
    TableFixture f;
    std::vector<ItemKey> activated;
    f.body.activated.connect([&](ItemKey k) { activated.push_back(k); });
    REQUIRE(ask(f, idOf(f.body, 5), AccessAction::Activate));
    REQUIRE(ask(f, idOf(f.body, 5), AccessAction::Focus));
    insertRow(*f.model, 0, "0");
    f.table.setSort(0, wb::SortOrder::Descending);
    f.table.setColumnVisible(2, false);
    f.frame();
    CHECK(activated == std::vector<ItemKey>{2});
    CHECK(f.body.current() == std::optional<ItemKey>{2});
}

TEST_CASE("an action read before the rows or columns changed is refused") {
    const auto readAt = [](Fixture& f, AccessNodeId id) { return f.node(id).partsChange; };
    TableFixture f;
    const AccessNodeId cell = f.id(1, 1);
    const auto asked = [&](std::uint64_t at, const char* text) {
        return f.ctx.requestAccessibilityAction(cell, AccessAction::SetText, {text, 0, 0}, at);
    };
    std::uint64_t read = readAt(f, cell);
    CHECK(read == f.node(idOf(f.body)).partsChange);
    REQUIRE(asked(read, "one"));
    f.frame();
    CHECK(f.model->rows[1][1] == "one");
    CHECK(readAt(f, cell) == read);  // a text is no change of the rows
    const auto stale = [&] {
        f.frame();
        f.frame();
        const bool refused = !asked(read, "no");
        read = readAt(f, cell);
        return refused;
    };
    insertRow(*f.model, 0, "0");
    CHECK(stale());
    f.table.moveColumn(1, 2);
    CHECK(stale());
    f.table.setSort(0, wb::SortOrder::Descending);
    CHECK(stale());
    f.frame();
    CHECK(f.model->commits == std::vector<std::string>{"one"});
    // The number does not matter for the widget itself.
    CHECK(f.ctx.requestAccessibilityAction(idOf(f.body), AccessAction::Focus, {}, read + 1));
    // An off-screen row, described on demand, has the counter too.
    NamesFixture<wb::ListView> l;
    l.names->setRows(std::vector<std::string>(500, "row"));
    l.frame();
    l.frame();
    const std::uint64_t far = readAt(l, l.id(400));
    CHECK(far != 0);
    CHECK(l.ctx.requestAccessibilityAction(l.id(400), AccessAction::SetText, {"far", 0, 0}, far));
    l.frame();
    CHECK(l.names->at(400) == "far");
}

TEST_CASE("an action on a table header's section stays on its column") {
    TableFixture f;
    wb::TableHeader& header = f.table.header();
    std::vector<std::string> sorted;
    f.table.sortChanged.connect([&](std::size_t c, wb::SortOrder) { sorted.push_back(f.table.column(c).title); });
    f.table.setSortingEnabled(true);
    f.frame();
    f.frame();
    const auto section = [&](std::uint32_t v) { return idOf(header, v + 1); };
    const auto drain = [&] {
        f.frame();
        f.frame();
        return std::exchange(sorted, {});
    };
    using Titles = std::vector<std::string>;

    REQUIRE(ask(f, section(1), AccessAction::Activate));  // B
    f.table.moveColumn(1, 2);
    CHECK(drain() == Titles{"B"});  // A, C, B
    REQUIRE(ask(f, section(1), AccessAction::Activate));  // C
    f.table.setColumnVisible(0, false);
    CHECK(drain() == Titles{"C"});
    // It is hidden, or gone, by then.
    REQUIRE(ask(f, section(0), AccessAction::Activate));
    f.table.setColumnVisible(1, false);
    CHECK(drain().empty());
    REQUIRE(ask(f, section(0), AccessAction::Activate));
    f.table.setSort(0, wb::SortOrder::Unsorted);
    sorted.clear();
    f.table.setColumns({{.title = "D", .width = 60}, {.title = "E", .width = 60}});
    CHECK(drain().empty());

    // Refused until a change is described, and with a number read before it. A row is no change.
    const std::uint64_t read = f.node(section(0)).partsChange;
    insertRow(*f.model, 0, "0");
    f.frame();
    f.frame();
    CHECK(f.node(section(0)).partsChange == read);
    f.table.moveColumn(0, 1);
    CHECK_FALSE(ask(f, section(0), AccessAction::Activate));
    f.frame();
    f.frame();
    CHECK_FALSE(f.ctx.requestAccessibilityAction(section(0), AccessAction::Activate, {}, read));
    CHECK(ask(f, section(0), AccessAction::Activate));
    CHECK(drain() == Titles{"E"});
}

TEST_CASE("rows are described again after a sort that threw") {
    TableFixture f;
    bool fail = false;
    f.table.setColumns({{.title = "A",
                         .width = 60,
                         .less = [&](std::size_t a, std::size_t b) {
                             if (fail) throw std::runtime_error("less");
                             return f.model->rows.at(a)[0] < f.model->rows.at(b)[0];
                         }},
                        {.title = "B", .width = 60},
                        {.title = "C", .width = 60}});
    f.table.setSort(0, wb::SortOrder::Descending);  // c, b, a
    f.frame();
    f.frame();
    const auto change = [&](const std::function<void()>& what) {
        fail = true;
        bool threw = false;
        const auto guarded = [&](const std::function<void()>& run) {
            try {
                run();
            } catch (const std::runtime_error&) {
                threw = true;
            }
        };
        guarded(what);
        for (int i = 0; i < 3; ++i) guarded([&] { f.frame(); });
        fail = false;
        CHECK(threw);
    };
    // The text a row shows is the text of the row an action on it reaches.
    const auto writes = [&](std::size_t row, const std::string& text) {
        const std::string name = f.node(f.id(row, 0)).info.name;
        REQUIRE(ask(f, f.id(row, 1), AccessAction::SetText, text));
        f.frame();
        const auto& rows = f.model->rows;
        const auto at = std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return r[1] == text; });
        REQUIRE(at != rows.end());
        CHECK((*at)[0] == name);
        f.frame();
    };
    change([&] { insertRow(*f.model, 0, "d"); });
    CHECK(f.body.count() == 4);
    for (std::size_t i = 0; i < 4; ++i) writes(i, "in" + std::to_string(i));
    change([&] { removeRow(*f.model, 2); });
    CHECK(f.body.count() == 3);
    for (std::size_t i = 0; i < 3; ++i) writes(i, "out" + std::to_string(i));
    // The next change sorts.
    insertRow(*f.model, 0, "e");
    f.frame();
    f.frame();
    CHECK(f.node(f.id(0, 0)).info.name == "e");
    CHECK(f.node(f.id(1, 0)).info.name == "d");
}

TEST_CASE("a table stays sorted when a handler of a reset throws") {
    TableFixture f;
    f.table.setSort(0, wb::SortOrder::Descending);  // c, b, a
    f.frame();
    f.body.setCurrent(0);
    bool fail = true;
    f.body.currentChanged.connect([&](std::optional<ItemKey>) {
        if (fail) throw std::runtime_error("handler");
    });
    const auto shown = [&] {
        std::string out;
        for (std::size_t i = 0; i < f.body.count(); ++i) out += f.model->rows.at(f.body.keyOfIndex(i).value())[0];
        return out;
    };
    f.model->rows.push_back({"d", "4", "w"});
    CHECK_THROWS_AS(f.model->reset.emit(), std::runtime_error);
    fail = false;
    CHECK(f.table.sortOrder() == wb::SortOrder::Descending);
    CHECK(shown() == "dcba");
    insertRow(*f.model, 0, "e");
    f.frame();
    CHECK(shown() == "edcba");
}

// AccessBinding: what an element of macOS or iOS stands for, however long ago it was read.
struct Bound : wb::detail::AccessBinding {
    Fixture& f;
    std::string name;  // as read
    Bound(Fixture& fixture, AccessNodeId id) : f(fixture) { read(id); }
    void read(AccessNodeId id) {
        name = f.node(id).info.name;
        bind(f.ctx, id);
    }
    std::string now() const {
        wb::AccessInfo info;
        return describe(f.ctx, info) ? info.name : "gone";
    }
    bool write(const std::string& text) const {
        const bool asked = request(f.ctx, AccessAction::SetText, {text, 0, 0});
        f.frame();
        f.frame();
        return asked;
    }
};

TEST_CASE("a bound cell is followed through every change of the rows and columns") {
    TableFixture f;
    f.table.setSort(0, wb::SortOrder::Ascending);
    f.frame();
    f.frame();
    const Bound b(f, f.id(1, 1));     // row b, column B
    const Bound same(f, f.id(1, 1));  // another element on it
    const Bound c(f, f.id(1, 2));     // the same row, column C
    CHECK(b.name == "2");
    const auto rowB = [&] {
        for (const auto& row : f.model->rows)
            if (row[0] == "b") return row;
        return std::vector<std::string>{};
    };
    int step = 0;
    // Acts before the change is described, and again after.
    const auto follows = [&] {
        CAPTURE(step);
        CHECK(b.now() == rowB().at(1));
        const std::string first = "B" + std::to_string(++step), second = "C" + std::to_string(step);
        CHECK(b.write(first));
        CHECK(rowB().at(1) == first);
        CHECK(c.write(second));
        CHECK(rowB().at(2) == second);
        CHECK(same.now() == first);
        // Nothing else was written.
        for (const auto& row : f.model->rows)
            if (row[0] != "b") CHECK((row[1] + row[2]).find_first_of("BC") == std::string::npos);
    };
    follows();
    insertRow(*f.model, 3, "z");  // below
    follows();
    for (int i = 0; i < 3; ++i) {
        insertRow(*f.model, 0, "0");  // above
        f.frame();
    }
    follows();
    f.table.setSort(0, wb::SortOrder::Descending);
    follows();
    f.table.setSort(0, wb::SortOrder::Unsorted);
    follows();
    std::rotate(f.model->rows.begin(), f.model->rows.end() - 1, f.model->rows.end());
    f.model->rowsMoved.emit(f.model->rows.size() - 1, 1, 0);
    follows();
    f.table.moveColumn(1, 2);
    follows();
    f.table.setColumnVisible(0, false);
    follows();
    f.table.setColumnVisible(0, true);
    // A change made while another is announced, by a handler that hears it first or last.
    {
        bool once = true;
        const wb::ScopedConnection nested = f.model->rowsInserted.connect([&](std::size_t, std::size_t) {
            if (!std::exchange(once, false)) return;
            removeRow(*f.model, 0);
            insertRow(*f.model, 1, "n");
        });
        insertRow(*f.model, 0, "m");
        follows();
    }
    // Its column is hidden: refused until it is shown.
    f.table.setColumnVisible(1, false);
    CHECK_FALSE(c.write("no"));
    f.table.setColumnVisible(1, true);
    follows();
    // The row goes, and one that reads the same comes in its place.
    const auto was = rowB();
    std::size_t at = 0;
    while (f.model->rows[at][0] != "b") ++at;
    removeRow(*f.model, at);
    f.model->rows.insert(f.model->rows.begin() + static_cast<std::ptrdiff_t>(at), was);
    f.model->rowsInserted.emit(at, 1);
    CHECK(b.now() == "gone");
    CHECK_FALSE(b.write("no"));
    CHECK_FALSE(c.write("no"));
    CHECK(rowB() == was);
    CHECK_FALSE(b.node(f.ctx));
}

TEST_CASE("a bound part is what was read last") {
    NamesFixture<wb::ListView> f;
    Bound b(f, f.id(1));
    f.names->insert(0, "0");
    f.frame();
    CHECK(b.now() == "b");
    b.read(f.id(1));
    CHECK(b.name == "a");
    f.names->insert(0, "-");
    // Read again before the change is described: the text is the old description's, and so is the row.
    b.read(f.id(1));
    CHECK(b.name == "a");
    CHECK(b.write("A"));
    CHECK(f.all() == Names{"-", "0", "A", "b", "c"});
    // Not bound since that description: nothing it could mean is safe.
    f.names->insert(0, "+");
    Bound fresh(f, f.id(1));
    CHECK(fresh.name == "0");
    CHECK_FALSE(fresh.write("no"));
    fresh.read(f.id(1));
    CHECK(fresh.write("one"));
    CHECK(f.all() == Names{"+", "one", "0", "A", "b", "c"});
    // The view itself.
    Bound view(f, idOf(f.view));
    f.names->insert(0, "x");
    CHECK(view.request(f.ctx, AccessAction::Focus));
    f.frame();
    CHECK(f.view.hasFocus());
    // Its row no longer takes the action.
    f.view.setEditable(false);
    CHECK(fresh.now() == "one");
    CHECK_FALSE(fresh.write("no"));
}

TEST_CASE("a bound part is gone with its rows, model, view, window and tree") {
    SUBCASE("reset, and another model") {
        NamesFixture<wb::ListView> f;
        Bound b(f, f.id(1));
        f.names->setRows({"a", "b", "c"});
        CHECK_FALSE(b.write("no"));
        b.read(f.id(1));
        const auto old = f.names;
        f.names = std::make_shared<wb::StringListModel>(Names{"a", "b", "c"});
        f.view.setModel(f.names);
        CHECK_FALSE(b.write("no"));
        CHECK(f.all() == Names{"a", "b", "c"});
        CHECK(old->at(1) == "b");
    }
    SUBCASE("the view, the tree") {
        NamesFixture<wb::ListView> f;
        const Bound b(f, f.id(1));
        f.ctx.setScreenReaderActive(false);
        CHECK_FALSE(b.write("no"));
        f.ctx.setScreenReaderActive(true);
        CHECK(b.write("B"));
        // Asked, then destroyed before it runs.
        CHECK(b.request(f.ctx, AccessAction::SetText, {"no", 0, 0}));
        f.view.remove(wb::Transition::Immediate);
        CHECK_FALSE(b.write("no"));
        CHECK(b.now() == "gone");
        CHECK(f.all() == Names{"a", "B", "c"});
    }
    SUBCASE("the window, and the Context") {
        wb::detail::AccessBinding kept;
        {
            Fixture f;
            wb::Window& other = f.ctx.createWindow({.size{200, 100}});
            auto& list = other.root().add<wb::ListView>();
            const auto names = std::make_shared<wb::StringListModel>(Names{"a", "b"});
            list.setModel(names);
            list.setEditable(true);
            f.activate();
            kept.bind(f.ctx, idOf(list, 2));
            REQUIRE(kept.node(f.ctx));
            f.ctx.destroyWindow(other);
            CHECK_FALSE(kept.request(f.ctx, AccessAction::SetText, {"no", 0, 0}));
            f.frame();
            CHECK_FALSE(kept.node(f.ctx));
            CHECK(names->at(1) == "b");
        }
        // Released after everything.
    }
}

TEST_CASE("a bound part of a tree and of a table header") {
    Fixture f;
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey a = store->add(wb::kRootItem, "a"), b = store->add(wb::kRootItem, "b");
    auto& tree = f.win.root().add<wb::TreeView>();
    tree.setModel(store);
    tree.setEditable(true);
    f.activate();
    const Bound row(f, idOf(tree, 2));
    REQUIRE(row.name == "b");
    store->add(a, "a1");
    tree.expand(a);
    f.frame();
    f.frame();
    CHECK(row.write("B"));
    CHECK(store->text(b, 0) == "B");

    TableFixture t;
    std::vector<std::string> sorted;
    t.table.sortChanged.connect([&](std::size_t c, wb::SortOrder) { sorted.push_back(t.table.column(c).title); });
    t.frame();
    t.frame();
    const Bound header(t, idOf(t.table.header(), 2));
    REQUIRE(header.name == "B");
    t.table.moveColumn(1, 2);
    t.frame();
    t.table.moveColumn(0, 1);
    CHECK(header.request(t.ctx, AccessAction::Activate));
    t.frame();
    CHECK(sorted == std::vector<std::string>{"B"});
    t.table.setColumnVisible(2, false);
    CHECK_FALSE(header.request(t.ctx, AccessAction::Activate));
}

TEST_CASE("the text of a SetText on a row or cell is one line") {
    TableFixture f;
    REQUIRE(f.act(f.id(1, 1), AccessAction::SetText, "one\r\ntwo\tthree\x01"));
    CHECK(f.model->rows[1][1] == "one  two three");
    NamesFixture<wb::ListView> l;
    REQUIRE(l.act(l.id(1), AccessAction::SetText, "one\ntwo"));
    CHECK(l.names->at(1) == "one two");
    // As the editor's field makes it.
    wb::TextField field;
    field.setText("one\r\ntwo\tthree\x01");
    CHECK(field.text() == f.model->rows[1][1]);
}

// ---- The text a SetText replaces ----

namespace {

// Shows "name  (kind)"; `name` is what is edited. An empty one shows as "(unnamed)".
struct ShownNames : wb::ListModel {
    std::vector<std::string> names{"Play", ""};
    std::vector<std::string> kinds{"  (Button)", "(unnamed)"};
    bool editable = true;
    mutable int asked = 0;
    std::size_t rowCount() const override { return names.size(); }
    std::string text(std::size_t row, std::size_t) const override { return names.at(row) + kinds.at(row); }
    bool canEdit(std::size_t, std::size_t) const override { return editable; }
    std::optional<std::string> editText(std::size_t row, std::size_t) const override {
        ++asked;
        return names.at(row);
    }
    std::optional<std::string> commitEdit(std::size_t row, std::size_t, std::string text) override {
        names.at(row) = std::move(text);
        rowsChanged.emit(row, 1);
        return std::nullopt;
    }
};

}  // namespace

TEST_CASE("a row or cell tells the text a SetText replaces when it shows another") {
    Fixture f;
    const auto model = std::make_shared<ShownNames>();
    auto& list = f.win.root().add<wb::ListView>();
    auto& table = f.win.root().add<wb::TableView>();
    for (wb::Widget* w : std::initializer_list<wb::Widget*>{&list, &table}) w->layout().preferred = wb::Size{300, 80};
    table.setColumns({{.title = "A", .width = 100}});
    list.setModel(model);
    table.setModel(model);
    f.activate();
    const auto ids = [&](std::uint32_t row) {
        return std::vector<AccessNodeId>{idOf(list, row + 1), idOf(table.body(), row * 2 + 2)};
    };
    for (const AccessNodeId id : ids(0)) CHECK_FALSE(f.node(id).info.editText);  // not editable: not asked
    CHECK(model->asked == 0);
    list.setEditable(true);
    table.setEditable(true);
    list.notifyAccessibilityChanged();
    table.body().notifyAccessibilityChanged();
    f.frame();
    for (const AccessNodeId id : ids(0)) {
        const wb::AccessInfo& info = f.node(id).info;
        CHECK(info.name == "Play  (Button)");
        CHECK(info.value.empty());  // it would be spoken after the name
        CHECK(info.editText == "Play");
    }
    for (const AccessNodeId id : ids(1)) {
        CHECK(f.node(id).info.name == "(unnamed)");
        CHECK(f.node(id).info.editText == "");
    }
    // A SetText replaces that text whole.
    REQUIRE(f.act(ids(0)[0], AccessAction::SetText, "Start"));
    f.frame();
    CHECK(model->names[0] == "Start");
    for (const AccessNodeId id : ids(0)) {
        CHECK(f.node(id).info.name == "Start  (Button)");
        CHECK(f.node(id).info.editText == "Start");
    }
    // Shown as it is edited: nothing to tell.
    model->kinds[0].clear();
    model->rowsChanged.emit(0, 1);
    f.frame();
    for (const AccessNodeId id : ids(0)) CHECK_FALSE(f.node(id).info.editText);
}

TEST_CASE("a change of the text a SetText replaces alone is a change of the value") {
    Fixture f;
    const auto model = std::make_shared<ShownNames>();
    auto& list = f.win.root().add<wb::ListView>();
    list.layout().preferred = wb::Size{300, 80};
    list.setModel(model);
    list.setEditable(true);
    f.activate();
    f.bridge.events.clear();
    model->names[0] = "Pla";
    model->kinds[0] = "y  (Button)";
    model->rowsChanged.emit(0, 1);
    f.frame();
    CHECK(f.node(idOf(list, 1)).info.editText == "Pla");
    CHECK(std::ranges::count_if(f.bridge.events, [&](const auto& e) {
              return e.kind == wb::AccessEvent::Kind::ValueChanged && e.node == idOf(list, 1);
          }) == 1);
}

TEST_CASE("a part whose description reads other parts is still the one asked for") {
    struct Asking : RowsModel {
        using RowsModel::RowsModel;
        std::function<void()> ask;
        bool canEdit(std::size_t, std::size_t) const override {
            if (ask) ask();
            return true;
        }
    };
    Fixture f;
    const auto model = std::make_shared<Asking>(1000);
    auto& list = f.win.root().add<wb::ListView>();
    list.setModel(model);
    list.setEditable(true);
    f.activate();
    int depth = 0;
    bool boom = false;
    std::vector<const wb::AccessNode*> inner;
    model->ask = [&] {
        if (depth == 3) {
            if (boom) throw std::runtime_error("app");
            return;
        }
        ++depth;
        inner.push_back(f.tree().node(idOf(list, static_cast<std::uint32_t>(500 + depth))));
        --depth;
    };
    SUBCASE("each its own") {
        const wb::AccessNode* const n = f.tree().node(idOf(list, 401));
        REQUIRE(n);
        CHECK(n->id == idOf(list, 401));
        CHECK(n->info.name == "Row 400");
        REQUIRE(inner.size() == 3);
        for (const wb::AccessNode* x : inner) {
            REQUIRE(x);
            CHECK(x->id.part > 500);
            CHECK(x->info.name == "Row " + std::to_string(x->id.part - 1));
        }
    }
    SUBCASE("one that throws is described again") {
        boom = true;
        CHECK_THROWS_AS((void)f.tree().node(idOf(list, 401)), std::runtime_error);
        model->ask = {};
        const wb::AccessNode* const n = f.tree().node(idOf(list, 401));
        REQUIRE(n);
        CHECK(n->id == idOf(list, 401));
        CHECK(n->info.name == "Row 400");
    }
}

// ---- Disabled rows ----

TEST_CASE("a disabled row is told as disabled and takes no action") {
    Fixture f;
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b", "c"});
    auto& list = f.win.root().add<wb::ListView>();
    list.setRowHeight(20).setEditable(true).setModel(model);
    int activated = 0;
    list.onActivated([&](ItemKey) { ++activated; });
    model->setEnabled(1, false);
    f.activate();
    CHECK_FALSE(f.node(idOf(list, 1)).info.states.disabled);
    CHECK(f.node(idOf(list, 1)).info.actions.has(AccessAction::SetText));
    const wb::AccessInfo& off = f.node(idOf(list, 2)).info;
    CHECK(off.states.disabled);
    for (const AccessAction a : {AccessAction::Activate, AccessAction::Focus, AccessAction::SetText, AccessAction::Edit}) {
        CHECK_FALSE(off.actions.has(a));
        f.act(idOf(list, 2), a, "x");
    }
    CHECK(activated == 0);
    CHECK_FALSE(list.current());
    CHECK_FALSE(list.editing());
    CHECK(model->at(1) == "b");
    model->setEnabled(1, true);
    f.frame();
    f.frame();
    CHECK_FALSE(f.node(idOf(list, 2)).info.states.disabled);
}

TEST_CASE("a disabled tree item still expands for a screen reader") {
    Fixture f;
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey a = store->add(wb::kRootItem, "a");
    store->add(a, "a1");
    store->setEnabled(a, false);
    auto& tree = f.win.root().add<wb::TreeView>();
    tree.setModel(store);
    f.activate();
    CHECK(f.node(idOf(tree, 1)).info.states.disabled);
    CHECK_FALSE(f.node(idOf(tree, 1)).info.actions.has(AccessAction::Activate));
    REQUIRE(f.node(idOf(tree, 1)).info.actions.has(AccessAction::Expand));
    CHECK(f.act(idOf(tree, 1), AccessAction::Expand));
    CHECK(tree.isExpanded(a));
    CHECK(f.act(idOf(tree, 1), AccessAction::Collapse));
    CHECK_FALSE(tree.isExpanded(a));
}

TEST_CASE("the cells of a table's disabled row are told as disabled and take no text") {
    Fixture f;
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b"});
    auto& table = f.win.root().add<wb::TableView>();
    table.setColumns({{.title = "Name"}});
    table.setModel(model);
    table.body().setEditable(true);
    model->setEnabled(0, false);
    f.activate();
    // Two parts per row: the row and its cell.
    CHECK(f.node(idOf(table.body(), 1)).info.states.disabled);
    CHECK(f.node(idOf(table.body(), 2)).info.states.disabled);
    CHECK_FALSE(f.node(idOf(table.body(), 2)).info.actions.has(AccessAction::SetText));
    f.act(idOf(table.body(), 2), AccessAction::SetText, "x");
    CHECK(model->at(0) == "a");
    CHECK_FALSE(f.node(idOf(table.body(), 4)).info.states.disabled);
    CHECK(f.node(idOf(table.body(), 4)).info.actions.has(AccessAction::SetText));
}
