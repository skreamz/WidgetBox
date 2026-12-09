#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;
using wb::SortOrder;
using wb::TableColumn;
using wb::TableView;

// Column 0: "#{row}"; column 1: names[row]. Counts the text calls per column.
struct NamesModel : wb::ListModel {
    std::vector<std::string> names;
    mutable std::size_t calls[2] = {0, 0};
    explicit NamesModel(std::vector<std::string> n) : names(std::move(n)) {}
    std::size_t rowCount() const override { return names.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        ++calls[column == 0 ? 0 : 1];
        if (row >= names.size()) return {};
        return column == 0 ? "#" + std::to_string(row) : names[row];
    }
    void insert(std::size_t at, std::vector<std::string> add) {
        const std::size_t n = add.size();
        names.insert(names.begin() + static_cast<std::ptrdiff_t>(at), add.begin(), add.end());
        rowsInserted.emit(at, n);
    }
    void erase(std::size_t at, std::size_t n) {
        names.erase(names.begin() + static_cast<std::ptrdiff_t>(at), names.begin() + static_cast<std::ptrdiff_t>(at + n));
        rowsRemoved.emit(at, n);
    }
};

TableColumn col(std::string title, float width) {
    TableColumn c;
    c.title = std::move(title);
    c.width = width;
    return c;
}

wb::ItemSelection one(wb::ItemKey k) {
    wb::ItemSelection s;
    s.add(k, k);
    return s;
}

std::vector<std::string> fruit() { return {"pear", "Apple", "file10", "file2", "banana"}; }

// "n0", "n1", ...: natural order is model order.
std::vector<std::string> numbered(std::size_t n) {
    std::vector<std::string> v;
    v.reserve(n);
    for (std::size_t i = 0; i < n; ++i) v.push_back("n" + std::to_string(i));
    return v;
}

// A 400 x 200 window filled by a TableView, columns "Row" 100 and "Name" 120, no stretch.
struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    TableView& table;
    std::shared_ptr<NamesModel> model;

    explicit Fixture(std::vector<std::string> names = fruit())
        : win(ctx.createWindow({.size{400, 200}})), table(win.root().add<TableView>()),
          model(std::make_shared<NamesModel>(std::move(names))) {
        ctx.setPlatform(&plat);
        table.setStretchLastColumn(false);
        table.setColumns({col("Row", 100), col("Name", 120)});
        table.setModel(model);
        ctx.update(0);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    void pointer(PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, 0, 0});
        ctx.update(0);
    }
    float headerY() const { return table.header().bounds().y + table.header().bounds().h * 0.5f; }
    // A click on the middle of section i.
    void clickSection(std::size_t i, PointerType t = PointerType::Mouse) {
        const wb::Rect r = table.header().sectionRect(i);
        const wb::Vec2 p{r.x + r.w * 0.5f, headerY()};
        pointer(PointerAction::Down, p, t);
        pointer(PointerAction::Up, p, t);
    }
    // The model rows in view order.
    std::vector<wb::ItemKey> order() const {
        std::vector<wb::ItemKey> v;
        for (std::size_t i = 0; i < table.body().count(); ++i) v.push_back(*table.body().keyOfIndex(i));
        return v;
    }
    // Whether the view order is sorted by the names (ascending).
    bool sortedByName() const {
        const auto o = order();
        for (std::size_t i = 1; i < o.size(); ++i)
            if (wb::naturalLess(model->names[o[i]], model->names[o[i - 1]])) return false;
        return true;
    }
};

// A fixed-seed local LCG, so every standard library draws the same strings.
struct Lcg {
    std::uint64_t s;
    std::uint32_t next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::uint32_t>(s >> 33);
    }
};

std::string randomString(Lcg& g) {
    static constexpr char kAlphabet[] = "aAbB0019x.";
    const std::size_t n = g.next() % 7;
    std::string s;
    for (std::size_t i = 0; i < n; ++i) s += kAlphabet[g.next() % (sizeof kAlphabet - 1)];
    return s;
}

}  // namespace

TEST_CASE("naturalLess orders digit runs by value and ignores ASCII case") {
    CHECK(wb::naturalLess("file2", "file10"));
    CHECK_FALSE(wb::naturalLess("file10", "file2"));
    CHECK(wb::naturalLess("File3", "file4"));
    CHECK_FALSE(wb::naturalLess("file4", "File3"));
    CHECK(wb::naturalLess("a01", "a1"));  // equal values: ties broken by bytes
    CHECK_FALSE(wb::naturalLess("a1", "a01"));
    CHECK(wb::naturalLess("File", "file"));
    CHECK(wb::naturalLess("a", "a0"));
    CHECK(wb::naturalLess("", "a"));
    CHECK_FALSE(wb::naturalLess("", ""));
    const std::string d25 = "x1" + std::string(24, '0');  // 25 digits
    const std::string d24 = "x" + std::string(24, '9');   // 24 digits
    CHECK(wb::naturalLess(d24, d25));
    CHECK_FALSE(wb::naturalLess(d25, d24));
    CHECK(wb::naturalLess("x" + std::string(30, '0') + "2", d25));  // leading zeros stripped

    Lcg g{12345};
    std::vector<std::string> s;
    for (int i = 0; i < 200; ++i) s.push_back(randomString(g));
    for (const std::string& a : s) CHECK_FALSE(wb::naturalLess(a, a));
    for (std::size_t i = 0; i < 20; ++i)
        for (std::size_t j = 0; j < 20; ++j) {
            if (s[i] != s[j]) CHECK(wb::naturalLess(s[i], s[j]) != wb::naturalLess(s[j], s[i]));
            for (std::size_t k = 0; k < 20; ++k)
                if (wb::naturalLess(s[i], s[j]) && wb::naturalLess(s[j], s[k])) CHECK(wb::naturalLess(s[i], s[k]));
        }
}

TEST_CASE("clicking a header sorts ascending then descending") {
    Fixture f;
    std::vector<std::pair<std::size_t, SortOrder>> sorts;
    f.table.onSortChanged([&](std::size_t c, SortOrder o) { sorts.emplace_back(c, o); });
    CHECK_FALSE(f.table.sortColumn());
    CHECK(f.table.sortOrder() == SortOrder::Unsorted);
    f.clickSection(1);
    REQUIRE(f.table.body().itemAt(0));
    CHECK(f.table.body().itemAt(0)->key() == 1);  // Apple
    CHECK(f.order() == std::vector<wb::ItemKey>{1, 4, 3, 2, 0});
    CHECK(f.table.body().itemAt(0)->cells()[1].text == "Apple");
    CHECK(f.table.sortColumn() == std::optional<std::size_t>{1});
    CHECK(f.table.sortOrder() == SortOrder::Ascending);
    f.clickSection(1);
    REQUIRE(f.table.body().itemAt(0));
    CHECK(f.table.body().itemAt(0)->key() == 0);  // pear
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 2, 3, 4, 1});
    CHECK(f.table.sortOrder() == SortOrder::Descending);
    f.clickSection(1);
    CHECK(f.table.sortOrder() == SortOrder::Ascending);
    // Another column starts ascending.
    f.clickSection(0);
    CHECK(f.table.sortColumn() == std::optional<std::size_t>{0});
    CHECK(f.table.sortOrder() == SortOrder::Ascending);
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 1, 2, 3, 4});
    CHECK(sorts == std::vector<std::pair<std::size_t, SortOrder>>{
                       {1, SortOrder::Ascending}, {1, SortOrder::Descending}, {1, SortOrder::Ascending},
                       {0, SortOrder::Ascending}});
    // The sort follows its column when the column moves.
    f.table.moveColumn(0, 1);
    CHECK(f.table.sortColumn() == std::optional<std::size_t>{1});
}

TEST_CASE("a column's less comparator is used") {
    Fixture f;
    auto cols = std::vector<TableColumn>{col("Row", 100), col("Name", 120)};
    cols[1].less = [](std::size_t a, std::size_t b) { return a > b; };  // model rows, reversed
    f.table.setColumns(cols);
    f.ctx.update(0);
    std::size_t before = f.model->calls[1], during = 0;
    f.table.onSortChanged([&](std::size_t, SortOrder) { during = f.model->calls[1]; });
    f.table.setSort(1, SortOrder::Ascending);
    CHECK(during == before);  // no text read
    CHECK(f.order() == std::vector<wb::ItemKey>{4, 3, 2, 1, 0});
    f.table.setSort(1, SortOrder::Descending);
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 1, 2, 3, 4});
}

TEST_CASE("sorting 100000 rows reads each row's text once") {
    Fixture f(numbered(100000));
    std::size_t before = f.model->calls[1], during = 0;
    f.table.onSortChanged([&](std::size_t, SortOrder) { during = f.model->calls[1]; });
    f.clickSection(1);  // ascending
    CHECK(during - before == 100000);
    before = f.model->calls[1];
    f.clickSection(1);  // descending
    CHECK(during - before == 100000);
    CHECK(*f.table.body().keyOfIndex(0) == 99999);
}

TEST_CASE("a sort keeps the selection and current on the same model rows") {
    Fixture f;
    f.table.setSelectionMode(wb::SelectionMode::Multi);
    wb::ItemSelection sel;
    sel.add(2, 3);  // file10, file2
    f.table.body().setSelection(sel);
    f.table.body().setCurrent(2);
    f.ctx.update(0);
    int selChanged = 0, curChanged = 0;
    f.table.onSelectionChanged([&] { ++selChanged; });
    f.table.onCurrentChanged([&](std::optional<wb::ItemKey>) { ++curChanged; });
    f.table.setSort(1, SortOrder::Ascending);  // Apple banana file2 file10 pear
    f.ctx.update(0);
    CHECK(f.table.current() == std::optional<wb::ItemKey>{2});
    CHECK(f.table.body().currentIndex() == std::optional<std::size_t>{3});
    CHECK(f.table.body().isSelected(2));
    CHECK(f.table.body().isSelected(3));
    CHECK_FALSE(f.table.body().isSelected(1));
    REQUIRE(f.table.body().itemAt(3));
    CHECK(f.table.body().itemAt(3)->cells()[1].text == "file10");
    CHECK((f.table.body().itemAt(3)->state() & wb::WidgetState::Checked) != 0);
    CHECK((f.table.body().itemAt(0)->state() & wb::WidgetState::Checked) == 0);
    f.clickSection(1);  // descending, from a handler
    CHECK(f.table.body().currentIndex() == std::optional<std::size_t>{1});
    CHECK(selChanged == 0);
    CHECK(curChanged == 0);
}

TEST_CASE("rows inserted while sorted land in sorted position") {
    Fixture f;
    f.table.setSort(1, SortOrder::Ascending);
    f.table.body().setSelection(one(3));  // file2
    f.table.body().setCurrent(3);
    f.ctx.update(0);
    int selChanged = 0, curChanged = 0;
    f.table.onSelectionChanged([&] { ++selChanged; });
    f.table.onCurrentChanged([&](std::optional<wb::ItemKey>) { ++curChanged; });
    // Rows after the selected key: it does not shift, so no signal, though its index moves.
    f.model->insert(5, {"aaa"});
    f.ctx.update(0);
    CHECK(f.table.body().currentIndex() == std::optional<std::size_t>{3});  // aaa Apple banana file2
    CHECK(selChanged == 0);
    CHECK(curChanged == 0);
    f.model->erase(5, 1);
    f.ctx.update(0);
    CHECK(selChanged == 0);
    CHECK(curChanged == 0);
    // Rows before it: the selected and current key shift, announced once each.
    f.model->insert(0, {"aardvark", "file3"});
    f.ctx.update(0);
    CHECK(selChanged == 1);
    CHECK(curChanged == 1);
    CHECK(f.table.body().count() == 7);
    CHECK(f.sortedByName());
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 3, 6, 5, 1, 4, 2});
    // The selected file2 (now model row 5) stays selected and current.
    CHECK(f.table.body().isSelected(5));
    CHECK_FALSE(f.table.body().isSelected(3));
    CHECK(f.table.current() == std::optional<wb::ItemKey>{5});
    CHECK(f.table.body().currentIndex() == std::optional<std::size_t>{3});
    REQUIRE(f.table.body().itemAt(0));
    CHECK(f.table.body().itemAt(0)->cells()[1].text == "aardvark");
    CHECK(f.table.body().itemAt(3)->cells()[1].text == "file2");
}

TEST_CASE("rows removed while sorted leave the order intact") {
    Fixture f;
    f.table.setSort(1, SortOrder::Descending);  // pear file10 file2 banana Apple
    f.table.body().setSelection(one(1));         // Apple
    f.table.body().setCurrent(1);
    f.ctx.update(0);
    int selChanged = 0, curChanged = 0;
    f.table.onSelectionChanged([&] { ++selChanged; });
    f.table.onCurrentChanged([&](std::optional<wb::ItemKey>) { ++curChanged; });
    // Rows after the selected key: no shift, no signal.
    f.model->erase(3, 2);  // file2, banana
    f.ctx.update(0);
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 2, 1});  // pear file10 Apple
    CHECK(f.table.body().currentIndex() == std::optional<std::size_t>{2});
    CHECK(selChanged == 0);
    CHECK(curChanged == 0);
    // A row before it: the key shifts, announced once each.
    f.model->erase(0, 1);  // pear
    f.ctx.update(0);
    CHECK(selChanged == 1);
    CHECK(curChanged == 1);
    CHECK(f.table.body().count() == 2);
    CHECK(f.order() == std::vector<wb::ItemKey>{1, 0});  // file10 Apple
    CHECK(f.table.body().isSelected(0));
    CHECK_FALSE(f.table.body().isSelected(1));
    CHECK(f.table.current() == std::optional<wb::ItemKey>{0});
    // A changed row moves to its sorted place.
    f.model->names[0] = "zebra";
    f.model->rowsChanged.emit(0, 1);
    f.ctx.update(0);
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 1});
    CHECK(f.table.body().currentIndex() == std::optional<std::size_t>{0});
    REQUIRE(f.table.body().itemAt(0));
    CHECK(f.table.body().itemAt(0)->cells()[1].text == "zebra");
    CHECK(selChanged == 1);
    CHECK(curChanged == 1);
}

TEST_CASE("SortOrder Unsorted restores model order") {
    Fixture f;
    std::vector<std::pair<std::size_t, SortOrder>> sorts;
    f.table.onSortChanged([&](std::size_t c, SortOrder o) { sorts.emplace_back(c, o); });
    f.table.setSort(1, SortOrder::Ascending);
    f.ctx.update(0);
    f.table.setSort(1, SortOrder::Unsorted);
    f.ctx.update(0);
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 1, 2, 3, 4});
    CHECK_FALSE(f.table.sortColumn());
    CHECK(f.table.sortOrder() == SortOrder::Unsorted);
    REQUIRE(f.table.body().itemAt(0));
    CHECK(f.table.body().itemAt(0)->cells()[1].text == "pear");
    CHECK(sorts == std::vector<std::pair<std::size_t, SortOrder>>{{1, SortOrder::Ascending}, {1, SortOrder::Unsorted}});
    // Unsorted again is no change.
    f.table.setSort(1, SortOrder::Unsorted);
    CHECK(sorts.size() == 2);
    // Out of range: ignored.
    f.table.setSort(7, SortOrder::Ascending);
    CHECK_FALSE(f.table.sortColumn());
    CHECK(sorts.size() == 2);
    // Unsorted names the column that was sorted, whatever column is passed (even out of range).
    f.table.setSort(1, SortOrder::Descending);
    f.table.setSort(0, SortOrder::Unsorted);
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 1, 2, 3, 4});
    f.table.setSort(1, SortOrder::Ascending);
    f.table.setSort(9, SortOrder::Unsorted);
    CHECK_FALSE(f.table.sortColumn());
    CHECK(sorts == std::vector<std::pair<std::size_t, SortOrder>>{
                       {1, SortOrder::Ascending}, {1, SortOrder::Unsorted}, {1, SortOrder::Descending},
                       {1, SortOrder::Unsorted}, {1, SortOrder::Ascending}, {1, SortOrder::Unsorted}});
}

TEST_CASE("setColumns drops a sort and announces the column that was sorted") {
    Fixture f;
    std::vector<std::pair<std::size_t, SortOrder>> sorts;
    f.table.onSortChanged([&](std::size_t c, SortOrder o) { sorts.emplace_back(c, o); });
    f.table.setColumns({col("Row", 100), col("Name", 120)});  // nothing sorted: no signal
    CHECK(sorts.empty());
    f.table.setSort(1, SortOrder::Descending);
    f.table.moveColumn(1, 0);  // the sorted column is now at 0
    f.table.setColumns({col("Row", 100), col("Name", 120)});
    CHECK_FALSE(f.table.sortColumn());
    CHECK(f.table.sortOrder() == SortOrder::Unsorted);
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 1, 2, 3, 4});
    CHECK(sorts == std::vector<std::pair<std::size_t, SortOrder>>{{1, SortOrder::Descending}, {0, SortOrder::Unsorted}});
}

TEST_CASE("ties keep model order in both directions") {
    SUBCASE("natural order") {
        Fixture f({"b", "a", "b", "a", "b"});
        f.table.setSort(1, SortOrder::Ascending);
        CHECK(f.order() == std::vector<wb::ItemKey>{1, 3, 0, 2, 4});
        f.table.setSort(1, SortOrder::Descending);
        CHECK(f.order() == std::vector<wb::ItemKey>{0, 2, 4, 1, 3});
    }
    SUBCASE("a comparator") {
        Fixture f;
        auto cols = std::vector<TableColumn>{col("Row", 100), col("Name", 120)};
        cols[1].less = [](std::size_t a, std::size_t b) { return a % 2 < b % 2; };
        f.table.setColumns(cols);
        f.table.setSort(1, SortOrder::Ascending);
        CHECK(f.order() == std::vector<wb::ItemKey>{0, 2, 4, 1, 3});
        f.table.setSort(1, SortOrder::Descending);
        CHECK(f.order() == std::vector<wb::ItemKey>{1, 3, 0, 2, 4});
    }
}

TEST_CASE("a model change from inside the sort's user code discards the stale result") {
    SUBCASE("from text") {
        Fixture f;
        std::vector<std::pair<std::size_t, SortOrder>> sorts;
        f.table.onSortChanged([&](std::size_t c, SortOrder o) { sorts.emplace_back(c, o); });
        // A model whose first column-1 read during the sort inserts a row before the others.
        struct Reentrant : NamesModel {
            mutable std::function<void()> onRead;
            using NamesModel::NamesModel;
            std::string text(std::size_t row, std::size_t column) const override {
                if (column == 1 && onRead) std::exchange(onRead, nullptr)();
                return NamesModel::text(row, column);
            }
        };
        auto m = std::make_shared<Reentrant>(fruit());
        f.table.setModel(m);
        f.ctx.update(0);
        m->onRead = [raw = m.get()] { raw->insert(0, {"aardvark"}); };
        f.table.setSort(1, SortOrder::Ascending);
        f.ctx.update(0);
        CHECK(f.table.body().count() == 6);
        CHECK(f.order() == std::vector<wb::ItemKey>{0, 2, 5, 4, 3, 1});  // aardvark Apple banana file2 file10 pear
        REQUIRE(f.table.body().itemAt(0));
        CHECK(f.table.body().itemAt(0)->cells()[1].text == "aardvark");
        CHECK(sorts == std::vector<std::pair<std::size_t, SortOrder>>{{1, SortOrder::Ascending}});
    }
    SUBCASE("from a comparator") {
        Fixture f;
        bool armed = true;
        NamesModel* model = f.model.get();
        auto cols = std::vector<TableColumn>{col("Row", 100), col("Name", 120)};
        cols[1].less = [&armed, model](std::size_t a, std::size_t b) {
            if (armed) {
                armed = false;
                model->erase(0, 2);  // pear, Apple
            }
            return a > b;
        };
        f.table.setColumns(cols);
        f.table.setSort(1, SortOrder::Ascending);
        f.ctx.update(0);
        CHECK(f.table.body().count() == 3);
        CHECK(f.order() == std::vector<wb::ItemKey>{2, 1, 0});
        REQUIRE(f.table.body().itemAt(0));
        CHECK(f.table.body().itemAt(0)->cells()[1].text == "banana");
    }
}

TEST_CASE("a sort changed by the sort's own user code announces only that change") {
    Fixture f;
    std::vector<std::pair<std::size_t, SortOrder>> sorts;
    f.table.onSortChanged([&](std::size_t c, SortOrder o) { sorts.emplace_back(c, o); });
    TableView* t = &f.table;
    bool armed = true;
    auto cols = std::vector<TableColumn>{col("Row", 100), col("Name", 120)};
    cols[1].less = [&armed, t](std::size_t a, std::size_t b) {
        if (armed) {
            armed = false;
            t->setSort(1, SortOrder::Unsorted);
        }
        return a > b;
    };
    f.table.setColumns(cols);
    f.table.setSort(1, SortOrder::Ascending);
    f.ctx.update(0);
    CHECK_FALSE(f.table.sortColumn());
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 1, 2, 3, 4});
    CHECK(sorts == std::vector<std::pair<std::size_t, SortOrder>>{{1, SortOrder::Unsorted}});
}

TEST_CASE("removing the table from the model's text during a top-level setSort is safe") {
    Fixture f;
    struct Remover : NamesModel {
        mutable TableView* table = nullptr;
        using NamesModel::NamesModel;
        std::string text(std::size_t row, std::size_t column) const override {
            if (column == 1 && table) std::exchange(table, nullptr)->remove();
            return NamesModel::text(row, column);
        }
    };
    auto m = std::make_shared<Remover>(fruit());
    f.table.setModel(m);
    f.ctx.update(0);
    m->table = &f.table;
    f.table.setSort(1, SortOrder::Ascending);  // not inside a dispatch
    f.ctx.update(0);
    CHECK(f.win.root().children().empty());
}

TEST_CASE("an unsortable column ignores clicks") {
    Fixture f;
    auto cols = std::vector<TableColumn>{col("Row", 100), col("Name", 120)};
    cols[1].sortable = false;
    f.table.setColumns(cols);
    f.ctx.update(0);
    int sorts = 0;
    f.table.onSortChanged([&](std::size_t, SortOrder) { ++sorts; });
    f.clickSection(1);
    CHECK(sorts == 0);
    CHECK_FALSE(f.table.sortColumn());
    CHECK(f.order() == std::vector<wb::ItemKey>{0, 1, 2, 3, 4});
}

TEST_CASE("setSortingEnabled(false) ignores clicks") {
    Fixture f;
    int sorts = 0;
    f.table.onSortChanged([&](std::size_t, SortOrder) { ++sorts; });
    f.table.setSortingEnabled(false);
    f.clickSection(1);
    CHECK(sorts == 0);
    CHECK_FALSE(f.table.sortColumn());
    f.table.setSortingEnabled(true);
    f.clickSection(1);
    CHECK(sorts == 1);
}

TEST_CASE("dragging a section past its neighbour moves the column") {
    Fixture f;
    std::vector<std::pair<std::size_t, std::size_t>> moves;
    int sorts = 0;
    f.table.onColumnMoved([&](std::size_t a, std::size_t b) { moves.emplace_back(a, b); });
    f.table.onSortChanged([&](std::size_t, SortOrder) { ++sorts; });
    const float y = f.headerY();
    f.pointer(PointerAction::Down, {50, y});
    f.pointer(PointerAction::Move, {120, y});
    f.pointer(PointerAction::Move, {190, y});  // the section's centre past the neighbour's
    CHECK(moves.empty());
    CHECK(f.table.column(0).title == "Row");
    f.pointer(PointerAction::Up, {190, y});
    CHECK(moves == std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}});
    CHECK(f.table.column(0).title == "Name");
    CHECK(f.table.column(1).title == "Row");
    CHECK(sorts == 0);
    // Not past the neighbour's centre: no move.
    f.pointer(PointerAction::Down, {50, y});
    f.pointer(PointerAction::Move, {80, y});
    f.pointer(PointerAction::Up, {80, y});
    CHECK(moves.size() == 1);
    CHECK(sorts == 0);
    // Back to the first place, from the right.
    const wb::Rect r1 = f.table.header().sectionRect(1);
    f.pointer(PointerAction::Down, {r1.x + 10, y});
    f.pointer(PointerAction::Move, {5, y});
    f.pointer(PointerAction::Up, {5, y});
    CHECK(moves == std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}, {1, 0}});
    // A press and release without moving sorts instead.
    f.clickSection(0);
    CHECK(sorts == 1);
    CHECK(moves.size() == 2);
}

TEST_CASE("a drag past no visible section moves nothing, hidden columns aside") {
    Fixture f;
    auto cols = std::vector<TableColumn>{col("Row", 100), col("Hidden", 50), col("Name", 120)};
    cols[1].visible = false;
    f.table.setColumns(cols);
    f.ctx.update(0);
    std::vector<std::pair<std::size_t, std::size_t>> moves;
    f.table.onColumnMoved([&](std::size_t a, std::size_t b) { moves.emplace_back(a, b); });
    const float y = f.headerY();
    // Right by 10: Name's centre (160) not passed.
    f.pointer(PointerAction::Down, {50, y});
    f.pointer(PointerAction::Move, {60, y});
    f.pointer(PointerAction::Up, {60, y});
    CHECK(moves.empty());
    // Name left by 10: Row's centre (50) not passed.
    f.pointer(PointerAction::Down, {160, y});
    f.pointer(PointerAction::Move, {150, y});
    f.pointer(PointerAction::Up, {150, y});
    CHECK(moves.empty());
    CHECK(f.table.column(0).title == "Row");
    CHECK(f.table.column(2).title == "Name");
    // Past Name: Row lands after it.
    f.pointer(PointerAction::Down, {50, y});
    f.pointer(PointerAction::Move, {200, y});
    f.pointer(PointerAction::Up, {200, y});
    CHECK(moves == std::vector<std::pair<std::size_t, std::size_t>>{{0, 2}});
    CHECK(f.table.column(2).title == "Row");
    CHECK(f.table.header().sectionRect(2).x > f.table.header().sectionRect(1).x);
}

TEST_CASE("a quick touch swipe on the header never drags a column and a tap still sorts") {
    Fixture f;
    std::vector<std::pair<std::size_t, std::size_t>> moves;
    int sorts = 0;
    f.table.onColumnMoved([&](std::size_t a, std::size_t b) { moves.emplace_back(a, b); });
    f.table.onSortChanged([&](std::size_t, SortOrder) { ++sorts; });
    const float y = f.headerY();
    SUBCASE("a quick swipe neither drags nor sorts") {
        f.pointer(PointerAction::Down, {50, y}, PointerType::Touch);
        f.ctx.update(0.1);
        f.pointer(PointerAction::Move, {190, y}, PointerType::Touch);
        f.ctx.update(0.6);
        f.pointer(PointerAction::Move, {200, y}, PointerType::Touch);
        f.pointer(PointerAction::Up, {200, y}, PointerType::Touch);
        CHECK(moves.empty());
        CHECK(sorts == 0);
        CHECK(f.table.column(0).title == "Row");
    }
    SUBCASE("a long press then a move drags") {
        f.pointer(PointerAction::Down, {50, y}, PointerType::Touch);
        f.pointer(PointerAction::Move, {53, y}, PointerType::Touch);  // within the slop
        f.ctx.update(0.6);
        f.pointer(PointerAction::Move, {190, y}, PointerType::Touch);
        CHECK(moves.empty());
        f.pointer(PointerAction::Up, {190, y}, PointerType::Touch);
        CHECK(moves == std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}});
        CHECK(sorts == 0);
    }
    SUBCASE("a quick tap sorts") {
        f.clickSection(1, PointerType::Touch);
        CHECK(sorts == 1);
        CHECK(moves.empty());
        CHECK(f.table.sortColumn() == std::optional<std::size_t>{1});
    }
}

TEST_CASE("a quick touch swipe on the header pans the body horizontally") {
    Fixture f;
    f.table.setColumns({col("Row", 300), col("Name", 300)});  // 600 wide in a 400 window
    f.ctx.update(0);
    std::vector<std::pair<std::size_t, std::size_t>> moves;
    int sorts = 0;
    f.table.onColumnMoved([&](std::size_t a, std::size_t b) { moves.emplace_back(a, b); });
    f.table.onSortChanged([&](std::size_t, SortOrder) { ++sorts; });
    const float y = f.headerY();
    const float x0 = f.table.header().sectionRect(1).x;
    f.pointer(PointerAction::Down, {250, y}, PointerType::Touch);
    f.pointer(PointerAction::Move, {230, y}, PointerType::Touch);
    CHECK(f.table.body().scrollOffset().x == doctest::Approx(20));
    f.pointer(PointerAction::Move, {150, y}, PointerType::Touch);
    CHECK(f.table.body().scrollOffset().x == doctest::Approx(100));
    CHECK(f.table.header().sectionRect(1).x == doctest::Approx(x0 - 100));  // in step
    f.pointer(PointerAction::Move, {-200, y}, PointerType::Touch);  // clamped at the content's end
    CHECK(f.table.body().scrollOffset().x == doctest::Approx(200));
    f.pointer(PointerAction::Move, {200, y}, PointerType::Touch);
    CHECK(f.table.body().scrollOffset().x == doctest::Approx(50));
    f.pointer(PointerAction::Up, {200, y}, PointerType::Touch);
    CHECK(moves.empty());
    CHECK(sorts == 0);
    CHECK(f.table.body().scrollOffset().x == doctest::Approx(50));
    // A long press still drags the section, a tap still sorts.
    f.pointer(PointerAction::Down, {f.table.header().sectionRect(0).x + 100, y}, PointerType::Touch);
    f.ctx.update(0.6);
    f.pointer(PointerAction::Move, {f.table.header().sectionRect(1).x + 250, y}, PointerType::Touch);
    f.pointer(PointerAction::Up, {f.table.header().sectionRect(1).x + 250, y}, PointerType::Touch);
    CHECK(moves == std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}});
    CHECK(f.table.body().scrollOffset().x == doctest::Approx(50));
    const float tapX = f.table.header().sectionRect(1).x + 50;  // the section's visible part
    f.pointer(PointerAction::Down, {tapX, y}, PointerType::Touch);
    f.pointer(PointerAction::Up, {tapX, y}, PointerType::Touch);
    CHECK(sorts == 1);
    CHECK(f.table.body().scrollOffset().x == doctest::Approx(50));
}

TEST_CASE("a scrollToIndex requested before a sort reveals the same model row after it") {
    Fixture f(numbered(1000));
    f.table.body().scrollToIndex(5);  // model row 5, at the top already
    f.table.setSort(1, SortOrder::Descending);  // row 5 moves to index 994
    f.ctx.update(0);
    REQUIRE(f.table.body().itemAt(994));
    CHECK(f.table.body().itemAt(994)->key() == 5);
    const wb::Rect row = f.table.body().itemRect(994);
    const wb::Rect view = f.table.body().bounds();
    CHECK(row.y >= view.y);
    CHECK(row.y + row.h <= view.y + view.h + 0.01f);
}

TEST_CASE("removing the table from a sortChanged handler is safe") {
    Fixture f(numbered(1000));
    TableView* t = &f.table;
    f.table.onSortChanged([t](std::size_t, SortOrder) { t->remove(); });
    f.clickSection(1);
    f.ctx.update(0);
    CHECK(f.win.root().children().empty());
    f.pointer(PointerAction::Move, {50, 10});
    CHECK(f.win.root().children().empty());
}

TEST_CASE("Escape cancels a header column drag or resize, with focus elsewhere") {
    Fixture f;
    std::vector<std::pair<std::size_t, std::size_t>> moves;
    int sorts = 0, resizes = 0;
    f.table.onColumnMoved([&](std::size_t a, std::size_t b) { moves.emplace_back(a, b); });
    f.table.onSortChanged([&](std::size_t, SortOrder) { ++sorts; });
    f.table.onColumnResized([&](std::size_t) { ++resizes; });
    // The body has focus (a click on a row); the header never takes it.
    const wb::Rect row = f.table.body().itemRect(1);
    f.pointer(PointerAction::Down, {row.x + 10, row.y + row.h * 0.5f});
    f.pointer(PointerAction::Up, {row.x + 10, row.y + row.h * 0.5f});
    REQUIRE(f.table.body().hasFocus());
    auto escape = [&] {
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Escape, true, false, {}});
        f.ctx.update(0);
    };
    const float y = f.headerY();
    // A column drag: Escape, then the release moves nothing and sorts nothing.
    f.pointer(PointerAction::Down, {50, y});
    f.pointer(PointerAction::Move, {120, y});
    f.pointer(PointerAction::Move, {190, y});
    escape();
    f.pointer(PointerAction::Move, {200, y});
    f.pointer(PointerAction::Up, {200, y});
    CHECK(moves.empty());
    CHECK(sorts == 0);
    CHECK(f.table.column(0).title == "Row");
    // A resize: Escape restores the width it started from, with no columnResized.
    const float e0 = f.table.header().sectionRect(0).x + f.table.header().sectionRect(0).w;
    f.pointer(PointerAction::Down, {e0, y});
    f.pointer(PointerAction::Move, {e0 + 50, y});
    CHECK(f.table.column(0).width == doctest::Approx(150));
    escape();
    CHECK(f.table.column(0).width == doctest::Approx(100));
    f.pointer(PointerAction::Move, {e0 + 80, y});
    f.pointer(PointerAction::Up, {e0 + 80, y});
    f.ctx.update(0);
    CHECK(f.table.column(0).width == doctest::Approx(100));
    CHECK(resizes == 0);
    // Escape with no gesture is not the header's: the body hears it as before (no crash, no
    // change), and a later drag works.
    escape();
    f.pointer(PointerAction::Down, {50, y});
    f.pointer(PointerAction::Move, {120, y});
    f.pointer(PointerAction::Move, {190, y});
    f.pointer(PointerAction::Up, {190, y});
    CHECK(moves == std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}});
}

TEST_CASE("dragging a header section near the edge auto-scrolls the body horizontally") {
    Fixture f;
    f.table.setColumns({col("A", 300), col("B", 300), col("C", 300)});
    f.ctx.update(0);
    std::vector<std::pair<std::size_t, std::size_t>> moves;
    f.table.onColumnMoved([&](std::size_t a, std::size_t b) { moves.emplace_back(a, b); });
    const float y = f.headerY();
    const float right = f.table.header().bounds().x + f.table.header().bounds().w;
    f.pointer(PointerAction::Down, {50, y});
    f.pointer(PointerAction::Move, {100, y});
    f.pointer(PointerAction::Move, {right - 10, y});  // held near the right edge
    CHECK(f.table.body().scrollOffset().x == 0);
    for (int i = 0; i < 40; ++i) f.ctx.update(1.0 / 60);
    const float scrolled = f.table.body().scrollOffset().x;
    CHECK(scrolled > 200);
    // The header follows the body.
    CHECK(f.table.header().sectionRect(1).x == doctest::Approx(f.table.header().bounds().x + 300 - scrolled));
    f.pointer(PointerAction::Up, {right - 10, y});
    // Carried past C's centre by the scroll (without it, only past B's).
    CHECK(moves == std::vector<std::pair<std::size_t, std::size_t>>{{0, 2}});
    // Away from the edges nothing scrolls.
    f.table.body().setScrollOffset({0, 0});
    f.ctx.update(0);
    f.pointer(PointerAction::Down, {50, y});
    f.pointer(PointerAction::Move, {150, y});
    for (int i = 0; i < 10; ++i) f.ctx.update(1.0 / 60);
    CHECK(f.table.body().scrollOffset().x == 0);
    f.pointer(PointerAction::Up, {150, y});
}
