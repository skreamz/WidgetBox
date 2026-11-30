#include <doctest/doctest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "dock_detail.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::DockDragData;
using wb::DockFrame;
using wb::DockNode;
using wb::DockPanel;
using wb::DockSide;
using wb::DockSpace;
using wb::DockStack;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::Vec2;
using Cursor = wb::PlatformBackend::Cursor;
using Strings = std::vector<std::string>;

DockStack& stackOf(const DockPanel& p) {
    auto* s = dynamic_cast<DockStack*>(p.parent());
    REQUIRE(s != nullptr);
    return *s;
}

DockFrame* frameOf(const wb::Widget& w) {
    for (const wb::Widget* x = &w; x; x = x->parent())
        if (auto* f = dynamic_cast<const DockFrame*>(x)) return const_cast<DockFrame*>(f);
    return nullptr;
}

Rect content(const DockStack& s) {
    const Rect b = s.bounds();
    const Rect bar = s.bar().bounds();
    const float top = bar.y + bar.h;
    return {b.x, top, b.w, b.y + b.h - top};
}

Vec2 centre(Rect r) { return {r.x + r.w * 0.5f, r.y + r.h * 0.5f}; }

// A point in a stack's empty tab-strip area (right of its tabs).
Vec2 stripPoint(const DockStack& s) {
    const Rect r = s.bar().stripRect();
    return {r.x + r.w - 10, r.y + r.h * 0.5f};
}

// The same, clear of the touch resize zone at the frame's right edge.
Vec2 touchStripPoint(const DockStack& s) {
    const Rect r = s.bar().stripRect();
    return {r.x + r.w - 40, r.y + r.h * 0.5f};
}

wb::detail::DockDropOverlay* dropOverlay(wb::Window& w) {
    for (const auto& c : w.overlay().children())
        if (auto* o = dynamic_cast<wb::detail::DockDropOverlay*>(c.get())) return o;
    return nullptr;
}

std::size_t overlayIndex(wb::Window& w, const wb::Widget& x) {
    const auto& kids = w.overlay().children();
    for (std::size_t i = 0; i < kids.size(); ++i)
        if (kids[i].get() == &x) return i;
    return wb::Widget::npos;
}

std::size_t countType(wb::Window& w, std::string_view type) {
    std::size_t n = 0;
    for (const auto& c : w.overlay().children()) n += c->typeName() == type;
    return n;
}

void collectItems(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
    if (auto* it = dynamic_cast<wb::MenuItem*>(const_cast<wb::Widget*>(&w))) out.push_back(it);
    for (const auto& c : w.children()) collectItems(*c, out);
}

// A 1000 x 700 window: a Column of a 40-unit Label header and the DockSpace, which holds scene |
// inspector (Right 0.25) and console below scene (Bottom 0.3).
// A panel with a minimum size.
class MinPanel : public DockPanel {
public:
    MinPanel(std::string id, std::string title, wb::Size min) : DockPanel(std::move(id), std::move(title)) {
        layout().minSize = min;
    }
};

struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::Label& header;
    DockSpace& space;
    DockPanel& scene;
    DockPanel& inspector;
    DockPanel& console;
    int changes = 0;
    std::vector<DockDragData> started;

    Fixture()
        : win(ctx.createWindow({.size = {1000, 700}})), col(win.root().add<wb::Column>()),
          header(col.add<wb::Label>("Header")), space(col.add<DockSpace>()), scene(space.addPanel("scene", "Scene")),
          inspector(space.addPanel("inspector", "Inspector", {"scene", DockSide::Right, 0.25f})),
          console(space.addPanel("console", "Console", {"scene", DockSide::Bottom, 0.3f})) {
        header.layout().preferred = wb::Size{1000, 40};
        space.layout().stretch = 1;
        ctx.setPlatform(&plat);
        ctx.update(0);
        space.onLayoutChanged([this] { ++changes; });
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    void ptr(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse, std::uint64_t id = 0, int button = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, button, id});
        ctx.update(0);
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
    void startDrag(DockPanel& p) {
        ctx.update(1);  // a press after an earlier one is not a double click
        DockStack& s = stackOf(p);
        const std::size_t i = s.indexOfPage(p);
        REQUIRE(i != wb::Widget::npos);
        s.bar().onDragStarting([this](std::size_t, wb::DragData& d, wb::DragOptions&) {
            if (const auto* v = d.value<DockDragData>(wb::kDockPanelFormat)) started.push_back(*v);
        });
        const Vec2 c = centre(s.bar().tabRect(i));
        ptr(PointerAction::Down, c);
        ptr(PointerAction::Move, {c.x, c.y + 40});
        REQUIRE(ctx.dragActive());
    }
    void dropAt(Vec2 p) {
        ptr(PointerAction::Move, p);
        ptr(PointerAction::Up, p);
    }
    // Floats p at r and lays out.
    DockFrame& floatAt(DockPanel& p, Rect r) {
        REQUIRE(space.floatPanel(p, r));
        ctx.update(0);
        DockFrame* f = frameOf(p);
        REQUIRE(f != nullptr);
        return *f;
    }
    std::string text() const { return wb::serializeDockLayout(space.dockLayout()); }
};

}  // namespace

TEST_CASE("releasing a dock drag over no target floats the panel in a frame at the release point") {
    Fixture f;
    f.startDrag(f.console);
    f.dropAt({500, 10});
    CHECK_FALSE(f.ctx.dragActive());
    REQUIRE(f.space.frames().size() == 1);
    DockFrame& fr = *f.space.frames()[0];
    CHECK(f.win.overlay().children().front().get() == &fr);
    CHECK(fr.frameRect() == Rect{480, 0, 320, 240});  // y -2 clamped to 0
    CHECK(fr.bounds() == fr.frameRect());
    CHECK(f.console.isFloating());
    CHECK(frameOf(f.console) == &fr);
    CHECK(&fr.area() == frameOf(stackOf(f.console))->area().stacks().front()->parent());
    CHECK(fr.area().isFloating());
    CHECK(fr.area().space() == &f.space);
    REQUIRE(f.space.dockLayout().floats.size() == 1);
    CHECK(f.space.dockLayout().floats[0].rect == Rect{480, 0, 320, 240});
    CHECK(f.changes == 1);
    f.ctx.update(0);
    CHECK(f.changes == 1);
    CHECK(dropOverlay(f.win) == nullptr);
}

TEST_CASE("a non-floatable panel released over no target stays where it was") {
    Fixture f;
    f.console.setFloatable(false);
    const std::string before = f.text();
    f.startDrag(f.console);
    f.dropAt({500, 10});
    f.ctx.update(0);
    CHECK(f.text() == before);
    CHECK(f.space.frames().empty());
    CHECK_FALSE(f.console.isFloating());
    CHECK(f.changes == 0);
    SUBCASE("and setFloatingAllowed false keeps every panel docked") {
        f.console.setFloatable(true);
        f.space.setFloatingAllowed(false);
        f.startDrag(f.console);
        f.dropAt({500, 10});
        CHECK(f.text() == before);
        CHECK(f.space.frames().empty());
    }
}

TEST_CASE("a cancelled dock drag or a release over a refusing area floats nothing") {
    Fixture f;
    const std::string before = f.text();
    f.startDrag(f.console);
    f.ptr(PointerAction::Move, {500, 10});
    f.key(wb::Key::Escape);
    f.ptr(PointerAction::Up, {500, 10});
    CHECK(f.text() == before);
    // Released over its own (refusing) single-panel stack.
    f.startDrag(f.console);
    f.dropAt(centre(content(stackOf(f.console))));
    CHECK(f.text() == before);
    CHECK(f.space.frames().empty());
}

TEST_CASE("dragging a frame's tab strip moves the frame and keeps it reachable") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    CHECK(fr.frameRect() == Rect{300, 200, 320, 240});
    f.changes = 0;
    const Vec2 p = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, p);
    f.ptr(PointerAction::Move, {p.x + 50, p.y + 30});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(fr.frameRect() == Rect{350, 230, 320, 240});
    f.ptr(PointerAction::Up, {p.x + 50, p.y + 30});
    CHECK(fr.frameRect() == Rect{350, 230, 320, 240});
    CHECK(fr.bounds() == fr.frameRect());
    CHECK(f.space.dockLayout().floats[0].rect == Rect{350, 230, 320, 240});
    CHECK(f.changes == 1);
    // Far off the top-left: 32 units of its strip stay inside the window.
    const Vec2 q = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, q);
    f.ptr(PointerAction::Move, {-900, -900});
    f.ptr(PointerAction::Up, {-900, -900});
    CHECK(fr.frameRect().y == doctest::Approx(0));
    CHECK(fr.frameRect().x + fr.frameRect().w == doctest::Approx(DockFrame::kKeepVisible));
    CHECK(fr.frameRect().w == doctest::Approx(320));
    // And far off the bottom-right.
    const Vec2 r = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, r);
    f.ptr(PointerAction::Move, {5000, 5000});
    f.ptr(PointerAction::Up, {5000, 5000});
    CHECK(fr.frameRect().x == doctest::Approx(1000 - DockFrame::kKeepVisible));
    CHECK(fr.frameRect().y == doctest::Approx(700 - DockFrame::kKeepVisible));
    CHECK(f.console.isFloating());
}

TEST_CASE("frame edges and corners resize it within its minimum") {
    Fixture f;
    DockPanel& big = f.space.addPanel<MinPanel>("big", "Big", {"scene", DockSide::Center}, wb::Size{200, 150});
    f.ctx.update(0);
    DockFrame& fr = f.floatAt(big, {300, 200, 320, 240});
    auto hoverAt = [&](Vec2 p) {
        f.ptr(PointerAction::Move, p);
        return f.plat.cursor;
    };
    CHECK(hoverAt({300 + 320 - 2, 200 + 240 - 2}) == Cursor::ResizeNWSE);
    CHECK(hoverAt({300 + 2, 200 + 2}) == Cursor::ResizeNWSE);
    CHECK(hoverAt({300 + 320 - 2, 200 + 2}) == Cursor::ResizeNESW);
    CHECK(hoverAt({300 + 2, 200 + 240 - 2}) == Cursor::ResizeNESW);
    CHECK(hoverAt({300 + 2, 320}) == Cursor::ResizeH);
    CHECK(hoverAt({300 + 320 - 2, 320}) == Cursor::ResizeH);
    CHECK(hoverAt({450, 200 + 240 - 2}) == Cursor::ResizeV);
    CHECK(hoverAt({450, 200 + 2}) == Cursor::ResizeV);
    CHECK(hoverAt(centre(content(stackOf(big)))) == Cursor::Arrow);
    // The bottom-right corner grows both sides.
    f.ptr(PointerAction::Down, {618, 438});
    CHECK(f.plat.cursor == Cursor::ResizeNWSE);
    f.ptr(PointerAction::Move, {658, 468});
    CHECK(fr.frameRect() == Rect{300, 200, 360, 270});
    f.ptr(PointerAction::Up, {658, 468});
    CHECK(f.space.dockLayout().floats[0].rect == Rect{300, 200, 360, 270});
    // The left edge, dragged far right, stops at the content minimum (the right edge stays).
    const wb::Size m = static_cast<const wb::Widget&>(stackOf(big)).layout().minSize;
    REQUIRE(m.w == doctest::Approx(200));
    f.ptr(PointerAction::Down, {302, 300});
    f.ptr(PointerAction::Move, {800, 300});
    f.ptr(PointerAction::Up, {800, 300});
    const float border = fr.style().borderWidth;
    CHECK(fr.frameRect().w == doctest::Approx(m.w + 2 * border));
    CHECK(fr.frameRect().x + fr.frameRect().w == doctest::Approx(660));
    // The top edge, dragged far down, stops at the minimum height (the bottom stays).
    f.ptr(PointerAction::Down, {fr.frameRect().x + 100, 202});
    f.ptr(PointerAction::Move, {fr.frameRect().x + 100, 690});
    f.ptr(PointerAction::Up, {fr.frameRect().x + 100, 690});
    CHECK(fr.frameRect().h == doctest::Approx(m.h + 2 * border));
    CHECK(fr.frameRect().y + fr.frameRect().h == doctest::Approx(470));
}

TEST_CASE("a touch drag on a frame edge resizes it") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    // 10 inside the right edge: outside the mouse zone, inside the touch zone.
    const Vec2 p{300 + 320 - 10, 320};
    f.ptr(PointerAction::Down, p, PointerType::Touch, 7);
    f.ptr(PointerAction::Move, {p.x + 50, p.y}, PointerType::Touch, 7);
    f.ptr(PointerAction::Up, {p.x + 50, p.y}, PointerType::Touch, 7);
    CHECK(fr.frameRect() == Rect{300, 200, 370, 240});
    CHECK(f.space.dockLayout().floats[0].rect == Rect{300, 200, 370, 240});
    // The same point with a mouse is the content: no resize.
    f.ptr(PointerAction::Down, {300 + 370 - 10, 320});
    f.ptr(PointerAction::Move, {300 + 370 + 40, 320});
    f.ptr(PointerAction::Up, {300 + 370 + 40, 320});
    CHECK(fr.frameRect() == Rect{300, 200, 370, 240});
}

TEST_CASE("a touch on a frame edge held still then dragged under a menu keeps resizing") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Close", [] {});
    fr.setContextMenu(&menu);
    f.ctx.update(0);
    const Vec2 p{300 + 320 - 10, 320};  // inside the touch resize zone
    f.ptr(PointerAction::Down, p, PointerType::Touch, 7);
    f.ctx.update(0.6);  // past the long-press deadline
    CHECK_FALSE(menu.isOpen());
    f.ptr(PointerAction::Move, {p.x + 50, p.y}, PointerType::Touch, 7);
    f.ptr(PointerAction::Up, {p.x + 50, p.y}, PointerType::Touch, 7);
    CHECK_FALSE(menu.isOpen());
    CHECK(fr.frameRect() == Rect{300, 200, 370, 240});
}

TEST_CASE("a press on a frame raises it above the other frames but below popups") {
    Fixture f;
    DockFrame& a = f.floatAt(f.console, {100, 100, 300, 200});
    DockFrame& b = f.floatAt(f.inspector, {450, 150, 300, 200});
    REQUIRE(f.space.frames() == std::vector<DockFrame*>{&a, &b});
    CHECK(overlayIndex(f.win, a) < overlayIndex(f.win, b));
    auto& pop = f.win.overlay().add<wb::Popup>();
    pop.setDismissible(false);
    pop.open(f.header);
    f.ctx.update(0);
    f.ptr(PointerAction::Down, {150, 250});
    f.ptr(PointerAction::Up, {150, 250});
    CHECK(f.space.frames() == std::vector<DockFrame*>{&b, &a});
    CHECK(overlayIndex(f.win, b) < overlayIndex(f.win, a));
    CHECK(f.win.overlay().children().back().get() == &pop);
    REQUIRE(f.space.dockLayout().floats.size() == 2);
    CHECK(f.space.dockLayout().floats[1].root.panels == Strings{"console"});
    // A Button inside the lower frame consumes the Down and still raises it.
    int clicks = 0;
    auto& btn = f.inspector.add<wb::Button>("Go");
    btn.onClick([&] { ++clicks; });
    f.ctx.update(0);
    const Vec2 c = centre(btn.bounds());
    REQUIRE(b.frameRect().contains(c));
    f.ptr(PointerAction::Down, c);
    CHECK(f.space.frames() == std::vector<DockFrame*>{&a, &b});
    f.ptr(PointerAction::Up, c);
    CHECK(clicks == 1);
    CHECK(overlayIndex(f.win, a) < overlayIndex(f.win, b));
    CHECK(f.win.overlay().children().back().get() == &pop);
    // activate() raises its frame too.
    f.console.activate();
    CHECK(f.space.frames() == std::vector<DockFrame*>{&b, &a});
    CHECK(overlayIndex(f.win, b) < overlayIndex(f.win, a));
}

TEST_CASE("Escape during a frame move or resize restores its rect") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    const std::string before = f.text();
    f.changes = 0;
    SUBCASE("move") {
        const Vec2 p = stripPoint(stackOf(f.console));
        f.ptr(PointerAction::Down, p);
        f.ptr(PointerAction::Move, {p.x - 100, p.y + 100});
        CHECK(fr.frameRect() == Rect{200, 300, 320, 240});
        f.key(wb::Key::Escape);
        CHECK(fr.frameRect() == Rect{300, 200, 320, 240});
        f.ptr(PointerAction::Move, {p.x - 150, p.y + 120});
        f.ptr(PointerAction::Up, {p.x - 150, p.y + 120});
    }
    SUBCASE("resize") {
        f.ptr(PointerAction::Down, {618, 438});
        f.ptr(PointerAction::Move, {700, 500});
        CHECK(fr.frameRect().w == doctest::Approx(402));
        f.key(wb::Key::Escape);
        f.ptr(PointerAction::Move, {720, 520});
        f.ptr(PointerAction::Up, {720, 520});
    }
    CHECK(fr.frameRect() == Rect{300, 200, 320, 240});
    CHECK(f.text() == before);
    CHECK(f.changes == 0);
    CHECK(dropOverlay(f.win) == nullptr);
}

TEST_CASE("a frame's stack strip moves the frame and the main area's strip drags the stack") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 300, 320, 240});
    const Vec2 p = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, p);
    f.ptr(PointerAction::Move, {p.x + 20, p.y + 10});
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(PointerAction::Up, {p.x + 20, p.y + 10});
    CHECK(fr.frameRect() == Rect{320, 310, 320, 240});
    // The main area's strip starts a whole-stack dock drag (and the frame stays put).
    DockStack& s = stackOf(f.scene);
    const Vec2 q = stripPoint(s);
    f.ptr(PointerAction::Down, q);
    f.ptr(PointerAction::Move, {q.x, q.y + 40});
    REQUIRE(f.ctx.dragActive());
    CHECK(fr.frameRect() == Rect{320, 310, 320, 240});
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("a tab dragged from a frame docks into the main area and the empty frame goes") {
    Fixture f;
    f.floatAt(f.console, {500, 300, 320, 240});
    f.startDrag(f.console);
    DockStack& scene = stackOf(f.scene);
    const Vec2 c = centre(content(scene));
    f.dropAt({c.x + 30, c.y + 30});
    f.ctx.update(0);
    CHECK(&stackOf(f.console) == &scene);
    CHECK_FALSE(f.console.isFloating());
    CHECK(f.space.frames().empty());
    CHECK(countType(f.win, "DockFrame") == 0);
    CHECK(f.space.dockLayout().floats.empty());
}

TEST_CASE("dropping a frame's strip on a marker docks the whole frame and a plain move docks nothing") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {650, 450, 300, 200});
    const Vec2 p = stripPoint(stackOf(f.console));
    DockStack& scene = stackOf(f.scene);
    const Vec2 c = centre(content(scene));
    const float step = DockSpace::kMarkerSize + DockSpace::kMarkerGap;
    // A plain move over the scene's content (no marker) docks nothing.
    f.ptr(PointerAction::Down, p);
    f.ptr(PointerAction::Move, {c.x + 60, c.y + 60});
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    CHECK(o->markers().size() == 9);
    CHECK_FALSE(o->hot());
    CHECK(o->preview() == Rect{});
    CHECK(overlayIndex(f.win, *o) > overlayIndex(f.win, fr));
    f.ptr(PointerAction::Up, {c.x + 60, c.y + 60});
    f.ctx.update(0);
    CHECK(f.console.isFloating());
    CHECK(dropOverlay(f.win) == nullptr);
    // Onto the Left marker of the scene stack: the frame's tree docks left of scene.
    const Vec2 p2 = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, p2);
    f.ptr(PointerAction::Move, {c.x - step, c.y});
    o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    REQUIRE(o->hot());
    CHECK(o->preview().w > 0);
    f.ptr(PointerAction::Up, {c.x - step, c.y});
    f.ctx.update(0);
    CHECK_FALSE(f.console.isFloating());
    CHECK(f.space.frames().empty());
    CHECK(countType(f.win, "DockFrame") == 0);
    CHECK(dropOverlay(f.win) == nullptr);
    const DockNode& m = f.space.dockLayout().main;
    REQUIRE(m.children.size() == 3);
    CHECK(m.children[0].panels == Strings{"console"});
    CHECK(m.children[1].panels == Strings{"scene"});
}

TEST_CASE("the window shrinking keeps frames reachable") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {600, 400, 320, 240});
    f.changes = 0;
    f.win.resize({500, 300});
    f.ctx.update(0);
    CHECK(fr.frameRect() == Rect{500 - DockFrame::kKeepVisible, 300 - DockFrame::kKeepVisible, 320, 240});
    CHECK(fr.bounds() == fr.frameRect());
    CHECK(f.space.dockLayout().floats[0].rect == fr.frameRect());
    CHECK(f.changes == 1);
}

TEST_CASE("floating and docking back keep focus") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    auto& tf = game.add<wb::TextField>();
    f.ctx.update(0);
    DockStack& s = stackOf(f.scene);
    REQUIRE(s.indexOfPage(game) == 1);
    const wb::DockNodeId node = s.node();
    game.activate();
    f.ctx.update(0);
    REQUIRE(tf.hasFocus());
    CHECK_FALSE(f.space.dockBack(game));  // docked already
    REQUIRE(f.space.floatPanel(game, {400, 200, 300, 200}));
    f.ctx.update(0);
    CHECK(game.isFloating());
    CHECK(frameOf(game) != nullptr);
    CHECK(tf.hasFocus());
    CHECK(f.space.activePanel() == &game);
    REQUIRE(f.space.dockBack(game));
    f.ctx.update(0);
    CHECK_FALSE(game.isFloating());
    CHECK(f.space.frames().empty());
    REQUIRE(&stackOf(game) == &s);
    CHECK(s.node() == node);
    CHECK(s.indexOfPage(game) == 1);
    CHECK(tf.hasFocus());
    CHECK(f.space.activePanel() == &game);
}

TEST_CASE("dock back goes beside a remembered neighbour when its stack is gone") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"console", DockSide::Center});
    f.ctx.update(0);
    REQUIRE(f.space.floatPanel(game, {400, 200, 300, 200}));
    f.ctx.update(0);
    // console's stack goes (console moves into scene's stack).
    REQUIRE(f.space.dockPanel(f.console, f.scene, DockSide::Center));
    f.ctx.update(0);
    REQUIRE(f.space.dockBack(game));
    f.ctx.update(0);
    CHECK(&stackOf(game) == &stackOf(f.console));
}

TEST_CASE("the tab menu offers Maximize, Float, Dock Back, Dock To and Close") {
    Fixture f;
    DockStack& s = stackOf(f.scene);
    wb::Menu* menu = s.bar().contextMenu();
    REQUIRE(menu != nullptr);
    auto items = [&] {
        std::vector<wb::MenuItem*> out;
        collectItems(*menu, out);
        return out;
    };
    auto texts = [&] {
        Strings out;
        for (wb::MenuItem* it : items()) out.push_back(it->text());
        return out;
    };
    auto openOn = [&](DockPanel& p) {
        DockStack& st = stackOf(p);
        const Vec2 c = centre(st.bar().tabRect(st.indexOfPage(p)));
        f.ptr(PointerAction::Down, c, PointerType::Mouse, 0, 2);
        f.ptr(PointerAction::Up, c, PointerType::Mouse, 0, 2);
        REQUIRE(menu->isOpen());
    };
    f.scene.setClosable(false);
    openOn(f.scene);
    REQUIRE(texts() == Strings{"Maximize", "Float", "Dock Back", "Dock To...", "Close"});
    CHECK(items()[0]->enabled());
    CHECK(items()[1]->enabled());
    CHECK_FALSE(items()[2]->enabled());  // docked
    CHECK(items()[3]->enabled());        // Dock To: on every platform
    CHECK_FALSE(items()[4]->enabled());  // not closable
    // Maximize from the menu, then the label reads Restore.
    const Vec2 mc = centre(items()[0]->bounds());
    f.ptr(PointerAction::Down, mc);
    f.ptr(PointerAction::Up, mc);
    CHECK(f.space.maximized() == &f.scene);
    openOn(f.scene);
    CHECK(texts().front() == "Restore");
    f.key(wb::Key::Escape);
    f.space.setMaximized(nullptr);
    f.ctx.update(0);
    // Float on console: it floats at its stack's rect.
    const Rect was = stackOf(f.console).bounds();
    openOn(f.console);
    CHECK(items()[4]->enabled());
    const Vec2 fc = centre(items()[1]->bounds());
    f.ptr(PointerAction::Down, fc);
    f.ptr(PointerAction::Up, fc);
    f.ctx.update(0);
    REQUIRE(f.console.isFloating());
    REQUIRE(frameOf(f.console) != nullptr);
    CHECK(frameOf(f.console)->frameRect().x == doctest::Approx(was.x));
    CHECK(frameOf(f.console)->frameRect().y == doctest::Approx(was.y));
    // In the frame: Float and Maximize disabled, Dock Back enabled and docks it back.
    openOn(f.console);
    CHECK_FALSE(items()[0]->enabled());
    CHECK_FALSE(items()[1]->enabled());
    REQUIRE(items()[2]->enabled());
    const Vec2 dc = centre(items()[2]->bounds());
    f.ptr(PointerAction::Down, dc);
    f.ptr(PointerAction::Up, dc);
    f.ctx.update(0);
    CHECK_FALSE(f.console.isFloating());
    // setTabMenuBuilder replaces the items.
    DockPanel* built = nullptr;
    f.space.setTabMenuBuilder([&](wb::Menu& m, DockPanel& p) {
        built = &p;
        m.addAction("Custom", [] {});
    });
    openOn(f.inspector);
    CHECK(built == &f.inspector);
    CHECK(texts() == Strings{"Custom"});
    f.key(wb::Key::Escape);
}

TEST_CASE("closing the last panel of a frame removes the frame") {
    Fixture f;
    f.floatAt(f.console, {300, 200, 320, 240});
    REQUIRE(f.console.close());
    f.ctx.update(0);
    CHECK(f.space.frames().empty());
    CHECK(countType(f.win, "DockFrame") == 0);
    CHECK(f.space.dockLayout().floats.empty());
    // Shown again, it goes back docked (its float is gone).
    REQUIRE(f.space.showPanel(f.console));
    f.ctx.update(0);
    CHECK(f.console.isOpen());
}

TEST_CASE("closing the last panel of a frame while moving it is safe") {
    Fixture f;
    f.floatAt(f.console, {300, 200, 320, 240});
    const Vec2 p = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, p);
    f.ptr(PointerAction::Move, {p.x + 40, p.y + 40});
    f.ptr(PointerAction::Move, {500, 200});  // over the main area: markers show
    REQUIRE(dropOverlay(f.win) != nullptr);
    REQUIRE(f.console.close());
    f.ptr(PointerAction::Move, {p.x + 60, p.y + 50});
    f.ptr(PointerAction::Up, {p.x + 60, p.y + 50});
    f.ctx.update(0);
    CHECK(f.space.frames().empty());
    CHECK(countType(f.win, "DockFrame") == 0);
    CHECK(dropOverlay(f.win) == nullptr);
    CHECK(f.plat.cursor == Cursor::Arrow);
}

TEST_CASE("removing a frame's panel from its closed handler is safe") {
    Fixture f;
    f.floatAt(f.console, {300, 200, 320, 240});
    f.console.onClosed([&] { f.console.remove(); });
    REQUIRE(f.console.close());
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.space.panel("console") == nullptr);
    CHECK(f.space.frames().empty());
    CHECK(countType(f.win, "DockFrame") == 0);
}

TEST_CASE("with OS windows unavailable a detachable panel still floats in-window") {
    Fixture f;
    f.plat.multi = false;
    f.console.setDetachable(true);
    f.startDrag(f.console);
    f.dropAt({500, 10});
    REQUIRE(f.space.frames().size() == 1);
    CHECK(f.console.isFloating());
    CHECK(frameOf(f.console) == f.space.frames()[0]);
    CHECK_FALSE(f.space.dockLayout().floats[0].osWindow);
}

TEST_CASE("a dock drag moving between a frame's area and the main area keeps one drop overlay") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.inspector, {600, 300, 300, 250});
    f.startDrag(f.console);
    DockStack& insp = stackOf(f.inspector);
    const Vec2 ic = centre(content(insp));
    f.ptr(PointerAction::Move, {ic.x + 30, ic.y + 30});
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    CHECK(o->area() == &fr.area());
    CHECK(overlayIndex(f.win, *o) > overlayIndex(f.win, fr));
    const Vec2 sc = centre(content(stackOf(f.scene)));
    f.ptr(PointerAction::Move, {sc.x + 30, sc.y + 30});
    CHECK(dropOverlay(f.win) == o);
    CHECK(o->area() == &f.space);
    f.ptr(PointerAction::Move, {ic.x + 30, ic.y + 30});
    CHECK(dropOverlay(f.win) == o);
    CHECK(o->area() == &fr.area());
    CHECK(countType(f.win, "DockDropOverlay") == 1);
    // Dropping into the frame tabs it there.
    f.dropAt({ic.x + 30, ic.y + 30});
    f.ctx.update(0);
    CHECK(frameOf(f.console) == &fr);
    CHECK(&stackOf(f.console) == &insp);
    CHECK(dropOverlay(f.win) == nullptr);
}

TEST_CASE("removing the DockSpace removes its frames and drop overlay") {
    Fixture f;
    f.floatAt(f.console, {600, 300, 300, 250});
    f.startDrag(f.inspector);
    const Vec2 c = centre(content(stackOf(f.console)));
    f.ptr(PointerAction::Move, {c.x + 30, c.y + 30});
    REQUIRE(dropOverlay(f.win) != nullptr);
    f.space.remove();
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(countType(f.win, "DockFrame") == 0);
    CHECK(dropOverlay(f.win) == nullptr);
    CHECK(countType(f.win, "Menu") == 0);
    f.ptr(PointerAction::Up, {c.x + 30, c.y + 30});
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("setFrameRect clamps and updates the layout") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    f.changes = 0;
    fr.setFrameRect({-2000, 50, 200, 100});
    f.ctx.update(0);
    CHECK(fr.frameRect() == Rect{DockFrame::kKeepVisible - 200, 50, 200, 100});
    CHECK(f.space.dockLayout().floats[0].rect == fr.frameRect());
    CHECK(f.changes == 1);
}


TEST_CASE("the Menu key on a focused tab bar opens the tab menu for the current tab") {
    Fixture f;
    DockStack& s = stackOf(f.scene);
    f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    f.ctx.update(0);
    REQUIRE(s.pageCount() == 2);
    DockPanel* seen = nullptr;
    f.space.setTabMenuBuilder([&](wb::Menu& m, DockPanel& p) {
        seen = &p;
        m.addAction("X", [] {});
    });
    s.bar().focus();
    f.key(wb::Key::Menu);
    REQUIRE(s.bar().contextMenu() != nullptr);
    CHECK(s.bar().contextMenu()->isOpen());
    CHECK(seen == s.currentPanel());
    f.key(wb::Key::Escape);
}

TEST_CASE("moving the DockSpace to another window takes its frames and tab menu along") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    wb::Window& other = f.ctx.createWindow({.size = {800, 600}});
    f.ctx.update(0);
    REQUIRE(f.space.moveTo(other.root()));
    f.ctx.update(0);
    CHECK(fr.window() == &other);
    CHECK(fr.parent() == &other.overlay());
    CHECK(countType(f.win, "DockFrame") == 0);
    CHECK(f.console.isFloating());
    REQUIRE(stackOf(f.scene).bar().contextMenu() != nullptr);
    CHECK(stackOf(f.scene).bar().contextMenu()->window() == &other);
    CHECK(countType(f.win, "Menu") == 0);
}

TEST_CASE("removing a frame widget removes its panels from the layout") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"console", DockSide::Right});
    f.ctx.update(0);
    REQUIRE(f.space.floatPanel(f.console, {300, 200, 320, 240}));
    f.ctx.update(0);
    // A split inside the frame: game docked beside console there.
    REQUIRE(f.space.dockPanel(game, f.console, DockSide::Right));
    f.ctx.update(0);
    DockFrame* fr = frameOf(f.console);
    REQUIRE(fr != nullptr);
    REQUIRE(frameOf(game) == fr);
    fr->remove();
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.space.frames().empty());
    CHECK(f.space.panel("console") == nullptr);
    CHECK(f.space.panel("game") == nullptr);
    CHECK(f.space.dockLayout().floats.empty());
    // The space keeps working.
    DockPanel& again = f.space.addPanel("again", "Again", {"scene", DockSide::Right});
    f.ctx.update(0);
    REQUIRE(f.space.floatPanel(again, {100, 100, 300, 200}));
    f.ctx.update(0);
    CHECK(f.space.frames().size() == 1);
}

namespace {

std::vector<wb::detail::DockDropOverlay*> dropOverlays(wb::Window& w) {
    std::vector<wb::detail::DockDropOverlay*> out;
    for (const auto& c : w.overlay().children())
        if (auto* o = dynamic_cast<wb::detail::DockDropOverlay*>(c.get())) out.push_back(o);
    return out;
}

}  // namespace

TEST_CASE("an edge dragged past the window stops at the window's edge and the opposite edge stays") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    auto drag = [&](Vec2 from, Vec2 to) {
        f.ptr(PointerAction::Down, from);
        f.ptr(PointerAction::Move, to);
        f.ptr(PointerAction::Up, to);
    };
    auto reset = [&] {
        fr.setFrameRect({300, 200, 320, 240});
        f.ctx.update(0);
        REQUIRE(fr.frameRect() == Rect{300, 200, 320, 240});
    };
    drag({450, 202}, {450, -200});
    CHECK(fr.frameRect() == Rect{300, 0, 320, 440});
    reset();
    drag({302, 320}, {-500, 320});
    CHECK(fr.frameRect() == Rect{0, 200, 620, 240});
    reset();
    drag({618, 320}, {5000, 320});
    CHECK(fr.frameRect() == Rect{300, 200, 700, 240});
    reset();
    drag({450, 438}, {450, 5000});
    CHECK(fr.frameRect() == Rect{300, 200, 320, 500});
    reset();
    drag({302, 202}, {-400, -400});  // the top-left corner
    CHECK(fr.frameRect() == Rect{0, 0, 620, 440});
    CHECK(f.space.dockLayout().floats[0].rect == Rect{0, 0, 620, 440});
}

TEST_CASE("Escape after the window shrank during a frame move clamps the restored rect") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {600, 400, 320, 240});
    const Vec2 p = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, p);
    f.ptr(PointerAction::Move, {p.x - 100, p.y - 100});
    f.win.resize({500, 300});
    f.ctx.update(0);
    f.key(wb::Key::Escape);
    f.ctx.update(0);
    const Rect want{500 - DockFrame::kKeepVisible, 300 - DockFrame::kKeepVisible, 320, 240};
    CHECK(fr.frameRect() == want);
    CHECK(fr.bounds() == want);
    CHECK(f.space.dockLayout().floats[0].rect == want);
    f.ptr(PointerAction::Up, {p.x - 100, p.y - 100});
    CHECK(fr.frameRect() == want);
}

TEST_CASE("a frame's edge cursor resets when the pointer leaves") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    f.ptr(PointerAction::Move, {618, 438});
    REQUIRE(f.plat.cursor == Cursor::ResizeNWSE);
    REQUIRE(fr.cursor() == Cursor::ResizeNWSE);
    f.ptr(PointerAction::Leave, {618, 438});
    CHECK(fr.cursor() == Cursor::Arrow);
    CHECK(f.plat.cursor == Cursor::Arrow);
}

TEST_CASE("two frames moved at once each keep their own markers") {
    Fixture f;
    DockFrame& a = f.floatAt(f.console, {100, 100, 300, 200});
    DockFrame& b = f.floatAt(f.inspector, {500, 400, 300, 200});
    const Vec2 pa = touchStripPoint(stackOf(f.console));
    const Vec2 pb = touchStripPoint(stackOf(f.inspector));
    f.ptr(PointerAction::Down, pa, PointerType::Touch, 1);
    f.ptr(PointerAction::Down, pb, PointerType::Touch, 2);
    CHECK(dropOverlays(f.win).size() == 2);
    f.ptr(PointerAction::Move, {250, 300}, PointerType::Touch, 1);  // over the scene stack
    f.ptr(PointerAction::Move, {700, 10}, PointerType::Touch, 2);   // over the header: no area
    auto overlays = dropOverlays(f.win);
    REQUIRE(overlays.size() == 2);
    wb::detail::DockDropOverlay* oa = nullptr;
    for (auto* o : overlays)
        if (o->area() == &f.space) oa = o;
    REQUIRE(oa != nullptr);
    CHECK(oa->markers().size() == 9);
    // b's move ends first: a's overlay stays and keeps its markers.
    f.ptr(PointerAction::Up, {700, 10}, PointerType::Touch, 2);
    f.ctx.update(0);
    REQUIRE(dropOverlays(f.win).size() == 1);
    CHECK(dropOverlays(f.win)[0] == oa);
    f.ptr(PointerAction::Move, {260, 310}, PointerType::Touch, 1);
    CHECK(oa->area() == &f.space);
    CHECK(oa->markers().size() == 9);
    // Every overlay sits after the frames.
    CHECK(overlayIndex(f.win, *oa) > overlayIndex(f.win, a));
    CHECK(overlayIndex(f.win, *oa) > overlayIndex(f.win, b));
    f.ptr(PointerAction::Up, {260, 310}, PointerType::Touch, 1);
    f.ctx.update(0);
    CHECK(dropOverlays(f.win).empty());
    CHECK(f.console.isFloating());
    CHECK(f.inspector.isFloating());
}

TEST_CASE("a dock drag during a frame move keeps both overlays apart") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"scene", DockSide::Right});
    f.ctx.update(0);
    f.floatAt(f.console, {100, 100, 300, 200});
    const Vec2 pa = touchStripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, pa, PointerType::Touch, 1);
    f.ptr(PointerAction::Move, {250, 400}, PointerType::Touch, 1);
    REQUIRE(dropOverlays(f.win).size() == 1);
    wb::detail::DockDropOverlay* frameOverlay = dropOverlays(f.win)[0];
    REQUIRE(frameOverlay->forMove());
    CHECK_FALSE(frameOverlay->markers().empty());
    // A mouse dock drag of game onto the scene's centre zone.
    f.startDrag(game);
    const Vec2 c = centre(content(stackOf(f.scene)));
    f.ptr(PointerAction::Move, {c.x + 30, c.y + 30});
    CHECK(dropOverlays(f.win).size() == 2);
    CHECK(wb::detail::DockDropOverlay::of(f.win) != frameOverlay);
    f.dropAt({c.x + 30, c.y + 30});
    f.ctx.update(0);
    CHECK(&stackOf(game) == &stackOf(f.scene));
    // The drag's overlay went; the frame move's stays with its markers.
    REQUIRE(dropOverlays(f.win).size() == 1);
    CHECK(dropOverlays(f.win)[0] == frameOverlay);
    f.ptr(PointerAction::Move, {260, 410}, PointerType::Touch, 1);
    CHECK_FALSE(frameOverlay->markers().empty());
    f.ptr(PointerAction::Up, {260, 410}, PointerType::Touch, 1);
    f.ctx.update(0);
    CHECK(dropOverlays(f.win).empty());
    CHECK(f.console.isFloating());
}

TEST_CASE("a moving frame shows markers only for the dock area actually under the pointer") {
    Fixture f;
    f.floatAt(f.console, {600, 100, 300, 200});
    DockFrame& b = f.floatAt(f.inspector, {100, 300, 300, 200});
    auto& cover = f.win.overlay().add<wb::Button>("Cover");
    cover.layout().offsets = {600, 400, 700, 500};
    f.ctx.update(0);
    REQUIRE(cover.bounds() == Rect{600, 400, 100, 100});
    const Vec2 p = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, p);
    // Over b (which covers part of the scene stack): b's area, not the main one.
    f.ptr(PointerAction::Move, {200, 420});
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    CHECK(o->area() == &b.area());
    // Over the scene stack itself.
    f.ptr(PointerAction::Move, {500, 200});
    CHECK(o->area() == &f.space);
    // Over the widget covering the main area: nothing.
    f.ptr(PointerAction::Move, {650, 450});
    CHECK(o->area() == nullptr);
    CHECK(o->markers().empty());
    f.ptr(PointerAction::Up, {650, 450});
    f.ctx.update(0);
    CHECK(f.console.isFloating());
    CHECK(dropOverlay(f.win) == nullptr);
}

TEST_CASE("a whole stack released over no target floats at the stack's size") {
    Fixture f;
    f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    f.ctx.update(0);
    DockStack& s = stackOf(f.scene);
    const Rect was = s.bounds();
    const Vec2 q = stripPoint(s);
    f.ctx.update(1);
    f.ptr(PointerAction::Down, q);
    f.ptr(PointerAction::Move, {q.x, q.y + 40});
    REQUIRE(f.ctx.dragActive());
    f.dropAt({500, 10});
    REQUIRE(f.space.frames().size() == 1);
    const Rect r = f.space.frames()[0]->frameRect();
    CHECK(r.w == doctest::Approx(was.w));
    CHECK(r.h == doctest::Approx(was.h));
    CHECK(r.x == doctest::Approx(480));
    CHECK(f.scene.isFloating());
    CHECK(f.space.panel("game")->isFloating());
}

TEST_CASE("Float in the tab menu uses the panel's remembered floating size") {
    Fixture f;
    REQUIRE(f.space.floatPanel(f.console, {300, 200, 350, 260}));
    f.ctx.update(0);
    REQUIRE(f.space.dockBack(f.console));
    f.ctx.update(0);
    DockStack& st = stackOf(f.console);
    const Rect was = st.bounds();
    const Vec2 c = centre(st.bar().tabRect(st.indexOfPage(f.console)));
    f.ptr(PointerAction::Down, c, PointerType::Mouse, 0, 2);
    f.ptr(PointerAction::Up, c, PointerType::Mouse, 0, 2);
    wb::Menu* menu = st.bar().contextMenu();
    REQUIRE(menu != nullptr);
    REQUIRE(menu->isOpen());
    std::vector<wb::MenuItem*> items;
    collectItems(*menu, items);
    REQUIRE(items.size() == 5);
    const Vec2 fc = centre(items[1]->bounds());
    f.ptr(PointerAction::Down, fc);
    f.ptr(PointerAction::Up, fc);
    f.ctx.update(0);
    REQUIRE(frameOf(f.console) != nullptr);
    CHECK(frameOf(f.console)->frameRect() == Rect{was.x, was.y, 350, 260});
}

TEST_CASE("a shrinking or inset window clamps frames on every side") {
    Fixture f;
    DockFrame& tl = f.floatAt(f.console, {-268, 0, 300, 200});
    DockFrame& br = f.floatAt(f.inspector, {960, 660, 320, 240});
    REQUIRE(tl.frameRect() == Rect{-268, 0, 300, 200});
    REQUIRE(br.frameRect() == Rect{960, 660, 320, 240});
    f.win.resize({800, 500});
    f.win.setSafeInsets({50, 40, 0, 0});
    f.ctx.update(0);
    CHECK(tl.frameRect() == Rect{50 - 300 + DockFrame::kKeepVisible, 40, 300, 200});
    CHECK(br.frameRect() == Rect{800 - DockFrame::kKeepVisible, 500 - DockFrame::kKeepVisible, 320, 240});
    CHECK(tl.bounds() == tl.frameRect());
    CHECK(br.bounds() == br.frameRect());
}

TEST_CASE("a frame dropped on a marker while a panel is maximised shows where it lands") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {650, 450, 300, 200});
    f.space.setMaximized(&f.scene);
    f.ctx.update(0);
    REQUIRE(f.space.maximized() == &f.scene);
    f.changes = 0;
    DockStack& scene = stackOf(f.scene);
    const Vec2 c = centre(content(scene));
    const float step = DockSpace::kMarkerSize + DockSpace::kMarkerGap;
    std::optional<Vec2> at;
    SUBCASE("a side marker of the maximised stack") { at = Vec2{c.x - step, c.y}; }
    SUBCASE("the area edge's marker") { at = Vec2{DockSpace::kMarkerGap + 4, c.y}; }
    REQUIRE(at);
    const Vec2 p = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, p);
    f.ptr(PointerAction::Move, *at);
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    REQUIRE(o->hot());
    CHECK(overlayIndex(f.win, *o) > overlayIndex(f.win, fr));
    f.ptr(PointerAction::Up, *at);
    f.ctx.update(0);
    CHECK_FALSE(f.console.isFloating());
    CHECK(f.space.maximized() == nullptr);
    CHECK(f.space.dockLayout().maximized.empty());
    CHECK(f.console.visibleBounds().w > 0);
    CHECK(f.inspector.visibleBounds().w > 0);
    CHECK(f.changes == 1);
}

TEST_CASE("a dialog opening during a frame move or resize ends the gesture") {
    Fixture f;
    DockFrame& fr = f.floatAt(f.console, {300, 200, 320, 240});
    f.changes = 0;
    Vec2 p{};
    bool isMove = false;
    SUBCASE("a move") {
        p = stripPoint(stackOf(f.console));
        isMove = true;
    }
    SUBCASE("a resize") { p = {300 + 320 - 2, 200 + 120}; }
    f.ptr(PointerAction::Down, p);
    f.ptr(PointerAction::Move, {p.x + 40, p.y + 40});
    const Rect moved = fr.frameRect();
    REQUIRE(moved != Rect{300, 200, 320, 240});
    if (isMove) REQUIRE(dropOverlay(f.win) != nullptr);
    wb::Dialog& d = f.win.overlay().add<wb::Dialog>("Prompt");
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    // No lingering move overlay, the frame keeps where it was dragged, and the layout says so.
    CHECK(dropOverlay(f.win) == nullptr);
    CHECK(fr.frameRect() == moved);
    CHECK(f.space.dockLayout().floats[0].rect == fr.frameRect());
    const auto saved = wb::parseDockLayout(f.space.saveLayout());
    REQUIRE(saved);
    REQUIRE(saved->floats.size() == 1);
    CHECK(saved->floats[0].rect == fr.frameRect());
    CHECK(f.changes == 1);
    CHECK(fr.cursor() == Cursor::Arrow);
    d.accept();
    f.ctx.update(0);
    // A move without a press afterwards does not move the frame.
    const Vec2 inside = centre(content(stackOf(f.console)));
    f.ptr(PointerAction::Move, inside);
    f.ptr(PointerAction::Move, {inside.x + 30, inside.y + 30});
    CHECK(fr.frameRect() == moved);
    f.ptr(PointerAction::Up, {inside.x + 30, inside.y + 30});
    CHECK(fr.frameRect() == moved);
    // A new press on the strip moves it again.
    f.ctx.update(1);
    const Vec2 q = stripPoint(stackOf(f.console));
    f.ptr(PointerAction::Down, q);
    f.ptr(PointerAction::Move, {q.x - 20, q.y});
    f.ptr(PointerAction::Up, {q.x - 20, q.y});
    CHECK(fr.frameRect().x == doctest::Approx(moved.x - 20));
    CHECK(f.space.dockLayout().floats[0].rect == fr.frameRect());
}
