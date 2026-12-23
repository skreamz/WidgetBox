// TableView column sizing: Fixed, FitContent and Stretch columns (TableColumn::sizing).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_scale.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ColumnSizing;
using wb::PointerAction;
using wb::PointerType;
using wb::TableColumn;
using wb::TableView;

// Column 0 is `texts` (rows past it: "x"); every other column is "c". Changes are silent until
// a signal is emitted by hand.
struct TextModel : wb::ListModel {
    std::vector<std::string> texts;
    std::size_t rows;
    TextModel(std::size_t n, std::vector<std::string> t) : texts(std::move(t)), rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t col) const override {
        if (col != 0) return "c";
        return row < texts.size() ? texts[row] : std::string("x");
    }
};

TableColumn fixed(std::string title, float width) {
    TableColumn c;
    c.title = std::move(title);
    c.width = width;
    return c;
}

TableColumn stretch(std::string title, float weight, float minWidth = 32) {
    TableColumn c;
    c.title = std::move(title);
    c.sizing = ColumnSizing::Stretch;
    c.stretch = weight;
    c.minWidth = minWidth;
    return c;
}

TableColumn fit(std::string title, std::size_t fitRows = 0) {
    TableColumn c;
    c.title = std::move(title);
    c.sizing = ColumnSizing::FitContent;
    c.fitRows = fitRows;
    c.modelColumn = 0;
    return c;
}

// A window of `width` x 200 filled by a TableView.
struct Sizing {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    TableView& table;

    explicit Sizing(float width = 600)
        : win(ctx.createWindow({.size{width, 200}})), table(win.root().add<TableView>()) {
        ctx.setPlatform(&plat);
    }
    ~Sizing() { ctx.setPlatform(nullptr); }

    void pointer(PointerAction a, wb::Vec2 p, int clicks = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, 0, 0, clicks});
        ctx.update(0);
    }
    float headerY() const { return table.header().bounds().y + table.header().bounds().h * 0.5f; }
    float edge(std::size_t i) const {
        const wb::Rect r = table.header().sectionRect(i);
        return r.x + r.w;
    }
    float textW(const wb::Widget& w, const std::string& s) {
        return ctx.fonts().measure(s, "", w.style().fontSize, 1, {}).w;
    }
    float pad() const {
        const wb::Insets p = table.theme().resolve("TableHeader", "", {}, "section").padding;
        return p.left + p.right;
    }
    // The width a fit of column `c`'s title and these texts gives (rows' font).
    float fitted(std::size_t c, const std::vector<std::string>& texts) {
        float w = textW(table.header(), table.column(c).title);
        const wb::Widget* row = nullptr;  // any row: they share a font
        for (const auto& child : table.body().children())
            if (dynamic_cast<const wb::ViewItem*>(child.get())) row = child.get();
        REQUIRE(row);
        for (const std::string& t : texts) w = std::max(w, textW(*row, t));
        return w + pad();
    }
};

bool near(float a, float b) { return std::abs(a - b) < 1e-3f; }

std::string longText(std::size_t n, char c = 'w') { return std::string(n, c); }

}  // namespace

TEST_CASE("Stretch columns share the leftover by weight") {
    Sizing f;
    f.table.setColumns({fixed("A", 300), stretch("B", 1), stretch("C", 2)});
    f.table.setModel(std::make_shared<TextModel>(10, std::vector<std::string>{}));
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), 300));
    CHECK(near(f.table.displayedColumnWidth(1), 100));
    CHECK(near(f.table.displayedColumnWidth(2), 200));
    CHECK(near(f.table.header().sectionRect(1).w, 100));
    CHECK(near(f.table.header().sectionRect(2).x - f.table.header().sectionRect(0).x, 400));
    REQUIRE(f.table.body().itemAt(0));
    CHECK(near(f.table.body().itemAt(0)->cells()[2].w, 200));
    CHECK(near(f.table.body().contentSize().w, 600));
    // The stored widths are kept.
    CHECK(f.table.column(1).width == 120);
    // Out of range or hidden: 0.
    CHECK(f.table.displayedColumnWidth(3) == 0);
    f.table.setColumnVisible(0, false);
    f.ctx.update(0);
    CHECK(f.table.displayedColumnWidth(0) == 0);
    CHECK(near(f.table.displayedColumnWidth(1), 200));
    CHECK(near(f.table.displayedColumnWidth(2), 400));
}

TEST_CASE("a Stretch column is never narrower than its minWidth, and the table scrolls sideways instead") {
    SUBCASE("a pinned column leaves the rest to the others") {
        Sizing f;
        f.table.setColumns({fixed("A", 300), stretch("B", 1, 200), stretch("C", 1)});
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(1), 200));
        CHECK(near(f.table.displayedColumnWidth(2), 100));
    }
    SUBCASE("too little room: each at its min width, scrolling sideways") {
        Sizing f(400);
        f.table.setColumns({fixed("A", 300), stretch("B", 1, 150), stretch("C", 1, 40)});
        f.table.setModel(std::make_shared<TextModel>(10, std::vector<std::string>{}));
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(1), 150));
        CHECK(near(f.table.displayedColumnWidth(2), 40));
        CHECK(near(f.table.body().contentSize().w, 490));
        f.table.body().setScrollOffset({1000, 0});
        f.ctx.update(0);
        CHECK(near(f.table.body().scrollOffset().x, 90));
        CHECK(near(f.edge(2), f.table.bounds().x + 400));
    }
    SUBCASE("a weight of 0 or one not finite holds the column at its min width") {
        Sizing f;
        f.table.setColumns({fixed("A", 300), stretch("B", 0, 50), stretch("C", std::nanf(""), 60), stretch("D", 1)});
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(1), 50));
        CHECK(near(f.table.displayedColumnWidth(2), 60));
        CHECK(near(f.table.displayedColumnWidth(3), 190));
    }
}

TEST_CASE("FitContent takes the widest of the header and the first fitRows rows") {
    Sizing f;
    // Row 50 is far below the rows on screen.
    std::vector<std::string> texts(60, "a");
    texts[1] = longText(10);
    texts[50] = longText(30);
    auto model = std::make_shared<TextModel>(1000, texts);
    SUBCASE("the first rows only") {
        f.table.setColumns({fit("Name", 2), fixed("B", 100)});
        f.table.setModel(model);
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {texts[1]})));
        CHECK(f.table.column(0).sizing == ColumnSizing::FitContent);
        CHECK(near(f.table.header().sectionRect(1).x - f.table.header().sectionRect(0).x,
                   f.table.displayedColumnWidth(0)));
    }
    SUBCASE("rows not on screen count") {
        f.table.setColumns({fit("Name", 60), fixed("B", 100)});
        f.table.setModel(model);
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {texts[50]})));
        // Scrolling changes nothing.
        const float w = f.table.displayedColumnWidth(0);
        f.table.scrollToIndex(900);
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.table.displayedColumnWidth(0) == w);
    }
    SUBCASE("a title wider than the rows") {
        f.table.setColumns({fit(longText(40, 'T'), 60), fixed("B", 100)});
        f.table.setModel(model);
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {})));
    }
    SUBCASE("never below the min width") {
        TableColumn c = fit("", 1);
        c.minWidth = 300;
        f.table.setColumns({c, fixed("B", 100)});
        f.table.setModel(model);
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(0), 300));
    }
}

TEST_CASE("FitContent with fitRows 0 measures the rows on screen and only grows while scrolling") {
    Sizing f;
    std::vector<std::string> texts(60, "a");
    texts[1] = longText(10);
    texts[50] = longText(30);
    f.table.setColumns({fit("Name"), fixed("B", 100)});
    f.table.setModel(std::make_shared<TextModel>(1000, texts));
    f.ctx.update(0);
    const float onScreen = f.table.displayedColumnWidth(0);
    CHECK(near(onScreen, f.fitted(0, {texts[1]})));
    f.table.scrollToIndex(50);
    f.ctx.update(0);
    f.ctx.update(0);
    const float grown = f.table.displayedColumnWidth(0);
    CHECK(near(grown, f.fitted(0, {texts[50]})));
    // Back up: it keeps the width.
    f.table.scrollToIndex(0);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.table.displayedColumnWidth(0) == grown);
}

TEST_CASE("a model reset refits FitContent columns, which may shrink") {
    Sizing f;
    auto model = std::make_shared<TextModel>(100, std::vector<std::string>{longText(20)});
    f.table.setColumns({fit("Name"), fit("Other", 5)});
    f.table.setModel(model);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {longText(20)})));
    model->texts = {longText(5)};
    model->reset.emit();
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {longText(5)})));
    // A new model is a reset too.
    f.table.setModel(std::make_shared<TextModel>(100, std::vector<std::string>{longText(12)}));
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {longText(12)})));
}

TEST_CASE("a data change, theme change or font scale change refits") {
    Sizing f;
    auto model = std::make_shared<TextModel>(100, std::vector<std::string>{longText(20)});
    // Column 1 reads the same cells, Fixed: fitColumn gives the width a full refit should.
    TableColumn shadow = fixed("Name", 50);
    shadow.modelColumn = 0;
    f.table.setColumns({fit("Name"), shadow});
    f.table.setModel(model);
    f.ctx.update(0);
    const float before = f.table.displayedColumnWidth(0);
    REQUIRE(near(before, f.fitted(0, {longText(20)})));
    // A silent change: only a refit sees it, and only a full one narrows.
    model->texts = {longText(5)};
    auto expectRefit = [&] {
        f.table.fitColumn(1);
        f.ctx.update(0);
        CHECK(f.table.displayedColumnWidth(0) < before);
        CHECK(near(f.table.displayedColumnWidth(0), f.table.column(1).width));
    };
    SUBCASE("nothing: no refit") {
        f.table.body().invalidateLayout();
        f.ctx.update(0);
        CHECK(f.table.displayedColumnWidth(0) == before);
    }
    SUBCASE("data change") {
        model->rowsChanged.emit(0, 1);
        f.ctx.update(0);
        expectRefit();
    }
    SUBCASE("theme change") {
        f.ctx.setTheme(wb::themes::light());
        f.ctx.update(0);
        expectRefit();
    }
    SUBCASE("scale preset") {
        wb::ScalePreset big = wb::presets::desktop();
        big.name = "big text";
        big.fontScale = 1.5f;
        f.ctx.setScalePreset(big);
        f.ctx.update(0);
        expectRefit();
    }
    SUBCASE("system text scale") {
        f.ctx.setTextScaleSettings({.followSystem = true, .maxScale = 2});
        f.ctx.update(0);
        model->texts = {longText(4)};
        f.ctx.setSystemTextScale(1.5f);
        f.ctx.update(0);
        expectRefit();
    }
}

TEST_CASE("FitContent on an empty model is the header's width") {
    Sizing f;
    f.table.setColumns({fit("A title"), fit("B", 10)});
    f.table.setModel(std::make_shared<TextModel>(0, std::vector<std::string>{}));
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), f.textW(f.table.header(), "A title") + f.pad()));
    // The last column stretches as before (no Stretch column): its floor is its fit.
    f.table.setStretchLastColumn(false);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(1), std::max(32.f, f.textW(f.table.header(), "B") + f.pad())));
    // No model at all.
    f.table.setModel(nullptr);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), f.textW(f.table.header(), "A title") + f.pad()));
}

TEST_CASE("dragging a column's edge makes it Fixed at the dragged width") {
    Sizing f;
    f.table.setColumns({stretch("A", 1), fit("B"), fixed("C", 100)});
    f.table.setModel(std::make_shared<TextModel>(100, std::vector<std::string>{longText(8)}));
    f.ctx.update(0);
    std::vector<std::size_t> resized;
    f.table.onColumnResized([&](std::size_t c) { resized.push_back(c); });
    const float y = f.headerY();
    SUBCASE("a Stretch column") {
        const float shown = f.table.displayedColumnWidth(0);
        const float e = f.edge(0);
        f.pointer(PointerAction::Down, {e - 1, y});
        f.pointer(PointerAction::Move, {e - 21, y});
        CHECK(f.table.column(0).sizing == ColumnSizing::Fixed);
        CHECK(near(f.table.column(0).width, shown - 20));
        CHECK(near(f.table.displayedColumnWidth(0), shown - 20));
        f.pointer(PointerAction::Up, {e - 21, y});
        CHECK(resized == std::vector<std::size_t>{0});
    }
    SUBCASE("a FitContent column") {
        const float shown = f.table.displayedColumnWidth(1);
        const float e = f.edge(1);
        f.pointer(PointerAction::Down, {e - 1, y});
        f.pointer(PointerAction::Move, {e + 29, y});
        CHECK(f.table.column(1).sizing == ColumnSizing::Fixed);
        CHECK(near(f.table.displayedColumnWidth(1), shown + 30));
        f.pointer(PointerAction::Up, {e + 29, y});
        CHECK(resized == std::vector<std::size_t>{1});
    }
    SUBCASE("a press with no move changes nothing") {
        const float e = f.edge(1);
        f.pointer(PointerAction::Down, {e - 1, y}, 1);
        f.pointer(PointerAction::Up, {e - 1, y});
        CHECK(f.table.column(1).sizing == ColumnSizing::FitContent);
        CHECK(resized.empty());
    }
    SUBCASE("Escape restores the sizing") {
        const float shown = f.table.displayedColumnWidth(0);
        const float e = f.edge(0);
        f.pointer(PointerAction::Down, {e - 1, y});
        f.pointer(PointerAction::Move, {e - 21, y});
        REQUIRE(f.table.column(0).sizing == ColumnSizing::Fixed);
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Escape, true, false, {}});
        f.ctx.update(0);
        CHECK(f.table.column(0).sizing == ColumnSizing::Stretch);
        CHECK(f.table.column(0).width == 120);
        CHECK(near(f.table.displayedColumnWidth(0), shown));
        f.pointer(PointerAction::Up, {e - 21, y});
        CHECK(resized.empty());
    }
}

TEST_CASE("setStretchLastColumn(true) is a Stretch last column") {
    Sizing f(400);
    f.table.setColumns({fixed("A", 100), fixed("B", 120), fixed("C", 80)});
    f.ctx.update(0);
    REQUIRE(f.table.stretchLastColumn());
    CHECK(near(f.table.displayedColumnWidth(2), 180));
    CHECK(f.table.column(2).width == 80);
    // Never narrower than its own width.
    f.table.setColumnWidth(2, 250);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(2), 250));
    // A Stretch column takes the room instead; the last column keeps its width.
    f.table.setColumns({fixed("A", 100), stretch("B", 1), fixed("C", 80)});
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(1), 220));
    CHECK(near(f.table.displayedColumnWidth(2), 80));
    // A hidden Stretch column does not count: the last visible one stretches.
    f.table.setColumnVisible(1, false);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(2), 300));
}

TEST_CASE("a double click on the edge fits once and leaves the sizing Fixed") {
    Sizing f;
    auto model = std::make_shared<TextModel>(100, std::vector<std::string>{longText(8)});
    TableColumn a = stretch("A", 1);
    a.modelColumn = 0;
    f.table.setColumns({a, fixed("B", 100)});
    f.table.setModel(model);
    f.ctx.update(0);
    std::vector<std::size_t> resized;
    f.table.onColumnResized([&](std::size_t c) { resized.push_back(c); });
    const float y = f.headerY();
    const float e = f.edge(0);
    f.pointer(PointerAction::Down, {e - 1, y}, 1);
    f.pointer(PointerAction::Up, {e - 1, y});
    f.pointer(PointerAction::Down, {e - 1, y}, 2);
    f.pointer(PointerAction::Up, {e - 1, y});
    const float want = f.fitted(0, {longText(8)});
    CHECK(f.table.column(0).sizing == ColumnSizing::Fixed);
    CHECK(near(f.table.column(0).width, want));
    CHECK(near(f.table.displayedColumnWidth(0), want));
    CHECK(resized == std::vector<std::size_t>{0});
    // It does not follow the data.
    model->texts = {longText(20)};
    model->rowsChanged.emit(0, 1);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), want));
}

TEST_CASE("table columns take the new fields as designated initializers") {
    // The consumers' shapes: a numbered FitContent column over the album's tracks, a Stretch title.
    const std::vector<TableColumn> cols{
        {.title = "#", .align = wb::Align::End, .sizing = ColumnSizing::FitContent, .fitRows = 12},
        {.title = "Title", .sizing = ColumnSizing::Stretch, .stretch = 2},
        {.title = "Time", .sizing = ColumnSizing::FitContent},
    };
    CHECK(cols[0].fitRows == 12);
    CHECK(cols[1].stretch == 2);
    CHECK(cols[2].sizing == ColumnSizing::FitContent);
    CHECK(TableColumn{}.sizing == ColumnSizing::Fixed);
    CHECK(TableColumn{}.stretch == 1);
    CHECK(TableColumn{}.fitRows == 0);
}

TEST_CASE("Stretch columns share the body's content width, less a scrollbar gutter") {
    Sizing f;
    f.table.body().setScrollbarGutter(wb::ScrollbarGutter::Stable);
    f.table.setColumns({fixed("A", 300), stretch("B", 1), stretch("C", 2)});
    f.table.setModel(std::make_shared<TextModel>(1000, std::vector<std::string>{}));
    f.ctx.update(0);
    const float room = 600 - 300 - (wb::ScrollArea::kBarThickness + 2 * wb::ScrollArea::kBarInset);
    CHECK(near(f.table.displayedColumnWidth(1), room / 3));
    CHECK(near(f.table.displayedColumnWidth(2), room * 2 / 3));
    // The header's sections and the rows' cells line up.
    REQUIRE(f.table.body().itemAt(0));
    const wb::ViewItem& row = *f.table.body().itemAt(0);
    CHECK(near(f.table.header().sectionRect(2).x - f.table.header().sectionRect(0).x, row.cells()[2].x));
    CHECK(near(f.table.header().sectionRect(2).w, row.cells()[2].w));
    CHECK(near(f.table.body().contentSize().w, 600 - (wb::ScrollArea::kBarThickness + 2 * wb::ScrollArea::kBarInset)));
}

TEST_CASE("setColumnWidth makes a FitContent or Stretch column Fixed at that width") {
    Sizing f;
    f.table.setColumns({fit("A", 5), stretch("B", 1), fixed("C", 100)});
    f.table.setModel(std::make_shared<TextModel>(100, std::vector<std::string>{longText(8)}));
    f.ctx.update(0);
    std::vector<std::size_t> resized;
    f.table.onColumnResized([&](std::size_t c) { resized.push_back(c); });
    SUBCASE("FitContent") {
        CHECK(&f.table.setColumnWidth(0, 210) == &f.table);
        CHECK(f.table.column(0).sizing == ColumnSizing::Fixed);
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(0), 210));
        CHECK(resized == std::vector<std::size_t>{0});
    }
    SUBCASE("Stretch") {
        f.table.setColumnWidth(1, 90);
        CHECK(f.table.column(1).sizing == ColumnSizing::Fixed);
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(1), 90));
        CHECK(resized == std::vector<std::size_t>{1});
    }
    SUBCASE("the stored width unchanged still emits when the sizing changed") {
        const float stored = f.table.column(1).width;
        f.table.setColumnWidth(1, stored);
        CHECK(f.table.column(1).sizing == ColumnSizing::Fixed);
        CHECK(resized == std::vector<std::size_t>{1});
        f.table.setColumnWidth(1, stored);
        CHECK(resized == std::vector<std::size_t>{1});
    }
}

TEST_CASE("setColumnSizing changes one column's sizing and refits it") {
    Sizing f;
    auto model = std::make_shared<TextModel>(100, std::vector<std::string>{longText(8)});
    TableColumn a = fixed("A", 300);
    a.modelColumn = 0;
    f.table.setColumns({a, fixed("B", 100), fixed("C", 100)});
    f.table.setModel(model);
    f.table.setStretchLastColumn(false);
    f.ctx.update(0);
    std::vector<std::size_t> resized;
    f.table.onColumnResized([&](std::size_t c) { resized.push_back(c); });
    CHECK(near(f.table.displayedColumnWidth(0), 300));
    // Back to FitContent, as an app's "reset column widths" after a user drag.
    CHECK(&f.table.setColumnSizing(0, ColumnSizing::FitContent) == &f.table);
    CHECK(f.table.column(0).sizing == ColumnSizing::FitContent);
    CHECK(resized == std::vector<std::size_t>{0});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {longText(8)})));
    // The same sizing again: nothing.
    f.table.setColumnSizing(0, ColumnSizing::FitContent);
    CHECK(resized == std::vector<std::size_t>{0});
    // Stretch takes the rest.
    f.table.setColumnSizing(1, ColumnSizing::Stretch);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(1), 600 - f.table.displayedColumnWidth(0) - 100));
    CHECK(resized == std::vector<std::size_t>{0, 1});
    // Out of range: ignored.
    f.table.setColumnSizing(7, ColumnSizing::Stretch);
    CHECK(resized == std::vector<std::size_t>{0, 1});
}

TEST_CASE("a refit after the first layout round keeps the header in step with the cells") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 300}});
    auto& column = win.root().add<wb::Column>();
    // A scroll area whose scrolled signal (round 1's after-layout step) changes the model, so
    // the table lays out and refits in round 2.
    auto& trigger = column.add<wb::ScrollArea>();
    trigger.layout().preferred = wb::Size{600, 20};
    trigger.add<wb::Widget>().layout().minSize = {10, 200};
    auto& table = column.add<TableView>();
    table.layout().stretch = 1;
    auto model = std::make_shared<TextModel>(100, std::vector<std::string>{longText(5)});
    table.setColumns({fit("Name"), fixed("B", 100)});
    table.setModel(model);
    ctx.update(0);
    auto inStep = [&] {
        REQUIRE(table.body().itemAt(0));
        const wb::ViewItem& row = *table.body().itemAt(0);
        REQUIRE(row.cells().size() == 2);
        CHECK(near(table.header().sectionRect(0).w, row.cells()[0].w));
        CHECK(near(table.header().sectionRect(1).x - table.header().sectionRect(0).x, row.cells()[1].x));
    };
    inStep();
    const float before = table.displayedColumnWidth(0);
    trigger.scrolled.connect([&](wb::Vec2) {
        model->texts = {longText(30)};
        model->rowsChanged.emit(0, 1);
    });
    trigger.setScrollOffset({0, 50});
    ctx.update(0);
    inStep();
    ctx.update(0);
    inStep();
    CHECK(table.displayedColumnWidth(0) > before);
}

TEST_CASE("inserted and removed rows refit a fitRows column and measure the rows on screen") {
    Sizing f;
    auto model = std::make_shared<TextModel>(100, std::vector<std::string>{"a", longText(10)});
    TableColumn m = fit("M");
    m.modelColumn = 0;
    f.table.setColumns({fit("N", 2), m, fixed("B", 100)});
    f.table.setModel(model);
    f.ctx.update(0);
    REQUIRE(near(f.table.displayedColumnWidth(0), f.fitted(0, {longText(10)})));
    SUBCASE("inserted") {
        model->texts.insert(model->texts.begin(), longText(20));
        ++model->rows;
        model->rowsInserted.emit(0, 1);
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {longText(20)})));
        // fitRows 0: the rows on screen are measured again and it grows.
        CHECK(near(f.table.displayedColumnWidth(1), f.fitted(1, {longText(20)})));
    }
    SUBCASE("removed: a fitRows column refits in full and may shrink") {
        model->texts.erase(model->texts.begin() + 1);
        --model->rows;
        model->rowsRemoved.emit(1, 1);
        f.ctx.update(0);
        f.ctx.update(0);
        // Narrower than the min width: the min width.
        CHECK(near(f.table.displayedColumnWidth(0), std::max(32.f, f.fitted(0, {"a", "x"}))));
        // fitRows 0 only grows.
        CHECK(near(f.table.displayedColumnWidth(1), f.fitted(1, {longText(10)})));
    }
}

TEST_CASE("a FitContent column shown again refits") {
    Sizing f;
    auto model = std::make_shared<TextModel>(100, std::vector<std::string>{longText(20)});
    f.table.setColumns({fit("Name", 5), fixed("B", 100)});
    f.table.setModel(model);
    f.ctx.update(0);
    REQUIRE(near(f.table.displayedColumnWidth(0), f.fitted(0, {longText(20)})));
    f.table.setColumnVisible(0, false);
    f.ctx.update(0);
    model->texts = {longText(6)};  // silent: only a refit sees it
    f.table.setColumnVisible(0, true);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), f.fitted(0, {longText(6)})));
}

TEST_CASE("moveColumn keeps each column's fit") {
    Sizing f;
    auto model = std::make_shared<TextModel>(100, std::vector<std::string>{longText(20)});
    f.table.setColumns({fit("Name", 5), fixed("B", 100)});
    f.table.setModel(model);
    f.table.setStretchLastColumn(false);
    f.ctx.update(0);
    const float w = f.table.displayedColumnWidth(0);
    REQUIRE(near(w, f.fitted(0, {longText(20)})));
    model->texts = {longText(6)};  // silent: a column that lost its fit would refit and shrink
    f.table.moveColumn(0, 1);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.table.column(1).title == "Name");
    CHECK(near(f.table.displayedColumnWidth(1), w));
    CHECK(near(f.table.displayedColumnWidth(0), 100));
}

TEST_CASE("a delegated FitContent column measures its widgets") {
    struct Wide : wb::Widget {
        wb::Size measure(wb::Size) override { return {150, 10}; }
    };
    Sizing f;
    TableColumn c = fit("D");
    c.delegate.create = [](wb::ViewItem& item) -> wb::Widget& { return item.add<Wide>(); };
    SUBCASE("fitRows 0") {}
    SUBCASE("fitRows 3") { c.fitRows = 3; }
    f.table.setColumns({c, fixed("B", 100)});
    f.table.setModel(std::make_shared<TextModel>(100, std::vector<std::string>{}));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(near(f.table.displayedColumnWidth(0), 150 + f.pad()));
}
