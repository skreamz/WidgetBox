// A whole update that scrolls a view to rows it bound before (events, layout, the scrolled signal,
// the binding of every row that came in) allocates nothing once it has warmed up, in every view and
// whatever the length of the texts: the rows' texts go through ListModel::textInto into strings that
// are kept, and what the binding lists is kept from one update to the next.
#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/tree_view.hpp"

namespace {

// Rows with texts of different lengths, all of them made before.
struct Texts : wb::ListModel {
    std::vector<std::string> texts;
    std::function<void(std::size_t)> onRead;
    bool someOff = false;  // every third row is disabled
    bool enabled(std::size_t row) const override { return !someOff || row % 3 != 0; }
    explicit Texts(bool longer, std::size_t n = 400) {
        for (std::size_t i = 0; i < n; ++i)
            texts.push_back((longer ? std::string(20 + i % 7 * 10, 'x') : std::string("row ")) + std::to_string(i));
    }
    std::size_t rowCount() const override { return texts.size(); }
    std::string text(std::size_t row, std::size_t) const override { return texts.at(row); }
    void textInto(std::size_t row, std::size_t, std::string& out) const override {
        if (onRead) onRead(row);
        out.assign(texts.at(row));
    }
};

enum class Kind { List, Grid, Table, SortedTable, FitTable, Tree };
constexpr std::array kKinds{Kind::List,        Kind::Grid,     Kind::Table,
                            Kind::SortedTable, Kind::FitTable, Kind::Tree};

struct Bar : wb::Widget {
    float height = 20;
    wb::Size measure(wb::Size) override { return {10, height}; }
};

struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    std::shared_ptr<Texts> model;
    std::shared_ptr<wb::TreeStore> store;
    wb::ItemView* view = nullptr;
    wb::TableView* table = nullptr;

    explicit Rig(Kind kind, bool longer) : model(std::make_shared<Texts>(longer)) {
        if (kind == Kind::List) {
            view = &win.root().add<wb::ListView>().setModel(model);
        } else if (kind == Kind::Grid) {
            view = &win.root().add<wb::GridView>().setCellSize({60, 40}).setModel(model);
        } else if (kind == Kind::Tree) {
            store = std::make_shared<wb::TreeStore>();
            for (const std::string& t : model->texts) store->add(wb::kRootItem, t);
            view = &win.root().add<wb::TreeView>().setModel(store);
        } else {
            table = &win.root().add<wb::TableView>();
            table->layout().stretch = 1;
            std::vector<wb::TableColumn> columns{{.title = "A"}, {.title = "B", .sizing = wb::ColumnSizing::Stretch}};
            if (kind == Kind::FitTable) columns[0].sizing = wb::ColumnSizing::FitContent;
            table->setColumns(std::move(columns)).setModel(model);
            if (kind == Kind::SortedTable) table->setSort(0, wb::SortOrder::Descending);
            view = &table->body();
        }
        view->setRowHeight(20);
        ctx.update(0);
        warmUp();
    }
    // Rounds enough for every kept string and list to have grown to its largest, however little a
    // library grows them by at a time.
    void warmUp() {
        for (int i = 0; i < 12; ++i) scroll();
    }
    // The allocations of 150 updates that scroll near and far, down and up.
    std::size_t scroll() {
        const float end = view->contentSize().h - view->contentViewportSize().h;
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 100; ++i) {
            view->setScrollOffset({0, static_cast<float>((i * 137) % static_cast<int>(end))});
            ctx.update(0);
        }
        for (int i = 0; i < 50; ++i) {
            ctx.queueEvent(win.id(), wb::ScrollEvent{{10, 100}, {0, i % 9 < 6 ? 1.f : -2.f}});
            ctx.update(0);
        }
        return wb::test::allocations() - before;
    }
};

}  // namespace

TEST_CASE("updates that scroll uniform rows allocate nothing in any view") {
    for (const Kind kind : kKinds)
        for (const bool longer : {false, true}) {
            CAPTURE(static_cast<int>(kind));
            CAPTURE(longer);
            Rig rig(kind, longer);
            const std::size_t used = rig.scroll();
            CHECK(used == 0);
        }
}

TEST_CASE("updates that scroll rows with the app's heights allocate nothing in any view") {
    for (const Kind kind : {Kind::List, Kind::Table, Kind::SortedTable, Kind::Tree}) {
        CAPTURE(static_cast<int>(kind));
        Rig rig(kind, true);
        const auto height = [](wb::ItemKey k) { return 12.f + static_cast<float>(k % 5) * 9; };
        if (rig.table) rig.table->setRowHeights(height);
        else if (kind == Kind::Tree) static_cast<wb::TreeView&>(*rig.view).setRowHeights(height);
        else static_cast<wb::ListView&>(*rig.view).setRowHeights(height);
        rig.ctx.update(0);
        rig.warmUp();
        const std::size_t used = rig.scroll();
        CHECK(used == 0);
    }
}

TEST_CASE("updates that scroll rows with a delegate allocate nothing of the view's own") {
    // The delegate only sets a number in the content it made.
    const wb::ItemDelegate bars{[](wb::ViewItem& it) -> wb::Widget& { return it.add<Bar>(); },
                                [](wb::ViewItem& it, wb::Widget& w) {
                                    static_cast<Bar&>(w).height = static_cast<float>(12 + it.index() % 7 * 9);
                                    w.invalidateLayout();
                                }};
    for (const Kind kind : {Kind::List, Kind::Grid, Kind::Table, Kind::Tree})
        for (const bool measured : {false, true}) {
            if (measured && kind == Kind::Grid) continue;
            CAPTURE(static_cast<int>(kind));
            CAPTURE(measured);
            Rig rig(kind, true);
            rig.view->setDelegate(bars);
            if (measured) {
                if (rig.table) rig.table->setRowSizing(wb::RowSizing::Measured);
                else if (kind == Kind::Tree) static_cast<wb::TreeView&>(*rig.view).setRowSizing(wb::RowSizing::Measured);
                else static_cast<wb::ListView&>(*rig.view).setRowSizing(wb::RowSizing::Measured);
            }
            rig.ctx.update(0);
            for (std::size_t i = 0; i < rig.view->count(); i += 2) {  // every row known
                rig.view->scrollToIndex(i, wb::RevealAlign::Start);
                rig.ctx.update(0);
            }
            rig.warmUp();
            const std::size_t used = rig.scroll();
            CHECK(used == 0);
        }
}

TEST_CASE("updates that scroll a table's delegate column allocate nothing of the view's own") {
    for (const bool measured : {false, true}) {
        CAPTURE(measured);
        Rig rig(Kind::Table, true);
        // More in the functions than a std::function holds without an allocation.
        const std::array<float, 16> steps{0, 9, 18, 27};
        wb::TableColumn bar{.title = "Bar", .width = 60};
        bar.delegate = {[steps](wb::ViewItem& it) -> wb::Widget& {
                            it.add<Bar>().height = steps[0];
                            return *it.children().back();
                        },
                        [steps](wb::ViewItem& it, wb::Widget& w) {
                            static_cast<Bar&>(w).height = 12 + steps[it.index() % 4];
                            w.invalidateLayout();
                        }};
        rig.table->setColumns({{.title = "A"}, bar});
        if (measured) rig.table->setRowSizing(wb::RowSizing::Measured);
        rig.ctx.update(0);
        for (std::size_t i = 0; i < rig.view->count(); i += 2) {
            rig.view->scrollToIndex(i, wb::RevealAlign::Start);
            rig.ctx.update(0);
        }
        rig.warmUp();
        const std::size_t used = rig.scroll();
        CHECK(used == 0);
    }
}

TEST_CASE("a bind that throws costs the scroll its kept storage at most once") {
    for (const Kind kind : {Kind::List, Kind::Grid, Kind::Table}) {
        CAPTURE(static_cast<int>(kind));
        Rig rig(kind, true);
        bool thrown = false;
        rig.model->onRead = [&](std::size_t) {
            if (!thrown) {
                thrown = true;
                throw std::runtime_error("read");
            }
        };
        rig.view->setScrollOffset({0, rig.view->scrollOffset().y > 1000 ? 0.f : 2000.f});
        CHECK_THROWS_AS(rig.ctx.update(0), std::runtime_error);
        rig.ctx.update(0);
        rig.warmUp();
        const std::size_t used = rig.scroll();
        CHECK(used == 0);
        std::size_t bound = 0;
        for (std::size_t i = 0; i < rig.view->count(); ++i)
            if (const wb::ViewItem* it = rig.view->itemAt(i)) {
                ++bound;
                CHECK(it->text() == rig.model->texts[i]);
            }
        CHECK(bound >= 10);
    }
}

TEST_CASE("a scroll with disabled rows allocates nothing") {
    for (const Kind kind : kKinds) {
        CAPTURE(static_cast<int>(kind));
        Rig rig(kind, true);
        if (rig.store) {
            for (std::size_t i = 0; i < rig.store->childCount(wb::kRootItem); i += 3)
                rig.store->setEnabled(rig.store->child(wb::kRootItem, i), false);
        } else {
            rig.model->someOff = true;
            rig.model->rowsChanged.emit(0, rig.model->rowCount());
        }
        rig.ctx.update(0);
        rig.warmUp();
        std::size_t off = 0;
        for (std::size_t i = 0; i < 6; ++i) off += rig.view->itemEnabled(i) ? 0u : 1u;
        CHECK(off == 2);
        const std::size_t used = rig.scroll();
        CHECK(used == 0);
    }
}
