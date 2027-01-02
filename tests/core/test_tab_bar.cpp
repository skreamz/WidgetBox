#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void down(wb::Context& c, wb::Window& w, wb::Vec2 p, int button = 0, PointerType t = PointerType::Mouse,
          std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, t, p, button, id});
    c.update(0);
}
void move(wb::Context& c, wb::Window& w, wb::Vec2 p, PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Move, t, p, 0, id});
    c.update(0);
}
void up(wb::Context& c, wb::Window& w, wb::Vec2 p, int button = 0, PointerType t = PointerType::Mouse,
        std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, t, p, button, id});
    c.update(0);
}
void click(wb::Context& c, wb::Window& w, wb::Vec2 p, int button = 0) {
    down(c, w, p, button);
    up(c, w, p, button);
}
void key(wb::Context& c, wb::Window& w, wb::Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}

// The window's tooltip while it shows, else null.
wb::Popup* shownTip(wb::Window& w) {
    for (auto& c : w.overlay().children())
        if (c->typeName() == "Tooltip")
            if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) return p;
    return nullptr;
}

wb::Vec2 centre(wb::Rect r) { return {r.x + r.w * 0.5f, r.y + r.h * 0.5f}; }
float mid(wb::Rect r) { return r.x + r.w * 0.5f; }

// A 400 x 200 window (MonoTestFont, the default provider) with a TabBar on top of a Column.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::TabBar& bar;
    std::vector<std::optional<std::size_t>> changed;
    std::vector<std::pair<std::size_t, std::size_t>> moved;
    std::vector<std::size_t> closes, doubles, drags;

    Fixture()
        : win(ctx.createWindow({.size = {400, 200}})),
          col(win.root().add<wb::Column>()),
          bar(col.add<wb::TabBar>()) {
        ctx.setAppleModifiers(false);
        bar.onCurrentChanged([this](std::optional<std::size_t> i) { changed.push_back(i); })
            .onTabMoved([this](std::size_t a, std::size_t b) { moved.emplace_back(a, b); })
            .onCloseRequested([this](std::size_t i) { closes.push_back(i); })
            .onTabDoubleClicked([this](std::size_t i) { doubles.push_back(i); });
    }
    void three() {
        bar.addTab({.text = "First tab"});
        bar.addTab({.text = "Second"});
        bar.addTab({.text = "Third tab here"});
        ctx.update(0);
    }
    void many(std::size_t n = 30) {
        for (std::size_t i = 0; i < n; ++i) bar.addTab({.text = "Tab number " + std::to_string(i)});
        ctx.update(0);
    }
};

void collect(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
    for (auto& ch : w.children()) {
        if (auto* it = dynamic_cast<wb::MenuItem*>(ch.get())) out.push_back(it);
        collect(*ch, out);
    }
}

}  // namespace

TEST_CASE("tabs lay out left to right at their measured widths") {
    Fixture f;
    f.three();
    CHECK(f.bar.typeName() == "TabBar");
    CHECK(f.bar.role() == wb::Role::TabBar);
    CHECK(f.bar.focusable());
    REQUIRE(f.bar.count() == 3);
    CHECK(f.bar.current() == std::optional<std::size_t>{0});  // the first tab added
    const wb::Rect r0 = f.bar.tabRect(0), r1 = f.bar.tabRect(1), r2 = f.bar.tabRect(2);
    CHECK(r0.x == doctest::Approx(f.bar.bounds().x));
    CHECK(r1.x == doctest::Approx(r0.x + r0.w));
    CHECK(r2.x == doctest::Approx(r1.x + r1.w));
    CHECK(r0.w > wb::TabBar::kMinTabWidth);  // "First tab" is wider than the minimum
    CHECK(r2.w > r0.w);
    CHECK(r1.w >= wb::TabBar::kMinTabWidth);
    CHECK_FALSE(f.bar.overflowing());
    CHECK(f.bar.stripRect().w == doctest::Approx(f.bar.bounds().w));
    for (std::size_t i = 0; i < 3; ++i) CHECK(f.bar.tabAt(centre(f.bar.tabRect(i))) == std::optional{i});
    CHECK_FALSE(f.bar.tabAt({r2.x + r2.w + 10, r2.y + 2}).has_value());
    CHECK(f.bar.insertionIndexAt({mid(r1) - 1, r1.y + 2}) == 1);
    CHECK(f.bar.insertionIndexAt({mid(r1) + 1, r1.y + 2}) == 2);
    CHECK(f.bar.insertionIndexAt({r0.x, r0.y}) == 0);
    CHECK(f.bar.insertionIndexAt({390, r0.y}) == 3);
    CHECK(f.bar.tabRect(7).w == 0);
}

TEST_CASE("a click selects a tab and currentChanged fires once") {
    Fixture f;
    f.three();
    click(f.ctx, f.win, centre(f.bar.tabRect(2)));
    CHECK(f.bar.current() == std::optional<std::size_t>{2});
    CHECK(f.changed == std::vector<std::optional<std::size_t>>{2});
    click(f.ctx, f.win, centre(f.bar.tabRect(2)));  // already current
    CHECK(f.changed.size() == 1);
    CHECK_FALSE(f.bar.hasFocus());  // a press leaves focus where it was
    f.bar.setCurrent(1);
    CHECK(f.bar.current() == std::optional<std::size_t>{1});
    CHECK(f.changed.size() == 1);  // programmatic: nothing
    // A press on the empty strip is not consumed and selects nothing.
    click(f.ctx, f.win, {390, f.bar.tabRect(0).y + 4});
    CHECK(f.bar.current() == std::optional<std::size_t>{1});
}

TEST_CASE("Left and Right on the focused bar move the current tab, Home and End") {
    Fixture f;
    f.three();
    f.bar.focus();
    REQUIRE(f.bar.hasFocus());
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.bar.current() == std::optional<std::size_t>{1});
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.bar.current() == std::optional<std::size_t>{0});  // wraps
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(f.bar.current() == std::optional<std::size_t>{2});
    key(f.ctx, f.win, wb::Key::Home);
    CHECK(f.bar.current() == std::optional<std::size_t>{0});
    key(f.ctx, f.win, wb::Key::End);
    CHECK(f.bar.current() == std::optional<std::size_t>{2});
    CHECK(f.changed == std::vector<std::optional<std::size_t>>{1, 2, 0, 2, 0, 2});
    CHECK(f.bar.hasFocus());
    // The Menu key opens the bar's context menu at the current tab.
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Close", [] {});
    f.bar.setContextMenu(&menu);
    key(f.ctx, f.win, wb::Key::Menu);
    REQUIRE(menu.isOpen());
    const wb::Rect r2 = f.bar.tabRect(2);
    CHECK(menu.bounds().x <= r2.x + 0.01f);
    CHECK(menu.bounds().y == doctest::Approx(r2.y + r2.h));
}

TEST_CASE("Ctrl+Tab and Ctrl+Shift+Tab cycle a TabView's pages from inside a page, and Ctrl+PageDown too") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        wb::Context ctx;
        ctx.setAppleModifiers(apple);
        wb::Window& win = ctx.createWindow({.size = {400, 200}});
        auto& view = win.root().add<wb::Column>().add<wb::TabView>();
        view.layout().stretch = 1;
        CHECK(view.typeName() == "TabView");
        CHECK(view.role() == wb::Role::TabView);
        auto& a = view.addPage<wb::Button>({.text = "A"}, "a");
        auto& b = view.addPage<wb::Button>({.text = "B"}, "b");
        auto& c = view.addPage<wb::Button>({.text = "C"}, "c");
        std::vector<std::optional<std::size_t>> fired;
        view.onCurrentChanged([&](std::optional<std::size_t> i) { fired.push_back(i); });
        ctx.update(0);
        CHECK(view.children().front().get() == &view.bar());
        CHECK(view.current() == std::optional<std::size_t>{0});
        CHECK(a.visible());
        CHECK_FALSE(b.visible());
        a.focus();
        REQUIRE(a.hasFocus());
        const wb::Modifiers ctrl{.ctrl = true};
        key(ctx, win, wb::Key::Tab, ctrl);
        CHECK(view.current() == std::optional<std::size_t>{1});
        CHECK(view.currentPage() == &b);
        CHECK(b.visible());
        CHECK_FALSE(a.visible());
        CHECK(b.hasFocus());  // focus follows into the new page
        key(ctx, win, wb::Key::Tab, {.shift = true, .ctrl = true});
        CHECK(view.current() == std::optional<std::size_t>{0});
        key(ctx, win, wb::Key::Tab, {.shift = true, .ctrl = true});
        CHECK(view.current() == std::optional<std::size_t>{2});  // wraps
        CHECK(c.hasFocus());
        key(ctx, win, wb::Key::PageDown, ctrl);
        CHECK(view.current() == std::optional<std::size_t>{0});
        key(ctx, win, wb::Key::PageUp, ctrl);
        CHECK(view.current() == std::optional<std::size_t>{2});
        CHECK(fired == std::vector<std::optional<std::size_t>>{1, 0, 2, 0, 2});
        // Cmd+Tab (super) is the OS app switcher, never the page cycle.
        key(ctx, win, wb::Key::Tab, {.super = true});
        CHECK(view.current() == std::optional<std::size_t>{2});
        CHECK(fired.size() == 5);
    }
}

TEST_CASE("the close button and a middle click request closing a closable tab") {
    Fixture f;
    f.bar.addTab({.text = "First tab"});
    f.bar.addTab({.text = "Closable", .closable = true});
    f.bar.addTab({.text = "Third"});
    f.ctx.update(0);
    const wb::Rect r1 = f.bar.tabRect(1);
    // The close button: 16 square at the right of the tab's padded box (padding 8).
    const wb::Vec2 closeAt{r1.x + r1.w - 8 - 8, r1.y + r1.h * 0.5f};
    click(f.ctx, f.win, closeAt);
    CHECK(f.closes == std::vector<std::size_t>{1});
    CHECK(f.bar.current() == std::optional<std::size_t>{0});  // the close button does not select
    click(f.ctx, f.win, centre(r1), 1);
    CHECK(f.closes == std::vector<std::size_t>{1, 1});
    click(f.ctx, f.win, centre(f.bar.tabRect(0)), 1);  // not closable
    CHECK(f.closes.size() == 2);
    CHECK(f.bar.count() == 3);  // the bar removes nothing
    // Delete on the focused bar, for a closable current tab.
    f.bar.focus();
    key(f.ctx, f.win, wb::Key::Delete);
    CHECK(f.closes.size() == 2);  // tab 0 is not closable
    f.bar.setCurrent(1);
    key(f.ctx, f.win, wb::Key::Delete);
    key(f.ctx, f.win, wb::Key::W, {.ctrl = true});
    CHECK(f.closes == std::vector<std::size_t>{1, 1, 1, 1});
}

TEST_CASE("dragging a tab along the bar reorders it and emits tabMoved at the release") {
    Fixture f;
    f.three();
    const wb::Rect r0 = f.bar.tabRect(0), r1 = f.bar.tabRect(1);
    const wb::Vec2 start = centre(r0);
    const float past = mid(r1) - mid(r0) + 5;
    down(f.ctx, f.win, start);
    move(f.ctx, f.win, {start.x + 6, start.y});
    move(f.ctx, f.win, {start.x + past, start.y});
    CHECK(f.moved.empty());  // live: nothing until the release
    CHECK(f.bar.tab(0).text == "First tab");
    // The other tab made room: tab 1 now sits at the strip's start.
    CHECK(f.bar.tabRect(1).x == doctest::Approx(r0.x));
    up(f.ctx, f.win, {start.x + past, start.y});
    CHECK(f.moved == std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}});
    CHECK(f.bar.tab(1).text == "First tab");
    CHECK(f.bar.tab(0).text == "Second");
    CHECK(f.bar.current() == std::optional<std::size_t>{1});  // follows the tab
    CHECK(f.changed.empty());
    // setMovable(false): a drag moves nothing.
    f.bar.setMovable(false);
    const wb::Vec2 s2 = centre(f.bar.tabRect(0));
    down(f.ctx, f.win, s2);
    move(f.ctx, f.win, {s2.x + 200, s2.y});
    up(f.ctx, f.win, {s2.x + 200, s2.y});
    CHECK(f.moved.size() == 1);
    CHECK(f.bar.tab(0).text == "Second");
}

TEST_CASE("Escape during a tab reorder puts the tab back") {
    Fixture f;
    f.three();
    const wb::Rect r0 = f.bar.tabRect(0), r1 = f.bar.tabRect(1);
    const wb::Vec2 start = centre(r0);
    const float past = mid(r1) - mid(r0) + 5;
    down(f.ctx, f.win, start);
    move(f.ctx, f.win, {start.x + past, start.y});
    REQUIRE(f.bar.tabRect(1).x == doctest::Approx(r0.x));
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(f.bar.tabRect(0).x == doctest::Approx(r0.x));
    CHECK(f.bar.tabRect(1).x == doctest::Approx(r1.x));
    move(f.ctx, f.win, {start.x + past + 20, start.y});
    up(f.ctx, f.win, {start.x + past + 20, start.y});
    CHECK(f.moved.empty());
    CHECK(f.bar.tab(0).text == "First tab");
    CHECK(f.bar.tab(1).text == "Second");
    CHECK(f.bar.current() == std::optional<std::size_t>{0});
}

TEST_CASE("dragging a tab out of the bar asks dragStarting and starts a drag when data was set") {
    Fixture f;
    f.three();
    f.bar.setDragOutEnabled(true);
    bool fill = true;
    std::vector<std::string> labels;
    f.bar.onDragStarting([&](std::size_t i, wb::DragData& data, wb::DragOptions& opts) {
        f.drags.push_back(i);
        labels.push_back(opts.label);
        if (fill) data.setText("test/tab", std::to_string(i));
    });
    const wb::Vec2 s = centre(f.bar.tabRect(0));
    down(f.ctx, f.win, s);
    move(f.ctx, f.win, {s.x, s.y + 20});
    CHECK(f.drags == std::vector<std::size_t>{0});
    CHECK(labels == std::vector<std::string>{"First tab"});
    CHECK(f.ctx.dragActive());
    f.ctx.cancelDrag();
    up(f.ctx, f.win, {s.x, s.y + 20});
    CHECK(f.bar.count() == 3);
    CHECK(f.bar.tab(0).text == "First tab");
    CHECK(f.moved.empty());
    // Without a format: no drag, the tab stays, and the press asks only once.
    fill = false;
    down(f.ctx, f.win, s);
    move(f.ctx, f.win, {s.x, s.y + 20});
    move(f.ctx, f.win, {s.x, s.y + 40});
    CHECK(f.drags == std::vector<std::size_t>{0, 0});
    CHECK_FALSE(f.ctx.dragActive());
    up(f.ctx, f.win, {s.x, s.y + 40});
    CHECK(f.bar.tab(0).text == "First tab");
    CHECK(f.moved.empty());
    // Off by default: nothing is asked.
    f.bar.setDragOutEnabled(false);
    down(f.ctx, f.win, s);
    move(f.ctx, f.win, {s.x, s.y + 30});
    up(f.ctx, f.win, {s.x, s.y + 30});
    CHECK(f.drags.size() == 2);
}

TEST_CASE("too many tabs shrink to the minimum width, then the strip scrolls and the overflow menu lists every tab") {
    Fixture f;
    f.many();
    REQUIRE(f.bar.count() == 30);
    for (std::size_t i = 0; i < 30; ++i) CHECK(f.bar.tabRect(i).w == doctest::Approx(wb::TabBar::kMinTabWidth));
    CHECK(f.bar.overflowing());
    const wb::Rect strip = f.bar.stripRect();
    const wb::Rect b = f.bar.bounds();
    CHECK(strip.w < b.w);
    CHECK(strip.w > 0);
    // Shrinking first: four wide tabs in 400 share it, each above the minimum.
    {
        Fixture g;
        g.many(5);
        CHECK_FALSE(g.bar.overflowing());
        float total = 0;
        for (std::size_t i = 0; i < 5; ++i) {
            CHECK(g.bar.tabRect(i).w >= wb::TabBar::kMinTabWidth);
            total += g.bar.tabRect(i).w;
        }
        CHECK(total <= g.bar.bounds().w + 0.01f);
    }
    CHECK(f.bar.overflowMenu() == nullptr);  // created on first open
    click(f.ctx, f.win, {strip.x + strip.w + (b.w - strip.w) * 0.5f, b.y + b.h * 0.5f});
    wb::Menu* menu = f.bar.overflowMenu();
    REQUIRE(menu != nullptr);
    CHECK(menu->parent() == &f.win.overlay());
    REQUIRE(menu->isOpen());
    std::vector<wb::MenuItem*> items;
    collect(*menu, items);
    REQUIRE(items.size() == 30);
    CHECK(items[25]->text() == "Tab number 25");
    for (wb::MenuItem* it : items) CHECK(!it->state().has(wb::WidgetState::Checked));  // no check mark
    items[25]->focus();
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK_FALSE(menu->isOpen());
    CHECK(f.bar.current() == std::optional<std::size_t>{25});
    CHECK(f.changed == std::vector<std::optional<std::size_t>>{25});
    f.ctx.update(0);
    const wb::Rect r = f.bar.tabRect(25);
    CHECK(r.x >= strip.x - 0.01f);
    CHECK(r.x + r.w <= strip.x + strip.w + 0.01f);
    CHECK(f.bar.scrollOffset() > 0);
    // setCurrent keeps the tab in view too.
    f.bar.setCurrent(0);
    f.ctx.update(0);
    CHECK(f.bar.scrollOffset() == doctest::Approx(0));
}

TEST_CASE("the wheel scrolls an overflowing strip") {
    Fixture f;
    f.many();
    const wb::Vec2 at = centre(f.bar.tabRect(1));
    const float x0 = f.bar.tabRect(0).x;
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{at, {0, -1}});
    f.ctx.update(0);
    CHECK(f.bar.scrollOffset() > 0);
    CHECK(f.bar.tabRect(0).x < x0);
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{at, {0, 100}});
    f.ctx.update(0);
    CHECK(f.bar.scrollOffset() == doctest::Approx(0));  // clamped
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{at, {0, -1000}});
    f.ctx.update(0);
    const wb::Rect last = f.bar.tabRect(29), strip = f.bar.stripRect();
    CHECK(last.x + last.w == doctest::Approx(strip.x + strip.w));
}

TEST_CASE("a touch long press on a tab starts a drag and a quick swipe scrolls the strip") {
    Fixture f;
    f.many();
    f.bar.setDragOutEnabled(true);
    f.bar.onDragStarting([&](std::size_t i, wb::DragData& data, wb::DragOptions&) {
        f.drags.push_back(i);
        data.setText("test/tab", std::to_string(i));
    });
    // A long press, then a move: the drag starts at once.
    const wb::Vec2 p1 = centre(f.bar.tabRect(1));
    down(f.ctx, f.win, p1, 0, PointerType::Touch, 7);
    f.ctx.update(0.6);
    move(f.ctx, f.win, {p1.x + 20, p1.y}, PointerType::Touch, 7);
    CHECK(f.drags == std::vector<std::size_t>{1});
    CHECK(f.ctx.dragActive());
    f.ctx.cancelDrag();
    up(f.ctx, f.win, {p1.x + 20, p1.y}, 0, PointerType::Touch, 7);
    CHECK(f.bar.current() == std::optional<std::size_t>{0});
    // A quick swipe scrolls the strip: no drag, no selection.
    const wb::Vec2 p2 = centre(f.bar.tabRect(2));
    down(f.ctx, f.win, p2, 0, PointerType::Touch, 8);
    move(f.ctx, f.win, {p2.x - 40, p2.y}, PointerType::Touch, 8);
    CHECK(f.bar.scrollOffset() == doctest::Approx(40));
    up(f.ctx, f.win, {p2.x - 40, p2.y}, 0, PointerType::Touch, 8);
    CHECK(f.drags.size() == 1);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.bar.current() == std::optional<std::size_t>{0});
    CHECK(f.changed.empty());
    // A tap selects.
    const wb::Vec2 p3 = centre(f.bar.tabRect(3));
    down(f.ctx, f.win, p3, 0, PointerType::Touch, 9);
    CHECK(f.bar.current() == std::optional<std::size_t>{0});  // not on the Down
    up(f.ctx, f.win, p3, 0, PointerType::Touch, 9);
    CHECK(f.bar.current() == std::optional<std::size_t>{3});
    CHECK(f.changed == std::vector<std::optional<std::size_t>>{3});
}

TEST_CASE("TabView shows only the current page and adoptPage moves an existing widget in") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& col = win.root().add<wb::Column>();
    auto& view = col.add<wb::TabView>();
    view.layout().stretch = 1;
    auto& p0 = view.addPage<wb::Label>({.text = "Zero"}, "zero");
    auto& p1 = view.addPage<wb::Label>({.text = "One"}, "one");
    auto& outside = col.add<wb::Panel>();
    auto& inner = outside.add<wb::Label>("inner");
    outside.add<wb::Label>("inner 2");
    std::vector<std::optional<std::size_t>> fired;
    view.onCurrentChanged([&](std::optional<std::size_t> i) { fired.push_back(i); });
    ctx.update(0);
    CHECK(view.bar().count() == 2);
    REQUIRE(view.adoptPage(outside, {.text = "Adopted", .closable = true}, 1));
    CHECK(outside.parent() == &view);
    CHECK(view.pageCount() == 3);
    CHECK(view.page(1) == &outside);
    CHECK(view.page(2) == &p1);
    CHECK(view.indexOfPage(outside) == 1);
    CHECK(view.indexOfPage(inner) == wb::Widget::npos);
    CHECK(outside.children().size() == 2);
    CHECK(outside.children().front().get() == &inner);
    CHECK(view.bar().tab(1).text == "Adopted");
    CHECK(view.bar().tab(1).closable);
    CHECK(view.indexOf(outside) == 2);  // the bar is child 0
    CHECK_FALSE(view.adoptPage(outside, {.text = "again"}));  // already a page
    CHECK_FALSE(view.adoptPage(view.bar(), {.text = "bar"}));
    ctx.update(0);
    CHECK(view.current() == std::optional<std::size_t>{0});
    CHECK(p0.visible());
    CHECK_FALSE(outside.visible());
    CHECK_FALSE(p1.visible());
    // The current page fills the view below the bar.
    const wb::Rect vb = view.bounds(), bb = view.bar().bounds(), pb = p0.bounds();
    CHECK(bb.y == doctest::Approx(vb.y));
    CHECK(pb.y == doctest::Approx(bb.y + bb.h));
    CHECK(pb.h == doctest::Approx(vb.h - bb.h));
    CHECK(pb.w == doctest::Approx(vb.w));
    view.setCurrent(1);
    ctx.update(0);
    CHECK(view.current() == std::optional<std::size_t>{1});
    CHECK(view.currentPage() == &outside);
    CHECK(outside.visible());
    CHECK_FALSE(p0.visible());
    CHECK(fired.empty());  // programmatic
    // A click on a tab switches pages and emits.
    click(ctx, win, centre(view.bar().tabRect(2)));
    CHECK(view.currentPage() == &p1);
    CHECK(p1.visible());
    CHECK(fired == std::vector<std::optional<std::size_t>>{2});
    // A user reorder reorders the pages.
    const wb::Rect r2 = view.bar().tabRect(2), r0 = view.bar().tabRect(0);
    down(ctx, win, centre(r2));
    move(ctx, win, {mid(r2) - 6, r2.y + 4});
    move(ctx, win, {mid(r0) - 5, r2.y + 4});
    up(ctx, win, {mid(r0) - 5, r2.y + 4});
    CHECK(view.page(0) == &p1);
    CHECK(view.page(1) == &p0);
    CHECK(view.page(2) == &outside);
    CHECK(view.indexOf(p1) == 1);
    CHECK(view.current() == std::optional<std::size_t>{0});
    CHECK(view.bar().tab(0).text == "One");
    CHECK(fired.size() == 1);
    view.setPageInfo(0, {.text = "Uno"});
    CHECK(view.bar().tab(0).text == "Uno");
}

TEST_CASE("removing the current page selects the next one") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& view = win.root().add<wb::Column>().add<wb::TabView>();
    auto& p0 = view.addPage<wb::Label>({.text = "Zero"}, "zero");
    auto& p1 = view.addPage<wb::Label>({.text = "One"}, "one");
    auto& p2 = view.addPage<wb::Label>({.text = "Two"}, "two");
    std::vector<std::optional<std::size_t>> fired;
    view.onCurrentChanged([&](std::optional<std::size_t> i) { fired.push_back(i); });
    view.setCurrent(1);
    ctx.update(0);
    p1.remove();
    ctx.update(0);
    CHECK(view.pageCount() == 2);
    CHECK(view.bar().count() == 2);
    CHECK(view.current() == std::optional<std::size_t>{1});
    CHECK(view.currentPage() == &p2);
    CHECK(p2.visible());
    CHECK_FALSE(p0.visible());
    CHECK(fired == std::vector<std::optional<std::size_t>>{1});
    // The last page leaving selects the previous one.
    p2.remove();
    ctx.update(0);
    CHECK(view.currentPage() == &p0);
    CHECK(p0.visible());
    CHECK(fired == std::vector<std::optional<std::size_t>>{1, 0});
    // A page moved elsewhere leaves too; a non-current page leaving emits nothing.
    auto& p3 = view.addPage<wb::Label>({.text = "Three"}, "three");
    ctx.update(0);
    REQUIRE(p3.moveTo(win.root()));
    ctx.update(0);
    CHECK(view.pageCount() == 1);
    CHECK(view.bar().count() == 1);
    CHECK(fired.size() == 2);
    p0.remove();
    ctx.update(0);
    CHECK(view.pageCount() == 0);
    CHECK_FALSE(view.current().has_value());
    CHECK(view.currentPage() == nullptr);
    CHECK(fired == std::vector<std::optional<std::size_t>>{1, 0, std::nullopt});
}

TEST_CASE("removing the TabView from a currentChanged handler is safe") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& holder = win.root().add<wb::Column>();
    auto& view = holder.add<wb::TabView>();
    auto& p0 = view.addPage<wb::Label>({.text = "Zero"}, "zero");
    view.addPage<wb::Label>({.text = "One"}, "one");
    int calls = 0;
    view.onCurrentChanged([&](std::optional<std::size_t>) {
        ++calls;
        view.remove();
    });
    ctx.update(0);
    p0.remove();
    ctx.update(0);
    CHECK(calls == 1);
    CHECK(holder.children().empty());
    ctx.update(0);
}

TEST_CASE("removing the TabBar while its overflow menu is open is safe") {
    Fixture f;
    f.many();
    const wb::Rect strip = f.bar.stripRect(), b = f.bar.bounds();
    click(f.ctx, f.win, {strip.x + strip.w + (b.w - strip.w) * 0.5f, b.y + b.h * 0.5f});
    REQUIRE(f.bar.overflowMenu() != nullptr);
    REQUIRE(f.bar.overflowMenu()->isOpen());
    f.bar.remove();
    f.ctx.update(0);
    CHECK(f.col.children().empty());
    for (const auto& c : f.win.overlay().children()) {
        auto* m = dynamic_cast<wb::Menu*>(c.get());
        CHECK((m == nullptr || !m->isOpen()));
    }
    f.ctx.update(0);
}

TEST_CASE("switching pages moves focus out of the outgoing page before it hides") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& view = win.root().add<wb::Column>().add<wb::TabView>();
    view.layout().stretch = 1;
    auto& a = view.addPage<wb::Button>({.text = "A"}, "a");
    auto& b = view.addPage<wb::Button>({.text = "B"}, "b");
    view.addPage<wb::Label>({.text = "L"}, "no focusable widget");
    ctx.update(0);
    // A bar gesture (a click on a tab): focus goes to the bar.
    a.focus();
    REQUIRE(a.hasFocus());
    click(ctx, win, centre(view.bar().tabRect(1)));
    CHECK(view.currentPage() == &b);
    CHECK(view.bar().hasFocus());
    CHECK(win.focusedWidget() != nullptr);
    // Programmatic: into the new page's first focusable widget.
    b.focus();
    view.setCurrent(0);
    ctx.update(0);
    CHECK(a.hasFocus());
    CHECK_FALSE(b.visible());
    // A new page with nothing focusable: the bar.
    view.setCurrent(2);
    ctx.update(0);
    CHECK(view.bar().hasFocus());
    // Focus outside the outgoing page stays where it is.
    auto& outside = win.root().children().front()->add<wb::Button>("outside");
    ctx.update(0);
    outside.focus();
    view.setCurrent(1);
    ctx.update(0);
    CHECK(outside.hasFocus());
}

TEST_CASE("movePage moves a page and its tab together and a bar reorder keeps the pages in step") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& view = win.root().add<wb::Column>().add<wb::TabView>();
    auto& p0 = view.addPage<wb::Label>({.text = "Zero"}, "zero");
    auto& p1 = view.addPage<wb::Label>({.text = "One"}, "one");
    auto& p2 = view.addPage<wb::Label>({.text = "Two"}, "two");
    int fired = 0, moved = 0;
    view.onCurrentChanged([&](std::optional<std::size_t>) { ++fired; });
    view.bar().onTabMoved([&](std::size_t, std::size_t) { ++moved; });
    view.setCurrent(1);
    ctx.update(0);
    view.movePage(0, 2);
    CHECK(view.page(0) == &p1);
    CHECK(view.page(1) == &p2);
    CHECK(view.page(2) == &p0);
    CHECK(view.bar().tab(0).text == "One");
    CHECK(view.bar().tab(2).text == "Zero");
    CHECK(view.indexOf(p1) == 1);
    CHECK(view.indexOf(p0) == 3);
    CHECK(view.current() == std::optional<std::size_t>{0});  // p1 stays current
    CHECK(view.currentPage() == &p1);
    view.movePage(2, 99);  // clamped: already last
    CHECK(view.page(2) == &p0);
    CHECK(fired == 0);
    CHECK(moved == 0);
    ctx.update(0);
    // A user reorder on the bar: pages, tabs and children in step.
    const wb::Rect r0 = view.bar().tabRect(0), r1 = view.bar().tabRect(1);
    down(ctx, win, centre(r0));
    move(ctx, win, {mid(r0) + 6, r0.y + 4});
    move(ctx, win, {mid(r1) + 5, r0.y + 4});
    up(ctx, win, {mid(r1) + 5, r0.y + 4});
    CHECK(moved == 1);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(view.indexOf(*view.page(i)) == i + 1);
        CHECK(view.bar().tab(i).text == (view.page(i) == &p0 ? "Zero" : view.page(i) == &p1 ? "One" : "Two"));
    }
    CHECK(view.page(1) == &p1);
    CHECK(view.currentPage() == &p1);
}

TEST_CASE("a drag-out needs the pointer off the bar") {
    Fixture f;
    f.three();
    f.bar.setDragOutEnabled(true);
    f.bar.onDragStarting([&](std::size_t i, wb::DragData&, wb::DragOptions&) { f.drags.push_back(i); });
    const wb::Rect b = f.bar.bounds();
    const wb::Vec2 s = centre(f.bar.tabRect(0));
    REQUIRE(b.y + b.h - 1 - s.y > wb::TabBar::kDragOutDistance);
    down(f.ctx, f.win, s);
    move(f.ctx, f.win, {s.x, b.y + b.h - 1});  // past the distance, still on the bar
    CHECK(f.drags.empty());
    move(f.ctx, f.win, {s.x, b.y + b.h + 2});
    CHECK(f.drags == std::vector<std::size_t>{0});
    up(f.ctx, f.win, {s.x, b.y + b.h + 2});
}

TEST_CASE("a reorder held at the edge of an overflowing strip scrolls it") {
    Fixture f;
    f.many();
    const wb::Rect strip = f.bar.stripRect();
    const wb::Vec2 s = centre(f.bar.tabRect(1));
    down(f.ctx, f.win, s);
    move(f.ctx, f.win, {s.x + 6, s.y});
    move(f.ctx, f.win, {strip.x + strip.w - 4, s.y});
    const float before = f.bar.scrollOffset();
    for (int i = 0; i < 20; ++i) f.ctx.update(0.05);
    CHECK(f.bar.scrollOffset() > before + 100);
    up(f.ctx, f.win, {strip.x + strip.w - 4, s.y});
    REQUIRE(f.moved.size() == 1);
    CHECK(f.moved[0].first == 1);
    CHECK(f.moved[0].second > 6);  // past the tabs that showed at the press
    CHECK(f.bar.tab(f.moved[0].second).text == "Tab number 1");
    // Released: the timer stops.
    const float after = f.bar.scrollOffset();
    f.ctx.update(0.05);
    CHECK(f.bar.scrollOffset() == doctest::Approx(after));
}

TEST_CASE("a page moved out of a TabView shows again") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& col = win.root().add<wb::Column>();
    auto& view = col.add<wb::TabView>();
    view.addPage<wb::Label>({.text = "Zero"}, "zero");
    auto& p1 = view.addPage<wb::Label>({.text = "One"}, "one");
    ctx.update(0);
    REQUIRE_FALSE(p1.visible());
    REQUIRE(p1.moveTo(col));
    CHECK(p1.visible());
    CHECK(view.pageCount() == 1);
    ctx.update(0);
    CHECK(p1.visible());
}

TEST_CASE("a double click on a tab emits tabDoubleClicked, Cmd+W closes with Apple modifiers") {
    Fixture f;
    f.bar.addTab({.text = "First tab"});
    f.bar.addTab({.text = "Closable", .closable = true});
    f.ctx.update(0);
    const wb::Vec2 c1 = centre(f.bar.tabRect(1));
    click(f.ctx, f.win, c1);
    CHECK(f.doubles.empty());
    click(f.ctx, f.win, c1);
    CHECK(f.doubles == std::vector<std::size_t>{1});
    CHECK(f.changed == std::vector<std::optional<std::size_t>>{1});
    f.ctx.setAppleModifiers(true);
    f.bar.focus();
    key(f.ctx, f.win, wb::Key::W, {.ctrl = true});
    CHECK(f.closes.empty());
    key(f.ctx, f.win, wb::Key::W, {.super = true});
    CHECK(f.closes == std::vector<std::size_t>{1});
}

TEST_CASE("a drag-out that starts mid-reorder puts the tab back") {
    Fixture f;
    f.three();
    f.bar.setDragOutEnabled(true);
    f.bar.onDragStarting([&](std::size_t i, wb::DragData& data, wb::DragOptions&) {
        f.drags.push_back(i);
        data.setText("test/tab", "x");
    });
    const wb::Rect r0 = f.bar.tabRect(0), r1 = f.bar.tabRect(1);
    const wb::Vec2 s = centre(r0);
    const float past = mid(r1) - mid(r0) + 5;
    down(f.ctx, f.win, s);
    move(f.ctx, f.win, {s.x + past, s.y});
    REQUIRE(f.bar.tabRect(1).x == doctest::Approx(r0.x));
    move(f.ctx, f.win, {s.x + past, s.y + 40});
    CHECK(f.drags == std::vector<std::size_t>{0});
    CHECK(f.ctx.dragActive());
    CHECK(f.bar.tabRect(0).x == doctest::Approx(r0.x));
    CHECK(f.bar.tabRect(1).x == doctest::Approx(r1.x));
    f.ctx.cancelDrag();
    up(f.ctx, f.win, {s.x + past, s.y + 40});
    CHECK(f.moved.empty());
    CHECK(f.bar.tab(0).text == "First tab");
}

TEST_CASE("a pen selects on the press and reorders like a mouse") {
    Fixture f;
    f.three();
    const wb::Rect r0 = f.bar.tabRect(0), r1 = f.bar.tabRect(1);
    down(f.ctx, f.win, centre(r1), 0, PointerType::Pen, 3);
    CHECK(f.bar.current() == std::optional<std::size_t>{1});
    up(f.ctx, f.win, centre(r1), 0, PointerType::Pen, 3);
    CHECK(f.changed == std::vector<std::optional<std::size_t>>{1});
    const wb::Vec2 s = centre(r0);
    const float past = mid(r1) - mid(r0) + 5;
    down(f.ctx, f.win, s, 0, PointerType::Pen, 3);
    move(f.ctx, f.win, {s.x + past, s.y}, PointerType::Pen, 3);
    up(f.ctx, f.win, {s.x + past, s.y}, 0, PointerType::Pen, 3);
    CHECK(f.moved == std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}});
}

TEST_CASE("a touch long press with the drag-out declined reorders the tab") {
    Fixture f;
    f.three();
    f.bar.setDragOutEnabled(true);
    f.bar.onDragStarting([&](std::size_t i, wb::DragData&, wb::DragOptions&) { f.drags.push_back(i); });
    const wb::Rect r0 = f.bar.tabRect(0), r1 = f.bar.tabRect(1);
    const wb::Vec2 s = centre(r0);
    const float past = mid(r1) - mid(r0) + 5;
    down(f.ctx, f.win, s, 0, PointerType::Touch, 4);
    f.ctx.update(0.6);
    move(f.ctx, f.win, {s.x + past, s.y}, PointerType::Touch, 4);
    CHECK(f.drags == std::vector<std::size_t>{0});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.bar.tabRect(1).x == doctest::Approx(r0.x));
    up(f.ctx, f.win, {s.x + past, s.y}, 0, PointerType::Touch, 4);
    CHECK(f.moved == std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}});
    CHECK(f.changed.empty());  // a long press selects nothing
}

TEST_CASE("after a press released over another tab the next Move shows that tab's tooltip") {
    Fixture f;
    f.bar.addTab({.text = "First tab", .tooltip = "first"});
    f.bar.addTab({.text = "Second", .tooltip = "second"});
    f.ctx.update(0);
    f.bar.setMovable(false);
    const wb::Vec2 c0 = centre(f.bar.tabRect(0)), c1 = centre(f.bar.tabRect(1));
    move(f.ctx, f.win, c0);
    f.ctx.update(wb::Window::kTooltipDelay);
    REQUIRE(shownTip(f.win));
    CHECK(shownTip(f.win)->label() == "first");
    down(f.ctx, f.win, c0);
    move(f.ctx, f.win, c1);
    up(f.ctx, f.win, c1);
    move(f.ctx, f.win, c1 + wb::Vec2{1, 0});
    f.ctx.update(wb::Window::kTooltipDelay);
    REQUIRE(shownTip(f.win));
    CHECK(shownTip(f.win)->label() == "second");
}

TEST_CASE("a tab's tooltip follows the hovered tab without a hover change") {
    Fixture f;
    f.bar.addTab({.text = "First tab", .tooltip = "a"});
    f.bar.addTab({.text = "Second", .tooltip = "b"});
    f.bar.addTab({.text = "Third"});
    wb::TabBar& same = f.bar.setTooltip("bar");
    CHECK(&same == &f.bar);
    CHECK(f.bar.tooltip() == "bar");
    f.ctx.update(0);
    move(f.ctx, f.win, centre(f.bar.tabRect(0)));
    f.ctx.update(wb::Window::kTooltipDelay);
    wb::Popup* t = shownTip(f.win);
    REQUIRE(t);
    CHECK(t->label() == "a");
    CHECK(t->bounds().center().x == doctest::Approx(mid(f.bar.tabRect(0))));
    CHECK(t->bounds().y == doctest::Approx(f.bar.tabRect(0).y + f.bar.tabRect(0).h + 4));
    // Onto tab 1: the same hovered widget, another spot.
    move(f.ctx, f.win, centre(f.bar.tabRect(1)));
    CHECK_FALSE(shownTip(f.win));
    f.ctx.update(wb::Window::kTooltipDelay);
    t = shownTip(f.win);
    REQUIRE(t);
    CHECK(t->label() == "b");
    CHECK(t->bounds().center().x == doctest::Approx(mid(f.bar.tabRect(1))));
    // A tab without a tooltip falls back to the bar's own.
    move(f.ctx, f.win, centre(f.bar.tabRect(2)));
    CHECK_FALSE(shownTip(f.win));
    f.ctx.update(wb::Window::kTooltipDelay);
    t = shownTip(f.win);
    REQUIRE(t);
    CHECK(t->label() == "bar");
}

TEST_CASE("a TabView whose bar was removed or moved has no tabs and bar() stays usable") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    auto& view = col.add<wb::TabView>();
    view.addPage<wb::Label>({.text = "One"}, "one");
    view.addPage<wb::Label>({.text = "Two"}, "two");
    ctx.update(0);
    REQUIRE(view.bar().count() == 2);
    SUBCASE("removed") { view.bar().remove(); }
    SUBCASE("moved") { REQUIRE(view.bar().moveTo(col)); }
    ctx.update(0);
    const wb::TabBar& bar = view.bar();
    CHECK(bar.count() == 0);
    CHECK_FALSE(bar.visible());
    CHECK(bar.parent() == nullptr);
    CHECK_FALSE(view.current());
    view.setCurrent(1);
    view.setPageInfo(0, {.text = "x"});
    view.movePage(0, 1);
    CHECK(view.bar().count() == 0);
    ctx.update(0);
}

TEST_CASE("a TabView's moved bar no longer drives the view, also after the view is gone") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    auto& view = col.add<wb::TabView>();
    wb::Widget& one = view.addPage<wb::Label>({.text = "One"}, "one");
    view.addPage<wb::Label>({.text = "Two"}, "two");
    int changed = 0;
    view.onCurrentChanged([&](std::optional<std::size_t>) { ++changed; });
    ctx.update(0);
    wb::TabBar& bar = view.bar();
    REQUIRE(bar.moveTo(col));
    ctx.update(0);
    REQUIRE(bar.count() == 2);
    // While the view lives: a reorder or a switch on the moved bar leaves its pages alone.
    bar.tabMoved.emit(0, 1);
    CHECK(view.page(0) == &one);
    bar.currentChanged.emit(std::optional<std::size_t>{1});
    ctx.update(0);
    CHECK(changed == 0);
    CHECK_FALSE(view.current());
    // The view removed, then a click on the moved bar's tab: nothing happens.
    view.remove();
    ctx.update(0);
    const wb::Rect r = bar.tabRect(0);
    const wb::Vec2 c{r.x + r.w / 2, r.y + r.h / 2};
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, c, 0, 0});
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, c, 0, 0});
    ctx.update(0);
    bar.currentChanged.emit(std::optional<std::size_t>{1});
    bar.tabMoved.emit(0, 1);
    CHECK(bar.count() == 2);
}

// ---- Shoulder buttons (Layer 3e Task 5) ----

namespace {
void shoulder(wb::Context& c, wb::Window& w, wb::GamepadButton b) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, true});
    c.queueEvent(w.id(), wb::GamepadEvent{b, false});
    c.update(0);
}
}  // namespace

TEST_CASE("shoulder buttons switch a TabView's pages and wrap") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& view = win.root().add<wb::Column>().add<wb::TabView>();
    auto& a = view.addPage<wb::Button>({.text = "A"}, "a");
    auto& b = view.addPage<wb::Button>({.text = "B"}, "b");
    view.addPage<wb::Button>({.text = "C"}, "c");
    std::vector<std::optional<std::size_t>> fired;
    view.onCurrentChanged([&](std::optional<std::size_t> i) { fired.push_back(i); });
    ctx.update(0);
    a.focus();
    shoulder(ctx, win, wb::GamepadButton::RightShoulder);
    CHECK(view.current() == std::optional<std::size_t>{1});
    CHECK(b.hasFocus());
    shoulder(ctx, win, wb::GamepadButton::LeftShoulder);
    shoulder(ctx, win, wb::GamepadButton::LeftShoulder);
    CHECK(view.current() == std::optional<std::size_t>{2});  // wraps
    shoulder(ctx, win, wb::GamepadButton::RightShoulder);
    CHECK(view.current() == std::optional<std::size_t>{0});
    CHECK(fired == std::vector<std::optional<std::size_t>>{1, 0, 2, 0});
}

TEST_CASE("the new page's remembered widget takes focus") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 300}});
    auto& view = win.root().add<wb::Column>().add<wb::TabView>();
    view.addPage<wb::Button>({.text = "A"}, "a");
    auto& page = view.addPage<wb::Column>({.text = "B"});
    auto& first = page.add<wb::Button>("first");
    auto& second = page.add<wb::Button>("second");
    page.setFocusGroup(wb::FocusGroup{});
    ctx.update(0);
    view.setCurrent(1);
    ctx.update(0);
    second.focus();
    view.setCurrent(0);
    ctx.update(0);
    REQUIRE(view.current() == std::optional<std::size_t>{0});
    view.page(0)->focus();
    shoulder(ctx, win, wb::GamepadButton::RightShoulder);
    CHECK(second.hasFocus());
    CHECK_FALSE(first.hasFocus());
    // Ctrl+Tab goes back through the same path.
    key(ctx, win, wb::Key::Tab, {.ctrl = true});
    key(ctx, win, wb::Key::Tab, {.ctrl = true});
    CHECK(second.hasFocus());
}

TEST_CASE("nested TabViews: the innermost switches") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 300}});
    auto& outer = win.root().add<wb::Column>().add<wb::TabView>();
    outer.addPage<wb::Column>({.text = "O1"});
    auto& o2 = outer.addPage<wb::TabView>({.text = "O2"});
    auto& i1 = o2.addPage<wb::Button>({.text = "I1"}, "i1");
    o2.addPage<wb::Button>({.text = "I2"}, "i2");
    ctx.update(0);
    outer.setCurrent(1);
    ctx.update(0);
    i1.focus();
    shoulder(ctx, win, wb::GamepadButton::RightShoulder);
    CHECK(o2.current() == std::optional<std::size_t>{1});
    CHECK(outer.current() == std::optional<std::size_t>{1});
}

TEST_CASE("setShoulderSwitching(false) lets shoulders bubble") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& col = win.root().add<wb::Column>();
    auto& view = col.add<wb::TabView>();
    auto& a = view.addPage<wb::Button>({.text = "A"}, "a");
    view.addPage<wb::Button>({.text = "B"}, "b");
    auto& cmd = ctx.commands().add("next", "Next");
    cmd.setGamepadButton(wb::GamepadButton::RightShoulder);
    int n = 0;
    cmd.onTriggered([&] { ++n; });
    ctx.update(0);
    CHECK(view.shoulderSwitching());
    view.setShoulderSwitching(false);
    CHECK_FALSE(view.shoulderSwitching());
    a.focus();
    shoulder(ctx, win, wb::GamepadButton::RightShoulder);
    CHECK(view.current() == std::optional<std::size_t>{0});
    CHECK(n == 1);
    view.bar().focus();
    shoulder(ctx, win, wb::GamepadButton::RightShoulder);
    CHECK(view.current() == std::optional<std::size_t>{0});
    CHECK(n == 2);
    view.setShoulderSwitching(true);
    a.focus();
    shoulder(ctx, win, wb::GamepadButton::RightShoulder);
    CHECK(view.current() == std::optional<std::size_t>{1});
    CHECK(n == 2);  // the view used it
}

TEST_CASE("a focused bare TabBar takes shoulders like arrows") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 200}});
    auto& bar = win.root().add<wb::TabBar>();
    bar.addTab({.text = "A"});
    bar.addTab({.text = "B"});
    bar.addTab({.text = "C"});
    std::vector<std::optional<std::size_t>> fired;
    bar.onCurrentChanged([&](std::optional<std::size_t> i) { fired.push_back(i); });
    ctx.update(0);
    bar.focus();
    shoulder(ctx, win, wb::GamepadButton::LeftShoulder);
    CHECK(bar.current() == std::optional<std::size_t>{2});
    shoulder(ctx, win, wb::GamepadButton::RightShoulder);
    CHECK(bar.current() == std::optional<std::size_t>{0});
    CHECK(fired == std::vector<std::optional<std::size_t>>{2, 0});
}

// ---- Disabled tabs ----

namespace {
// Four tabs, a to d, with those in `off` disabled.
void fourTabs(Fixture& f, std::vector<std::size_t> off, bool closable = false) {
    for (std::size_t i = 0; i < 4; ++i)
        f.bar.addTab({.text = std::string(1, static_cast<char>('a' + i)), .closable = closable});
    f.ctx.update(0);
    for (const std::size_t i : off) {
        wb::TabInfo info = f.bar.tab(i);
        info.enabled = false;
        f.bar.setTab(i, info);
    }
    f.ctx.update(0);
}
void setTabEnabled(wb::TabBar& bar, std::size_t i, bool on) {
    wb::TabInfo info = bar.tab(i);
    info.enabled = on;
    bar.setTab(i, info);
}
std::string order(const wb::TabBar& bar) {
    std::string out;
    for (std::size_t i = 0; i < bar.count(); ++i) out += bar.tab(i).text;
    return out;
}
using Current = std::optional<std::size_t>;
}  // namespace

TEST_CASE("a disabled tab is not selected, closed or reported by a double click") {
    Fixture f;
    fourTabs(f, {1}, true);
    const wb::Rect r = f.bar.tabRect(1);
    click(f.ctx, f.win, {r.x + 6, r.y + r.h * 0.5f});
    click(f.ctx, f.win, {r.x + 6, r.y + r.h * 0.5f});  // a double click
    f.ctx.update(1);
    click(f.ctx, f.win, centre(r), 1);  // the middle button
    const wb::Style s = f.ctx.theme().resolve("TabBar", "", {}, "tab");
    click(f.ctx, f.win, {r.x + r.w - s.padding.right - 8, r.y + r.h * 0.5f});  // the close button
    down(f.ctx, f.win, centre(r), 0, PointerType::Touch, 7);
    up(f.ctx, f.win, centre(r), 0, PointerType::Touch, 7);
    CHECK(f.bar.current() == Current{0});
    CHECK(f.changed.empty());
    CHECK(f.closes.empty());
    CHECK(f.doubles.empty());
    // App code may select it; the keys do not close it then.
    f.bar.setCurrent(1);
    CHECK(f.bar.current() == Current{1});
    f.bar.focus();
    key(f.ctx, f.win, wb::Key::Delete);
    key(f.ctx, f.win, wb::Key::W, {.ctrl = true});
    CHECK(f.closes.empty());
    setTabEnabled(f.bar, 1, true);
    key(f.ctx, f.win, wb::Key::Delete);
    CHECK(f.closes == std::vector<std::size_t>{1});
}

TEST_CASE("arrows, Home, End and the shoulders pass over disabled tabs") {
    Fixture f;
    fourTabs(f, {0, 2, 3});
    f.bar.addTab({.text = "e"});
    f.bar.addTab({.text = "f", .enabled = false});
    f.ctx.update(0);
    f.bar.setCurrent(1);
    f.bar.focus();
    const auto now = [&] { return f.bar.current(); };
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(now() == Current{4});
    key(f.ctx, f.win, wb::Key::Right);  // round the end
    CHECK(now() == Current{1});
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(now() == Current{4});
    key(f.ctx, f.win, wb::Key::Home);
    CHECK(now() == Current{1});
    key(f.ctx, f.win, wb::Key::End);
    CHECK(now() == Current{4});
    const auto pad = [&](wb::GamepadButton b) {
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{b, true});
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{b, false});
        f.ctx.update(0);
    };
    pad(wb::GamepadButton::LeftShoulder);
    CHECK(now() == Current{1});
    pad(wb::GamepadButton::RightShoulder);
    CHECK(now() == Current{4});
}

TEST_CASE("the current tab is disabled, arrows go on from it") {
    Fixture f;
    fourTabs(f, {});
    f.bar.setCurrent(1);
    setTabEnabled(f.bar, 1, false);
    CHECK(f.bar.current() == Current{1});
    CHECK(f.changed.empty());
    f.bar.focus();
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.bar.current() == Current{2});
    f.bar.setCurrent(1);
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(f.bar.current() == Current{0});
}

TEST_CASE("all entries disabled in a TabBar") {
    Fixture f;
    fourTabs(f, {0, 1, 2, 3}, true);
    f.bar.focus();
    for (const wb::Key k : {wb::Key::Left, wb::Key::Right, wb::Key::Home, wb::Key::End, wb::Key::Delete})
        key(f.ctx, f.win, k);
    for (std::size_t i = 0; i < 4; ++i) click(f.ctx, f.win, centre(f.bar.tabRect(i)));
    CHECK(f.bar.hasFocus());
    CHECK(f.bar.current() == Current{0});
    CHECK(f.changed.empty());
    CHECK(f.closes.empty());
    f.bar.removeTab(0);
    CHECK_FALSE(f.bar.current());
    key(f.ctx, f.win, wb::Key::Right);
    CHECK_FALSE(f.bar.current());
    f.ctx.render();
    setTabEnabled(f.bar, 1, true);
    CHECK_FALSE(f.bar.current());  // the user, or the app, selects it
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.bar.current() == Current{1});
}

TEST_CASE("removing the current tab picks the next enabled one, else the one before") {
    for (const auto& [off, want] : {std::pair{std::vector<std::size_t>{}, 'c'}, std::pair{std::vector<std::size_t>{2}, 'd'},
                                    std::pair{std::vector<std::size_t>{2, 3}, 'a'}}) {
        Fixture f;
        fourTabs(f, off);
        f.bar.setCurrent(1);
        f.bar.removeTab(1);
        REQUIRE(f.bar.current());
        CHECK(f.bar.tab(*f.bar.current()).text == std::string(1, want));
        CHECK(f.changed.empty());
    }
}

TEST_CASE("a disabled tab added to an empty bar is not made current, the first enabled one is") {
    Fixture f;
    f.bar.addTab({.text = "a", .enabled = false});
    CHECK_FALSE(f.bar.current());
    f.bar.addTab({.text = "b"});
    CHECK(f.bar.current() == Current{1});
    f.bar.addTab({.text = "c"});
    CHECK(f.bar.current() == Current{1});
}

TEST_CASE("a disabled tab is not dragged, and others are moved past it") {
    Fixture f;
    fourTabs(f, {1});
    f.bar.setDragOutEnabled(true);
    f.bar.onDragStarting([&](std::size_t i, wb::DragData& data, wb::DragOptions&) {
        f.drags.push_back(i);
        data.setText("test/tab", "x");
    });
    const wb::Vec2 held = centre(f.bar.tabRect(1));
    down(f.ctx, f.win, held);
    move(f.ctx, f.win, {held.x + 100, held.y});
    CHECK(f.bar.tabRect(1).contains(held));
    move(f.ctx, f.win, {held.x + 100, held.y + 60});
    up(f.ctx, f.win, {held.x + 100, held.y + 60});
    // A finger held on it, then moved.
    down(f.ctx, f.win, held, 0, PointerType::Touch, 7);
    f.ctx.update(0.6);
    move(f.ctx, f.win, {held.x + 100, held.y}, PointerType::Touch, 7);
    up(f.ctx, f.win, {held.x + 100, held.y}, 0, PointerType::Touch, 7);
    CHECK(f.drags.empty());
    CHECK(f.moved.empty());
    CHECK(order(f.bar) == "abcd");
    const wb::Vec2 a = centre(f.bar.tabRect(0));
    down(f.ctx, f.win, a);
    move(f.ctx, f.win, centre(f.bar.tabRect(2)));
    up(f.ctx, f.win, centre(f.bar.tabRect(2)));
    REQUIRE(f.moved.size() == 1);
    CHECK(order(f.bar) != "abcd");
    CHECK(f.bar.tab(0).text == "b");
    CHECK_FALSE(f.bar.tab(0).enabled);
}

TEST_CASE("a swipe that starts on a disabled tab scrolls the strip, also after a hold") {
    for (const double hold : {0.0, 0.6}) {
        Fixture f;
        f.many();
        setTabEnabled(f.bar, 2, false);
        const wb::Vec2 p = centre(f.bar.tabRect(2));
        down(f.ctx, f.win, p, 0, PointerType::Touch, 8);
        f.ctx.update(hold);
        move(f.ctx, f.win, {p.x - 40, p.y}, PointerType::Touch, 8);
        CHECK(f.bar.scrollOffset() == doctest::Approx(40));
        up(f.ctx, f.win, {p.x - 40, p.y}, 0, PointerType::Touch, 8);
        CHECK(f.moved.empty());
    }
}

TEST_CASE("a tab disabled during its own drag ends the drag without tabMoved") {
    Fixture f;
    fourTabs(f, {});
    const wb::Vec2 a = centre(f.bar.tabRect(0)), c = centre(f.bar.tabRect(2));
    const wb::Rect place = f.bar.tabRect(0);
    down(f.ctx, f.win, a);
    move(f.ctx, f.win, c);
    REQUIRE(f.bar.tabRect(0).x > place.x);
    setTabEnabled(f.bar, 0, false);
    CHECK(f.bar.tabRect(0).x == doctest::Approx(place.x));
    setTabEnabled(f.bar, 0, true);  // it does not go on
    move(f.ctx, f.win, {c.x + 5, c.y});
    up(f.ctx, f.win, {c.x + 5, c.y});
    CHECK(f.moved.empty());
    CHECK(order(f.bar) == "abcd");
    // Another tab's state does not matter to a drag.
    down(f.ctx, f.win, a);
    move(f.ctx, f.win, c);
    setTabEnabled(f.bar, 1, false);
    up(f.ctx, f.win, c);
    CHECK(f.moved.size() == 1);
}

TEST_CASE("a tab disabled while it is dragged out of its bar cancels that drag, and no other") {
    Fixture f;
    fourTabs(f, {});
    f.bar.setDragOutEnabled(true);
    std::vector<wb::DropAction> ends;
    f.bar.onDragStarting([&](std::size_t, wb::DragData& data, wb::DragOptions& o) {
        data.setText("test/tab", "x");
        o.finished = [&](const wb::DragResult& r) { ends.push_back(r.action); };
    });
    const wb::Vec2 a = centre(f.bar.tabRect(0));
    const wb::Vec2 out{a.x, a.y + 60};
    down(f.ctx, f.win, a);
    move(f.ctx, f.win, out);
    REQUIRE(f.ctx.dragActive());
    setTabEnabled(f.bar, 1, false);
    CHECK(f.ctx.dragActive());
    setTabEnabled(f.bar, 0, false);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(ends == std::vector<wb::DropAction>{wb::DropAction::Ignore});
    up(f.ctx, f.win, out);
    // A later drag of something else is not its.
    setTabEnabled(f.bar, 0, true);
    wb::DragData data;
    data.setText("test/other", "y");
    REQUIRE(f.ctx.startStickyDrag(f.col, std::move(data), {}));
    setTabEnabled(f.bar, 0, false);
    CHECK(f.ctx.dragActive());
    f.ctx.cancelDrag();
}

TEST_CASE("the overflow menu's item of a disabled tab is disabled") {
    Fixture f;
    f.many();
    setTabEnabled(f.bar, 3, false);
    const wb::Rect strip = f.bar.stripRect(), b = f.bar.bounds();
    click(f.ctx, f.win, {strip.x + strip.w + (b.w - strip.w) * 0.5f, b.y + b.h * 0.5f});
    REQUIRE(f.bar.overflowMenu());
    std::vector<wb::MenuItem*> items;
    collect(*f.bar.overflowMenu(), items);
    REQUIRE(items.size() == 30);
    CHECK(items[3]->state().has(wb::WidgetState::Disabled));
    CHECK_FALSE(items[4]->state().has(wb::WidgetState::Disabled));
    // One disabled while the menu is open is not selected through it.
    setTabEnabled(f.bar, 5, false);
    items[5]->focus();
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(f.bar.current() == Current{0});
    CHECK(f.changed.empty());
}

TEST_CASE("a disabled tab's tooltip still shows, and it is drawn with the Disabled state") {
    Fixture f;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    constexpr wb::Color kOff{1, 2, 3, 255}, kHover{4, 5, 6, 255};
    theme->rule({"TabBar", "", wb::WidgetState::Hovered, "tab"}, {.background = kHover});
    theme->rule({"TabBar", "", wb::WidgetState::Disabled, "tab"}, {.background = kOff});
    f.ctx.setTheme(theme);
    f.bar.addTab({.text = "First"});
    f.bar.addTab({.text = "Second", .tooltip = "why not", .enabled = false});
    f.ctx.update(0);
    move(f.ctx, f.win, centre(f.bar.tabRect(1)));
    f.ctx.update(1);
    f.ctx.update(0);
    CHECK(shownTip(f.win) != nullptr);
    const auto drawn = [&](wb::Color c) {
        const auto& v = f.ctx.paintWindow(f.win).vertices;
        return std::any_of(v.begin(), v.end(), [&](const auto& x) { return x.color == c.packABGR(); });
    };
    CHECK(drawn(kOff));
    CHECK_FALSE(drawn(kHover));
}

TEST_CASE("a TabView without a current page shows none when a page is enabled again") {
    Fixture f;
    auto& view = f.win.root().add<wb::TabView>();
    for (const char* name : {"a", "b"}) view.addPage<wb::Button>({.text = name}, name);
    view.setPageInfo(1, {.text = "b", .enabled = false});
    f.ctx.update(0);
    view.page(0)->remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK_FALSE(view.current());
    view.setPageInfo(0, {.text = "b"});
    f.ctx.update(0);
    CHECK_FALSE(view.current());
    view.setCurrent(0);
    CHECK(view.current() == Current{0});
}

TEST_CASE("a TabView's keys and shoulders pass over disabled pages") {
    Fixture f;
    auto& view = f.win.root().add<wb::TabView>();
    for (const char* name : {"a", "b", "c"}) view.addPage<wb::Button>({.text = name}, name);
    view.setPageInfo(1, {.text = "b", .enabled = false});
    f.ctx.update(0);
    std::vector<Current> changes;
    view.onCurrentChanged([&](Current i) { changes.push_back(i); });
    view.page(0)->focus();
    const wb::Modifiers ctrl{.ctrl = true};
    key(f.ctx, f.win, wb::Key::Tab, ctrl);
    CHECK(view.current() == Current{2});
    CHECK(view.page(2)->hasFocus());
    key(f.ctx, f.win, wb::Key::PageUp, ctrl);
    CHECK(view.current() == Current{0});
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::RightShoulder, true});
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::RightShoulder, false});
    f.ctx.update(0);
    CHECK(view.current() == Current{2});
    CHECK(changes.size() == 3);
    view.setCurrent(1);  // app code may
    CHECK(view.current() == Current{1});
    // All the others off too: the keys find nothing, and a page that leaves has no successor.
    view.setPageInfo(0, {.text = "a", .enabled = false});
    view.setPageInfo(2, {.text = "c", .enabled = false});
    CHECK(view.current() == Current{1});
    view.page(1)->focus();
    key(f.ctx, f.win, wb::Key::Tab, ctrl);
    CHECK(view.current() == Current{1});
    view.page(1)->remove();
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK_FALSE(view.current());
    CHECK(changes.back() == std::nullopt);
    CHECK_FALSE(view.page(0)->visible());
    CHECK_FALSE(view.page(1)->visible());
    view.setCurrent(1);
    f.ctx.update(0);
    CHECK(view.page(1)->visible());
}

TEST_CASE("a dragStarting handler that disables the tab stops a finger's drag too") {
    for (const bool data : {true, false}) {
        CAPTURE(data);
        Fixture f;
        fourTabs(f, {});
        f.bar.setDragOutEnabled(true);
        f.bar.onDragStarting([&](std::size_t i, wb::DragData& d, wb::DragOptions&) {
            f.drags.push_back(i);
            if (data) d.setText("test/tab", "x");
            setTabEnabled(f.bar, i, false);
        });
        const wb::Vec2 p = centre(f.bar.tabRect(0)), to = centre(f.bar.tabRect(2));
        const wb::Rect place = f.bar.tabRect(0);
        down(f.ctx, f.win, p, 0, PointerType::Touch, 7);
        f.ctx.update(0.6);
        move(f.ctx, f.win, to, PointerType::Touch, 7);
        CHECK(f.drags == std::vector<std::size_t>{0});
        CHECK_FALSE(f.ctx.dragActive());
        move(f.ctx, f.win, {to.x + 5, to.y}, PointerType::Touch, 7);
        CHECK(f.bar.tabRect(0).x == doctest::Approx(place.x));
        up(f.ctx, f.win, {to.x + 5, to.y}, 0, PointerType::Touch, 7);
        CHECK(f.moved.empty());
        CHECK(order(f.bar) == "abcd");
        CHECK(f.drags.size() == 1);
    }
}

TEST_CASE("a layout without a current tab leaves no scroll to one for later") {
    Fixture f;
    f.many();
    for (std::size_t i = 0; i < 30; ++i) setTabEnabled(f.bar, i, false);
    f.bar.removeTab(0);
    f.ctx.update(0);
    REQUIRE_FALSE(f.bar.current());
    f.bar.setCurrent(0);
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{centre(f.bar.stripRect()), {0, -5}});
    f.ctx.update(0);
    const float at = f.bar.scrollOffset();
    REQUIRE(at > wb::TabBar::kMinTabWidth);
    setTabEnabled(f.bar, 3, true);  // lays the tabs out again
    f.ctx.update(0);
    CHECK(f.bar.scrollOffset() == doctest::Approx(at));
}
