#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ItemView;
using wb::ListView;
using wb::PointerAction;
using wb::PointerType;
using wb::ViewItem;

// Rows named "Row <i>"; counts the calls a view makes.
struct CountingModel : wb::ListModel {
    std::size_t rows = 0;
    mutable int rowCountCalls = 0, textCalls = 0;
    explicit CountingModel(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override {
        ++rowCountCalls;
        return rows;
    }
    std::string text(std::size_t row, std::size_t) const override {
        ++textCalls;
        return "Row " + std::to_string(row);
    }
    void insertRows(std::size_t first, std::size_t n) {
        rows += n;
        rowsInserted.emit(first, n);
    }
    void removeRows(std::size_t first, std::size_t n) {
        rows -= n;
        rowsRemoved.emit(first, n);
    }
    void changeRows(std::size_t first, std::size_t n) { rowsChanged.emit(first, n); }
    void resetTo(std::size_t n) {
        rows = n;
        reset.emit();
    }
};

constexpr std::size_t kPool = 10 + 2 * ItemView::kOverscan + 1;

// A 300 x 200 window filled by a ListView with 20-unit rows.
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    ListView& list = win.root().add<ListView>();
    std::shared_ptr<CountingModel> model;

    explicit Fixture(std::size_t rows = 100000) : model(std::make_shared<CountingModel>(rows)) {
        list.setRowHeight(20);
        list.setModel(model);
    }
};

std::shared_ptr<wb::StringListModel> stringRows(std::size_t n, const std::string& prefix = "a") {
    std::vector<std::string> rows;
    for (std::size_t i = 0; i < n; ++i) rows.push_back(prefix + std::to_string(i));
    return std::make_shared<wb::StringListModel>(std::move(rows));
}

void wheel(wb::Context& c, wb::Window& w, wb::Vec2 p, float notches) {
    c.queueEvent(w.id(), wb::ScrollEvent{p, {0, notches}});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, {}});
    c.update(0);
}

bool inside(const wb::Widget& w, const wb::Widget& ancestor) {
    for (const wb::Widget* x = &w; x; x = x->parent())
        if (x == &ancestor) return true;
    return false;
}

// Counts its arranges.
struct Leaf : wb::Widget {
    int arranges = 0;
    Leaf() { setHitTestVisible(false); }
    void arrange(wb::Rect r) override {
        ++arranges;
        Widget::arrange(r);
    }
};

}  // namespace

TEST_CASE("a list of 100000 rows materialises only the visible rows") {
    Fixture f;
    f.ctx.update(0);
    CHECK(f.list.count() == 100000);
    CHECK(f.list.children().size() <= kPool);
    CHECK(f.model->textCalls <= static_cast<int>(kPool));
    CHECK(f.model->rowCountCalls == 1);  // read once by setModel, never per frame
    CHECK(f.list.contentSize().h == doctest::Approx(2000000));
    f.ctx.update(0);
    CHECK(f.model->rowCountCalls == 1);
    CHECK(f.list.typeName() == "ListView");
    CHECK(f.list.role() == wb::Role::ListView);
    REQUIRE(f.list.itemAt(0));
    CHECK(f.list.itemAt(0)->typeName() == "ListRow");
    CHECK(f.list.itemAt(0)->role() == wb::Role::ViewItem);
    CHECK_FALSE(f.list.itemAt(0)->focusable());
}

TEST_CASE("rows show in the first update") {
    Fixture f;
    f.ctx.update(0);
    ViewItem* row = f.list.itemAt(0);
    REQUIRE(row);
    CHECK(row->bounds().y == doctest::Approx(f.list.bounds().y));
    CHECK(row->bounds().h == doctest::Approx(20));
    CHECK(row->bounds().w == doctest::Approx(300));
    CHECK(row->text() == "Row 0");
    CHECK(row->index() == 0);
    CHECK(row->key() == 0);
    CHECK(row->depth() == 0);
    ViewItem* last = f.list.itemAt(9);
    REQUIRE(last);
    CHECK(last->bounds().y == doctest::Approx(180));
    CHECK(last->text() == "Row 9");
    CHECK(last->visible());
}

TEST_CASE("scrolling one row binds one row") {
    Fixture f;
    f.ctx.update(0);
    f.ctx.update(0);
    const int t0 = f.model->textCalls;
    f.list.setScrollOffset({0, 20});
    f.ctx.update(0);
    CHECK(f.model->textCalls == t0 + 1);
    REQUIRE(f.list.itemAt(1));
    CHECK(f.list.itemAt(1)->bounds().y == doctest::Approx(0));
    REQUIRE(f.list.itemAt(12));
    CHECK(f.list.itemAt(12)->text() == "Row 12");
    const int t1 = f.model->textCalls;
    wheel(f.ctx, f.win, {50, 50}, -1);  // 48 units: offset 68
    CHECK(f.list.scrollOffset().y == doctest::Approx(68));
    CHECK(f.model->textCalls - t1 <= 3);
    REQUIRE(f.list.itemAt(3));
    CHECK(f.list.itemAt(3)->bounds().y == doctest::Approx(60 - 68));
    REQUIRE(f.list.itemAt(13));
    CHECK(f.list.itemAt(13)->text() == "Row 13");
    CHECK(f.list.itemAt(13)->bounds().y == doctest::Approx(260 - 68));
}

TEST_CASE("a jump to the end binds at most one screen of rows and lays out nothing else") {
    Fixture f;
    Leaf& leaf = f.win.root().add<Leaf>();
    f.ctx.update(0);
    const int a0 = leaf.arranges;
    const int t0 = f.model->textCalls;
    f.list.setScrollOffset({0, 1e9f});
    f.ctx.update(0);
    CHECK(f.model->textCalls - t0 <= static_cast<int>(10 + 2 * ItemView::kOverscan));
    CHECK(leaf.arranges == a0);
    ViewItem* last = f.list.itemAt(99999);
    REQUIRE(last);
    CHECK(last->text() == "Row 99999");
    CHECK(last->bounds().y + last->bounds().h == doctest::Approx(200));
    CHECK(f.list.itemAt(0) == nullptr);
    CHECK(f.list.children().size() <= kPool);
}

TEST_CASE("a taller window shows the new rows in the same update") {
    Fixture f;
    f.ctx.update(0);
    f.win.resize({300, 400});
    f.ctx.update(0);
    ViewItem* row = f.list.itemAt(19);
    REQUIRE(row);
    CHECK(row->text() == "Row 19");
    CHECK(row->bounds().y == doctest::Approx(380));
    CHECK(row->visible());
}

TEST_CASE("inserting rows above shows the new content in place") {
    Fixture f;
    auto m = stringRows(100);
    f.list.setModel(m);
    f.ctx.update(0);
    m->insert(0, "new");
    f.ctx.update(0);
    CHECK(f.list.count() == 101);
    REQUIRE(f.list.itemAt(0));
    CHECK(f.list.itemAt(0)->text() == "new");
    CHECK(f.list.itemAt(0)->bounds().y == doctest::Approx(0));
    REQUIRE(f.list.itemAt(1));
    CHECK(f.list.itemAt(1)->text() == "a0");
    CHECK(f.list.itemAt(1)->bounds().y == doctest::Approx(20));
    REQUIRE(f.list.itemAt(9));
    CHECK(f.list.itemAt(9)->text() == "a8");
    CHECK(f.list.itemAt(9)->key() == 9);
    // Inserted below the shown rows: nothing shown changes.
    m->insert(50, "far");
    f.ctx.update(0);
    CHECK(f.list.itemAt(1)->text() == "a0");
    CHECK(f.list.count() == 102);
}

TEST_CASE("removing rows parks their items and the pool stays bounded") {
    Fixture f;
    f.ctx.update(0);
    f.list.setScrollOffset({0, 1000000});
    f.ctx.update(0);
    f.model->removeRows(10, 99990);
    f.ctx.update(0);
    CHECK(f.list.count() == 10);
    CHECK(f.list.children().size() <= 15);
    CHECK(f.list.scrollOffset().y == doctest::Approx(0));
    for (std::size_t i = 0; i < 10; ++i) {
        ViewItem* row = f.list.itemAt(i);
        REQUIRE(row);
        CHECK(row->text() == "Row " + std::to_string(i));
        CHECK(row->bounds().y == doctest::Approx(20.f * static_cast<float>(i)));
    }
    // Every other item is parked: hidden, above the viewport.
    for (const auto& c : f.list.children()) {
        auto* row = static_cast<ViewItem*>(c.get());
        if (row->index() < 10) continue;
        CHECK_FALSE(row->visible());
        CHECK(row->bounds().y + row->bounds().h < f.list.bounds().y);
    }
}

TEST_CASE("a pool grown by a tall window is trimmed when the model shrinks") {
    Fixture f;
    f.win.resize({300, 800});
    f.ctx.update(0);
    CHECK(f.list.children().size() >= 40);
    f.model->removeRows(3, 99997);
    f.ctx.update(0);
    CHECK(f.list.count() == 3);
    CHECK(f.list.children().size() <= 6);  // twice the needed rows
}

TEST_CASE("setScrollOffset right after a shrink places no row past the count") {
    Fixture f;
    f.ctx.update(0);
    f.list.setScrollOffset({0, 1000000});
    f.ctx.update(0);
    f.model->removeRows(20, 99980);
    // Placed at once against the last layout's content, which still holds 100000 rows.
    f.list.setScrollOffset({0, 500000});
    CHECK(f.list.count() == 20);
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y == doctest::Approx(200));
    REQUIRE(f.list.itemAt(19));
    CHECK(f.list.itemAt(19)->text() == "Row 19");
    CHECK(f.list.itemAt(19)->bounds().y == doctest::Approx(180));
    CHECK(f.list.itemAt(20) == nullptr);
}

TEST_CASE("rowsChanged rebinds only bound rows in the range") {
    Fixture f;
    f.ctx.update(0);
    const int t0 = f.model->textCalls;
    f.model->changeRows(50000, 11);
    f.ctx.update(0);
    CHECK(f.model->textCalls == t0);
    f.model->changeRows(3, 2);
    f.ctx.update(0);
    CHECK(f.model->textCalls == t0 + 2);
}

TEST_CASE("a reset rebinds every visible row") {
    Fixture f;
    f.ctx.update(0);
    const int t0 = f.model->textCalls;
    const int r0 = f.model->rowCountCalls;
    f.model->resetTo(100000);
    f.ctx.update(0);
    CHECK(f.model->rowCountCalls == r0 + 1);
    CHECK(f.model->textCalls - t0 >= 10);
    CHECK(f.model->textCalls - t0 <= static_cast<int>(10 + ItemView::kOverscan));
    f.model->resetTo(5);
    f.ctx.update(0);
    CHECK(f.list.count() == 5);
    REQUIRE(f.list.itemAt(4));
    CHECK(f.list.itemAt(4)->text() == "Row 4");
    CHECK(f.list.itemAt(5) == nullptr);
    CHECK(f.list.contentSize().h == doctest::Approx(200));  // at least the viewport
}

TEST_CASE("the default row height follows the row style") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    ListView& list = win.root().add<ListView>();
    list.setModel(stringRows(10));
    list.setRowHeight(0);
    ctx.setTheme(wb::themes::dark());
    ctx.update(0);
    const wb::ThemeTokens dk = wb::themes::darkTokens();
    CHECK(list.rowHeight() == doctest::Approx(std::max(1.2f * dk.fontSize, ItemView::kIconSize) + 2 * dk.itemPadY));
    CHECK(list.rowHeight() == doctest::Approx(26.8));
    REQUIRE(list.itemAt(1));
    CHECK(list.itemAt(1)->bounds().y == doctest::Approx(26.8));
    ctx.setTheme(wb::themes::editorDark());
    ctx.update(0);
    const wb::ThemeTokens ed = wb::themes::editorDarkTokens();
    CHECK(list.rowHeight() == doctest::Approx(std::max(1.2f * ed.fontSize, ItemView::kIconSize) + 2 * ed.itemPadY));
    CHECK(list.rowHeight() == doctest::Approx(20));
    CHECK(list.itemAt(1)->bounds().y == doctest::Approx(20));
    list.setRowHeight(30);
    CHECK(list.rowHeight() == doctest::Approx(30));
}

TEST_CASE("a delegate creates content once per pooled item and binds it per row") {
    Fixture f;
    int creates = 0, binds = 0;
    f.list.setDelegate({.create = [&](ViewItem& item) -> wb::Widget& {
                            ++creates;
                            return item.add<wb::Label>("");
                        },
                        .bind = [&](ViewItem& item, wb::Widget& content) {
                            ++binds;
                            static_cast<wb::Label&>(content).setText("L " + item.text());
                        }});
    f.ctx.update(0);
    CHECK(creates == static_cast<int>(f.list.children().size()));
    CHECK(binds == creates);
    ViewItem* row = f.list.itemAt(2);
    REQUIRE(row);
    REQUIRE(row->content());
    CHECK(static_cast<wb::Label*>(row->content())->text() == "L Row 2");
    const wb::Insets pad = row->style().padding;
    CHECK(row->content()->bounds().x == doctest::Approx(row->bounds().x + pad.left));
    CHECK(row->content()->bounds().y == doctest::Approx(row->bounds().y + pad.top));
    const int b0 = binds, c0 = creates;
    f.list.setScrollOffset({0, 20});
    f.ctx.update(0);
    CHECK(binds == b0 + 1);
    CHECK(creates <= c0 + 1);  // the overscan above the first row grows the pool by one
    CHECK(creates == static_cast<int>(f.list.children().size()));
    REQUIRE(f.list.itemAt(12));
    CHECK(static_cast<wb::Label*>(f.list.itemAt(12)->content())->text() == "L Row 12");
}

TEST_CASE("a focused delegate content is not recycled while focused") {
    Fixture f(100);
    f.list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::TextField>(); },
                        .bind = [](ViewItem& item, wb::Widget& content) {
                            static_cast<wb::TextField&>(content).setText(item.text());
                        }});
    f.ctx.update(0);
    ViewItem* first = f.list.itemAt(0);
    REQUIRE(first);
    auto* field = static_cast<wb::TextField*>(first->content());
    field->focus();
    REQUIRE(field->hasFocus());
    f.list.setScrollOffset({0, 1e9f});
    f.ctx.update(0);
    CHECK(field->hasFocus());
    CHECK(first->index() == 0);
    CHECK(field->text() == "Row 0");
    CHECK(f.list.itemAt(0) == first);
    REQUIRE(f.list.itemAt(99));
    CHECK(f.list.itemAt(99)->text() == "Row 99");
    // Outside the viewport while it is out of the range.
    CHECK(first->bounds().y + first->bounds().h <= f.list.bounds().y);
    f.list.setScrollOffset({0, 0});
    f.ctx.update(0);
    CHECK(f.list.itemAt(0) == first);
    CHECK(first->content() == field);
    CHECK(first->bounds().y == doctest::Approx(0));
    CHECK(field->hasFocus());
}

TEST_CASE("setDelegate hands focus held by a row's content to the view") {
    Fixture f(100);
    f.list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::TextField>(); },
                        .bind = [](ViewItem& item, wb::Widget& content) {
                            static_cast<wb::TextField&>(content).setText(item.text());
                        }});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(2));
    f.list.itemAt(2)->content()->focus();
    REQUIRE(f.list.itemAt(2)->content()->hasFocus());
    f.list.setDelegate({});
    CHECK(f.list.hasFocus());
    f.ctx.update(0);
    CHECK(f.list.hasFocus());
    REQUIRE(f.list.itemAt(2));
    CHECK(f.list.itemAt(2)->content() == nullptr);
}

TEST_CASE("hover follows the row under a resting mouse after a wheel scroll") {
    Fixture f;
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, {50, 30}, 0, 0});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(1));
    CHECK((f.list.itemAt(1)->state() & wb::WidgetState::Hovered) != 0);
    wheel(f.ctx, f.win, {50, 30}, -1);  // offset 48: y 30 is content 78, row 3
    CHECK((f.list.itemAt(1)->state() & wb::WidgetState::Hovered) == 0);
    REQUIRE(f.list.itemAt(3));
    CHECK((f.list.itemAt(3)->state() & wb::WidgetState::Hovered) != 0);
    wheel(f.ctx, f.win, {50, 30}, -5);  // offset 288: content 318, row 15, bound by this update
    REQUIRE(f.list.itemAt(15));
    CHECK((f.list.itemAt(15)->state() & wb::WidgetState::Hovered) != 0);
    int hovered = 0;
    for (const auto& c : f.list.children()) hovered += (c->state() & wb::WidgetState::Hovered) != 0;
    CHECK(hovered == 1);
}

TEST_CASE("Tab never reaches a parked row's content") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& col = win.root().add<wb::Column>();
    ListView& list = col.add<ListView>();
    list.layout().stretch = 1;
    auto& after = col.add<wb::Button>("after");
    list.setRowHeight(20);
    auto m = stringRows(100);
    list.setModel(m);
    list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::TextField>(); },
                      .bind = [](ViewItem& item, wb::Widget& content) {
                          static_cast<wb::TextField&>(content).setText(item.text());
                      }});
    ctx.update(0);
    list.setScrollOffset({0, 1e9f});
    ctx.update(0);
    m->remove(3, 97);
    ctx.update(0);
    CHECK(list.count() == 3);
    list.focus();
    REQUIRE(list.hasFocus());
    int fields = 0;
    for (int i = 0; i < 10; ++i) {
        key(ctx, win, wb::Key::Tab);
        wb::Widget* f = win.focusedWidget();
        REQUIRE(f);
        if (!inside(*f, list)) break;
        ++fields;
        auto* row = static_cast<ViewItem*>(f->parent());
        CHECK(row->visible());
        CHECK(row->index() < 3);
    }
    CHECK(fields <= 3);
    CHECK(win.focusedWidget() == &after);
}

TEST_CASE("a list view is one focusable widget whatever its rows hold") {
    Fixture f(100);
    f.list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::TextField>(); },
                        .bind = {}});
    f.ctx.update(0);
    CHECK(f.list.focusable());
    f.model->resetTo(0);
    f.ctx.update(0);
    CHECK(f.list.focusable());
}

TEST_CASE("itemRect and indexAt follow the offset") {
    Fixture f;
    f.ctx.update(0);
    const wb::Rect r = f.list.itemRect(2);
    CHECK(r.x == doctest::Approx(0));
    CHECK(r.y == doctest::Approx(40));
    CHECK(r.w == doctest::Approx(300));
    CHECK(r.h == doctest::Approx(20));
    CHECK(f.list.indexAt({50, 45}) == std::optional<std::size_t>{2});
    f.list.setScrollOffset({0, 30});
    f.ctx.update(0);
    CHECK(f.list.itemRect(2).y == doctest::Approx(10));
    CHECK(f.list.indexAt({50, 45}) == std::optional<std::size_t>{3});
    CHECK_FALSE(f.list.indexAt({50, 250}).has_value());  // below the viewport
    CHECK_FALSE(f.list.indexAt({-5, 45}).has_value());
    f.model->resetTo(2);
    f.ctx.update(0);
    CHECK_FALSE(f.list.indexAt({50, 45}).has_value());  // past the last row
}

TEST_CASE("scrollToIndex reveals the row at the next layout") {
    Fixture f;
    f.list.scrollToIndex(500);  // before the first layout
    f.ctx.update(0);
    ViewItem* row = f.list.itemAt(500);
    REQUIRE(row);
    CHECK(row->bounds().y + row->bounds().h == doctest::Approx(200));  // the least scroll
    f.list.scrollToIndex(3);
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(3));
    CHECK(f.list.itemAt(3)->bounds().y == doctest::Approx(0));
    const float y = f.list.scrollOffset().y;
    f.list.scrollToIndex(5);  // already shown: nothing moves
    f.ctx.update(0);
    CHECK(f.list.scrollOffset().y == doctest::Approx(y));
}

TEST_CASE("onScrolled and setTooltip chain on a ListView") {
    Fixture f;
    int scrolled = 0;
    ListView& same = f.list.onScrolled([&](wb::Vec2) { ++scrolled; }).setTooltip("rows");
    CHECK(&same == &f.list);
    f.ctx.update(0);
    f.list.setScrollOffset({0, 40});
    f.ctx.update(0);
    CHECK(scrolled == 1);
}

TEST_CASE("a bind that removes the view is safe") {
    Fixture f;
    f.list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::Label>(""); },
                        .bind = [&](ViewItem&, wb::Widget&) { f.list.remove(); }});
    f.ctx.update(0);
    CHECK(f.win.root().children().empty());
    f.ctx.update(0);
}

TEST_CASE("a bind that replaces the model is safe") {
    Fixture f;
    auto other = stringRows(4, "b");
    bool swapped = false;
    f.list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::Label>(""); },
                        .bind = [&](ViewItem&, wb::Widget&) {
                            if (swapped) return;
                            swapped = true;
                            f.list.setModel(other);
                        }});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.list.count() == 4);
    REQUIRE(f.list.itemAt(3));
    CHECK(f.list.itemAt(3)->text() == "b3");
    CHECK(f.list.itemAt(4) == nullptr);
}

TEST_CASE("a bind that removes its own item rebinds the row with another item") {
    Fixture f;
    bool removed = false;
    f.list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::Label>(""); },
                        .bind = [&](ViewItem& item, wb::Widget&) {
                            if (removed || item.index() != 3) return;
                            removed = true;
                            item.remove();
                        }});
    f.ctx.update(0);
    f.ctx.update(0);
    ViewItem* row = f.list.itemAt(3);
    REQUIRE(row);  // another item (the removed one is destroyed: ASan)
    CHECK(row->text() == "Row 3");
    CHECK(row->bounds().y == doctest::Approx(60));
    f.list.setScrollOffset({0, 400});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(25));
    CHECK(f.list.itemAt(25)->text() == "Row 25");
}

TEST_CASE("destroying the model's last owner while the view shows it is safe") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    ListView& list = win.root().add<ListView>();
    list.setRowHeight(20);
    {
        auto m = stringRows(100);
        list.setModel(m);
    }
    ctx.update(0);
    REQUIRE(list.itemAt(0));
    REQUIRE(list.model());
    list.setModel(nullptr);
    CHECK(list.model() == nullptr);
    ctx.update(0);
    CHECK(list.count() == 0);
    CHECK(list.itemAt(0) == nullptr);
    CHECK(list.children().empty());
    ctx.update(0);
}

namespace {

// Appends one row the first time its last row is read (a lazy, infinite-scroll model).
struct GrowingModel : wb::ListModel {
    std::size_t rows;
    mutable bool grown = false;
    explicit GrowingModel(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t) const override {
        if (!grown && row + 1 == rows) {
            grown = true;
            auto* self = const_cast<GrowingModel*>(this);
            ++self->rows;
            self->rowsInserted.emit(rows - 1, 1);
        }
        return "Row " + std::to_string(row);
    }
};

wb::ItemDelegate labelDelegate(int* binds = nullptr) {
    return {.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::Label>(""); },
            .bind = [binds](ViewItem& item, wb::Widget& content) {
                if (binds) ++*binds;
                static_cast<wb::Label&>(content).setText("L " + item.text());
            }};
}

wb::ItemDelegate fieldDelegate() {
    return {.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::TextField>(); },
            .bind = [](ViewItem& item, wb::Widget& content) {
                static_cast<wb::TextField&>(content).setText(item.text());
            }};
}

// A list with TextField rows over 100 strings "a<i>", then a Button, in a 300 x 200 window.
struct FieldFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    ListView& list = col.add<ListView>();
    wb::Button& after = col.add<wb::Button>("after");
    std::shared_ptr<wb::StringListModel> model = stringRows(100);
    FieldFixture() {
        list.layout().stretch = 1;
        list.setRowHeight(20);
        list.setModel(model);
        list.setDelegate(fieldDelegate());
        ctx.update(0);
    }
    wb::TextField& field(std::size_t row) {
        ViewItem* item = list.itemAt(row);
        REQUIRE(item);
        return *static_cast<wb::TextField*>(item->content());
    }
    // The row whose content has focus (npos: focus is not in a row).
    std::size_t focusedRow() {
        wb::Widget* f = win.focusedWidget();
        if (!f || !f->parent() || f->parent()->parent() != &list) return wb::Widget::npos;
        return static_cast<ViewItem*>(f->parent())->index();
    }
};

// A Column that records whether an arrange is in progress below it.
struct ArrangeProbe : wb::Column {
    bool arranging = false;
    void arrange(wb::Rect r) override {
        arranging = true;
        wb::Column::arrange(r);
        arranging = false;
    }
};

// Counts the calls made while `probe` is arranging.
struct ProbeModel : CountingModel {
    const ArrangeProbe* probe = nullptr;
    mutable int duringArrange = 0;
    using CountingModel::CountingModel;
    std::size_t rowCount() const override {
        if (probe && probe->arranging) ++duringArrange;
        return CountingModel::rowCount();
    }
    std::string text(std::size_t row, std::size_t column) const override {
        if (probe && probe->arranging) ++duringArrange;
        return CountingModel::text(row, column);
    }
};

}  // namespace

TEST_CASE("a model change while a row is read rebinds that row") {
    Fixture f;
    auto m = std::make_shared<GrowingModel>(5);
    f.list.setDelegate(labelDelegate());
    f.list.setModel(m);
    f.ctx.update(0);
    CHECK(f.list.count() == 6);
    for (std::size_t i = 0; i < 6; ++i) {
        ViewItem* row = f.list.itemAt(i);
        REQUIRE(row);
        CHECK(row->text() == "Row " + std::to_string(i));
        CHECK(static_cast<wb::Label*>(row->content())->text() == "L Row " + std::to_string(i));
    }
}

TEST_CASE("Tab walks delegate fields in row order after scrolling") {
    FieldFixture f;
    f.list.setScrollOffset({0, 100});
    f.ctx.update(0);
    f.field(5).focus();
    for (std::size_t want = 6; want <= 10; ++want) {
        key(f.ctx, f.win, wb::Key::Tab);
        CHECK(f.focusedRow() == want);
    }
    f.list.setScrollOffset({0, 1e9f});
    f.ctx.update(0);
    f.field(90).focus();
    for (std::size_t want = 91; want <= 99; ++want) {
        key(f.ctx, f.win, wb::Key::Tab);
        CHECK(f.focusedRow() == want);
    }
    key(f.ctx, f.win, wb::Key::Tab);  // from the last row's field out of the list
    CHECK(f.win.focusedWidget() == &f.after);
    // Bound rows come first among the children, in row order.
    std::size_t last = 0;
    bool parked = false;
    for (const auto& c : f.list.children()) {
        auto* row = static_cast<ViewItem*>(c.get());
        if (row->index() == wb::Widget::npos) {
            parked = true;
            continue;
        }
        CHECK_FALSE(parked);
        CHECK(row->index() >= last);
        last = row->index();
    }
}

TEST_CASE("focus and hover survive the reordering of recycled rows") {
    FieldFixture f;
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, {250, 50}, 0, 0});
    f.ctx.update(0);
    wb::TextField& kept = f.field(4);
    kept.focus();
    ViewItem* row0 = f.list.itemAt(0);
    f.list.setScrollOffset({0, 60});  // rows 1-14: row 0's item is recycled and moves
    f.ctx.update(0);
    CHECK(row0->index() != 0);
    CHECK(kept.hasFocus());
    CHECK(f.focusedRow() == 4);
    REQUIRE(f.list.itemAt(5));  // y 50 is content 110: row 5
    CHECK(((f.list.itemAt(5)->state() | f.field(5).state()) & wb::WidgetState::Hovered) != 0);
    CHECK(f.list.indexOf(*f.list.itemAt(5)) < f.list.indexOf(*f.list.itemAt(6)));
}

TEST_CASE("removing the rows under a focused delegate field moves focus to the view") {
    FieldFixture f;
    f.field(2).focus();
    f.model->remove(0, 5);
    f.ctx.update(0);
    CHECK(f.win.focusedWidget() == &f.list);
    REQUIRE(f.list.itemAt(0));
    CHECK(f.list.itemAt(0)->text() == "a5");
    for (const auto& c : f.list.children())
        if (!c->visible()) CHECK_FALSE(c->children().front()->hasFocus());
    f.model->remove(0, 95);  // everything
    f.ctx.update(0);
    CHECK(f.list.count() == 0);
    CHECK(f.win.focusedWidget() == &f.list);
    f.ctx.update(0);
}

TEST_CASE("a row whose content holds a pointer capture keeps its row until the release") {
    FieldFixture f;
    ViewItem* held = f.list.itemAt(3);
    REQUIRE(held);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, {50, 70}, 0, 0});
    f.ctx.update(0);
    f.list.focus();  // only the capture pins the row now
    f.list.setScrollOffset({0, 400});  // rows 20-29
    f.ctx.update(0);
    CHECK(f.list.itemAt(3) == held);
    CHECK(held->index() == 3);
    CHECK(held->visible());
    CHECK(static_cast<wb::TextField*>(held->content())->text() == "a3");
    REQUIRE(f.list.itemAt(25));
    CHECK(f.list.itemAt(25)->text() == "a25");
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {50, 70}, 0, 0});
    f.ctx.update(0);
    f.list.focus();  // the press focused the field, which pins the row too
    f.list.setScrollOffset({0, 420});
    f.ctx.update(0);
    CHECK(f.list.itemAt(3) == nullptr);
    CHECK(held->index() != 3);
}

TEST_CASE("layout runs no model or delegate code") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& probe = win.root().add<ArrangeProbe>();
    ListView& list = probe.add<ListView>();
    list.layout().stretch = 1;
    list.setRowHeight(20);
    auto m = std::make_shared<ProbeModel>(1000);
    m->probe = &probe;
    int delegateDuringArrange = 0, binds = 0;
    list.setDelegate({.create = [&](ViewItem& item) -> wb::Widget& {
                          if (probe.arranging) ++delegateDuringArrange;
                          return item.add<wb::Label>("");
                      },
                      .bind = [&](ViewItem&, wb::Widget&) {
                          ++binds;
                          if (probe.arranging) ++delegateDuringArrange;
                      }});
    list.setModel(m);
    ctx.update(0);
    // A pure re-layout binds nothing.
    const int t0 = m->textCalls, b0 = binds;
    list.invalidateLayout();
    ctx.update(0);
    CHECK(m->textCalls == t0);
    CHECK(binds == b0);
    wheel(ctx, win, {50, 50}, -2);
    list.setScrollOffset({0, 5000});
    ctx.update(0);
    win.resize({300, 500});
    ctx.update(0);
    m->insertRows(250, 3);
    ctx.update(0);
    m->changeRows(251, 4);
    ctx.update(0);
    m->removeRows(240, 20);
    ctx.update(0);
    m->resetTo(300);
    ctx.update(0);
    list.scrollToIndex(299);
    ctx.update(0);
    CHECK(m->textCalls > t0);
    CHECK(m->duringArrange == 0);
    CHECK(delegateDuringArrange == 0);
}

TEST_CASE("ItemView and ScrollArea setters chain as ListView") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 200}});
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b", "c"});
    ListView& list = w.root()
                         .add<ListView>()
                         .setRowHeight(24)
                         .setDelegate({})
                         .scrollToIndex(2)
                         .setKeyboardScroll(wb::KeyboardScroll::Never)
                         .setDirections(false, true)
                         .setModel(model);
    ctx.update(0);
    CHECK(list.rowHeight() == 24);
    CHECK(list.count() == 3);
    // Item views are always focusable: KeyboardScroll::Never does not change that.
    CHECK(list.focusable());
}

namespace {
// The window's tooltip while it shows, else null.
wb::Popup* shownTooltip(wb::Window& w) {
    for (auto& c : w.overlay().children())
        if (c->typeName() == "Tooltip")
            if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) return p;
    return nullptr;
}
}  // namespace

TEST_CASE("an elided list row shows its full text as a tooltip and a row that fits shows none") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    ListView& list = win.root().add<ListView>();
    list.setRowHeight(20);
    const std::string longText = "A row whose text is much too long to fit in a three hundred unit list";
    list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"short", longText}));
    ctx.update(0);
    const wb::Rect r0 = list.itemRect(0), r1 = list.itemRect(1);
    const auto spot = list.tooltipAt(r1.center());
    REQUIRE(spot);
    CHECK(spot->text == longText);
    CHECK(spot->anchor == r1);
    CHECK_FALSE(list.tooltipAt(r0.center()));
    ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, r1.center()});
    ctx.update(0);
    ctx.update(wb::Window::kTooltipDelay);
    wb::Popup* t = shownTooltip(win);
    REQUIRE(t);
    CHECK(t->label() == longText);
    CHECK(t->bounds().y == doctest::Approx(r1.y + r1.h + 4));
    ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, r0.center()});
    ctx.update(0);
    CHECK_FALSE(shownTooltip(win));
    ctx.update(1);
    CHECK_FALSE(shownTooltip(win));
}
