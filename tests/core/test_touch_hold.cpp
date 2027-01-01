// The window's built-in touch hold (Layer 4b D2): a touch held still opens the context menu, or
// gives the finger to a widget whose acceptsTouchHold is true.
#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::GestureState;
using wb::HapticFeedback;
using wb::PointerType;

void touch(wb::Context& ctx, wb::Window& win, A a, wb::Vec2 p, std::uint64_t id = 1,
           PointerType t = PointerType::Touch, int button = 0) {
    ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, button, id});
    ctx.update(0);
}
void hold(wb::Context& ctx, double seconds) { ctx.update(seconds); }

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// A 400 x 300 window with a Canvas filling it, so widgets are placed by window rects. The bare
// Context's settings: longPressSeconds 0.5, touchSlop 8.
struct Rig {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    Rig() : win(ctx.createWindow({.size = {400, 300}})), canvas(win.root().add<wb::Canvas>()) {}
    wb::Panel& panel(wb::Rect r) {
        auto& p = canvas.add<wb::Panel>();
        place(p, r);
        return p;
    }
    void down(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Down, p, id); }
    void move(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Move, p, id); }
    void up(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Up, p, id); }
};

// A context menu in the window's overlay, recording where it was asked to open.
struct MenuRig {
    wb::Menu& menu;
    wb::MenuItem& first;
    int triggered = 0;
    std::vector<wb::Vec2> openedAt;
    explicit MenuRig(wb::Window& win)
        : menu(win.overlay().add<wb::Menu>()), first(menu.addAction("Cut", [this] { ++triggered; })) {
        menu.addAction("Copy", [] {});
        menu.aboutToOpen.connect([this](wb::Widget&, wb::Vec2 p) { openedAt.push_back(p); });
    }
};

struct RecordingHaptics : wb::HapticsBackend {
    std::vector<HapticFeedback> performed;
    void perform(HapticFeedback f) override { performed.push_back(f); }
};

bool dragSource(wb::DragData& d, wb::DragOptions&) {
    d.setText(std::string(wb::kTextFormat), "x");
    return true;
}

// Wants the hold everywhere: records touchHeld's event position and every pointer action its
// handleEvent sees (it consumes none, so an enclosing ScrollArea would pan from them).
struct Holdable : wb::Widget {
    std::vector<wb::Vec2> held;
    std::vector<A> got;
    bool removeSelf = false;
    bool* aliveInHandler = nullptr;  // outside: the widget is gone after the dispatch
    bool* destroyedFlag = nullptr;
    Holdable() { setHitTestVisible(true); }
    bool handleEvent(const wb::Event& e) override {
        if (const auto* p = std::get_if<wb::PointerEvent>(&e)) got.push_back(p->action);
        return false;
    }

protected:
    bool acceptsTouchHold(wb::Vec2) const override { return true; }
    void touchHeld(const wb::PointerEvent& e) override {
        held.push_back(e.pos);
        if (removeSelf) {
            remove(wb::Transition::Immediate);
            if (aliveInHandler && destroyedFlag) *aliveInHandler = !*destroyedFlag;
        }
    }
};

}  // namespace

TEST_CASE("a touch held on a widget with a context menu opens it at the deadline") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.49);
    CHECK_FALSE(m.menu.isOpen());
    hold(f.ctx, 0.02);
    CHECK(m.menu.isOpen());
    REQUIRE(m.openedAt.size() == 1);
    CHECK(m.openedAt[0] == wb::Vec2{50, 50});
}

TEST_CASE("a touch held on a button inside a panel with a menu opens the menu and the button does not click") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    auto& b = p.add<wb::Button>("OK");
    int clicks = 0;
    b.clicked.connect([&] { ++clicks; });
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    const wb::Vec2 c = b.bounds().center();
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK(m.menu.isOpen());
    f.up(c);
    CHECK(clicks == 0);
    CHECK(m.menu.isOpen());
}

TEST_CASE("lifting after a long-press menu opens activates no item") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.6);
    REQUIRE(m.menu.isOpen());
    f.ctx.update(0);  // the menu's layout
    const wb::Vec2 item = m.first.bounds().center();
    REQUIRE(m.first.bounds().w > 0);
    f.move({52, 52});
    f.up(item);
    CHECK(m.triggered == 0);
    CHECK(m.menu.isOpen());
    // A new tap on the item uses the menu.
    f.down(item, 2);
    f.up(item, 2);
    CHECK(m.triggered == 1);
}

TEST_CASE("a move past the slop before the deadline disarms the hold") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.1);
    f.move({59, 50});  // 9 units, past the 8-unit slop
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    hold(f.ctx, 1);
    CHECK_FALSE(m.menu.isOpen());
    f.up({59, 50});
    // Within the slop it still opens.
    f.down({50, 50});
    f.move({57, 50});
    hold(f.ctx, 0.6);
    CHECK(m.menu.isOpen());
    REQUIRE(m.openedAt.size() == 1);
    CHECK(m.openedAt[0] == wb::Vec2{57, 50});
}

TEST_CASE("a scroll pan in a ScrollArea disarms the hold") {
    Rig f;
    auto& area = f.canvas.add<wb::ScrollArea>();
    place(area, {0, 0, 400, 300});
    auto& content = area.add<wb::Column>();
    content.layout().preferred = wb::Size{400, 2000};
    auto& row = content.add<wb::Panel>();
    row.layout().preferred = wb::Size{400, 200};
    MenuRig m(f.win);
    row.setContextMenu(&m.menu);
    f.ctx.update(0);
    const wb::Vec2 c{50, 150};
    REQUIRE(row.bounds().contains(c));
    f.down(c);
    for (int i = 1; i <= 4; ++i) {
        hold(f.ctx, 0.05);
        f.move({c.x, c.y - 7.5f * static_cast<float>(i)});
    }
    hold(f.ctx, 1);
    CHECK_FALSE(m.menu.isOpen());
    CHECK(area.scrollOffset().y > 0);
    f.up({c.x, c.y - 30});
}

TEST_CASE("a second finger before the deadline disarms the hold") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.2);
    f.down({200, 200}, 2);
    hold(f.ctx, 1);
    CHECK_FALSE(m.menu.isOpen());
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    f.up({50, 50});
    f.up({200, 200}, 2);
}

TEST_CASE("a long press recogniser on the path wins over the menu") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    auto& lp = p.addGesture<wb::LongPressRecognizer>();
    std::vector<GestureState> states;
    lp.longPressed.connect([&](const wb::LongPressGesture& g) { states.push_back(g.state); });
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.6);
    CHECK(states == std::vector{GestureState::Began});
    CHECK_FALSE(m.menu.isOpen());
    hold(f.ctx, 1);
    f.up({50, 50});
    CHECK_FALSE(m.menu.isOpen());
}

TEST_CASE("a tap recogniser on the path fails when the menu opens") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    auto& tap = p.addGesture<wb::TapRecognizer>();
    int taps = 0;
    tap.tapped.connect([&](const wb::TapGesture&) { ++taps; });
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.6);
    CHECK(m.menu.isOpen());
    f.up({50, 50});
    CHECK(taps == 0);
}

TEST_CASE("a drag source with a menu drags on hold then move and opens the menu on hold then lift") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    p.setDragSource(dragSource);
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    SUBCASE("hold then move drags") {
        f.down({50, 50});
        hold(f.ctx, 0.6);
        CHECK_FALSE(m.menu.isOpen());
        f.move({70, 50});
        CHECK(f.ctx.dragActive());
        CHECK_FALSE(m.menu.isOpen());
        f.ctx.cancelDrag();
        f.up({70, 50});
        CHECK_FALSE(m.menu.isOpen());
    }
    SUBCASE("hold then lift opens the menu") {
        f.down({50, 50});
        hold(f.ctx, 0.6);
        CHECK_FALSE(m.menu.isOpen());
        f.move({53, 50});  // within the slop
        f.up({53, 50});
        CHECK(m.menu.isOpen());
        CHECK_FALSE(f.ctx.dragActive());
        REQUIRE(m.openedAt.size() == 1);
        CHECK(m.openedAt[0] == wb::Vec2{53, 50});
        hold(f.ctx, 1);
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(m.triggered == 0);
    }
}

TEST_CASE("a list row held opens the list menu with the row selected") {
    Rig f;
    auto& list = f.canvas.add<wb::ListView>();
    place(list, {0, 0, 400, 300});
    std::vector<std::string> rows{"Row 0", "Row 1", "Row 2", "Row 3", "Row 4"};
    list.setModel(std::make_shared<wb::StringListModel>(std::move(rows))).setRowHeight(20);
    MenuRig m(f.win);
    list.setContextMenu(&m.menu);
    std::vector<bool> selectedAtOpen;
    m.menu.aboutToOpen.connect([&](wb::Widget&, wb::Vec2) { selectedAtOpen.push_back(list.isSelected(2)); });
    f.ctx.update(0);
    const wb::Rect r = list.itemRect(2);
    const wb::Vec2 c{r.x + 50, r.y + r.h * 0.5f};
    CHECK_FALSE(list.isSelected(2));
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK(list.isSelected(2));
    CHECK(m.menu.isOpen());
    CHECK(selectedAtOpen == std::vector<bool>{true});
    f.up(c);
    CHECK(m.menu.isOpen());
}

TEST_CASE("a menu removed before the deadline opens nothing and the button still clicks at the up") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    auto& b = p.add<wb::Button>("OK");
    int clicks = 0;
    b.clicked.connect([&] { ++clicks; });
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Cut", [] {});
    p.setContextMenu(&menu);
    f.ctx.update(0);
    const wb::Vec2 c = b.bounds().center();
    f.down(c);
    hold(f.ctx, 0.2);
    menu.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    hold(f.ctx, 0.6);
    f.up(c);
    CHECK(clicks == 1);
}

TEST_CASE("the target removed before the deadline disarms the hold") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.2);
    p.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    hold(f.ctx, 1);
    CHECK_FALSE(m.menu.isOpen());
    f.up({50, 50});
    CHECK_FALSE(m.menu.isOpen());
}

TEST_CASE("a modal pushed during the hold disarms it") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    auto& modal = f.panel({250, 0, 100, 100});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.2);
    f.win.pushModal(modal);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    hold(f.ctx, 1);
    CHECK_FALSE(m.menu.isOpen());
    f.up({50, 50});
}

TEST_CASE("suspend disarms the hold") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.2);
    f.ctx.suspend();
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    hold(f.ctx, 1);
    f.ctx.resume();
    hold(f.ctx, 1);
    CHECK_FALSE(m.menu.isOpen());
}

TEST_CASE("a mouse or pen held still never opens the menu") {
    Rig f;
    auto& p = f.panel({0, 0, 200, 200});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    for (const PointerType t : {PointerType::Mouse, PointerType::Pen}) {
        CAPTURE(static_cast<int>(t));
        touch(f.ctx, f.win, A::Down, {50, 50}, 0, t);
        CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
        hold(f.ctx, 1);
        CHECK_FALSE(m.menu.isOpen());
        touch(f.ctx, f.win, A::Up, {50, 50}, 0, t);
        CHECK_FALSE(m.menu.isOpen());
    }
}

TEST_CASE("nothing is armed where nothing wants a hold") {
    Rig f;
    f.panel({0, 0, 200, 200});
    f.ctx.update(0);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    f.down({50, 50});
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    hold(f.ctx, 1);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    f.up({50, 50});
}

TEST_CASE("the hold performs a medium haptic") {
    Rig f;
    RecordingHaptics h;
    f.ctx.setHaptics(&h);
    auto& p = f.panel({0, 0, 200, 200});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.6);
    REQUIRE(m.menu.isOpen());
    f.up({50, 50});
    hold(f.ctx, 1);
    CHECK(h.performed == std::vector{HapticFeedback::Medium});
}

TEST_CASE("a handler hold gives the finger to the handler") {
    Rig f;
    auto& area = f.canvas.add<wb::ScrollArea>();
    place(area, {0, 0, 400, 300});
    auto& content = area.add<wb::Column>();
    content.layout().preferred = wb::Size{400, 2000};
    auto& w = content.add<Holdable>();
    w.layout().preferred = wb::Size{400, 200};
    f.ctx.update(0);
    const wb::Vec2 c{60, 70};
    REQUIRE(w.bounds().contains(c));
    const std::optional<wb::Vec2> local = w.mapFromWindow(c);
    REQUIRE(local);
    f.down(c);
    hold(f.ctx, 0.49);
    CHECK(w.held.empty());
    hold(f.ctx, 0.02);
    REQUIRE(w.held.size() == 1);
    CHECK(w.held[0] == *local);
    w.got.clear();
    f.move({c.x, c.y - 30});
    f.move({c.x, c.y - 60});
    CHECK(w.got == std::vector{A::Move, A::Move});
    CHECK(area.scrollOffset().y == 0);
    f.up({c.x, c.y - 60});
    CHECK(w.got == std::vector{A::Move, A::Move, A::Up});
    CHECK(w.held.size() == 1);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

TEST_CASE("a handler removed from its own touchHeld is removed after the dispatch") {
    Rig f;
    auto& w = f.canvas.add<Holdable>();
    place(w, {0, 0, 200, 200});
    bool destroyed = false;
    bool alive = false;
    w.destroyed.connect([&] { destroyed = true; });
    w.destroyedFlag = &destroyed;
    w.aliveInHandler = &alive;
    w.removeSelf = true;
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.6);
    CHECK(alive);
    CHECK(destroyed);
    f.up({50, 50});
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

TEST_CASE("a movable tab with a menu reorders on hold then move and opens the menu on hold then lift") {
    Rig f;
    auto& bar = f.canvas.add<wb::TabBar>();
    place(bar, {0, 0, 400, 40});
    bar.addTab({.text = "One"});
    bar.addTab({.text = "Two"});
    bar.addTab({.text = "Three"});
    MenuRig m(f.win);
    bar.setContextMenu(&m.menu);
    f.ctx.update(0);
    const wb::Rect r0 = bar.tabRect(0);
    const wb::Vec2 c{r0.x + r0.w * 0.5f, r0.y + r0.h * 0.5f};
    SUBCASE("hold then move reorders") {
        const wb::Rect r2 = bar.tabRect(2);
        f.down(c);
        hold(f.ctx, 0.6);
        CHECK_FALSE(m.menu.isOpen());
        f.move({c.x + 20, c.y});
        f.move({r2.x + r2.w * 0.5f, c.y});
        f.up({r2.x + r2.w * 0.5f, c.y});
        CHECK_FALSE(m.menu.isOpen());
        CHECK(bar.tab(0).text != "One");  // the held tab moved
    }
    SUBCASE("hold then lift opens the menu") {
        f.down(c);
        hold(f.ctx, 0.6);
        f.up(c);
        CHECK(m.menu.isOpen());
        CHECK(bar.tab(0).text == "One");
    }
}

namespace {
// Since Task 5 a hold on a TextEdit's text selects (D3: the edit bar, More opens the menu). A
// TextEdit that declines the hold keeps the menu path, which this test pins (touchContextPress).
struct NoHoldTextEdit : wb::TextEdit {
    bool acceptsTouchHold(wb::Vec2) const override { return false; }
};
}  // namespace

TEST_CASE("a touch held on a TextEdit puts the caret there and opens its own menu") {
    Rig f;
    auto& edit = f.canvas.add<NoHoldTextEdit>();
    place(edit, {0, 0, 400, 300});
    edit.setText("hello world\nsecond line");
    int selectionChanges = 0;
    edit.selectionChanged.connect([&] { ++selectionChanges; });
    std::vector<wb::TextPosition> caretAtOpen;
    edit.contextMenuOpening.connect([&](wb::Menu&, wb::TextPosition p) { caretAtOpen.push_back(p); });
    f.ctx.update(0);
    REQUIRE(edit.contextMenu());
    const wb::Vec2 at = edit.rectAt({1, 3})->center();
    const wb::TextPosition expected = edit.positionAt(at);
    REQUIRE(expected.line == 1);
    f.down(at);
    hold(f.ctx, 0.6);
    CHECK(edit.contextMenu()->isOpen());
    CHECK(edit.caret() == expected);
    CHECK(selectionChanges == 1);
    CHECK(caretAtOpen == std::vector{expected});
    f.up(at);
    CHECK(edit.caret() == expected);
}

TEST_CASE("a menu bar title held keeps its dropdown and opens no context menu") {
    Rig f;
    RecordingHaptics h;
    f.ctx.setHaptics(&h);
    auto& p = f.panel({0, 0, 400, 300});
    auto& bar = p.add<wb::MenuBar>();
    wb::Menu& file = bar.addMenu("File");
    file.addAction("Open", [] {});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    REQUIRE_FALSE(bar.children().empty());
    const wb::Vec2 c = bar.children()[0]->bounds().center();
    f.down(c);
    REQUIRE(file.isOpen());
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    hold(f.ctx, 0.6);
    CHECK(file.isOpen());
    CHECK_FALSE(m.menu.isOpen());
    CHECK(h.performed.empty());
    f.up(c);
    CHECK_FALSE(m.menu.isOpen());
}

TEST_CASE("a handler hold inside a drag-enabled list row drops the row drag") {
    Rig f;
    auto& list = f.canvas.add<wb::ListView>();
    place(list, {0, 0, 400, 300});
    std::vector<Holdable*> made;
    list.setDelegate({.create = [&](wb::ViewItem& item) -> wb::Widget& {
        auto& w = item.add<Holdable>();
        w.layout().stretch = 1;
        made.push_back(&w);
        return w;
    }, .bind = {}});
    std::vector<std::string> rows{"Row 0", "Row 1", "Row 2", "Row 3", "Row 4"};
    list.setModel(std::make_shared<wb::StringListModel>(std::move(rows))).setRowHeight(40).setDragEnabled(true);
    f.ctx.update(0);
    const wb::Rect r = list.itemRect(1);
    const wb::Vec2 c{r.x + 50, r.y + r.h * 0.5f};
    Holdable* w = nullptr;
    for (Holdable* x : made)
        if (x->bounds().contains(c)) w = x;
    REQUIRE(w);
    f.down(c);
    hold(f.ctx, 0.6);
    REQUIRE(w->held.size() == 1);
    w->got.clear();
    f.move({c.x, c.y + 30});
    CHECK_FALSE(f.ctx.dragActive());
    f.move({c.x, c.y + 60});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(w->got == std::vector{A::Move, A::Move});
    f.up({c.x, c.y + 60});
    CHECK_FALSE(f.ctx.dragActive());
}

// ---- continuous drag controls under an ancestor menu (ruling F-I1) -----------------------------

TEST_CASE("a slider in a PropertyGrid held still then dragged keeps dragging") {
    Rig f;
    RecordingHaptics h;
    f.ctx.setHaptics(&h);
    auto& grid = f.canvas.add<wb::PropertyGrid>();
    place(grid, {0, 0, 400, 300});
    double value = 0;
    grid.setEditor("float", {.create = [](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& {
                                 auto& s = parent.add<wb::Slider>(0.f, 10.f);
                                 s.onChange([&ctx](float v) { ctx.apply(wb::PropertyValue(static_cast<double>(v))); });
                                 return s;
                             },
                             .refresh = {}});
    wb::PropertyDesc d;
    d.id = "speed";
    d.type = wb::PropertyType::Float;
    d.get = [&](std::size_t) { return wb::PropertyValue(value); };
    d.set = [&](std::size_t, const wb::PropertyValue& v) { value = std::get<double>(v); };
    wb::PropertySet set;
    set.objects = 1;
    set.properties.push_back(std::move(d));
    grid.setProperties(std::move(set));
    f.ctx.update(0);
    wb::PropertyRow* row = grid.rowFor({"speed"});
    REQUIRE(row);
    auto* slider = dynamic_cast<wb::Slider*>(row->editor());
    REQUIRE(slider);
    REQUIRE(grid.contextMenu());  // the grid always has one
    const wb::Rect b = slider->bounds();
    const wb::Vec2 start{b.x + b.w * 0.25f, b.y + b.h * 0.5f};
    f.down(start);
    const float first = slider->value();
    // No hold is armed for the slider's Down: nothing waits.
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    hold(f.ctx, 0.6);
    CHECK_FALSE(grid.contextMenu()->isOpen());
    f.move({b.x + b.w * 0.75f, start.y});
    CHECK_FALSE(grid.contextMenu()->isOpen());
    CHECK(slider->value() > first);
    CHECK(value == doctest::Approx(slider->value()));
    f.up({b.x + b.w * 0.75f, start.y});
    CHECK_FALSE(grid.contextMenu()->isOpen());
    CHECK(h.performed.empty());
}

TEST_CASE("an unfocused NumberField in a panel with a menu held still then dragged keeps scrubbing") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& nf = p.add<wb::NumberField>(50);
    nf.setRange(0, 100);
    nf.layout().crossAlign = wb::Align::Start;
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    REQUIRE_FALSE(nf.hasFocus());
    const wb::Vec2 c{nf.bounds().x + 20, nf.bounds().center().y};
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK_FALSE(m.menu.isOpen());
    f.move({c.x + 40, c.y + 2});
    CHECK_FALSE(m.menu.isOpen());
    CHECK(nf.value() > 50);
    f.up({c.x + 40, c.y + 2});
    CHECK_FALSE(m.menu.isOpen());
    // The panel's own area still opens its menu on a hold.
    hold(f.ctx, 1);
    f.down({200, 250}, 2);
    hold(f.ctx, 0.6);
    CHECK(m.menu.isOpen());
    f.up({200, 250}, 2);
}

TEST_CASE("a splitter handle under a panel menu held still then dragged keeps dragging") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& sp = p.add<wb::Splitter>();
    sp.layout().stretch = 1;
    sp.add<wb::Panel>();
    sp.add<wb::Panel>();
    sp.setSizes({100, 200});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    const float first = sp.sizes()[0];
    const wb::Vec2 c{sp.bounds().x + first + 3, sp.bounds().center().y};  // the 6-unit handle
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK_FALSE(m.menu.isOpen());
    f.move({c.x + 50, c.y});
    CHECK_FALSE(m.menu.isOpen());
    f.up({c.x + 50, c.y});
    CHECK(sp.sizes()[0] == doctest::Approx(first + 50));
}

TEST_CASE("a PropertyGrid's name divider held still then dragged keeps dragging") {
    Rig f;
    auto& grid = f.canvas.add<wb::PropertyGrid>();
    place(grid, {0, 0, 400, 300});
    double value = 1;
    wb::PropertyDesc d;
    d.id = "speed";
    d.type = wb::PropertyType::Float;
    d.get = [&](std::size_t) { return wb::PropertyValue(value); };
    d.set = [&](std::size_t, const wb::PropertyValue& v) { value = std::get<double>(v); };
    wb::PropertySet set;
    set.objects = 1;
    set.properties.push_back(std::move(d));
    grid.setProperties(std::move(set));
    f.ctx.update(0);
    wb::PropertyRow* row = grid.rowFor({"speed"});
    REQUIRE(row);
    REQUIRE(grid.contextMenu());  // the grid always has one
    const float first = grid.nameFraction();
    const wb::Rect b = row->bounds();
    const wb::Vec2 start{b.x + first * b.w, b.center().y};
    f.down(start);
    hold(f.ctx, 0.6);
    CHECK_FALSE(grid.contextMenu()->isOpen());
    f.move({start.x + 0.1f * b.w, start.y});
    f.up({start.x + 0.1f * b.w, start.y});
    CHECK_FALSE(grid.contextMenu()->isOpen());
    CHECK(grid.nameFraction() == doctest::Approx(first + 0.1f));
}

namespace {
struct Rows : wb::ListModel {
    std::size_t rowCount() const override { return 20; }
    std::string text(std::size_t row, std::size_t col) const override {
        return "r" + std::to_string(row) + "c" + std::to_string(col);
    }
};
}  // namespace

TEST_CASE("a table header's column edge held still then dragged keeps resizing") {
    Rig f;
    auto& table = f.canvas.add<wb::TableView>();
    place(table, {0, 0, 400, 300});
    table.setStretchLastColumn(false);
    wb::TableColumn a;
    a.title = "Name";
    a.width = 100;
    wb::TableColumn b = a;
    b.title = "Size";
    table.setColumns({a, b});
    table.setModel(std::make_shared<Rows>());
    MenuRig m(f.win);
    table.setContextMenu(&m.menu);
    f.ctx.update(0);
    const wb::Rect r = table.header().sectionRect(0);
    const wb::Vec2 start{r.x + r.w - 1, table.header().bounds().center().y};
    f.down(start);
    hold(f.ctx, 0.6);
    CHECK_FALSE(m.menu.isOpen());
    f.move({start.x + 40, start.y});
    f.up({start.x + 40, start.y});
    CHECK_FALSE(m.menu.isOpen());
    CHECK(table.column(0).width == doctest::Approx(140));
}

// ---- text that cannot take focus (ruling F-I2) --------------------------------------------------

namespace {
struct NoFocusEdit : wb::TextEdit {
    bool focusable() const override { return false; }
};
}  // namespace

TEST_CASE("a hold on a non-focusable read-only TextEdit arms nothing and a later pan still scrolls") {
    Rig f;
    RecordingHaptics h;
    f.ctx.setHaptics(&h);
    auto& te = f.canvas.add<NoFocusEdit>();
    place(te, {0, 0, 400, 200});
    std::string text;
    for (int i = 0; i < 60; ++i) text += "line " + std::to_string(i) + " word\n";
    te.setText(text);
    te.setReadOnly(true);
    f.ctx.update(0);
    f.down({100, 100});
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);  // nothing armed
    hold(f.ctx, 0.6);
    CHECK(h.performed.empty());
    CHECK_FALSE(te.hasFocus());
    CHECK(te.selectedText().empty());
    f.up({100, 100});
    hold(f.ctx, 1);
    // A pan scrolls the log.
    f.down({100, 150}, 2);
    f.move({100, 140}, 2);
    f.move({100, 100}, 2);
    f.move({100, 60}, 2);
    CHECK(te.scrollOffset().y > 40);
    f.up({100, 60}, 2);
}

TEST_CASE("a hold on a non-focusable TextEdit in a panel with a menu opens the panel's menu, not the edit menu") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& te = p.add<NoFocusEdit>();
    te.layout().stretch = 1;
    std::string text;
    for (int i = 0; i < 10; ++i) text += "line " + std::to_string(i) + " word\n";
    te.setText(text);
    te.setReadOnly(true);
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    REQUIRE(te.bounds().contains({100, 60}));
    const auto before = te.selections();
    f.down({100, 60});
    hold(f.ctx, 0.6);
    CHECK(m.menu.isOpen());
    wb::Menu* own = te.contextMenu();
    CHECK((own == nullptr || own == &m.menu || !own->isOpen()));
    CHECK(te.selections() == before);  // no caret put at the finger
    CHECK_FALSE(te.hasFocus());
    f.up({100, 60});
    CHECK(m.menu.isOpen());
}

TEST_CASE("an at-Up hold on a non-focusable TextEdit in a dragging panel opens the panel's menu at the Up") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    p.setDragSource(dragSource);
    auto& te = p.add<NoFocusEdit>();
    te.layout().stretch = 1;
    std::string text;
    for (int i = 0; i < 10; ++i) text += "line " + std::to_string(i) + " word\n";
    te.setText(text);
    te.setReadOnly(true);
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    REQUIRE(te.bounds().contains({100, 60}));
    const auto before = te.selections();
    f.down({100, 60});
    hold(f.ctx, 0.6);
    CHECK_FALSE(m.menu.isOpen());  // waits for the Up (a drag press is pending)
    f.up({100, 60});
    CHECK(m.menu.isOpen());
    wb::Menu* own = te.contextMenu();
    CHECK((own == nullptr || own == &m.menu || !own->isOpen()));
    CHECK(te.selections() == before);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("a non-focusable TextEdit with a host menu owns the hold: its menu opens and the caret moves") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& te = p.add<NoFocusEdit>();
    te.layout().stretch = 1;
    std::string text;
    for (int i = 0; i < 10; ++i) text += "line " + std::to_string(i) + " word\n";
    te.setText(text);
    te.setReadOnly(true);
    MenuRig panelMenu(f.win);
    p.setContextMenu(&panelMenu.menu);
    MenuRig host(f.win);
    te.setContextMenu(&host.menu);
    f.ctx.update(0);
    REQUIRE(te.bounds().contains({100, 60}));
    const auto before = te.selections();
    f.down({100, 60});
    hold(f.ctx, 0.6);
    CHECK(host.menu.isOpen());
    CHECK_FALSE(panelMenu.menu.isOpen());
    CHECK(te.selections() != before);  // the caret went to the finger, as a secondary press puts it
    f.up({100, 60});
}

namespace {
// A panel whose touchContextPress opens a modal dialog (as a row's focus handler might).
struct ModalOnPress : wb::Panel {
    wb::Dialog* dialog = nullptr;
    void touchContextPress(wb::Vec2) override {
        if (dialog) dialog->open();
    }
};
}  // namespace

TEST_CASE("a held menu does not open when a touchContextPress opens a modal") {
    Rig f;
    auto& p = f.canvas.add<ModalOnPress>();
    place(p, {0, 0, 400, 300});
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    auto& d = f.win.overlay().add<wb::Dialog>("Prompt");
    d.addButton("OK", wb::Dialog::Accepted, true);
    p.dialog = &d;
    f.ctx.update(0);
    f.down({200, 150});
    hold(f.ctx, 0.6);
    CHECK(d.isOpen());
    CHECK_FALSE(m.menu.isOpen());
    f.up({200, 150});
    CHECK_FALSE(m.menu.isOpen());
}

// ---- the at-Up menu hold's slop (a drag source below a menu) ------------------------------------

TEST_CASE("an at-Up menu hold survives a move between the touch slop and the long-press slop") {
    Rig f;
    wb::GestureSettings g = f.ctx.gestureSettings();
    g.touchSlop = 4;
    f.ctx.setGestureSettings(g);
    auto& p = f.panel({0, 0, 200, 200});
    p.setDragSource(dragSource);
    MenuRig m(f.win);
    p.setContextMenu(&m.menu);
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.6);
    CHECK_FALSE(m.menu.isOpen());
    f.move({56, 50});  // past touchSlop 4, inside kLongPressSlop 8
    CHECK_FALSE(f.ctx.dragActive());
    f.up({56, 50});
    CHECK(m.menu.isOpen());
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("what a touch hold sends by itself has the modifiers held then") {
    Rig f;
    struct Capturer : wb::Widget {
        std::vector<wb::PointerEvent> cancels;
        Capturer() { setHitTestVisible(true); }
        bool handleEvent(const wb::Event& e) override {
            const auto* p = std::get_if<wb::PointerEvent>(&e);
            if (p && p->action == A::Cancel) cancels.push_back(*p);
            return p && p->action == A::Down;
        }
    };
    struct Held : wb::Widget {
        std::vector<wb::Modifiers> mods;
        bool acceptsTouchHold(wb::Vec2) const override { return true; }
        void touchHeld(const wb::PointerEvent& e) override { mods.push_back(e.mods); }
    };
    f.ctx.setAppleModifiers(false);
    const auto ctrlDown = [&] {
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::LeftCtrl, true});
        f.ctx.update(0);
    };
    SUBCASE("given to a widget") {
        auto& h = f.canvas.add<Held>();
        place(h, {0, 0, 200, 200});
        auto& c = h.add<Capturer>();
        c.layout().offsets = {0, 0, 200, 200};
        c.layout().preferred = wb::Size{200, 200};
        f.ctx.update(0);
        f.down({50, 50});
        ctrlDown();  // after the finger came down
        hold(f.ctx, 0.6);
        REQUIRE(h.mods.size() == 1);
        CHECK(h.mods[0].ctrl);
        CHECK(h.mods[0].primary);
        for (const auto& e : c.cancels) CHECK(e.mods.ctrl);
    }
    SUBCASE("a menu") {
        auto& c = f.canvas.add<Capturer>();
        place(c, {0, 0, 200, 200});
        MenuRig m(f.win);
        c.setContextMenu(&m.menu);
        f.ctx.update(0);
        f.down({50, 50});
        ctrlDown();
        hold(f.ctx, 0.6);
        CHECK(m.menu.isOpen());
        REQUIRE(c.cancels.size() == 1);
        CHECK(c.cancels[0].mods.ctrl);
        CHECK(c.cancels[0].mods.primary);
    }
}
