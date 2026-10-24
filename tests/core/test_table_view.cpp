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

}  // namespace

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
    const wb::Insets pad = f.table.theme().resolve("TableHeader", "", 0, "section").padding;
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
        CHECK(cell.widget->state() == (r == 1 ? wb::Checked : 0));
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
        f.pointer(PointerAction::Move, {200, y});
        CHECK(f.plat.cursor == Cursor::Arrow);
    }
}
