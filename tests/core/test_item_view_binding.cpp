// Rows bound with lists and strings that a view keeps from one pass to the next: what user code in a
// bind does (throw, change the model or the columns, scroll, remove the view) leaves every row with
// its own text, and nothing of another one.
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// Texts and, now and then, an icon; a hook runs in each read of a text.
struct HookModel : wb::ListModel {
    std::vector<std::string> rows;
    std::function<void()> hook;
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        if (hook) {
            const std::function<void()> h = hook;
            h();
        }
        return row < rows.size() ? rows[row] + "/" + std::to_string(column) : std::string();
    }
    std::optional<wb::Icon> icon(std::size_t row, std::size_t) const override {
        if (row >= rows.size() || rows[row].size() % 3 != 0) return std::nullopt;  // follows the data
        return wb::Icon{.texture = static_cast<wb::TextureId>(rows[row].size() + 1)};
    }
};

enum class Kind : std::uint8_t { List, Grid, Table, DelegateTable };
constexpr std::array kKinds{Kind::List, Kind::Grid, Kind::Table, Kind::DelegateTable};

struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    std::shared_ptr<HookModel> model = std::make_shared<HookModel>();
    wb::ItemView* view = nullptr;
    wb::TableView* table = nullptr;
    wb::Widget* top = nullptr;

    explicit Rig(Kind kind) {
        for (int i = 0; i < 300; ++i)
            model->rows.push_back(std::string(static_cast<std::size_t>(i % 4) * 12, 'x') + std::to_string(i));
        if (kind == Kind::List) {
            view = &win.root().add<wb::ListView>().setModel(model);
        } else if (kind == Kind::Grid) {
            view = &win.root().add<wb::GridView>().setCellSize({60, 40}).setModel(model);
        } else {
            table = &win.root().add<wb::TableView>();
            table->layout().stretch = 1;
            table->setColumns(columns(kind == Kind::DelegateTable)).setModel(model);
            view = &table->body();
        }
        top = table ? static_cast<wb::Widget*>(table) : view;
        view->setRowHeight(20);
        ctx.update(0);
    }
    std::vector<wb::TableColumn> columns(bool delegated) {
        wb::TableColumn b{.title = "B"};
        if (delegated)
            b.delegate = {[](wb::ViewItem& it) -> wb::Widget& { return it.add<wb::Label>(""); },
                          [m = model](wb::ViewItem& it, wb::Widget& w) {
                              static_cast<wb::Label&>(w).setText(m->text(static_cast<std::size_t>(it.key()), 7));
                          }};
        return {{.title = "A"}, b, {.title = "C"}};
    }
    void settle() {
        for (int i = 0; i < 4; ++i) ctx.update(0);
    }
    // Every row in view shows its own data; one of them may show none (its read threw).
    void check(int blanks = 0) {
        for (std::size_t i = 0; i < view->count() && blanks > 0; ++i) {
            const wb::ViewItem* it = view->itemAt(i);
            if (!it || !it->text().empty()) continue;
            --blanks;
            CHECK_FALSE(it->icon());
            for (const wb::ViewItem::Cell& c : it->cells()) CHECK((c.text.empty() && !c.icon));
            model->rowsChanged.emit(i, 1);  // which reads it again
            ctx.update(0);
        }
        CHECK(blanks == 0);
        std::size_t rows = 0;
        for (std::size_t i = 0; i < view->count(); ++i) {
            const wb::ViewItem* it = view->itemAt(i);
            const wb::Rect r = view->itemRect(i), b = view->bounds();
            if (r.y + r.h > b.y + 1 && r.y < b.y + b.h - 1) {
                ++rows;
                REQUIRE(it);
                CHECK(it->visible());
            }
            if (!it) continue;
            CAPTURE(i);
            if (!table) {
                CHECK(it->text() == model->rows[i] + "/0");
                CHECK(it->icon() == model->icon(i, 0));
                continue;
            }
            REQUIRE(it->cells().size() == table->columnCount());
            for (std::size_t c = 0; c < table->columnCount(); ++c) {
                CAPTURE(c);
                const wb::ViewItem::Cell& cell = it->cells()[c];
                if (table->column(c).delegate.create) {
                    REQUIRE(cell.widget);
                    CHECK(cell.text.empty());
                    CHECK_FALSE(cell.icon);
                    CHECK(static_cast<const wb::Label&>(*cell.widget).text() == model->rows[i] + "/7");
                    continue;
                }
                CHECK_FALSE(cell.widget);
                CHECK(cell.text == model->rows[i] + "/" + std::to_string(table->column(c).modelColumn));
                CHECK(cell.icon == model->icon(i, 0));
            }
        }
        CHECK(rows > 5);
    }
};

}  // namespace

TEST_CASE("user code in a bind leaves every row its own text") {
    for (const Kind kind : kKinds) {
        CAPTURE(static_cast<int>(kind));
        // In the first read of a pass, in the middle of a row, and in a later row.
        for (const int nth : {1, 2, 5, 12}) {
            CAPTURE(nth);
            Rig f(kind);
            f.check();
            int reads = 0;
            const auto during = [&](std::function<void()> act) {
                f.model->hook = [&reads, nth, run = std::move(act)] {
                    if (++reads == nth) run();
                };
                f.view->setScrollOffset({0, 1500});
            };
            SUBCASE("a throw") {
                during([] { throw std::runtime_error("read"); });
                CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
                f.settle();  // the row does not throw again, and the others are bound
                // A delegate's own bind reads too: the row then has its text, and keeps it.
                bool blank = false;
                for (std::size_t i = 0; i < f.view->count(); ++i)
                    if (const wb::ViewItem* it = f.view->itemAt(i)) blank = blank || it->text().empty();
                CHECK((blank || kind == Kind::DelegateTable));
                if (blank) f.check(1);
                else f.model->rowsChanged.emit(0, f.model->rows.size());
            }
            SUBCASE("rows inserted") {
                during([&] {
                    f.model->rows.insert(f.model->rows.begin() + 80, {"new", "newer than the others by far"});
                    f.model->rowsInserted.emit(80, 2);
                });
            }
            SUBCASE("rows removed") {
                during([&] {
                    f.model->rows.erase(f.model->rows.begin() + 70, f.model->rows.begin() + 200);
                    f.model->rowsRemoved.emit(70, 130);
                });
            }
            SUBCASE("a reset") {
                during([&] {
                    f.model->rows.resize(40);
                    f.model->reset.emit();
                });
            }
            SUBCASE("a scroll") {
                during([&] { f.view->setScrollOffset({0, 300}); });
            }
            SUBCASE("other columns") {
                if (!f.table) return;
                during([&] { f.table->setColumns({{.title = "Only", .modelColumn = 2}}); });
            }
            SUBCASE("a column moved") {
                if (!f.table) return;
                during([&] { f.table->moveColumn(0, 2); });
            }
            f.settle();
            CHECK(reads >= nth);
            f.check();
            f.view->setScrollOffset({0, 700});
            f.settle();
            f.check();
        }
    }
}

TEST_CASE("user code in a bind may remove the view") {
    for (const Kind kind : kKinds) {
        CAPTURE(static_cast<int>(kind));
        Rig f(kind);
        int reads = 0;
        f.model->hook = [&] {
            if (++reads == 3) f.top->remove(wb::Transition::Immediate);
        };
        f.view->setScrollOffset({0, 1500});
        f.settle();
        CHECK(reads >= 3);
        CHECK(f.win.root().children().empty());
    }
}

TEST_CASE("a cell's widget that goes leaves its cell empty after the row was bound again") {
    Rig f(Kind::DelegateTable);
    f.view->setScrollOffset({0, 1500});
    f.settle();
    f.model->rowsChanged.emit(0, f.model->rows.size());  // the same widgets, other cells
    f.settle();
    f.check();
    wb::ViewItem* row = f.view->itemAt(80);
    REQUIRE(row);
    REQUIRE(row->cells()[1].widget);
    row->cells()[1].widget->remove(wb::Transition::Immediate);
    CHECK_FALSE(row->cells()[1].widget);
    f.settle();
    f.model->rowsChanged.emit(80, 1);
    f.settle();
    f.check();
}

TEST_CASE("a subclass of a ready-made model shows the text it answers") {
    struct Loud : wb::StringListModel {
        using StringListModel::StringListModel;
        std::string text(std::size_t row, std::size_t column) const override {
            return StringListModel::text(row, column) + "!";
        }
    };
    struct LoudTree : wb::TreeStore {
        std::string text(wb::ItemKey item, std::size_t column) const override { return TreeStore::text(item, column) + "!"; }
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& column = win.root().add<wb::Column>();
    auto& list = column.add<wb::ListView>().setModel(std::make_shared<Loud>(std::vector<std::string>{"a"}));
    auto tree = std::make_shared<LoudTree>();
    tree->add(wb::kRootItem, "b");
    auto& view = column.add<wb::TreeView>().setModel(tree);
    list.layout().preferred = view.layout().preferred = wb::Size{200, 80};
    ctx.update(0);
    REQUIRE(list.itemAt(0));
    REQUIRE(view.itemAt(0));
    CHECK(list.itemAt(0)->text() == "a!");
    CHECK(view.itemAt(0)->text() == "b!");
}

TEST_CASE("a subclass of a ready-made model may answer textInto itself, from the base's text") {
    struct Loud : wb::StringListModel {
        using StringListModel::StringListModel;
        std::string text(std::size_t row, std::size_t column) const override {
            return StringListModel::text(row, column) + "!";
        }
        void textInto(std::size_t row, std::size_t column, std::string& out) const override {
            if (column == 0 && row < rowCount()) out.assign(at(row));
            else out.clear();
            out += '!';
        }
    };
    struct LoudTree : wb::TreeStore {
        std::string text(wb::ItemKey item, std::size_t column) const override { return TreeStore::text(item, column) + "!"; }
        void textInto(wb::ItemKey item, std::size_t column, std::string& out) const override {
            out = TreeStore::text(item, column);
            out += '!';
        }
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& column = win.root().add<wb::Column>();
    auto& list = column.add<wb::ListView>().setModel(std::make_shared<Loud>(std::vector<std::string>{"a"}));
    auto tree = std::make_shared<LoudTree>();
    const wb::ItemKey b = tree->add(wb::kRootItem, "b");
    auto& view = column.add<wb::TreeView>().setModel(tree);
    list.layout().preferred = view.layout().preferred = wb::Size{200, 80};
    ctx.update(0);
    REQUIRE(list.itemAt(0));
    REQUIRE(view.itemAt(0));
    CHECK(list.itemAt(0)->text() == "a!");
    CHECK(view.itemAt(0)->text() == "b!");
    std::string out = "old";
    tree->textInto(b, 1, out);
    CHECK(out == tree->text(b, 1));
}
