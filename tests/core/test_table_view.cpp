#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;
using wb::TableColumn;
using wb::TableView;
using wb::ViewItem;
using Cursor = wb::PlatformBackend::Cursor;

// "r{row}c{col}"; counts the text calls.
struct GridModel : wb::ListModel {
    std::size_t rows = 0;
    mutable int textCalls = 0;
    explicit GridModel(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t col) const override {
        ++textCalls;
        return "r" + std::to_string(row) + "c" + std::to_string(col);
    }
};

TableColumn col(std::string title, float width) {
    TableColumn c;
    c.title = std::move(title);
    c.width = width;
    return c;
}

// A 400 x 200 window filled by a TableView of 100000 rows, columns 100, 120, 80, no stretch.
struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    TableView& table;
    std::shared_ptr<GridModel> model = std::make_shared<GridModel>(100000);

    explicit Fixture(float width = 400)
        : win(ctx.createWindow({.size{width, 200}})), table(win.root().add<TableView>()) {
        ctx.setPlatform(&plat);
        table.setStretchLastColumn(false);
        table.setColumns({col("Name", 100), col("Size", 120), col("Kind", 80)});
        table.setModel(model);
        ctx.update(0);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    void pointer(PointerAction a, wb::Vec2 p, int clicks = 0, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, 0, clicks});
        ctx.update(0);
    }
    // The header's vertical centre.
    float headerY() const { return table.header().bounds().y + table.header().bounds().h * 0.5f; }
    // The right edge of section i, in window units.
    float edge(std::size_t i) {
        const wb::Rect r = table.header().sectionRect(i);
        return r.x + r.w;
    }
};

bool near(float a, float b) { return std::abs(a - b) < 1e-3f; }

TableColumn checkColumn() {
    TableColumn c = col("Done", 60);
    c.delegate.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::Checkbox>(""); };
    return c;
}

// The row index of the focused widget (npos when it is not inside a row).
std::size_t focusedRow(wb::Window& w) {
    for (const wb::Widget* x = w.focusedWidget(); x; x = x->parent())
        if (auto* row = dynamic_cast<const ViewItem*>(x)) return row->index();
    return wb::Widget::npos;
}

}  // namespace

// Compiled with -Werror: Clang's -Wmissing-designated-field-initializers fails this file if a
// TableColumn field loses its default member initializer.
TEST_CASE("a TableColumn takes designated initializers naming only some fields") {
    const TableColumn c{.title = "Size", .width = 90, .align = wb::Align::End, .modelColumn = 2};
    CHECK(c.title == "Size");
    CHECK(c.width == 90);
    CHECK(c.minWidth == 32);
    CHECK(c.align == wb::Align::End);
    CHECK(c.modelColumn == 2u);
    CHECK(c.resizable);
    CHECK(c.sortable);
    CHECK(c.visible);
    CHECK_FALSE(c.less);
    CHECK_FALSE(c.delegate.create);
    CHECK_FALSE(c.delegate.bind);
}

TEST_CASE("the header is a sibling of the body and stays put when the body scrolls") {
    Fixture f;
    CHECK(f.table.typeName() == "TableView");
    CHECK(f.table.role() == wb::Role::Generic);
    CHECK(f.table.header().typeName() == "TableHeader");
    CHECK(f.table.header().role() == wb::Role::TableHeader);
    CHECK(f.table.body().typeName() == "TableBody");
    CHECK(f.table.body().role() == wb::Role::TableView);
    CHECK(f.table.header().parent() == &f.table);
    CHECK(f.table.body().parent() == &f.table);
    REQUIRE(f.table.body().itemAt(0));
    CHECK(f.table.body().itemAt(0)->typeName() == "TableRow");
    const wb::Rect h = f.table.header().bounds();
    CHECK(h.y == 0);
    CHECK(h.h > 0);
    CHECK(f.table.body().bounds().y == h.y + h.h);
    f.table.body().setScrollOffset({0, 500});
    f.ctx.update(0);
    CHECK(f.table.body().scrollOffset().y == 500);
    CHECK(f.table.header().bounds() == h);
}

TEST_CASE("a horizontal scroll moves the header sections with the cells") {
    Fixture f;
    f.table.setColumnWidth(0, 300);  // 500 wide in a 400 viewport
    f.ctx.update(0);
    CHECK(f.table.body().contentSize().w == 500);
    f.table.body().setScrollOffset({50, 0});
    f.ctx.update(0);
    CHECK(f.table.body().scrollOffset().x == 50);
    CHECK(f.table.header().sectionRect(0).x == f.table.bounds().x - 50);
    const ViewItem* row = f.table.body().itemAt(0);
    REQUIRE(row);
    REQUIRE(row->cells().size() == 3);
    CHECK(row->bounds().x + row->cells()[0].x == f.table.bounds().x - 50);
    CHECK(f.table.header().sectionRect(1).x == f.table.bounds().x + 250);
}

TEST_CASE("cells show each column's model text at the column's x") {
    Fixture f;
    for (std::size_t r : {std::size_t{0}, std::size_t{3}}) {
        const ViewItem* row = f.table.body().itemAt(r);
        REQUIRE(row);
        const auto cells = row->cells();
        REQUIRE(cells.size() == 3);
        const float xs[] = {0, 100, 220}, ws[] = {100, 120, 80};
        for (std::size_t c = 0; c < 3; ++c) {
            CAPTURE(c);
            CHECK(cells[c].text == "r" + std::to_string(r) + "c" + std::to_string(c));
            CHECK(cells[c].x == xs[c]);
            CHECK(cells[c].w == ws[c]);
            CHECK(cells[c].widget == nullptr);
            CHECK(f.table.header().sectionRect(c).x == f.table.bounds().x + xs[c]);
            CHECK(f.table.header().sectionRect(c).w == ws[c]);
        }
    }
    CHECK(f.table.columnCount() == 3);
    CHECK(f.table.column(1).title == "Size");
    CHECK(f.table.column(2).modelColumn == 2);
}

TEST_CASE("dragging a section edge resizes the column and clamps to its min width") {
    Fixture f;
    std::vector<std::size_t> resized;
    f.table.onColumnResized([&](std::size_t c) { resized.push_back(c); });
    const float y = f.headerY();
    f.pointer(PointerAction::Down, {f.edge(0) - 1, y});
    f.pointer(PointerAction::Move, {150, y});
    f.pointer(PointerAction::Move, {161, y});
    CHECK(near(f.table.column(0).width, 100 + 161 - 99));  // the pointer's travel from the press
    CHECK(resized.empty());
    CHECK(near(f.table.header().sectionRect(1).x, f.table.column(0).width));
    REQUIRE(f.table.body().itemAt(0));
    CHECK(near(f.table.body().itemAt(0)->cells()[1].x, f.table.column(0).width));
    f.pointer(PointerAction::Up, {161, y});
    CHECK(resized == std::vector<std::size_t>{0});
    // Past the min width it stops there.
    const float w = f.table.column(0).width;
    f.pointer(PointerAction::Down, {w, y});
    f.pointer(PointerAction::Move, {-200, y});
    CHECK(f.table.column(0).width == f.table.column(0).minWidth);
    f.pointer(PointerAction::Up, {-200, y});
    CHECK(resized == std::vector<std::size_t>{0, 0});
    CHECK(f.table.column(0).minWidth == 32);
    // setColumnWidth clamps too.
    f.table.setColumnWidth(1, 3);
    CHECK(f.table.column(1).width == 32);
    // A column that is not resizable has no edge.
    auto cols = std::vector<TableColumn>{col("A", 100), col("B", 100)};
    cols[0].resizable = false;
    f.table.setColumns(cols);
    f.ctx.update(0);
    f.pointer(PointerAction::Down, {100, y});
    f.pointer(PointerAction::Move, {140, y});
    f.pointer(PointerAction::Up, {140, y});
    CHECK(f.table.column(0).width == 100);
}

TEST_CASE("the cursor is ResizeH over a section edge and Arrow elsewhere") {
    Fixture f;
    const float y = f.headerY();
    f.pointer(PointerAction::Move, {50, y});
    CHECK(f.plat.cursor == Cursor::Arrow);
    f.pointer(PointerAction::Move, {f.edge(0) + 3, y});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    CHECK(f.table.header().cursor() == Cursor::ResizeH);
    f.pointer(PointerAction::Move, {f.edge(0) + wb::TableHeader::kEdgeZone + 2, y});
    CHECK(f.plat.cursor == Cursor::Arrow);
    f.pointer(PointerAction::Move, {f.edge(1) - 2, y});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    // Over the rows: Arrow.
    f.pointer(PointerAction::Move, {f.edge(1), 100});
    CHECK(f.plat.cursor == Cursor::Arrow);
    // While dragging it stays ResizeH.
    f.pointer(PointerAction::Move, {f.edge(0), y});
    f.pointer(PointerAction::Down, {f.edge(0), y});
    f.pointer(PointerAction::Move, {f.edge(0) + 30, y});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    f.pointer(PointerAction::Up, {f.edge(0), y});
    f.pointer(PointerAction::Move, {f.edge(0) - 40, y});
    CHECK(f.plat.cursor == Cursor::Arrow);
}

TEST_CASE("a double click on an edge fits the column") {
    Fixture f;
    std::vector<std::size_t> resized;
    f.table.onColumnResized([&](std::size_t c) { resized.push_back(c); });
    f.table.setColumns({col("A much longer title", 50), col("Size", 120), col("Kind", 80)});
    f.ctx.update(0);
    auto textW = [&](const wb::Widget& w, const std::string& s) {
        return f.ctx.fonts().measure(s, "", w.style().fontSize, 1, {}).w;
    };
    const wb::Insets pad = f.table.theme().resolve("TableHeader", "", {}, "section").padding;
    auto fitted = [&](std::size_t c) {
        float w = textW(f.table.header(), f.table.column(c).title);
        for (std::size_t r = 0; f.table.body().itemAt(r); ++r) {
            const ViewItem& row = *f.table.body().itemAt(r);
            w = std::max(w, textW(row, row.cells()[c].text));
        }
        return w + pad.left + pad.right;
    };
    const float y = f.headerY();
    // The title is the widest.
    const float want0 = fitted(0);
    f.pointer(PointerAction::Down, {f.edge(0), y}, 1);
    f.pointer(PointerAction::Up, {f.edge(0), y});
    f.pointer(PointerAction::Down, {f.edge(0), y}, 2);
    f.pointer(PointerAction::Up, {f.edge(0), y});
    CHECK(near(f.table.column(0).width, want0));
    CHECK(resized == std::vector<std::size_t>{0});
    // The cells are the widest.
    const float want1 = fitted(1);
    CHECK(want1 < 120);
    f.pointer(PointerAction::Down, {f.edge(1), y}, 1);
    f.pointer(PointerAction::Up, {f.edge(1), y});
    f.pointer(PointerAction::Down, {f.edge(1), y}, 2);
    f.pointer(PointerAction::Up, {f.edge(1), y});
    CHECK(near(f.table.column(1).width, want1));
    CHECK(resized == std::vector<std::size_t>{0, 1});
}

TEST_CASE("the last column stretches to the viewport") {
    Fixture f;
    f.table.setStretchLastColumn(true);
    f.ctx.update(0);
    CHECK(f.table.header().sectionRect(2).w == 400 - 100 - 120);
    CHECK(f.table.column(2).width == 80);  // the stored width is kept
    REQUIRE(f.table.body().itemAt(0));
    CHECK(f.table.body().itemAt(0)->cells()[2].w == 180);
    f.table.setStretchLastColumn(false);
    f.ctx.update(0);
    const wb::Rect last = f.table.header().sectionRect(2);
    CHECK(last.x + last.w - f.table.header().sectionRect(0).x == 300);
    CHECK(f.table.body().itemAt(0)->cells()[2].w == 80);
}

TEST_CASE("a table narrower than its columns scrolls horizontally and no column goes below its min width") {
    Fixture f(150);
    f.table.setStretchLastColumn(true);
    f.ctx.update(0);
    CHECK(f.table.body().contentSize().w == 300);
    for (std::size_t c = 0; c < 3; ++c) CHECK(f.table.header().sectionRect(c).w >= f.table.column(c).minWidth);
    CHECK(f.table.header().sectionRect(2).w == 80);
    f.table.body().setScrollOffset({1000, 0});
    f.ctx.update(0);
    CHECK(f.table.body().scrollOffset().x == 150);
    CHECK(f.table.header().sectionRect(0).x == -150);
    CHECK(f.edge(2) == 150);
    // A window narrower than the minimums: nothing goes below them, nothing is negative.
    f.win.resize({20, 200});
    f.table.setColumnWidth(0, 0);
    f.table.setColumnWidth(1, -5);
    f.table.setColumnWidth(2, std::numeric_limits<float>::quiet_NaN());
    f.ctx.update(0);
    for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c);
        CHECK(f.table.column(c).width == 32);
        CHECK(f.table.header().sectionRect(c).w == 32);
    }
    CHECK(f.table.body().contentSize().w == 96);
    CHECK(f.table.body().bounds().w == 20);
}

TEST_CASE("hidden columns take no space") {
    Fixture f;
    f.table.setColumnVisible(1, false);
    f.ctx.update(0);
    CHECK_FALSE(f.table.column(1).visible);
    CHECK(f.table.header().sectionRect(1).w == 0);
    CHECK(f.table.header().sectionRect(2).x == f.table.bounds().x + 100);
    const ViewItem* row = f.table.body().itemAt(0);
    REQUIRE(row);
    REQUIRE(row->cells().size() == 2);
    CHECK(row->cells()[1].text == "r0c2");
    CHECK(row->cells()[1].x == 100);
    f.table.setColumnVisible(1, true);
    f.ctx.update(0);
    REQUIRE(f.table.body().itemAt(0)->cells().size() == 3);
    CHECK(f.table.body().itemAt(0)->cells()[1].text == "r0c1");
}

TEST_CASE("moveColumn reorders sections and cells and emits columnMoved") {
    Fixture f;
    std::vector<std::pair<std::size_t, std::size_t>> moved;
    f.table.onColumnMoved([&](std::size_t from, std::size_t to) { moved.emplace_back(from, to); });
    f.table.moveColumn(0, 2);
    CHECK(moved == std::vector<std::pair<std::size_t, std::size_t>>{{0, 2}});
    f.ctx.update(0);
    CHECK(f.table.column(0).title == "Size");
    CHECK(f.table.column(2).title == "Name");
    CHECK(f.table.column(2).modelColumn == 0);
    CHECK(f.table.header().sectionRect(2).x == f.table.bounds().x + 200);
    const ViewItem* row = f.table.body().itemAt(1);
    REQUIRE(row);
    REQUIRE(row->cells().size() == 3);
    CHECK(row->cells()[0].text == "r1c1");
    CHECK(row->cells()[2].text == "r1c0");
    CHECK(row->cells()[2].x == 200);
    f.table.moveColumn(1, 1);  // no move, no signal
    f.table.moveColumn(5, 0);  // out of range: ignored
    CHECK(moved.size() == 1);
}

TEST_CASE("a per-column delegate places its widget in the cell") {
    Fixture f;
    TableColumn check = col("Done", 60);
    int binds = 0;
    check.delegate.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::Checkbox>(""); };
    check.delegate.bind = [&](ViewItem& item, wb::Widget& w) {
        ++binds;
        static_cast<wb::Checkbox&>(w).setChecked(item.index() % 2 == 1);
    };
    f.table.addColumn(check);
    f.ctx.update(0);
    CHECK(f.table.column(3).modelColumn == 3);
    CHECK(binds > 0);
    for (std::size_t r : {std::size_t{0}, std::size_t{1}}) {
        const ViewItem* row = f.table.body().itemAt(r);
        REQUIRE(row);
        REQUIRE(row->cells().size() == 4);
        const ViewItem::Cell& cell = row->cells()[3];
        REQUIRE(cell.widget);
        CHECK(cell.widget->parent() == row);
        CHECK(cell.widget->typeName() == "Checkbox");
        CHECK(cell.widget->state() == (r == 1 ? wb::WidgetState::Checked : wb::WidgetState::Normal));
        const wb::Rect box{row->bounds().x + cell.x, row->bounds().y, cell.w, row->bounds().h};
        const wb::Rect b = cell.widget->bounds();
        CHECK(b.w > 0);
        CHECK(b.x >= box.x);
        CHECK(b.y >= box.y);
        CHECK(b.x + b.w <= box.x + box.w);
        CHECK(b.y + b.h <= box.y + box.h);
    }
    // Hidden, the column's widgets hide; resized, they follow.
    f.table.setColumnWidth(0, 150);
    f.ctx.update(0);
    {
        const ViewItem* row = f.table.body().itemAt(0);
        REQUIRE(row);
        const ViewItem::Cell& cell = row->cells()[3];
        REQUIRE(cell.widget);
        CHECK(cell.widget->bounds().x >= row->bounds().x + 350);
    }
    wb::Widget* w0 = f.table.body().itemAt(0)->cells()[3].widget;
    f.table.setColumnVisible(3, false);
    f.ctx.update(0);
    CHECK(f.table.body().itemAt(0)->cells().size() == 3);
    CHECK_FALSE(w0->visible());
}

TEST_CASE("a 100000-row table binds only visible rows when scrolling") {
    Fixture f;
    const float rh = f.table.body().rowHeight();
    REQUIRE(rh > 0);
    CHECK(f.table.body().count() == 100000);
    CHECK(f.table.body().children().size() <= 20);
    for (int step = 1; step <= 5; ++step) {
        const int before = f.model->textCalls;
        f.table.body().setScrollOffset({0, rh * static_cast<float>(step)});
        f.ctx.update(0);
        CAPTURE(step);
        CHECK(f.model->textCalls - before == 3);  // one row binds, one text per visible column
    }
    // A hidden column is not read.
    f.table.setColumnVisible(2, false);
    f.ctx.update(0);
    const int before = f.model->textCalls;
    f.table.body().setScrollOffset({0, rh * 6});
    f.ctx.update(0);
    CHECK(f.model->textCalls - before == 2);
}

TEST_CASE("TableView forwards selection and currentChanged with an optional key") {
    Fixture f;
    std::vector<std::optional<wb::ItemKey>> currents;
    int selections = 0;
    std::vector<wb::ItemKey> activated;
    f.table.setSelectionMode(wb::SelectionMode::Multi)
        .onSelectionChanged([&] { ++selections; })
        .onCurrentChanged([&](std::optional<wb::ItemKey> k) { currents.push_back(k); })
        .onActivated([&](wb::ItemKey k) { activated.push_back(k); });
    CHECK(f.table.body().selectionMode() == wb::SelectionMode::Multi);
    const wb::Rect r3 = f.table.body().itemRect(3);
    f.pointer(PointerAction::Down, {r3.x + 10, r3.y + r3.h * 0.5f}, 1);
    f.pointer(PointerAction::Up, {r3.x + 10, r3.y + r3.h * 0.5f});
    CHECK(f.table.selection().contains(3));
    CHECK(f.table.selection().count() == 1);
    CHECK(selections == 1);
    REQUIRE(currents.size() == 1);
    CHECK(currents[0] == std::optional<wb::ItemKey>{3});
    CHECK(f.table.current() == std::optional<wb::ItemKey>{3});
    f.pointer(PointerAction::Down, {r3.x + 10, r3.y + r3.h * 0.5f}, 2);
    f.pointer(PointerAction::Up, {r3.x + 10, r3.y + r3.h * 0.5f});
    CHECK(activated == std::vector<wb::ItemKey>{3});
    f.table.setModel(nullptr);
    CHECK(f.table.model() == nullptr);
    REQUIRE(currents.size() == 2);
    CHECK(currents[1] == std::nullopt);
    CHECK(f.table.current() == std::nullopt);
}

TEST_CASE("removing the table while resizing a column is safe") {
    SUBCASE("between events") {
        Fixture f;
        const float y = f.headerY();
        f.pointer(PointerAction::Move, {f.edge(0), y});
        f.pointer(PointerAction::Down, {f.edge(0), y});
        f.pointer(PointerAction::Move, {f.edge(0) + 20, y});
        CHECK(f.plat.cursor == Cursor::ResizeH);
        f.table.remove();
        f.ctx.update(0);
        CHECK(f.plat.cursor == Cursor::Arrow);  // restored before any pointer event
        f.pointer(PointerAction::Move, {200, y});
        f.pointer(PointerAction::Up, {200, y});
        CHECK(f.win.root().children().empty());
        CHECK(f.plat.cursor == Cursor::Arrow);
    }
    SUBCASE("from the columnResized handler") {
        Fixture f;
        TableView* t = &f.table;
        f.table.onColumnResized([t](std::size_t) { t->remove(); });
        const float y = f.headerY();
        f.pointer(PointerAction::Move, {f.edge(0), y});
        f.pointer(PointerAction::Down, {f.edge(0), y});
        f.pointer(PointerAction::Move, {f.edge(0) + 20, y});
        f.pointer(PointerAction::Up, {f.edge(0) + 20, y});
        CHECK(f.win.root().children().empty());
        f.ctx.update(0);
        CHECK(f.plat.cursor == Cursor::Arrow);  // restored before any further pointer event
        f.pointer(PointerAction::Move, {200, y});
        CHECK(f.plat.cursor == Cursor::Arrow);
    }
}

TEST_CASE("Tab walks the column delegates' widgets in row order after scrolling") {
    Fixture f;
    f.table.addColumn(checkColumn());
    f.ctx.update(0);
    const float rh = f.table.body().rowHeight();
    for (float rows : {5.f, 11.f}) {
        f.table.body().setScrollOffset({0, rh * rows});
        f.ctx.update(0);
        std::size_t first = wb::Widget::npos, last = 0;
        for (const auto& c : f.table.body().children()) {
            const auto* row = static_cast<const ViewItem*>(c.get());
            if (row->index() == wb::Widget::npos) continue;
            first = std::min(first, row->index());
            last = std::max(last, row->index());
        }
        REQUIRE(first < last);
        REQUIRE(f.table.body().itemAt(first)->cells()[3].widget);
        f.table.body().itemAt(first)->cells()[3].widget->focus();
        CHECK(focusedRow(f.win) == first);
        for (std::size_t want = first + 1; want <= last; ++want) {
            f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Tab, true, false, {}});
            f.ctx.update(0);
            CAPTURE(want);
            CHECK(focusedRow(f.win) == want);
        }
        f.table.body().focus();
    }
}

TEST_CASE("dragging a stretched last column's edge starts from its displayed width") {
    Fixture f;
    f.table.setStretchLastColumn(true);
    f.ctx.update(0);
    std::vector<std::size_t> resized;
    f.table.onColumnResized([&](std::size_t c) { resized.push_back(c); });
    const float y = f.headerY();
    REQUIRE(f.edge(2) == 400);
    SUBCASE("widening sets the width and the edge follows") {
        f.pointer(PointerAction::Down, {398, y}, 1);
        f.pointer(PointerAction::Move, {408, y});
        CHECK(f.table.column(2).width == 190);
        CHECK(f.edge(2) == 410);
        f.pointer(PointerAction::Move, {448, y});
        CHECK(f.table.column(2).width == 230);
        CHECK(f.edge(2) == 450);
        CHECK(f.table.header().sectionRect(2).w == 230);
        f.pointer(PointerAction::Up, {448, y});
        CHECK(resized == std::vector<std::size_t>{2});
    }
    SUBCASE("narrowing stores the smaller width and the edge stays at the viewport") {
        f.pointer(PointerAction::Down, {398, y}, 1);
        f.pointer(PointerAction::Move, {348, y});
        CHECK(f.table.column(2).width == 130);
        CHECK(f.edge(2) == 400);
        CHECK(f.table.header().sectionRect(2).w == 180);
        f.pointer(PointerAction::Up, {348, y});
        CHECK(resized == std::vector<std::size_t>{2});
        // Widening again from the pinned edge: the travel counts from the displayed width.
        f.pointer(PointerAction::Down, {398, y}, 1);
        f.pointer(PointerAction::Move, {418, y});
        CHECK(f.table.column(2).width == 200);
        CHECK(f.edge(2) == 420);
        f.pointer(PointerAction::Up, {418, y});
        CHECK(resized == std::vector<std::size_t>{2, 2});
    }
    SUBCASE("no move, no signal") {
        f.pointer(PointerAction::Down, {398, y}, 1);
        f.pointer(PointerAction::Up, {398, y});
        CHECK(resized.empty());
        CHECK(f.table.column(2).width == 80);
    }
}

TEST_CASE("the edge zone reaches at most a third into a narrow section") {
    Fixture f;
    TableColumn narrow = col("N", 24);
    narrow.minWidth = 8;
    f.table.setColumns({col("Name", 100), narrow, col("Kind", 80)});
    f.ctx.update(0);
    const wb::Rect r = f.table.header().sectionRect(1);
    REQUIRE(r.w == 24);
    const float y = f.headerY();
    // A touch at the middle presses the section: nothing resizes.
    f.pointer(PointerAction::Down, {r.x + 12, y}, 1, PointerType::Touch);
    f.pointer(PointerAction::Move, {r.x + 40, y}, 0, PointerType::Touch);
    f.pointer(PointerAction::Up, {r.x + 40, y}, 0, PointerType::Touch);
    CHECK(f.table.column(0).width == 100);
    CHECK(f.table.column(1).width == 24);
    // Within a third of its width from the right edge, a touch resizes it.
    f.pointer(PointerAction::Down, {r.x + 24 - 7, y}, 1, PointerType::Touch);
    f.pointer(PointerAction::Move, {r.x + 24 - 7 + 10, y}, 0, PointerType::Touch);
    f.pointer(PointerAction::Up, {r.x + 24 - 7 + 10, y}, 0, PointerType::Touch);
    CHECK(f.table.column(1).width == 34);
    // The previous column's edge reaches only a third into this one from the left.
    f.table.setColumnWidth(1, 24);
    f.ctx.update(0);
    f.pointer(PointerAction::Down, {r.x + 9, y}, 1, PointerType::Touch);
    f.pointer(PointerAction::Move, {r.x + 29, y}, 0, PointerType::Touch);
    f.pointer(PointerAction::Up, {r.x + 29, y}, 0, PointerType::Touch);
    CHECK(f.table.column(0).width == 100);
    // A wide section keeps the full touch zone.
    f.pointer(PointerAction::Down, {f.edge(0) - 11, y}, 1, PointerType::Touch);
    f.pointer(PointerAction::Move, {f.edge(0) + 9, y}, 0, PointerType::Touch);
    f.pointer(PointerAction::Up, {f.edge(0) + 9, y}, 0, PointerType::Touch);
    CHECK(f.table.column(0).width == 120);
}

TEST_CASE("fitColumn reads the column's own cells right after a move or a hide") {
    Fixture f;
    // Each model column's texts have their own length.
    struct Lengths : wb::ListModel {
        std::size_t rowCount() const override { return 1000; }
        std::string text(std::size_t row, std::size_t c) const override {
            return std::string(4 + 6 * c, 'x') + std::to_string(row % 10);
        }
    };
    f.table.setModel(std::make_shared<Lengths>());
    f.table.setColumns({col("A", 300), col("B", 300), col("C", 300)});
    f.ctx.update(0);
    auto fitted = [&](std::size_t modelColumn) {
        const wb::Style sec = f.table.theme().resolve("TableHeader", "", {}, "section");
        const ViewItem& row = *f.table.body().itemAt(0);
        const float w = f.ctx.fonts().measure(std::string(5 + 6 * modelColumn, 'x'), "", row.style().fontSize, 1, {}).w;
        return w + sec.padding.left + sec.padding.right;
    };
    f.table.moveColumn(0, 2);  // no update: the rows' cells are still in the old order
    f.table.fitColumn(2);      // "A", model column 0
    CHECK(near(f.table.column(2).width, fitted(0)));
    f.table.setColumnVisible(0, false);  // "B" hidden, no update
    f.table.fitColumn(1);                // "C", model column 2
    CHECK(near(f.table.column(1).width, fitted(2)));
    f.ctx.update(0);
    f.table.setColumnWidth(1, 300);
    f.table.fitColumn(1);
    CHECK(near(f.table.column(1).width, fitted(2)));
}

TEST_CASE("the header uses the section style's font for its height, titles and fit") {
    Fixture f;
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    th->rule({"TableHeader", "", {}, "section"}, {.fontSize = 30.f});
    f.table.setTheme(th);
    f.table.setColumns({col("Title", 100)});
    f.ctx.update(0);
    const wb::Style sec = f.table.theme().resolve("TableHeader", "", {}, "section");
    REQUIRE(sec.fontSize == 30.f);
    CHECK(near(f.table.header().bounds().h,
               30.f * 1.2f + sec.padding.top + sec.padding.bottom + f.table.header().style().borderWidth));
    f.table.setModel(std::make_shared<GridModel>(0));
    f.table.fitColumn(0);
    CHECK(near(f.table.column(0).width,
               f.ctx.fonts().measure("Title", "", 30.f, 1, {}).w + sec.padding.left + sec.padding.right));
}

TEST_CASE("a row delegate takes precedence over the column delegates") {
    Fixture f;
    f.table.addColumn(checkColumn());
    f.table.body().setDelegate(
        {.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::Label>("row"); }, .bind = {}});
    f.ctx.update(0);
    const ViewItem* row = f.table.body().itemAt(0);
    REQUIRE(row);
    REQUIRE(row->content());
    CHECK(row->content()->typeName() == "Label");
    CHECK(row->children().size() == 1);  // no Checkbox
    REQUIRE(row->cells().size() == 4);
    CHECK(row->cells()[3].widget == nullptr);
    // The content fills the row; the cells place nothing.
    CHECK(row->content()->bounds().w > 300);
}

TEST_CASE("TableView forwards setSelection, clearSelection and scrollToIndex fluently") {
    Fixture f;
    wb::ItemSelection s;
    s.add(5, 7);
    int selections = 0;
    f.table.setSelectionMode(wb::SelectionMode::Multi).onSelectionChanged([&] { ++selections; });
    TableView& same = f.table.setSelection(s);
    CHECK(&same == &f.table);
    CHECK(f.table.selection().count() == 3);
    CHECK(f.table.selection().contains(6));
    CHECK(&f.table.scrollToIndex(5000) == &f.table);
    f.ctx.update(0);
    CHECK(f.table.body().scrollOffset().y > 0);
    CHECK(f.table.body().itemAt(5000) != nullptr);
    CHECK(&f.table.clearSelection() == &f.table);
    CHECK(f.table.selection().count() == 0);
}

namespace {
// The window's tooltip while it shows, else null.
wb::Popup* shownTooltip(wb::Window& w) {
    for (auto& c : w.overlay().children())
        if (c->typeName() == "Tooltip")
            if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) return p;
    return nullptr;
}

// Row 0: a long name in column 0 and short texts after it.
struct LongNameModel : wb::ListModel {
    std::size_t rowCount() const override { return 3; }
    std::string text(std::size_t row, std::size_t col) const override {
        if (row == 0 && col == 0) return "A very long file name that cannot fit.txt";
        return "r" + std::to_string(row) + "c" + std::to_string(col);
    }
};
}  // namespace

TEST_CASE("an elided cell shows its full text as a tooltip and a cell that fits shows none") {
    Fixture f;
    f.table.setModel(std::make_shared<LongNameModel>());
    f.ctx.update(0);
    const ViewItem* row = f.table.body().itemAt(0);
    REQUIRE(row);
    const wb::Rect rr = row->bounds();
    const wb::Vec2 inName{rr.x + 50, rr.y + rr.h * 0.5f}, inSize{rr.x + 160, rr.y + rr.h * 0.5f};
    // The body answers per cell (window units).
    const auto spot = f.table.body().tooltipAt(inName);
    REQUIRE(spot);
    CHECK(spot->text == "A very long file name that cannot fit.txt");
    CHECK(spot->anchor == wb::Rect{rr.x, rr.y, 100, rr.h});
    CHECK_FALSE(f.table.body().tooltipAt(inSize));
    // Through the window: the elided cell shows its text below the cell, centred.
    f.pointer(PointerAction::Move, inName);
    f.ctx.update(wb::Window::kTooltipDelay);
    wb::Popup* t = shownTooltip(f.win);
    REQUIRE(t);
    CHECK(t->label() == "A very long file name that cannot fit.txt");
    CHECK(t->bounds().y == doctest::Approx(rr.y + rr.h + 4));
    // The cell beside it fits: no tooltip.
    f.pointer(PointerAction::Move, inSize);
    CHECK_FALSE(shownTooltip(f.win));
    f.ctx.update(1);
    CHECK_FALSE(shownTooltip(f.win));
}

TEST_CASE("moving inside an elided cell measures its text once, not on every Move") {
    Fixture f;
    f.table.setModel(std::make_shared<LongNameModel>());
    f.ctx.update(0);
    const ViewItem* row = f.table.body().itemAt(0);
    REQUIRE(row);
    const wb::Rect rr = row->bounds();
    f.pointer(PointerAction::Move, {rr.x + 20, rr.y + rr.h * 0.5f});
    const auto lookups = [&] { return f.ctx.textCache().hits() + f.ctx.textCache().misses(); };
    const auto before = lookups();
    for (int i = 0; i < 20; ++i) f.pointer(PointerAction::Move, {rr.x + 21 + static_cast<float>(i), rr.y + rr.h * 0.5f});
    CHECK(lookups() - before == 0);
    // A new width (a column resize) measures again, and the answer follows it.
    f.table.setColumnWidth(0, 1000);
    f.ctx.update(0);
    f.pointer(PointerAction::Move, {rr.x + 50, rr.y + rr.h * 0.5f});
    CHECK_FALSE(f.table.body().tooltipAt({rr.x + 50, rr.y + rr.h * 0.5f}));
}

// ---- Disabled rows ----

TEST_CASE("a sort keeps a table's disabled rows with their data") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    TableView& table = win.root().add<TableView>();
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"c", "a", "d", "b"});
    table.setColumns({col("Name", 100)});
    table.setModel(model);
    table.setSelectionMode(wb::SelectionMode::Multi);
    model->setEnabled(0, false);  // "c"
    ctx.update(0);
    const auto off = [&](std::size_t i) {
        REQUIRE(table.body().itemAt(i));
        return table.body().itemAt(i)->state().has(wb::WidgetState::Disabled);
    };
    CHECK(off(0));
    table.setSort(0, wb::SortOrder::Ascending);  // a b c d
    ctx.update(0);
    CHECK_FALSE(off(0));
    CHECK(off(2));
    CHECK_FALSE(table.body().itemEnabled(2));
    const auto press = [&](wb::Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    };
    table.body().focus();
    press(wb::Key::A, {.ctrl = true});
    CHECK(table.body().selection().count() == 3);
    CHECK_FALSE(table.body().isSelected(0));
    table.body().setCurrent(3);  // "b"
    press(wb::Key::Down);
    CHECK(table.body().current() == wb::ItemKey{2});  // "d"
    // A row disabled while sorted.
    model->setEnabled(1, false);
    ctx.update(0);
    CHECK(off(0));
}

TEST_CASE("an edit in a sorted table ends when its row is disabled, and a cell's widget is disabled") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    TableView& table = win.root().add<TableView>();
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"c", "a"});
    table.setColumns({col("Name", 100), checkColumn()});
    table.setModel(model);
    table.body().setEditable(true);
    table.setSort(0, wb::SortOrder::Ascending);
    ctx.update(0);
    REQUIRE(table.body().beginEdit(0, 0));
    model->setEnabled(0, false);
    ctx.update(0);
    CHECK_FALSE(table.body().editing());
    CHECK_FALSE(table.body().beginEdit(0, 0));
    const ViewItem* row = table.body().itemAt(1);
    REQUIRE(row);
    REQUIRE_FALSE(row->children().empty());
    CHECK_FALSE(row->children().front()->enabled());
}

TEST_CASE("a sorted table adds a range without its disabled row, and a removed current row goes to an enabled one") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    TableView& table = win.root().add<TableView>();
    // Shown: a(1) b(3) c(0) d(2) e(5) f(4)
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"c", "a", "d", "b", "f", "e"});
    table.setColumns({col("Name", 100)});
    table.setModel(model);
    table.setSelectionMode(wb::SelectionMode::Multi);
    table.setSort(0, wb::SortOrder::Ascending);
    model->setEnabled(2, false);  // "d"
    ctx.update(0);
    const auto texts = [&] {
        std::string s;
        for (std::size_t i = 0; i < table.body().count(); ++i)
            if (const wb::ItemKey k = *table.body().keyOfIndex(i); table.body().isSelected(k))
                s += model->at(static_cast<std::size_t>(k));
        return s;
    };
    const auto click = [&](std::size_t i, wb::Modifiers m) {
        const wb::Rect r = table.body().itemRect(i);
        wb::PointerEvent e{PointerAction::Down, PointerType::Mouse, {r.x + 20, r.y + r.h / 2}, 0, 0, 1, m};
        ctx.queueEvent(win.id(), e);
        e.action = PointerAction::Up;
        ctx.queueEvent(win.id(), e);
        ctx.update(0);
    };
    click(0, {});
    click(2, {.ctrl = true});
    click(5, {.shift = true, .ctrl = true});
    CHECK(texts() == "acef");
    // "c" goes: "d" took its place and is disabled.
    table.body().setCurrent(0);
    std::vector<std::optional<wb::ItemKey>> told;
    table.body().onCurrentChanged([&](std::optional<wb::ItemKey> k) { told.push_back(k); });
    model->remove(0);
    REQUIRE(table.body().current());
    CHECK(model->at(static_cast<std::size_t>(*table.body().current())) == "e");
    CHECK(told.size() == 1);
}
