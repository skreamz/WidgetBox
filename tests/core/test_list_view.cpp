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

TEST_CASE("hover follows the row under a resting mouse after a wheel scroll") {
    Fixture f;
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, {50, 30}, 0, 0});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(1));
    CHECK((f.list.itemAt(1)->state() & wb::Hovered) != 0);
    wheel(f.ctx, f.win, {50, 30}, -1);  // offset 48: y 30 is content 78, row 3
    CHECK((f.list.itemAt(1)->state() & wb::Hovered) == 0);
    REQUIRE(f.list.itemAt(3));
    CHECK((f.list.itemAt(3)->state() & wb::Hovered) != 0);
    wheel(f.ctx, f.win, {50, 30}, -5);  // offset 288: content 318, row 15, bound by this update
    REQUIRE(f.list.itemAt(15));
    CHECK((f.list.itemAt(15)->state() & wb::Hovered) != 0);
    int hovered = 0;
    for (const auto& c : f.list.children()) hovered += (c->state() & wb::Hovered) != 0;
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
