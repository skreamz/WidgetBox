#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dock_detail.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/tab_bar.hpp"

namespace {

using wb::DockDragData;
using wb::DockDropSpot;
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

// A stack's content: its bounds below its tab bar.
Rect content(const DockStack& s) {
    const Rect b = s.bounds();
    const Rect bar = s.bar().bounds();
    const float top = bar.y + bar.h;
    return {b.x, top, b.w, b.y + b.h - top};
}

Vec2 centre(Rect r) { return {r.x + r.w * 0.5f, r.y + r.h * 0.5f}; }

// The window's drop overlay, or null.
wb::detail::DockDropOverlay* dropOverlay(wb::Window& w) {
    for (const auto& c : w.overlay().children())
        if (auto* o = dynamic_cast<wb::detail::DockDropOverlay*>(c.get())) return o;
    return nullptr;
}

std::size_t overlayIndex(wb::Window& w, std::string_view type) {
    const auto& kids = w.overlay().children();
    for (std::size_t i = 0; i < kids.size(); ++i)
        if (kids[i]->typeName() == type) return i;
    return wb::Widget::npos;
}

void countWidgets(const wb::Widget& w, std::size_t& n) {
    ++n;
    for (const auto& c : w.children()) countWidgets(*c, n);
}

// A 1000 x 700 window with a DockSpace filling it: scene | inspector (Right 0.25), console below
// scene (Bottom 0.3).
struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    DockSpace& space;
    DockPanel& scene;
    DockPanel& inspector;
    DockPanel& console;
    std::vector<DockDragData> started;  // what each tab drag carried

    Fixture()
        : win(ctx.createWindow({.size = {1000, 700}})), space(win.root().add<DockSpace>()),
          scene(space.addPanel("scene", "Scene")),
          inspector(space.addPanel("inspector", "Inspector", {"scene", DockSide::Right, 0.25f})),
          console(space.addPanel("console", "Console", {"scene", DockSide::Bottom, 0.3f})) {
        ctx.setPlatform(&plat);
        ctx.update(0);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    void ptr(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, id});
        ctx.update(0);
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
    // Presses p's tab and drags it off its bar (40 below the tab's centre): a dock drag.
    void startDrag(DockPanel& p) {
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
    void dragTo(Vec2 p) { ptr(PointerAction::Move, p); }
    void dropAt(Vec2 p) {
        ptr(PointerAction::Move, p);
        ptr(PointerAction::Up, p);
    }
    std::string text() const { return wb::serializeDockLayout(space.dockLayout()); }
    DockDragData data(Strings ids, bool whole = false) const { return DockDragData{&space, std::move(ids), whole}; }
};

// A point inside the stack's content that is in its centre zone and on no marker.
Vec2 centreZone(const DockStack& s) {
    const Vec2 c = centre(content(s));
    return {c.x + 30, c.y + 30};
}

}  // namespace

TEST_CASE("dragging a tab out of its bar starts a dock drag carrying the panel id") {
    Fixture f;
    f.startDrag(f.console);
    REQUIRE(f.started.size() == 1);
    CHECK(f.started[0].space == &f.space);
    CHECK(f.started[0].panels == Strings{"console"});
    CHECK_FALSE(f.started[0].wholeStack);
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("dropping on the centre of a stack tabs the panel there") {
    Fixture f;
    const wb::DockNodeId consoleStack = stackOf(f.console).node();
    f.startDrag(f.console);
    const Vec2 p = centreZone(stackOf(f.scene));
    const auto spot = f.space.dropSpotAt(p, f.data({"console"}));
    REQUIRE(spot);
    CHECK(spot->side == DockSide::Center);
    CHECK_FALSE(spot->marker);
    CHECK_FALSE(spot->areaEdge);
    f.dropAt(p);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(&stackOf(f.console) == &stackOf(f.scene));
    CHECK(stackOf(f.scene).currentPanel() == &f.console);
    CHECK(f.space.stackOf(consoleStack) == nullptr);
    CHECK(f.space.stacks().size() == 2);
    CHECK(f.space.dockLayout().main.kind == DockNode::Kind::Split);
    CHECK(f.space.dockLayout().main.children.size() == 2);
}

TEST_CASE("dropping on a stack's side zones splits it") {
    Fixture f;
    const Rect c = content(stackOf(f.scene));
    const float y = c.y + c.h * 0.5f, x = c.x + c.w * 0.5f;
    // Nearest edge share 0.1: well inside the side zone, away from the markers.
    auto check = [&](Vec2 p, DockSide side) {
        f.startDrag(f.console);
        const auto spot = f.space.dropSpotAt(p, f.data({"console"}));
        REQUIRE(spot);
        CHECK(spot->side == side);
        CHECK(spot->fraction == doctest::Approx(DockSpace::kSplitFraction));
        CHECK_FALSE(spot->marker);
        f.dropAt(p);
        CHECK_FALSE(f.ctx.dragActive());
    };
    const DockNode& m = f.space.dockLayout().main;
    SUBCASE("Left inserts a sibling before scene") {
        check({c.x + c.w * 0.1f, y + 60}, DockSide::Left);
        REQUIRE(m.children.size() == 3);
        CHECK(m.orientation == wb::Orientation::Horizontal);
        CHECK(m.children[0].panels == Strings{"console"});
        CHECK(m.children[1].panels == Strings{"scene"});
        CHECK(m.weights[0] == doctest::Approx(0.375f));
        CHECK(m.weights[1] == doctest::Approx(0.375f));
        CHECK(m.weights[2] == doctest::Approx(0.25f));
    }
    SUBCASE("Right inserts a sibling after scene") {
        check({c.x + c.w * 0.9f, y + 60}, DockSide::Right);
        REQUIRE(m.children.size() == 3);
        CHECK(m.children[0].panels == Strings{"scene"});
        CHECK(m.children[1].panels == Strings{"console"});
        CHECK(m.weights[0] == doctest::Approx(0.375f));
        CHECK(m.weights[1] == doctest::Approx(0.375f));
        CHECK(m.weights[2] == doctest::Approx(0.25f));
    }
    SUBCASE("Top wraps scene in a vertical split") {
        check({x + 80, c.y + c.h * 0.1f}, DockSide::Top);
        REQUIRE(m.children.size() == 2);
        const DockNode& v = m.children[0];
        CHECK(v.orientation == wb::Orientation::Vertical);
        REQUIRE(v.children.size() == 2);
        CHECK(v.children[0].panels == Strings{"console"});
        CHECK(v.children[1].panels == Strings{"scene"});
        CHECK(v.weights[0] == doctest::Approx(0.5f));
        CHECK(m.weights[0] == doctest::Approx(0.75f));
    }
    SUBCASE("Bottom wraps scene in a vertical split") {
        check({x + 80, c.y + c.h * 0.9f}, DockSide::Bottom);
        REQUIRE(m.children.size() == 2);
        const DockNode& v = m.children[0];
        CHECK(v.orientation == wb::Orientation::Vertical);
        REQUIRE(v.children.size() == 2);
        CHECK(v.children[0].panels == Strings{"scene"});
        CHECK(v.children[1].panels == Strings{"console"});
        CHECK(v.weights[1] == doctest::Approx(0.5f));
    }
}

TEST_CASE("dropping on the tab bar inserts at the pointer's index") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    f.ctx.update(0);
    DockStack& s = stackOf(f.scene);
    REQUIRE(s.pageCount() == 2);
    const Rect bar = s.bar().bounds();
    // Between the two tabs, at the bar's middle: inside the area's top edge zone, where the bar
    // wins.
    const Vec2 p{s.bar().tabRect(1).x, bar.y + bar.h * 0.5f};
    REQUIRE(p.y < DockSpace::kEdgeZone);
    f.startDrag(f.console);
    const auto spot = f.space.dropSpotAt(p, f.data({"console"}));
    REQUIRE(spot);
    CHECK(spot->side == DockSide::Center);
    CHECK(spot->tabIndex == 1);
    CHECK(spot->target == s.node());
    f.dragTo(p);
    CHECK(s.bar().insertIndicator() == std::optional<std::size_t>{1});
    f.dropAt(p);
    CHECK_FALSE(s.bar().insertIndicator());
    REQUIRE(s.pageCount() == 3);
    CHECK(s.panelAt(0) == &f.scene);
    CHECK(s.panelAt(1) == &f.console);
    CHECK(s.panelAt(2) == &game);
    CHECK(s.currentPanel() == &f.console);
}

TEST_CASE("the area edge docks across the whole area") {
    Fixture f;
    const Vec2 p{8, 200};
    f.startDrag(f.console);
    const auto spot = f.space.dropSpotAt(p, f.data({"console"}));
    REQUIRE(spot);
    CHECK(spot->areaEdge);
    CHECK_FALSE(spot->marker);
    CHECK(spot->side == DockSide::Left);
    CHECK(spot->target == f.space.dockLayout().main.id);
    CHECK(spot->fraction == doctest::Approx(DockSpace::kEdgeFraction));
    f.dropAt(p);
    const DockNode& m = f.space.dockLayout().main;
    REQUIRE(m.kind == DockNode::Kind::Split);
    CHECK(m.orientation == wb::Orientation::Horizontal);
    REQUIRE(!m.children.empty());
    CHECK(m.children[0].panels == Strings{"console"});
    CHECK(m.weights[0] == doctest::Approx(0.25f));
    // The edge's markers: Left at the edge midpoint, inset by the gap.
    f.startDrag(f.inspector);
    const Vec2 mk{DockSpace::kMarkerGap + 4, 350};
    const auto ms = f.space.dropSpotAt(mk, f.data({"inspector"}));
    REQUIRE(ms);
    CHECK(ms->marker);
    CHECK(ms->areaEdge);
    CHECK(ms->side == DockSide::Left);
    f.key(wb::Key::Escape);
}

TEST_CASE("a marker under the pointer wins over the zone") {
    Fixture f;
    const Vec2 c = centre(content(stackOf(f.scene)));
    const float step = DockSpace::kMarkerSize + DockSpace::kMarkerGap;
    const Vec2 left{c.x - step, c.y};
    f.startDrag(f.console);
    const auto spot = f.space.dropSpotAt(left, f.data({"console"}));
    REQUIRE(spot);
    CHECK(spot->marker);
    CHECK(spot->side == DockSide::Left);
    // The Center marker, and nothing beside the markers is a marker.
    const auto mid = f.space.dropSpotAt(c, f.data({"console"}));
    REQUIRE(mid);
    CHECK(mid->marker);
    CHECK(mid->side == DockSide::Center);
    const auto off = f.space.dropSpotAt({c.x - step, c.y + step}, f.data({"console"}));
    REQUIRE(off);
    CHECK_FALSE(off->marker);
    CHECK(off->side == DockSide::Center);
    f.dragTo(left);
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    REQUIRE(o->hot());
    CHECK(o->markers()[*o->hot()].w == doctest::Approx(DockSpace::kMarkerSize));
    f.dropAt(left);
    const DockNode& m = f.space.dockLayout().main;
    REQUIRE(m.children.size() == 3);
    CHECK(m.children[0].panels == Strings{"console"});
    CHECK(m.children[1].panels == Strings{"scene"});
}

TEST_CASE("the preview shows where the panel will land and goes when the drag ends") {
    Fixture f;
    f.startDrag(f.console);
    // Over its own single-panel stack: refused, so the overlay (made at the drag's start) is empty.
    REQUIRE(dropOverlay(f.win) != nullptr);
    CHECK(dropOverlay(f.win)->preview() == Rect{});
    CHECK(dropOverlay(f.win)->markers().empty());
    const Rect c = content(stackOf(f.scene));
    const Vec2 p{c.x + c.w * 0.1f, c.y + c.h * 0.5f + 60};  // scene's Left zone
    f.dragTo(p);
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    CHECK(o->typeName() == "DockDropOverlay");
    CHECK_FALSE(o->hitTestVisible());
    const auto spot = f.space.dropSpotAt(p, f.data({"console"}));
    REQUIRE(spot);
    CHECK(o->preview() == spot->preview);
    const Rect sb = stackOf(f.scene).bounds();
    CHECK(spot->preview == Rect{sb.x, sb.y, sb.w * 0.5f, sb.h});
    CHECK(o->markers().size() == 9);  // five around the stack's centre, four at the area edges
    CHECK_FALSE(o->hot());
    CHECK(f.plat.cursor == Cursor::Arrow);
    // Center: the stack's content.
    const Vec2 q = centreZone(stackOf(f.scene));
    f.dragTo(q);
    CHECK(o->preview() == content(stackOf(f.scene)));
    CHECK(dropOverlay(f.win) == o);
    f.dropAt(q);
    CHECK(dropOverlay(f.win) == nullptr);
    CHECK(overlayIndex(f.win, "DockDropOverlay") == wb::Widget::npos);
}

TEST_CASE("dropping a stack's only panel onto its own stack is refused") {
    Fixture f;
    const std::string before = f.text();
    f.startDrag(f.console);
    DockStack& own = stackOf(f.console);
    const Vec2 p = centre(content(own));
    CHECK_FALSE(f.space.dropSpotAt(p, f.data({"console"})));
    CHECK_FALSE(f.space.dropSpotAt({p.x + 70, p.y + 30}, f.data({"console"})));
    CHECK_FALSE(f.space.dropSpotAt(centre(own.bar().bounds()), f.data({"console"})));
    f.dragTo({p.x + 70, p.y + 30});
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    auto* o = dropOverlay(f.win);
    CHECK((o == nullptr || o->preview() == Rect{}));
    f.dropAt({p.x + 70, p.y + 30});
    CHECK(f.text() == before);
    CHECK(dropOverlay(f.win) == nullptr);
}

TEST_CASE("Center on its own multi-panel stack's content is refused but its tab bar reorders") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    f.ctx.update(0);
    DockStack& s = stackOf(f.scene);
    REQUIRE(s.pageCount() == 2);
    f.startDrag(game);
    CHECK_FALSE(f.space.dropSpotAt(centreZone(s), f.data({"game"})));
    CHECK_FALSE(f.space.dropSpotAt(centre(content(s)), f.data({"game"})));  // no Center marker
    // A side of its own stack still splits it.
    const Rect c = content(s);
    const auto side = f.space.dropSpotAt({c.x + c.w * 0.1f, c.y + c.h * 0.5f + 60}, f.data({"game"}));
    REQUIRE(side);
    CHECK(side->side == DockSide::Left);
    f.dragTo(centreZone(s));
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    // Its tab bar: before the first tab.
    const Rect bar = s.bar().bounds();
    const Vec2 p{s.bar().tabRect(0).x + s.bar().tabRect(0).w * 0.4f, bar.y + bar.h * 0.5f};
    const auto spot = f.space.dropSpotAt(p, f.data({"game"}));
    REQUIRE(spot);
    CHECK(spot->tabIndex == 0);
    f.dropAt(p);
    REQUIRE(s.pageCount() == 2);
    CHECK(s.panelAt(0) == &game);
    CHECK(s.panelAt(1) == &f.scene);
    CHECK(s.currentPanel() == &game);
}

TEST_CASE("moving a dock drag from one area to another keeps one drop overlay") {
    // The frame-area case (a floating DockArea beside the main one) is Task 8's; here the drag
    // moves between the stacks of the main area and over the area edge.
    Fixture f;
    f.startDrag(f.console);
    f.dragTo(centreZone(stackOf(f.scene)));
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    const std::size_t kids = f.win.overlay().children().size();
    // After the frames (none yet), before the drag's preview.
    CHECK(overlayIndex(f.win, "DockDropOverlay") < overlayIndex(f.win, "DragPreview"));
    f.dragTo(centreZone(stackOf(f.inspector)));
    CHECK(dropOverlay(f.win) == o);
    f.dragTo({8, 200});
    CHECK(dropOverlay(f.win) == o);
    f.dragTo(centreZone(stackOf(f.scene)));
    CHECK(dropOverlay(f.win) == o);
    CHECK(f.win.overlay().children().size() == kids);
    // Over its own stack (refused) and back: emptied, then shown again.
    f.dragTo(centreZone(stackOf(f.console)));
    CHECK(dropOverlay(f.win) == o);
    CHECK(o->preview() == Rect{});
    CHECK(o->markers().empty());
    CHECK_FALSE(o->hot());
    f.ctx.update(0);
    CHECK(dropOverlay(f.win) == o);  // only emptied while the drag runs
    f.dragTo(centreZone(stackOf(f.scene)));
    REQUIRE(dropOverlay(f.win) == o);
    CHECK(dropOverlay(f.win)->preview() == content(stackOf(f.scene)));
    std::size_t n = 0;
    for (const auto& c : f.win.overlay().children()) n += c->typeName() == "DockDropOverlay";
    CHECK(n == 1);
    f.key(wb::Key::Escape);
    CHECK(dropOverlay(f.win) == nullptr);
}

TEST_CASE("dragging a stack's empty tab-strip area drags the whole stack") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    f.ctx.update(0);
    DockStack& s = stackOf(f.scene);
    s.setCurrent(1);
    f.ctx.update(0);
    REQUIRE(s.currentPanel() == &game);
    const Rect t1 = s.bar().tabRect(1);
    const Vec2 strip{t1.x + t1.w + 60, t1.y + t1.h * 0.5f};
    REQUIRE(s.bar().stripRect().contains(strip));
    REQUIRE_FALSE(s.bar().tabAt(strip));
    f.ptr(PointerAction::Down, strip);
    f.ptr(PointerAction::Move, {strip.x, strip.y + 30});
    REQUIRE(f.ctx.dragActive());
    // The whole stack onto itself is refused; onto the inspector's stack it is accepted.
    CHECK_FALSE(f.space.dropSpotAt(centreZone(s), f.data({"scene", "game"}, true)));
    DockStack& insp = stackOf(f.inspector);
    f.dropAt(centreZone(insp));
    CHECK_FALSE(f.ctx.dragActive());
    REQUIRE(insp.pageCount() == 3);
    CHECK(insp.panelAt(0) == &f.inspector);
    CHECK(insp.panelAt(1) == &f.scene);
    CHECK(insp.panelAt(2) == &game);
    CHECK(insp.currentPanel() == &game);
    // A press on page content drags nothing.
    const Vec2 in = centre(content(stackOf(f.console)));
    f.ptr(PointerAction::Down, in);
    f.ptr(PointerAction::Move, {in.x + 30, in.y + 30});
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(PointerAction::Up, {in.x + 30, in.y + 30});
}

TEST_CASE("Escape cancels a dock drag and leaves the layout unchanged") {
    Fixture f;
    const std::string before = f.text();
    f.startDrag(f.console);
    const Rect c = content(stackOf(f.scene));
    f.dragTo({c.x + c.w * 0.1f, c.y + c.h * 0.5f + 60});
    REQUIRE(dropOverlay(f.win) != nullptr);
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.text() == before);
    CHECK(dropOverlay(f.win) == nullptr);
    // The rest of the gesture docks nothing.
    f.ptr(PointerAction::Up, {c.x + c.w * 0.1f, c.y + c.h * 0.5f + 60});
    CHECK(f.text() == before);
}

TEST_CASE("a drag from another DockSpace is refused") {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    ctx.setPlatform(&plat);
    wb::Window& win = ctx.createWindow({.size = {1000, 700}});
    auto& row = win.root().add<wb::Row>();
    DockSpace& one = row.add<DockSpace>();
    DockSpace& two = row.add<DockSpace>();
    one.layout().stretch = 1;
    two.layout().stretch = 1;
    DockPanel& a = one.addPanel("a", "A");
    one.addPanel("a2", "A2", {"a", DockSide::Right});
    DockPanel& b = two.addPanel("b", "B");
    ctx.update(0);
    const std::string oneBefore = wb::serializeDockLayout(one.dockLayout());
    const std::string twoBefore = wb::serializeDockLayout(two.dockLayout());
    DockStack& sa = stackOf(a);
    const Vec2 c = centre(sa.bar().tabRect(0));
    auto ev = [&](PointerAction act, Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{act, PointerType::Mouse, p, 0, 0});
        ctx.update(0);
    };
    ev(PointerAction::Down, c);
    ev(PointerAction::Move, {c.x, c.y + 40});
    REQUIRE(ctx.dragActive());
    const Vec2 there = centreZone(stackOf(b));
    CHECK_FALSE(two.dropSpotAt(there, DockDragData{&one, {"a"}, false}));
    ev(PointerAction::Move, there);
    CHECK(plat.cursor == Cursor::NotAllowed);
    CHECK((dropOverlay(win) == nullptr || dropOverlay(win)->preview() == Rect{}));
    ev(PointerAction::Up, there);
    CHECK(dropOverlay(win) == nullptr);
    CHECK(wb::serializeDockLayout(one.dockLayout()) == oneBefore);
    CHECK(wb::serializeDockLayout(two.dockLayout()) == twoBefore);
    ctx.setPlatform(nullptr);
}

TEST_CASE("a touch long press on a tab docks it and the markers are touch-sized") {
    Fixture f;
    DockStack& s = stackOf(f.console);
    const Vec2 c = centre(s.bar().tabRect(0));
    f.ptr(PointerAction::Down, c, PointerType::Touch, 5);
    f.ctx.update(0.6);
    f.ptr(PointerAction::Move, {c.x, c.y + 20}, PointerType::Touch, 5);
    REQUIRE(f.ctx.dragActive());
    const Vec2 sc = centre(content(stackOf(f.scene)));
    const Vec2 left{sc.x - (DockSpace::kTouchMarkerSize + DockSpace::kMarkerGap), sc.y};
    const auto spot = f.space.dropSpotAt(left, f.data({"console"}), PointerType::Touch);
    REQUIRE(spot);
    CHECK(spot->marker);
    CHECK(spot->side == DockSide::Left);
    f.ptr(PointerAction::Move, left, PointerType::Touch, 5);
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    REQUIRE(o->markers().size() == 9);
    for (const Rect& r : o->markers()) {
        CHECK(r.w == doctest::Approx(DockSpace::kTouchMarkerSize));
        CHECK(r.h == doctest::Approx(DockSpace::kTouchMarkerSize));
    }
    REQUIRE(o->hot());
    f.ptr(PointerAction::Up, left, PointerType::Touch, 5);
    CHECK_FALSE(f.ctx.dragActive());
    const DockNode& m = f.space.dockLayout().main;
    REQUIRE(m.children.size() == 3);
    CHECK(m.children[0].panels == Strings{"console"});
}

TEST_CASE("removing the dragged panel during a dock drag cancels it safely") {
    Fixture f;
    f.startDrag(f.console);
    f.dragTo(centreZone(stackOf(f.scene)));
    REQUIRE(dropOverlay(f.win) != nullptr);
    f.console.remove();
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(dropOverlay(f.win) == nullptr);
    CHECK_FALSE(wb::findDockPanel(f.space.dockLayout(), "console"));
    CHECK(f.space.panel("console") == nullptr);
    // The rest of the gesture is harmless.
    f.dropAt(centreZone(stackOf(f.scene)));
    CHECK(f.space.stacks().size() == 2);
    // A drag whose panel stays registered but leaves the layout (closed) is refused, then
    // cancelled too.
    f.startDrag(f.inspector);
    f.dragTo(centreZone(stackOf(f.scene)));
    REQUIRE(dropOverlay(f.win) != nullptr);
    CHECK(f.inspector.close());
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(dropOverlay(f.win) == nullptr);
    f.dropAt(centreZone(stackOf(f.scene)));
    CHECK_FALSE(f.inspector.isOpen());
}

TEST_CASE("a dock drag creates and destroys no widgets after its first Move") {
    Fixture f;
    const Rect sc = content(stackOf(f.scene));
    const Rect ic = content(stackOf(f.inspector));
    const Rect oc = content(stackOf(f.console));
    const Rect ib = stackOf(f.inspector).bounds();
    // The first Move (off the tab) is over its own single-panel stack: refused.
    f.startDrag(f.console);
    REQUIRE(dropOverlay(f.win) != nullptr);
    std::size_t before = 0;
    countWidgets(f.win.root(), before);
    countWidgets(f.win.overlay(), before);
    const std::size_t overlayKids = f.win.overlay().children().size();
    int destroyed = 0;
    std::vector<wb::ScopedConnection> conns;
    std::vector<wb::Widget*> all;
    auto gather = [&](auto& self, wb::Widget& w) -> void {
        all.push_back(&w);
        for (const auto& c : w.children()) self(self, *c);
    };
    gather(gather, f.win.root());
    gather(gather, f.win.overlay());
    for (wb::Widget* w : all) conns.emplace_back(w->destroyed.connect([&] { ++destroyed; }));
    const std::vector<Vec2> pts = {
        centreZone(stackOf(f.scene)),        {sc.x + sc.w * 0.1f, sc.y + sc.h * 0.6f},
        centre(sc),                          {sc.x + sc.w * 0.5f + 80, sc.y + sc.h * 0.9f},
        centreZone(stackOf(f.inspector)),    {ic.x + ic.w * 0.9f, ic.y + ic.h * 0.5f + 60},
        {8, 200},                            {500, 692},
        centre(oc),                          {ib.x - 1, ib.y + ib.h * 0.5f},  // own stack, a handle
        centreZone(stackOf(f.console)),
    };
    for (int i = 0; i < 20; ++i) f.dragTo(pts[static_cast<std::size_t>(i) % pts.size()]);
    std::size_t after = 0;
    countWidgets(f.win.root(), after);
    countWidgets(f.win.overlay(), after);
    CHECK(destroyed == 0);
    CHECK(after == before);
    CHECK(f.win.overlay().children().size() == overlayKids);
    f.key(wb::Key::Escape);
    CHECK(dropOverlay(f.win) == nullptr);
}

TEST_CASE("removing the DockSpace during a dock drag is safe") {
    Fixture f;
    int finished = 0;
    stackOf(f.console).bar().onDragStarting([&](std::size_t, wb::DragData&, wb::DragOptions& o) {
        o.finished = [&](const wb::DragResult&) { ++finished; };
    });
    f.startDrag(f.console);
    f.dragTo(centreZone(stackOf(f.scene)));
    REQUIRE(dropOverlay(f.win) != nullptr);
    f.space.remove();
    f.ctx.update(0);
    CHECK(dropOverlay(f.win) == nullptr);
    f.ptr(PointerAction::Move, {400, 300});
    CHECK(dropOverlay(f.win) == nullptr);
    f.ptr(PointerAction::Up, {400, 300});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(finished == 0);
    CHECK(f.win.overlay().children().empty());
}

TEST_CASE("closing the window during a dock drag is safe") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {1000, 700}});
    DockSpace& space = win.root().add<DockSpace>();
    DockPanel& a = space.addPanel("a", "A");
    space.addPanel("b", "B", {"a", DockSide::Right});
    wb::Window& other = ctx.createWindow({.size = {200, 200}});
    ctx.update(0);
    DockStack& s = stackOf(a);
    const Vec2 c = centre(s.bar().tabRect(0));
    auto ev = [&](PointerAction act, Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{act, PointerType::Mouse, p, 0, 0});
        ctx.update(0);
    };
    ev(PointerAction::Down, c);
    ev(PointerAction::Move, {c.x, c.y + 40});
    ev(PointerAction::Move, {800, 400});
    REQUIRE(ctx.dragActive());
    REQUIRE(dropOverlay(win) != nullptr);
    ctx.destroyWindow(win);
    ctx.update(0);
    CHECK_FALSE(ctx.dragActive());
    CHECK(ctx.windows().size() == 1);
    CHECK(ctx.windows().front() == &other);
}

TEST_CASE("a tab dragged forward along its own bar lands after the tab it passed") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    DockPanel& hier = f.space.addPanel("hier", "Hierarchy", {"scene", DockSide::Center});
    f.ctx.update(0);
    DockStack& s = stackOf(f.scene);
    REQUIRE(s.pageCount() == 3);
    const Rect bar = s.bar().bounds();
    // Between game and hier: insertion index 2, counted before the move.
    const Vec2 p{s.bar().tabRect(2).x, bar.y + bar.h * 0.5f};
    f.startDrag(f.scene);
    const auto spot = f.space.dropSpotAt(p, f.data({"scene"}));
    REQUIRE(spot);
    CHECK(spot->tabIndex == 2);
    f.dropAt(p);
    REQUIRE(s.pageCount() == 3);
    CHECK(s.panelAt(0) == &game);
    CHECK(s.panelAt(1) == &f.scene);
    CHECK(s.panelAt(2) == &hier);
    CHECK(s.currentPanel() == &f.scene);
}

TEST_CASE("a tab dropped on its own slot changes nothing and emits no layoutChanged") {
    Fixture f;
    f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    f.ctx.update(0);
    int changes = 0;
    f.space.onLayoutChanged([&] { ++changes; });
    DockStack& s = stackOf(f.scene);
    const std::string before = f.text();
    const Rect bar = s.bar().bounds();
    // Before scene (index 0) and right after it (index 1): both its own slot.
    for (const float x : {s.bar().tabRect(0).x + 4, s.bar().tabRect(1).x}) {
        f.startDrag(f.scene);
        const Vec2 p{x, bar.y + bar.h * 0.5f};
        f.dragTo(p);
        CHECK(s.bar().insertIndicator().has_value());  // the caret still shows
        f.dropAt(p);
        f.ctx.update(0);
        CHECK_FALSE(f.ctx.dragActive());
        INFO(x);
        CHECK(f.text() == before);
        CHECK(changes == 0);
        f.ctx.update(1);  // the next press is no double click
    }
}

TEST_CASE("a dock drop while a panel is maximised shows where the panel lands") {
    Fixture f;
    // Console tabbed with scene, inspector to the right, scene maximised.
    REQUIRE(f.space.dockPanel(f.console, f.scene, DockSide::Center));
    f.ctx.update(0);
    f.space.setMaximized(&f.scene);
    f.ctx.update(0);
    REQUIRE(f.space.maximized() == &f.scene);
    int changes = 0;
    f.space.onLayoutChanged([&] { ++changes; });
    std::optional<Vec2> at;
    SUBCASE("the area edge's zone") { at = Vec2{8, 200}; }
    SUBCASE("the area edge's marker") { at = Vec2{DockSpace::kMarkerGap + 4, 350}; }
    SUBCASE("a side marker of the maximised stack") {
        const Vec2 c = centre(content(stackOf(f.scene)));
        at = Vec2{c.x - (DockSpace::kMarkerSize + DockSpace::kMarkerGap), c.y};
    }
    REQUIRE(at);
    f.startDrag(f.console);
    const auto spot = f.space.dropSpotAt(*at, f.data({"console"}));
    REQUIRE(spot);
    CHECK(spot->side == DockSide::Left);
    f.dropAt(*at);
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.space.maximized() == nullptr);
    CHECK(f.space.dockLayout().maximized.empty());
    DockStack& cs = stackOf(f.console);
    CHECK(cs.visible());
    CHECK(f.console.visibleBounds().w > 0);
    CHECK(f.inspector.visibleBounds().w > 0);
    CHECK(changes == 1);
}

TEST_CASE("a tab reordered in the maximised stack keeps the maximise") {
    Fixture f;
    REQUIRE(f.space.dockPanel(f.console, f.scene, DockSide::Center));
    f.ctx.update(0);
    f.space.setMaximized(&f.scene);
    f.ctx.update(0);
    DockStack& s = stackOf(f.scene);
    REQUIRE(s.indexOfPage(f.console) == 1);
    f.startDrag(f.console);
    const Rect bar = s.bar().bounds();
    f.dropAt({s.bar().tabRect(0).x + 4, bar.y + bar.h * 0.5f});
    f.ctx.update(0);
    CHECK(stackOf(f.scene).indexOfPage(f.console) == 0);
    CHECK(f.space.maximized() == &f.scene);
}

TEST_CASE("docking a panel beside or at the edge while one is maximised shows it") {
    Fixture f;
    REQUIRE(f.space.dockPanel(f.console, f.scene, DockSide::Center));
    f.ctx.update(0);
    f.space.setMaximized(&f.scene);
    f.ctx.update(0);
    int changes = 0;
    f.space.onLayoutChanged([&] { ++changes; });
    SUBCASE("dockPanel to a side") { REQUIRE(f.space.dockPanel(f.console, f.scene, DockSide::Bottom)); }
    SUBCASE("dockPanelAtEdge") { REQUIRE(f.space.dockPanelAtEdge(f.console, DockSide::Top)); }
    f.ctx.update(0);
    CHECK(f.space.maximized() == nullptr);
    CHECK(f.console.visibleBounds().w > 0);
    CHECK(changes == 1);
}

TEST_CASE("dock markers are drawn where they are hit through a translated DockSpace") {
    Fixture f;
    const wb::Vec2 shift{60, 40};
    f.space.setRenderTransform({.translate = shift});
    f.ctx.update(0);
    const wb::Color glyph = f.ctx.theme().tokens().palette.onPrimary;
    auto glyphExtent = [&](const wb::DrawList& dl) {
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        int n = 0;
        for (const auto& v : dl.vertices) {
            if ((v.color & 0xFFFFFFu) != (glyph.packABGR() & 0xFFFFFFu)) continue;
            ++n;
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
        return std::pair{n, Rect{x0, y0, x1 - x0, y1 - y0}};
    };
    REQUIRE(glyphExtent(f.ctx.paintWindow(f.win)).first == 0);  // the hot glyph's colour alone
    // Drag console's tab off its bar, where the tab is drawn.
    DockStack& s = stackOf(f.console);
    const Vec2 tab = f.space.mapToWindow(centre(s.bar().tabRect(s.indexOfPage(f.console))));
    f.ptr(PointerAction::Down, tab);
    f.ptr(PointerAction::Move, {tab.x, tab.y + 40});
    REQUIRE(f.ctx.dragActive());
    // Onto the drawn Left marker beside scene's centre.
    const Vec2 c = centre(content(stackOf(f.scene)));
    const float step = DockSpace::kMarkerSize + DockSpace::kMarkerGap;
    const Vec2 left{c.x - step, c.y};
    f.dragTo(f.space.mapToWindow(left));
    auto* o = dropOverlay(f.win);
    REQUIRE(o != nullptr);
    REQUIRE(o->hot());
    const Rect hot = o->markers()[*o->hot()];  // in the area's frame
    CHECK(hot.contains(left));
    const Rect drawn = f.space.mapRectToWindow(hot);
    const auto [n, ext] = glyphExtent(f.ctx.paintWindow(f.win));
    REQUIRE(n > 0);
    CHECK(ext.x >= drawn.x);
    CHECK(ext.y >= drawn.y);
    CHECK(ext.x + ext.w <= drawn.x + drawn.w);
    CHECK(ext.y + ext.h <= drawn.y + drawn.h);
    f.dropAt(f.space.mapToWindow(left));
    const DockNode& m = f.space.dockLayout().main;
    REQUIRE(m.children.size() == 3);
    CHECK(m.children[0].panels == Strings{"console"});
}
