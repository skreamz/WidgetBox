// TableColumn::id: stable column names, and TableView's saved and restored layouts.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ColumnSizing;
using wb::PointerAction;
using wb::SortOrder;
using wb::TableColumn;
using wb::TableColumnState;
using wb::TableLayoutState;
using wb::TableView;

// Column 0 is a letter, column 1 a number, column 2 the row itself; sorting by 0 or by 1 gives
// different orders.
struct Rows : wb::ListModel {
    std::size_t rowCount() const override { return 4; }
    std::string text(std::size_t row, std::size_t column) const override {
        static const char* const letters[] = {"c", "a", "d", "b"};
        static const char* const numbers[] = {"3", "4", "1", "2"};
        if (row >= 4) return {};
        if (column == 0) return letters[row];
        return column == 1 ? numbers[row] : std::to_string(row);
    }
};

const std::vector<std::size_t> kByLetter{1, 3, 0, 2}, kByNumber{2, 3, 0, 1}, kModelOrder{0, 1, 2, 3};

TableColumn col(std::string id, float width = 100, ColumnSizing sizing = ColumnSizing::Fixed) {
    TableColumn c;
    c.title = id;
    c.width = width;
    c.sizing = sizing;
    c.id = std::move(id);
    return c;
}

std::vector<TableColumn> abc() { return {col("a"), col("b"), col("c")}; }

std::vector<std::string> titles(const TableView& t) {
    std::vector<std::string> v;
    for (std::size_t i = 0; i < t.columnCount(); ++i) v.push_back(t.column(i).title);
    return v;
}

using Titles = std::vector<std::string>;

// A 600 x 200 window filled by a TableView; every signal is logged.
struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    TableView& table;
    std::vector<std::string> log;

    explicit Fixture(std::vector<TableColumn> columns)
        : win(ctx.createWindow({.size{600, 200}})), table(win.root().add<TableView>()) {
        ctx.setPlatform(&plat);
        table.setStretchLastColumn(false);
        table.setColumns(std::move(columns));
        table.setModel(std::make_shared<Rows>());
        ctx.update(0);
        table.onColumnMoved([this](std::size_t from, std::size_t to) {
            log.push_back("moved " + std::to_string(from) + " " + std::to_string(to));
        });
        table.onColumnResized([this](std::size_t c) { log.push_back("resized " + std::to_string(c)); });
        table.onSortChanged([this](std::size_t c, SortOrder o) {
            log.push_back("sort " + std::to_string(c) + " " + std::to_string(static_cast<int>(o)));
        });
    }

    ~Fixture() { ctx.setPlatform(nullptr); }

    // The model rows in view order.
    std::vector<std::size_t> rows() const {
        std::vector<std::size_t> v;
        for (std::size_t i = 0; i < table.body().count(); ++i)
            v.push_back(static_cast<std::size_t>(*table.body().keyOfIndex(i)));
        return v;
    }
    void drag(std::size_t column, float dx) {
        const wb::Rect r = table.header().sectionRect(column);
        const wb::Vec2 at{r.x + r.w - 1, r.y + r.h * 0.5f};
        auto send = [&](PointerAction a, wb::Vec2 p) {
            ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0, 0});
            ctx.update(0);
        };
        send(PointerAction::Down, at);
        send(PointerAction::Move, {at.x + dx, at.y});
        send(PointerAction::Up, {at.x + dx, at.y});
    }
};

TableColumnState entry(std::string id, float width = 100, bool visible = true,
                       std::optional<ColumnSizing> sizing = {}) {
    return {std::move(id), width, visible, sizing};
}

bool anyVisible(const TableView& t) {
    for (std::size_t i = 0; i < t.columnCount(); ++i)
        if (t.column(i).visible) return true;
    return false;
}

}  // namespace

TEST_CASE("columnIndex follows a column through moves") {
    Fixture f(abc());
    CHECK(f.table.columnIndex("a") == 0);
    f.table.moveColumn(0, 2);
    CHECK(f.table.columnIndex("a") == 2);
    CHECK(f.table.columnIndex("b") == 0);
    CHECK_FALSE(f.table.columnIndex("nope").has_value());
    f.table.addColumn(col(""));
    CHECK_FALSE(f.table.columnIndex("").has_value());
}

TEST_CASE("a repeated column id throws and changes nothing") {
    Fixture f(abc());
    f.table.setSort(1, SortOrder::Ascending);
    f.log.clear();
    const TableLayoutState before = f.table.layoutState();
    SUBCASE("setColumns") {
        CHECK_THROWS_AS(f.table.setColumns({col("x"), col("y"), col("x")}), std::invalid_argument);
    }
    SUBCASE("addColumn") { CHECK_THROWS_AS(f.table.addColumn(col("b")), std::invalid_argument); }
    CHECK(titles(f.table) == Titles{"a", "b", "c"});
    CHECK(f.table.layoutState() == before);
    CHECK(f.table.sortColumn() == 1);
    CHECK(f.rows() == kByNumber);
    CHECK(f.log.empty());
}

TEST_CASE("columns without an id may repeat") {
    Fixture f({col(""), col("")});
    f.table.addColumn(col(""));
    CHECK(f.table.columnCount() == 3);
    CHECK(f.table.layoutState().columns.empty());
}

TEST_CASE("layoutState describes the columns that have an id") {
    Fixture f({col("a", 90), col(""), col("c", 80, ColumnSizing::Stretch)});
    f.table.setColumnVisible(0, false);
    TableLayoutState s = f.table.layoutState();
    REQUIRE(s.columns.size() == 2);
    CHECK(s.columns[0] == entry("a", 90, false, ColumnSizing::Fixed));
    CHECK(s.columns[1] == entry("c", 80, true, ColumnSizing::Stretch));
    CHECK(s.sortColumn.empty());
    CHECK(s.sortOrder == SortOrder::Unsorted);
    f.table.setSort(2, SortOrder::Descending);
    s = f.table.layoutState();
    CHECK(s.sortColumn == "c");
    CHECK(s.sortOrder == SortOrder::Descending);
    f.table.setSort(1, SortOrder::Ascending);  // a column without an id: not in the state
    s = f.table.layoutState();
    CHECK(s.sortColumn.empty());
    CHECK(s.sortOrder == SortOrder::Unsorted);
}

TEST_CASE("layoutState round-trips") {
    Fixture f(abc());
    f.table.moveColumn(0, 2);           // b c a
    f.table.setColumnWidth(0, 150);     // b
    f.table.setColumnVisible(1, false); // c
    f.table.setSort(2, SortOrder::Descending);  // a
    const TableLayoutState saved = f.table.layoutState();
    REQUIRE(saved.columns.size() == 3);

    Fixture g(abc());
    g.table.restoreLayoutState(saved);
    CHECK(g.table.layoutState() == saved);
    CHECK(titles(g.table) == Titles{"b", "c", "a"});
    CHECK(g.table.column(0).width == 150);
    CHECK_FALSE(g.table.column(1).visible);
    CHECK(g.table.sortColumn() == 2);
    CHECK(g.rows() == std::vector<std::size_t>{2, 0, 3, 1});
    // Indices are the final ones.
    CHECK(g.log == std::vector<std::string>{"moved 0 2", "resized 0", "sort 2 2"});
    g.ctx.update(0);
    CHECK(g.table.displayedColumnWidth(0) == 150);
    CHECK(g.table.displayedColumnWidth(1) == 0);

    SUBCASE("restoring it again changes and announces nothing") {
        g.log.clear();
        g.table.restoreLayoutState(saved);
        CHECK(g.log.empty());
        CHECK(g.table.layoutState() == saved);
    }
    SUBCASE("a layout without a sort drops the sort") {
        g.log.clear();
        TableLayoutState s = saved;
        s.sortColumn.clear();
        s.sortOrder = SortOrder::Unsorted;
        g.table.restoreLayoutState(s);
        CHECK(g.log == std::vector<std::string>{"sort 2 0"});
        CHECK(g.rows() == kModelOrder);
    }
}

TEST_CASE("the moves a restore announces replay to the new order") {
    std::vector<std::string> ids{"a", "b", "c", "d"};
    std::vector<std::string> want = ids;
    do {
        Fixture f({col("a"), col("b"), col("c"), col("d")});
        std::vector<std::string> copy = ids;
        bool finalOrder = true;
        f.table.onColumnMoved([&](std::size_t from, std::size_t to) {
            finalOrder = finalOrder && titles(f.table) == want;
            REQUIRE(from < copy.size());
            REQUIRE(to < copy.size());
            CHECK(from != to);
            const std::string id = copy[from];
            copy.erase(copy.begin() + static_cast<std::ptrdiff_t>(from));
            copy.insert(copy.begin() + static_cast<std::ptrdiff_t>(to), id);
        });
        TableLayoutState s;
        for (const std::string& id : want) s.columns.push_back(entry(id));
        f.table.restoreLayoutState(s);
        CHECK(titles(f.table) == want);
        CHECK(copy == want);
        CHECK(finalOrder);
    } while (std::next_permutation(want.begin(), want.end()));
}

TEST_CASE("a column the user dragged keeps its width through a saved layout") {
    const std::vector<TableColumn> cols{col("a", 120, ColumnSizing::Stretch), col("b", 120, ColumnSizing::FitContent),
                                        col("c", 100)};
    Fixture f(cols);
    f.drag(0, -40);
    REQUIRE(f.table.column(0).sizing == ColumnSizing::Fixed);
    const float width = f.table.column(0).width;
    const TableLayoutState saved = f.table.layoutState();

    Fixture g(cols);
    REQUIRE(g.table.displayedColumnWidth(0) != width);
    g.table.restoreLayoutState(saved);
    g.ctx.update(0);
    CHECK(g.table.column(0).sizing == ColumnSizing::Fixed);
    CHECK(g.table.displayedColumnWidth(0) == width);
    CHECK(g.log == std::vector<std::string>{"resized 0"});  // one signal for width and sizing
    CHECK(g.table.layoutState() == saved);
}

TEST_CASE("restoring untouched Stretch and FitContent columns leaves them so") {
    const std::vector<TableColumn> cols{col("a", 120, ColumnSizing::Stretch), col("b", 120, ColumnSizing::FitContent),
                                        col("c", 100)};
    Fixture f(cols);
    const float stretched = f.table.displayedColumnWidth(0), fitted = f.table.displayedColumnWidth(1);
    const TableLayoutState saved = f.table.layoutState();
    SUBCASE("in a fresh table") {
        f.table.restoreLayoutState(saved);
        CHECK(f.log.empty());
    }
    SUBCASE("after the user resized them") {
        f.table.setColumnWidth(0, 60).setColumnWidth(1, 200);
        f.log.clear();
        f.table.restoreLayoutState(saved);
        CHECK(f.log == std::vector<std::string>{"resized 0", "resized 1"});
    }
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.table.column(0).sizing == ColumnSizing::Stretch);
    CHECK(f.table.column(1).sizing == ColumnSizing::FitContent);
    CHECK(f.table.displayedColumnWidth(0) == stretched);
    CHECK(f.table.displayedColumnWidth(1) == fitted);
}

TEST_CASE("a layout without a usable sizing keeps the column's") {
    Fixture f({col("a", 120, ColumnSizing::Stretch), col("b", 100)});
    std::optional<ColumnSizing> sizing;
    SUBCASE("none") {}
    SUBCASE("out of range") { sizing = static_cast<ColumnSizing>(200); }
    f.table.restoreLayoutState({{entry("a", 90, true, sizing), entry("b", 70, true, sizing)}, "", SortOrder::Unsorted});
    CHECK(f.table.column(0).sizing == ColumnSizing::Stretch);
    CHECK(f.table.column(0).width == 90);
    CHECK(f.table.column(1).sizing == ColumnSizing::Fixed);
    CHECK(f.table.column(1).width == 70);
    CHECK(f.log == std::vector<std::string>{"resized 0", "resized 1"});
}

TEST_CASE("restoring a layout from another version") {
    TableColumn b = col("b");
    b.minWidth = 50;
    Fixture f({col("new1"), col("a"), col(""), b, col("new2")});
    TableLayoutState s;
    SUBCASE("unknown ids are ignored and new columns follow the known ones") {
        s.columns = {entry("gone"), entry("b"), entry(""), entry("a")};
        CHECK_NOTHROW(f.table.restoreLayoutState(s));
        CHECK(titles(f.table) == Titles{"b", "a", "new1", "", "new2"});
    }
    SUBCASE("the first entry of a repeated id counts") {
        s.columns = {entry("b", 70), entry("a", 80), entry("b", 90, false)};
        CHECK_NOTHROW(f.table.restoreLayoutState(s));
        CHECK(titles(f.table) == Titles{"b", "a", "new1", "", "new2"});
        CHECK(f.table.column(0).width == 70);
        CHECK(f.table.column(0).visible);
    }
    SUBCASE("a width that is not finite is ignored") {
        s.columns = {entry("a", std::numeric_limits<float>::quiet_NaN()),
                     entry("b", std::numeric_limits<float>::infinity())};
        CHECK_NOTHROW(f.table.restoreLayoutState(s));
        CHECK(f.table.column(0).width == 100);
        CHECK(f.table.column(1).width == 100);
    }
    SUBCASE("a width below the min width is raised to it") {
        s.columns = {entry("a", -5), entry("b", 49)};
        CHECK_NOTHROW(f.table.restoreLayoutState(s));
        CHECK(f.table.column(0).width == 32);
        CHECK(f.table.column(1).width == 50);
    }
    SUBCASE("a sort by a missing column, a column that is not sortable or a bad order") {
        f.table.setSort(1, SortOrder::Ascending);
        s.sortColumn = "gone";
        s.sortOrder = SortOrder::Ascending;
        SUBCASE("missing") {}
        SUBCASE("bad order") {
            s.sortColumn = "a";
            s.sortOrder = static_cast<SortOrder>(9);
        }
        SUBCASE("not sortable") {
            TableColumn fixed = col("x");
            fixed.sortable = false;
            f.table.addColumn(fixed);
            s.sortColumn = "x";
        }
        CHECK_NOTHROW(f.table.restoreLayoutState(s));
        CHECK_FALSE(f.table.sortColumn().has_value());
        CHECK(f.rows() == kModelOrder);
    }
    CHECK(anyVisible(f.table));
    f.ctx.update(0);
}

TEST_CASE("a layout that would hide every column hides none") {
    Fixture f(abc());
    f.table.setColumnVisible(2, false);
    f.table.restoreLayoutState({{entry("c", 60, false), entry("b", 100, false), entry("a", 100, false)}, "", {}});
    CHECK(titles(f.table) == Titles{"c", "b", "a"});
    CHECK(f.table.column(0).width == 60);  // the rest is applied
    CHECK_FALSE(f.table.column(0).visible);
    CHECK(f.table.column(1).visible);
    CHECK(f.table.column(2).visible);
}

TEST_CASE("setColumns keeps the sort for a column id that is still there") {
    Fixture f({col("a"), col("b")});
    f.table.setSort(0, SortOrder::Ascending);
    REQUIRE(f.rows() == kByLetter);
    f.log.clear();
    SUBCASE("at another index") {
        TableColumn b = col("b"), a = col("a");
        b.modelColumn = 1;
        a.modelColumn = 0;
        f.table.setColumns({b, col("x"), a});
        CHECK(f.log.empty());
        CHECK(f.table.sortColumn() == 2);
        CHECK(f.table.sortOrder() == SortOrder::Ascending);
        CHECK(f.rows() == kByLetter);
    }
    SUBCASE("reading another model column now") {
        TableColumn a = col("a");
        a.modelColumn = 1;
        f.table.setColumns({a});
        CHECK(f.log.empty());
        CHECK(f.table.sortColumn() == 0);
        CHECK(f.rows() == kByNumber);
    }
    SUBCASE("gone") {
        f.table.setColumns({col("b"), col("c")});
        CHECK(f.log == std::vector<std::string>{"sort 0 0"});
        CHECK_FALSE(f.table.sortColumn().has_value());
        CHECK(f.rows() == kModelOrder);
    }
    f.ctx.update(0);
}

TEST_CASE("setColumns drops the sort of a column without an id") {
    Fixture f({col(""), col("")});
    f.table.setSort(1, SortOrder::Ascending);
    f.log.clear();
    f.table.setColumns({col(""), col("")});
    CHECK(f.log == std::vector<std::string>{"sort 1 0"});
    CHECK(f.rows() == kModelOrder);
}

TEST_CASE("a handler of a restore may destroy the table") {
    const TableLayoutState s{{entry("c", 60), entry("a", 70), entry("b", 80)}, "a", SortOrder::Ascending};
    int which = 0;
    SUBCASE("columnMoved") { which = 0; }
    SUBCASE("columnResized") { which = 1; }
    SUBCASE("sortChanged") { which = 2; }
    int calls = 0;
    SUBCASE("removed from its window") {
        Fixture f(abc());
        TableView* t = &f.table;
        auto kill = [&calls, t] {
            if (++calls == 1) t->remove();
        };
        if (which == 0) t->onColumnMoved([kill](std::size_t, std::size_t) { kill(); });
        if (which == 1) t->onColumnResized([kill](std::size_t) { kill(); });
        if (which == 2) t->onSortChanged([kill](std::size_t, SortOrder) { kill(); });
        t->restoreLayoutState(s);
        f.ctx.update(0);
        CHECK(f.win.root().children().empty());
        CHECK(calls >= 1);
    }
    SUBCASE("deleted at once, outside a window") {
        auto owned = std::make_unique<TableView>();
        owned->setColumns(abc());
        owned->setModel(std::make_shared<Rows>());
        auto kill = [&calls, &owned] {
            ++calls;
            owned.reset();
        };
        if (which == 0) owned->onColumnMoved([kill](std::size_t, std::size_t) { kill(); });
        if (which == 1) owned->onColumnResized([kill](std::size_t) { kill(); });
        if (which == 2) owned->onSortChanged([kill](std::size_t, SortOrder) { kill(); });
        TableView* t = owned.get();
        t->restoreLayoutState(s);
        CHECK(owned == nullptr);
        CHECK(calls == 1);
    }
}

TEST_CASE("a handler of a restore may change the columns") {
    const TableLayoutState s{{entry("c", 60), entry("b", 70), entry("a", 80)}, "a", SortOrder::Ascending};
    Fixture f(abc());
    bool inRange = true;
    f.table.onColumnMoved([&](std::size_t from, std::size_t to) {
        inRange = inRange && from < f.table.columnCount() && to < f.table.columnCount();
        if (f.table.columnCount() > 1) f.table.setColumns({col("z")});
    });
    f.table.onColumnResized([&](std::size_t c) { inRange = inRange && c < f.table.columnCount(); });
    f.table.restoreLayoutState(s);
    CHECK(inRange);
    CHECK(titles(f.table) == Titles{"z"});
    CHECK_FALSE(f.table.sortColumn().has_value());
    // The sort went with setColumns, which announced it; the restore's own is not announced.
    CHECK(std::count_if(f.log.begin(), f.log.end(), [](const std::string& l) { return l.starts_with("sort"); }) == 1);
    f.ctx.update(0);
}

TEST_CASE("a delegate column keeps its widgets through a restore that moves it") {
    int made = 0, bound = 0;
    std::vector<TableColumn> columns = abc();
    columns[1].delegate = {[&](wb::ViewItem& item) -> wb::Widget& {
                               ++made;
                               return item.add<wb::Label>("");
                           },
                           [&](wb::ViewItem& item, wb::Widget& w) {
                               ++bound;
                               static_cast<wb::Label&>(w).setText("cell " + std::to_string(item.key()));
                           }};
    Fixture f(std::move(columns));
    const auto labels = [&] {
        std::vector<wb::Label*> out;
        for (std::size_t i = 0; i < 4; ++i) {
            wb::ViewItem* const item = f.table.body().itemAt(i);
            REQUIRE(item);
            REQUIRE(item->children().size() == 1);
            out.push_back(dynamic_cast<wb::Label*>(item->children().front().get()));
            REQUIRE(out.back());
        }
        return out;
    };
    const std::vector<wb::Label*> before = labels();
    REQUIRE(made == 4);
    REQUIRE(before[0]->bounds().x >= 100);
    f.table.restoreLayoutState({{entry("b", 150), entry("c", 60), entry("a", 70)}, "", SortOrder::Unsorted});
    f.ctx.update(0);
    CHECK(titles(f.table) == Titles{"b", "c", "a"});
    CHECK(labels() == before);
    CHECK(made == 4);
    const auto inColumn = [&](std::size_t column) {
        const wb::Rect section = f.table.header().sectionRect(column);
        const std::vector<wb::Label*> now = labels();
        for (std::size_t i = 0; i < now.size(); ++i) {
            CHECK(now[i]->text() == "cell " + std::to_string(i));
            CHECK(now[i]->bounds().x >= section.x);
            CHECK(now[i]->bounds().x + now[i]->bounds().w <= section.x + section.w);
        }
    };
    inColumn(0);
    // Hidden by one, shown at another place by the next.
    f.table.restoreLayoutState({{entry("b", 150, false), entry("c", 60), entry("a", 70)}, "", SortOrder::Unsorted});
    f.ctx.update(0);
    f.table.restoreLayoutState({{entry("a", 70), entry("c", 60), entry("b", 90)}, "", SortOrder::Unsorted});
    f.ctx.update(0);
    inColumn(2);
}

TEST_CASE("a FitContent column keeps its fitted width through a restore that moves it") {
    struct Wide : Rows {
        std::string text(std::size_t row, std::size_t column) const override {
            return column == 1 && row == 2 ? "a much wider text" : Rows::text(row, column);
        }
    };
    Fixture f({col("a", 50), col("b", 120, ColumnSizing::FitContent), col("c", 60)});
    f.table.setModel(std::make_shared<Wide>());
    f.ctx.update(0);
    f.ctx.update(0);
    const float fitted = f.table.displayedColumnWidth(1);
    REQUIRE(fitted > 120);
    TableLayoutState s = f.table.layoutState();
    std::swap(s.columns[0], s.columns[1]);
    f.table.restoreLayoutState(s);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(titles(f.table) == Titles{"b", "a", "c"});
    CHECK(f.table.column(0).sizing == ColumnSizing::FitContent);
    CHECK(f.table.displayedColumnWidth(0) == fitted);
    CHECK(f.table.displayedColumnWidth(1) == 50);
    CHECK(f.table.displayedColumnWidth(2) == 60);
    // Shown again elsewhere it is fitted afresh, to the same.
    s.columns[0].visible = false;
    f.table.restoreLayoutState(s);
    f.ctx.update(0);
    s.columns[0].visible = true;
    std::rotate(s.columns.begin(), s.columns.begin() + 1, s.columns.end());
    f.table.restoreLayoutState(s);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(titles(f.table) == Titles{"a", "c", "b"});
    CHECK(f.table.displayedColumnWidth(2) == fitted);
}

TEST_CASE("a header press stays with its column through a restore") {
    Fixture f(abc());
    const TableLayoutState turned{{entry("c"), entry("b"), entry("a")}, "", SortOrder::Unsorted};
    const auto send = [&](PointerAction a, float x) {
        const wb::Rect r = f.table.header().sectionRect(0);
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, {x, r.y + r.h * 0.5f}, 0, 0, 0});
        f.ctx.update(0);
    };
    const auto middle = [&](std::size_t column) {
        const wb::Rect r = f.table.header().sectionRect(column);
        return r.x + r.w * 0.5f;
    };
    send(PointerAction::Down, middle(0));  // "a"
    SUBCASE("a click where the column is now sorts by it") {
        f.table.restoreLayoutState(turned);
        f.ctx.update(0);
        f.log.clear();
        send(PointerAction::Up, middle(2));
        CHECK(f.table.sortColumn() == std::size_t{2});
        CHECK(f.log.size() == 1);
        CHECK(f.rows() == kByLetter);
    }
    SUBCASE("a release over the column that took its place sorts nothing") {
        f.table.restoreLayoutState(turned);
        f.ctx.update(0);
        f.log.clear();
        send(PointerAction::Up, middle(0));
        CHECK_FALSE(f.table.sortColumn());
        CHECK(f.log.empty());
    }
    SUBCASE("a drag moves it from where it is now") {
        send(PointerAction::Move, middle(0) + 20);
        f.table.restoreLayoutState({{entry("b"), entry("a"), entry("c")}, "", SortOrder::Unsorted});
        f.ctx.update(0);
        f.log.clear();
        send(PointerAction::Move, middle(0) + 110);
        send(PointerAction::Up, middle(0) + 110);
        CHECK(titles(f.table) == Titles{"b", "c", "a"});
        CHECK(f.log == std::vector<std::string>{"moved 1 2"});
    }
    SUBCASE("a column the restore hides") {
        f.table.restoreLayoutState({{entry("b"), entry("c"), entry("a", 100, false)}, "", SortOrder::Unsorted});
        f.ctx.update(0);
        f.log.clear();
        send(PointerAction::Up, middle(0));
        CHECK_FALSE(f.table.sortColumn());
        CHECK(titles(f.table) == Titles{"b", "c", "a"});
        CHECK(f.log.empty());
    }
}
