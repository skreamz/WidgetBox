// Editing the cells of a TableView in place, and its open edit through sorts and column changes.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ItemKey;
using wb::Key;
using wb::SortOrder;
using wb::TextField;
using Row = std::vector<std::string>;
using Started = std::tuple<ItemKey, std::size_t, std::string>;
using Ended = std::tuple<ItemKey, std::size_t, bool>;
using Write = std::tuple<std::size_t, std::size_t, std::string>;

constexpr wb::Modifiers kShift{.shift = true};

// A grid of texts. Reads outside it fail the test.
struct Cells : wb::ListModel {
    std::vector<Row> rows;
    std::vector<Write> writes;  // what commitEdit was given: row, column, text
    std::function<bool(std::size_t, std::size_t)> can;
    std::function<std::optional<std::string>(const std::string&)> refuse;
    std::function<void()> inCommit;
    bool icons = false;

    explicit Cells(std::vector<Row> r) : rows(std::move(r)) {}
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        REQUIRE(row < rows.size());
        return column < rows[row].size() ? rows[row][column] : std::string();
    }
    std::optional<wb::Icon> icon(std::size_t row, std::size_t) const override {
        REQUIRE(row < rows.size());
        return icons ? std::optional<wb::Icon>(wb::Icon{}) : std::nullopt;
    }
    bool canEdit(std::size_t row, std::size_t column) const override {
        REQUIRE(row < rows.size());
        return !can || can(row, column);
    }
    std::optional<std::string> commitEdit(std::size_t row, std::size_t column, std::string text) override {
        REQUIRE(row < rows.size());
        writes.emplace_back(row, column, text);
        if (inCommit) inCommit();
        if (refuse)
            if (auto r = refuse(text)) return r;
        rows[row].at(column) = std::move(text);
        rowsChanged.emit(row, 1);
        return std::nullopt;
    }
    void insertRow(std::size_t at, Row r) {
        rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(at), std::move(r));
        rowsInserted.emit(at, 1);
    }
    void removeRow(std::size_t at) {
        rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(at));
        rowsRemoved.emit(at, 1);
    }
};

std::vector<Row> people() { return {{"ann", "1", "red"}, {"bob", "2", "blue"}, {"cid", "3", "green"}}; }

// A 300 x 200 window with a table of three 80 wide columns (ids a, b, c) and 20 high rows.
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::TableView* table = &win.root().add<wb::TableView>();
    std::shared_ptr<Cells> model;
    std::vector<Started> started;
    std::vector<Ended> ended;
    std::vector<ItemKey> activations;
    wb::ScopedConnection gone;

    explicit Fixture(std::vector<Row> rows = people(), float width = 80) : model(std::make_shared<Cells>(std::move(rows))) {
        ctx.setAppleModifiers(false);
        table->layout().stretch = 1;
        table->setStretchLastColumn(false);
        table->setColumns({{.title = "A", .width = width, .id = "a"},
                           {.title = "B", .width = width, .id = "b"},
                           {.title = "C", .width = width, .id = "c"}});
        table->body().setRowHeight(20);
        table->setModel(model);
        table->setEditable(true);
        table->editStarted.connect(
            [this](ItemKey k, std::size_t c, TextField& f) { started.emplace_back(k, c, f.text()); });
        table->editEnded.connect([this](ItemKey k, std::size_t c, bool ok) { ended.emplace_back(k, c, ok); });
        table->onActivated([this](ItemKey k) { activations.push_back(k); });
        gone = table->destroyed.connect([this] { table = nullptr; });
        update();
        table->body().focus();
        update();
    }
    void update() { ctx.update(0); }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        update();
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        update();
    }
    void type(const std::string& text) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{text});
        update();
    }
    void doubleClick(wb::Vec2 p) {
        for (const int clicks : {1, 2}) {
            wb::PointerEvent e{wb::PointerAction::Down, wb::PointerType::Mouse, p, 0, 0};
            e.clicks = clicks;
            ctx.queueEvent(win.id(), e);
            ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p, 0, 0});
            update();
        }
    }
    // Cell `column` (a display index) of view row `row`, in window units.
    wb::Rect cell(std::size_t row, std::size_t column) const {
        const wb::Rect h = table->header().sectionRect(column);
        const wb::Rect r = table->body().itemRect(row);
        return {h.x, r.y, h.w, r.h};
    }
    TextField* editor() const {
        if (!table) return nullptr;
        for (const auto& c : table->body().children())
            if (auto* f = dynamic_cast<TextField*>(c.get())) return f;
        return nullptr;
    }
    std::string edited() const {
        const TextField* f = editor();
        return f ? f->text() : "(none)";
    }
    // Whether the editor lies in that cell, over most of it.
    void checkOver(std::size_t row, std::size_t column) const {
        CAPTURE(row);
        CAPTURE(column);
        REQUIRE(editor());
        const wb::Rect e = editor()->bounds(), c = cell(row, column);
        CHECK(e.x >= c.x - 0.01f);
        CHECK(e.x + e.w <= c.x + c.w + 0.01f);
        CHECK(e.y >= c.y - 0.01f);
        CHECK(e.y + e.h <= c.y + c.h + 0.01f);
        CHECK(e.w > c.w * 0.7f);
    }
};

}  // namespace

TEST_CASE("a cell's editor is named after its column") {
    Fixture f({{"ann", "1", "red"}, {"", "2", "blue"}});
    auto name = [&] {
        REQUIRE(f.editor());
        wb::AccessInfo info;
        f.editor()->describeAccessibilityInto(info);
        return info.name;
    };
    f.table->setColumns({{.title = "Name"}, {.title = "Age"}, {.title = ""}});
    f.update();
    REQUIRE(f.table->beginEdit(0, 0));
    CHECK(name() == "Name");
    f.type("typed");
    CHECK(name() == "Name");
    f.key(Key::Tab);
    CHECK(name() == "Age");
    // No title: the row's text, then the view's name, then a word of the library's.
    f.key(Key::Tab);
    CHECK(name() == "typed");
    REQUIRE(f.table->beginEdit(1, 2));
    CHECK(name() == "Text");
    f.table->body().setAccessibleName("People");
    REQUIRE(f.table->beginEdit(1, 1));
    CHECK(name() == "Age");
    REQUIRE(f.table->beginEdit(1, 2));
    CHECK(name() == "People");
    // The app's name wins, for that edit only.
    f.table->editStarted.connect([](ItemKey, std::size_t column, TextField& field) {
        if (column == 0) field.setAccessibleName("Mine");
    });
    REQUIRE(f.table->beginEdit(0, 0));
    CHECK(name() == "Mine");
    f.table->setSort(1, SortOrder::Descending);
    f.update();
    CHECK(name() == "Mine");
    f.key(Key::Tab);
    CHECK(name() == "Age");
}

TEST_CASE("table editing is off by default") {
    wb::TableView t;
    CHECK_FALSE(t.editable());
    CHECK_FALSE(t.editOnDoubleClick());
    CHECK_FALSE(t.editing());
    CHECK(t.commitEditor());
    t.cancelEditor();
    Fixture f;
    f.table->setEditable(false);
    f.table->setEditOnDoubleClick(true);
    CHECK_FALSE(f.table->beginEdit(0, 0));
    f.doubleClick(f.cell(1, 1).center());
    CHECK(f.activations == std::vector<ItemKey>{1});
    CHECK(f.started.empty());
}

TEST_CASE("F2 and double-click pick the cell") {
    Fixture f;
    f.model->can = [](std::size_t row, std::size_t column) { return column != 0 && row != 2; };
    f.key(Key::Down);
    f.key(Key::F2);  // the first column cannot be edited
    CHECK(f.started == std::vector<Started>{{0, 1, "1"}});
    f.checkOver(0, 1);
    f.type("9");
    f.key(Key::Enter);
    CHECK(f.model->writes == std::vector<Write>{{0, 1, "9"}});
    CHECK(f.ended == std::vector<Ended>{{0, 1, true}});
    CHECK(f.table->body().hasFocus());
    // A hidden column is not picked.
    f.table->setColumnVisible(1, false);
    f.update();
    f.key(Key::F2);
    CHECK(f.started.back() == Started{0, 2, "red"});
    f.key(Key::Escape);
    f.table->setColumnVisible(1, true);
    f.update();
    // A row with no editable cell.
    REQUIRE(f.table->body().setCurrent(2));
    f.started.clear();
    f.key(Key::F2);
    CHECK_FALSE(f.table->editing());
    // Double-click activates until it is asked to edit.
    f.doubleClick(f.cell(1, 2).center());
    CHECK(f.activations == std::vector<ItemKey>{1});
    f.table->setEditOnDoubleClick(true);
    CHECK(f.table->editOnDoubleClick());
    f.doubleClick(f.cell(1, 2).center());
    CHECK(f.started == std::vector<Started>{{1, 2, "blue"}});
    f.checkOver(1, 2);
    CHECK(f.activations.size() == 1);
    f.key(Key::Escape);
    // On a cell that cannot be edited, and beside the columns, it still activates.
    f.doubleClick(f.cell(1, 0).center());
    f.doubleClick({290, f.cell(1, 0).center().y});
    CHECK(f.activations.size() == 3);
    CHECK(f.started.size() == 1);
}

TEST_CASE("the model gets the model column and the signals the display index") {
    Fixture f;
    f.table->moveColumn(2, 0);  // C A B
    f.update();
    std::vector<std::size_t> body;
    f.table->body().editStarted.connect([&](ItemKey, std::size_t c, TextField&) { body.push_back(c); });
    REQUIRE(f.table->beginEdit(1, 0));
    CHECK(f.started == std::vector<Started>{{1, 0, "blue"}});
    CHECK(body == std::vector<std::size_t>{0});
    f.type("pink");
    CHECK(f.table->commitEditor());
    CHECK(f.model->writes == std::vector<Write>{{1, 2, "pink"}});
    CHECK(f.ended == std::vector<Ended>{{1, 0, true}});
    CHECK(f.table->body().beginEdit(1, 1));  // the body's columns are the same ones
    CHECK(f.edited() == "bob");
    f.table->cancelEditor();
    CHECK_FALSE(f.table->editing());
    CHECK_FALSE(f.table->beginEdit(1, 3));
    CHECK_FALSE(f.table->beginEdit(3, 0));
    f.table->setColumnVisible(1, false);
    CHECK_FALSE(f.table->beginEdit(1, 1));
}

TEST_CASE("Tab walks the editable cells") {
    Fixture f({{"ann", "1", "red"}, {"bob", "2", "blue"}});
    f.model->can = [](std::size_t, std::size_t column) { return column != 1; };
    REQUIRE(f.table->beginEdit(0, 0));
    for (int i = 0; i < 3; ++i) f.key(Key::Tab);
    CHECK(f.started == std::vector<Started>{{0, 0, "ann"}, {0, 2, "red"}, {1, 0, "bob"}, {1, 2, "blue"}});
    f.key(Key::Tab);
    CHECK_FALSE(f.table->editing());
    CHECK(f.table->body().hasFocus());
    CHECK(f.started.size() == 4);
    f.started.clear();
    REQUIRE(f.table->beginEdit(1, 2));
    for (int i = 0; i < 4; ++i) f.key(Key::Tab, kShift);
    CHECK(f.started == std::vector<Started>{{1, 2, "blue"}, {1, 0, "bob"}, {0, 2, "red"}, {0, 0, "ann"}});
    CHECK_FALSE(f.table->editing());
    CHECK(f.model->writes.empty());
}

TEST_CASE("Tab follows the columns' order and skips hidden ones and delegates") {
    Fixture f({{"ann", "1", "red"}, {"bob", "2", "blue"}});
    wb::TableColumn box{.title = "Box", .width = 40, .modelColumn = 0};
    box.delegate.create = [](wb::ViewItem& item) -> wb::Widget& { return item.add<wb::Label>("x"); };
    f.table->addColumn(box);
    f.table->moveColumn(2, 0);  // C A B Box
    f.table->setColumnVisible(1, false);
    f.update();
    CHECK_FALSE(f.table->beginEdit(0, 3));
    REQUIRE(f.table->beginEdit(0, 0));
    f.key(Key::Tab);
    f.key(Key::Tab);
    CHECK(f.started == std::vector<Started>{{0, 0, "red"}, {0, 2, "1"}, {1, 0, "blue"}});
}

TEST_CASE("a cell edit follows a sort") {
    Fixture f({{"ann", "1", "red"}, {"bob", "2", "blue"}, {"cid", "3", "green"}, {"dan", "4", "grey"}});
    f.table->setSort(0, SortOrder::Ascending);
    f.update();
    REQUIRE(f.table->beginEdit(1, 0));
    f.type("zoe");
    SUBCASE("Tab goes on in the row, at its new place") {
        f.key(Key::Tab);
        CHECK(f.model->writes == std::vector<Write>{{1, 0, "zoe"}});
        CHECK(f.table->body().keyOfIndex(3) == ItemKey{1});
        CHECK(f.started.back() == Started{1, 1, "2"});
        f.checkOver(3, 1);
    }
    SUBCASE("from the last cell Tab goes to the row that was next before the commit") {
        f.key(Key::Escape);
        f.table->setSort(2, SortOrder::Ascending);  // blue green grey red: 1 2 3 0
        f.update();
        REQUIRE(f.table->beginEdit(2, 2));
        f.type("zinc");
        f.key(Key::Tab);
        CHECK(f.model->writes == std::vector<Write>{{2, 2, "zinc"}});
        CHECK(f.table->body().keyOfIndex(3) == ItemKey{2});
        CHECK(f.started.back() == Started{3, 0, "dan"});
        f.checkOver(1, 0);
    }
    SUBCASE("a sort and changed rows take the open edit along") {
        f.table->setSort(0, SortOrder::Descending);
        f.model->insertRow(0, {"abe", "0", "tan"});  // bob is row 2
        f.model->removeRow(1);                       // row 1
        f.update();
        f.checkOver(2, 0);  // dan cid bob abe
        f.key(Key::Enter);
        CHECK(f.model->writes == std::vector<Write>{{1, 0, "zoe"}});
        CHECK(f.ended == std::vector<Ended>{{1, 0, true}});
    }
}

TEST_CASE("a cell edit follows its column and cancels when it is hidden") {
    Fixture f;
    REQUIRE(f.table->beginEdit(1, 1));
    f.type("7");
    SUBCASE("moves, resizes and other columns hidden") {
        f.table->moveColumn(1, 2);
        f.update();
        f.checkOver(1, 2);
        f.table->setColumnWidth(2, 120);
        f.table->setColumnWidth(0, 50);
        f.update();
        f.checkOver(1, 2);
        f.table->setColumnVisible(0, false);
        f.update();
        f.checkOver(1, 2);
        CHECK(f.ended.empty());
        f.key(Key::Enter);
        CHECK(f.model->writes == std::vector<Write>{{1, 1, "7"}});
        CHECK(f.ended == std::vector<Ended>{{1, 2, true}});
    }
    SUBCASE("hidden") {
        f.table->setColumnVisible(1, false);
        CHECK_FALSE(f.table->editing());
        CHECK(f.ended == std::vector<Ended>{{1, 1, false}});
        CHECK(f.table->body().hasFocus());
        f.update();
        CHECK_FALSE(f.editor());
    }
    SUBCASE("replaced, even by a column with the same id") {
        f.table->setColumns({{.title = "New", .id = "n"}, {.title = "Other", .id = "o"}, {.title = "B", .id = "b"}});
        CHECK_FALSE(f.table->editing());
        CHECK(f.ended == std::vector<Ended>{{1, 1, false}});  // the last index it had
    }
    SUBCASE("a restored layout that moves it") {
        f.table->restoreLayoutState({.columns = {{"b", 90}, {"c", 60}, {"a", 60}}, .sortColumn = {}});
        f.update();
        f.checkOver(1, 0);
        f.key(Key::Enter);
        CHECK(f.model->writes == std::vector<Write>{{1, 1, "7"}});
        CHECK(f.ended == std::vector<Ended>{{1, 0, true}});
    }
    SUBCASE("a restored layout that hides it") {
        f.table->restoreLayoutState({.columns = {{"b", 90, false}, {"c", 60}, {"a", 60}}, .sortColumn = "a",
                                     .sortOrder = SortOrder::Ascending});
        CHECK_FALSE(f.table->editing());
        CHECK(f.ended == std::vector<Ended>{{1, 0, false}});
    }
    if (f.ended.size() == 1 && !std::get<2>(f.ended[0])) CHECK(f.model->writes.empty());
    CHECK_FALSE(f.table->editing());
}

TEST_CASE("a column hidden while its edit starts, commits or moves on") {
    Fixture f;
    SUBCASE("in currentChanged, as the edit starts") {
        f.table->onCurrentChanged([&](std::optional<ItemKey>) { f.table->setColumnVisible(1, false); });
        CHECK_FALSE(f.table->beginEdit(1, 1));
        CHECK_FALSE(f.table->editing());
        CHECK(f.started.empty());
        CHECK(f.ended.empty());
    }
    SUBCASE("in commitEdit") {
        REQUIRE(f.table->beginEdit(1, 1));
        f.type("7");
        f.model->inCommit = [&] { f.table->setColumnVisible(1, false); };
        f.key(Key::Enter);
        CHECK(f.model->rows[1][1] == "7");
        CHECK(f.ended == std::vector<Ended>{{1, 1, true}});
    }
    SUBCASE("in commitEdit, that refuses") {
        REQUIRE(f.table->beginEdit(1, 1));
        f.type("7");
        f.model->inCommit = [&] { f.table->setColumns({{.title = "X"}}); };
        f.model->refuse = [](const std::string&) { return "no"; };
        f.key(Key::Enter);
        CHECK_FALSE(f.table->editing());
        CHECK(f.ended == std::vector<Ended>{{1, 1, false}});
    }
    SUBCASE("the column Tab goes to") {
        REQUIRE(f.table->beginEdit(1, 0));
        f.type("x");
        f.model->inCommit = [&] { f.table->setColumnVisible(1, false); };
        f.key(Key::Tab);
        CHECK(f.model->writes.size() == 1);
        CHECK_FALSE(f.table->editing());
        CHECK(f.table->body().hasFocus());
    }
}

TEST_CASE("handlers may destroy the table when an edit ends") {
    Fixture f;
    const auto destroy = [&](ItemKey, std::size_t, bool) {
        if (f.table) f.table->remove(wb::Transition::Immediate);
    };
    f.table->editEnded.connect(destroy);
    REQUIRE(f.table->beginEdit(1, 1));
    f.type("7");
    SUBCASE("Enter") { f.key(Key::Enter); }
    SUBCASE("Tab") { f.key(Key::Tab); }
    SUBCASE("its column hidden") { f.table->setColumnVisible(1, false); }
    SUBCASE("the columns replaced") { f.table->setColumns({{.title = "X"}}); }
    SUBCASE("the columns replaced in a sorted table") {
        f.table->setSort(0, SortOrder::Ascending);
        f.table->setColumns({{.title = "X", .id = "a"}});
    }
    SUBCASE("a restored layout") {
        f.table->restoreLayoutState({.columns = {{"b", 90, false}, {"c", 60}, {"a", 60}}, .sortColumn = {}});
    }
    SUBCASE("a reset of a sorted table") {
        f.table->setSort(0, SortOrder::Descending);
        f.model->rows.resize(1);
        f.model->reset.emit();
    }
    SUBCASE("its row removed from a sorted table") {
        f.table->setSort(0, SortOrder::Descending);
        f.model->removeRow(1);
    }
    CHECK(f.table == nullptr);
    CHECK(f.ended.size() == 1);
    f.update();
}

TEST_CASE("an edit in a sideways-scrolled table shows its cell") {
    Fixture f(people(), 200);  // 600 wide in a 300 wide window
    const auto inView = [&](std::size_t row, std::size_t column) {
        f.checkOver(row, column);
        const wb::Rect e = f.editor()->bounds(), v = f.table->body().bounds();
        CHECK(e.x >= v.x - 0.01f);
        CHECK(e.x + e.w <= v.x + v.w + 0.01f);
    };
    REQUIRE(f.table->beginEdit(0, 2));
    f.update();
    inView(0, 2);
    CHECK(f.table->body().scrollOffset().x == doctest::Approx(300));
    f.key(Key::Tab);  // back to the first column
    inView(1, 0);
    CHECK(f.table->body().scrollOffset().x == doctest::Approx(0));
    // The user scrolls: the editor goes with its cell.
    f.table->body().setScrollOffset({60, 0});
    f.update();
    f.checkOver(1, 0);
    CHECK(f.editor()->bounds().x < 0);
    // A cell wider than the view shows from its start.
    f.table->setColumnWidth(1, 500);
    f.update();
    REQUIRE(f.table->beginEdit(1, 1));
    f.update();
    CHECK(f.cell(1, 1).x == doctest::Approx(0));
}

TEST_CASE("a cell's editor leaves its icon and its neighbours uncovered") {
    Fixture f;
    f.model->icons = true;
    f.model->rowsChanged.emit(0, 3);
    f.update();
    REQUIRE(f.table->beginEdit(0, 1));
    f.update();
    const wb::Rect e = f.editor()->bounds(), c = f.cell(0, 1);
    CHECK(e.x >= c.x + wb::ItemView::kIconSize);
    CHECK(e.x + e.w <= c.x + c.w + 0.01f);
    CHECK(e.w > 40);
    f.table->setColumnWidth(1, 32);  // no room for the text beside the icon
    f.update();
    CHECK(f.editor()->bounds().x + f.editor()->bounds().w <= f.cell(0, 1).x + 32.01f);
    CHECK(f.table->editing());
}

TEST_CASE("a cell edit waits while the table is behind its model") {
    auto model = std::make_shared<Cells>(people());
    std::function<void()> handler;
    const wb::ScopedConnection c = model->rowsInserted.connect([&](std::size_t, std::size_t) {
        if (handler) std::exchange(handler, nullptr)();
    });
    for (const bool sorted : {false, true}) {
        CAPTURE(sorted);
        Fixture f;
        f.table->setModel(model);
        if (sorted) f.table->setSort(0, SortOrder::Descending);
        f.update();
        model->writes.clear();
        REQUIRE(f.table->beginEdit(1, 2));
        f.type("teal");
        handler = [&] {
            f.key(Key::F2);
            CHECK_FALSE(f.table->beginEdit(0, 0));
            CHECK_FALSE(f.table->commitEditor());
            CHECK(model->writes.empty());
        };
        model->insertRow(0, {"new", "0", "tan"});
        f.update();
        f.update();
        CHECK(model->writes == std::vector<Write>{{2, 2, "teal"}});
        CHECK(f.ended == std::vector<Ended>{{2, 2, true}});
    }
}

TEST_CASE("an edit does not open once its start left the table behind its model") {
    // An app handler that hears the model before the table starts an edit. What runs as it starts
    // removes the first row, which the table then has not applied.
    const auto run = [](const std::function<void(Fixture&, const std::function<void()>&)>& arrange) {
        Fixture f;
        auto model = std::make_shared<Cells>(people());
        std::function<void()> handler;
        const wb::ScopedConnection c = model->rowsChanged.connect([&](std::size_t, std::size_t) {
            if (const auto h = std::exchange(handler, nullptr)) h();
        });
        f.model = model;
        f.table->setModel(model);
        f.update();
        bool armed = false;
        arrange(f, [&] {
            if (std::exchange(armed, false)) model->removeRow(0);
        });
        int asked = 0;
        handler = [&] {
            armed = true;
            ++asked;
            CHECK_FALSE(f.table->beginEdit(1, 0));
            CHECK_FALSE(armed);
            armed = false;
        };
        model->rowsChanged.emit(2, 1);
        CHECK(asked == 1);
        f.update();
        f.update();
        CHECK_FALSE(f.table->editing());
        CHECK(f.started.empty());
        CHECK(f.ended.empty());
        CHECK(model->rows.size() == 2);
        // It opens once the table has caught up.
        CHECK(f.table->beginEdit(0, 0));
        CHECK(f.started == std::vector<Started>{{0, 0, "bob"}});
    };
    SUBCASE("from currentChanged") {
        run([](Fixture& f, const std::function<void()>& remove) {
            f.table->body().currentChanged.connect([remove](std::optional<ItemKey>) { remove(); });
        });
    }
    SUBCASE("from canEdit") {
        run([](Fixture& f, const std::function<void()>& remove) {
            // The second time: the first answer is looked at again anyway.
            f.model->can = [remove, n = 0](std::size_t, std::size_t) mutable {
                if (++n == 2) remove();
                return true;
            };
        });
    }
    SUBCASE("from the focus moving into the field") {
        run([](Fixture& f, const std::function<void()>& remove) {
            f.table->body().blurred.connect([remove] { remove(); });
        });
    }
}

TEST_CASE("random changes never send a cell edit to another cell") {
    std::uint32_t seed = 4711;
    const auto rnd = [&](std::size_t n) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<std::size_t>(seed >> 8) % n;
    };
    Fixture f;
    for (int i = 3; i < 9; ++i) f.model->insertRow(0, {"n" + std::to_string(i), std::to_string(i), "c"});
    int next = 100;
    for (int round = 0; round < 300; ++round) {
        CAPTURE(round);
        for (std::size_t c = 0; c < 3; ++c) f.table->setColumnVisible(c, true);
        const std::size_t row = rnd(f.model->rows.size()), shown = rnd(3);
        const std::size_t column = f.table->column(shown).modelColumn;
        const std::string mark = "id" + std::to_string(round), typed = "t" + std::to_string(rnd(50));
        f.model->rows[row].resize(3);
        f.model->rows[row].push_back(mark);  // finds the row again, unseen by the table
        REQUIRE(f.table->beginEdit(row, shown));
        f.type(typed);
        f.ended.clear();
        f.model->writes.clear();
        bool hidden = false;
        for (int step = 0; step < 4; ++step) {
            const std::size_t n = f.model->rows.size();
            switch (rnd(7)) {
            case 0: f.model->insertRow(rnd(n + 1), {"i" + std::to_string(next++), "0", "x"}); break;
            case 1:
                if (n > 4) f.model->removeRow(rnd(n));
                break;
            case 2: f.table->setSort(rnd(3), rnd(2) ? SortOrder::Ascending : SortOrder::Descending); break;
            case 3: f.table->setSort(0, SortOrder::Unsorted); break;
            case 4: f.table->moveColumn(rnd(3), rnd(3)); break;
            case 5: {
                const std::size_t c = rnd(3);
                f.table->setColumnVisible(c, false);
                hidden = hidden || f.table->column(c).modelColumn == column;
                break;
            }
            default: f.update(); break;
            }
        }
        const auto it = std::find_if(f.model->rows.begin(), f.model->rows.end(),
                                     [&](const Row& r) { return r.size() == 4 && r[3] == mark; });
        const bool there = it != f.model->rows.end() && !hidden;
        CHECK(f.table->editing() == there);
        const auto at = static_cast<std::size_t>(it - f.model->rows.begin());
        const bool changes = there && (*it)[column] != typed;
        f.key(Key::Enter);
        if (changes) CHECK(f.model->writes == std::vector<Write>{{at, column, typed}});
        else CHECK(f.model->writes.empty());
        CHECK(f.ended.size() == 1);
        CHECK_FALSE(f.table->editing());
    }
}

TEST_CASE("a cell's edit starts from the model's editText") {
    // Column 1 shows a unit that is no part of the text to edit.
    struct Units : wb::ListModel {
        std::vector<std::string> sizes{"10", "20"};
        std::size_t rowCount() const override { return sizes.size(); }
        std::string text(std::size_t row, std::size_t column) const override {
            return column == 1 ? sizes.at(row) + " kB" : "asset";
        }
        bool canEdit(std::size_t, std::size_t) const override { return true; }
        std::optional<std::string> editText(std::size_t row, std::size_t column) const override {
            return column == 1 ? std::optional(sizes.at(row)) : std::nullopt;
        }
        std::optional<std::string> commitEdit(std::size_t row, std::size_t, std::string text) override {
            sizes.at(row) = std::move(text);
            rowsChanged.emit(row, 1);
            return std::nullopt;
        }
    };
    Fixture f;
    const auto units = std::make_shared<Units>();
    f.table->setModel(units);
    f.table->moveColumn(1, 0);  // by the model's column, wherever it is shown
    f.update();
    REQUIRE(f.table->beginEdit(1, 0));
    f.type("25");
    f.key(Key::Enter);
    CHECK(units->sizes == std::vector<std::string>{"10", "25"});
    REQUIRE(f.table->beginEdit(0, 1));  // none given: the shown text
    CHECK(f.started == std::vector<Started>{{1, 0, "20"}, {0, 1, "asset"}});
}
