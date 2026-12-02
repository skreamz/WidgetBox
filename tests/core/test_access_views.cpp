#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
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
    bool act(AccessNodeId id, AccessAction a) {
        if (!tree().node(id)) return false;
        if (!ctx.requestAccessibilityAction(id, a)) return false;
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
