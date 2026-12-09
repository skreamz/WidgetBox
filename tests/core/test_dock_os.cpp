#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dock_detail.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::DockDragData;
using wb::DockFrame;
using wb::DockPanel;
using wb::DockSide;
using wb::DockSpace;
using wb::DockStack;
using wb::FloatClose;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::Size;
using wb::Vec2;
using Cursor = wb::PlatformBackend::Cursor;
using Strings = std::vector<std::string>;

DockStack& stackOf(const DockPanel& p) {
    auto* s = dynamic_cast<DockStack*>(p.parent());
    REQUIRE(s != nullptr);
    return *s;
}

Vec2 centre(Rect r) { return {r.x + r.w * 0.5f, r.y + r.h * 0.5f}; }

Rect content(const DockStack& s) {
    const Rect b = s.bounds();
    const Rect bar = s.bar().bounds();
    const float top = bar.y + bar.h;
    return {b.x, top, b.w, b.y + b.h - top};
}

// A point in a stack's empty tab-strip area (right of its tabs).
Vec2 stripPoint(const DockStack& s) {
    const Rect r = s.bar().stripRect();
    return {r.x + r.w - 10, r.y + r.h * 0.5f};
}

void collectItems(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
    if (auto* it = dynamic_cast<wb::MenuItem*>(const_cast<wb::Widget*>(&w))) out.push_back(it);
    for (const auto& c : w.children()) collectItems(*c, out);
}

bool holds(const std::vector<wb::WindowId>& v, wb::WindowId id) {
    return std::find(v.begin(), v.end(), id) != v.end();
}

bool alive(const wb::Context& ctx, const wb::Window* w) {
    const auto ws = ctx.windows();
    return std::find(ws.begin(), ws.end(), w) != ws.end();
}

bool previewLeft(const wb::Context& ctx) {
    for (const wb::Window* w : ctx.windows())
        if (w->kind() == wb::WindowKind::Preview) return true;
    return false;
}

// A 1000 x 700 main window at desktop (0, 0): a Column of a 40-unit Label header and the
// DockSpace, which holds scene | inspector (Right 0.25) and console below scene (Bottom 0.3).
// The inspector is detachable, the console is not. The platform has multiple windows, window
// positions (unless `positions` is false), moves, preview windows and raising.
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
    bool positions;

    explicit Fixture(bool withPositions = true)
        : win(ctx.createWindow({.size = {1000, 700}})), col(win.root().add<wb::Column>()),
          header(col.add<wb::Label>("Header")), space(col.add<DockSpace>()), scene(space.addPanel("scene", "Scene")),
          inspector(space.addPanel("inspector", "Inspector", {"scene", DockSide::Right, 0.25f})),
          console(space.addPanel("console", "Console", {"scene", DockSide::Bottom, 0.3f})),
          positions(withPositions) {
        header.layout().preferred = wb::Size{1000, 40};
        space.layout().stretch = 1;
        inspector.setDetachable(true);
        plat.caps.windowPositions = withPositions;
        plat.caps.moveWindows = withPositions;
        plat.caps.previewWindows = true;
        plat.caps.raiseWindows = true;
        if (withPositions) {
            plat.origins[win.id()] = {0, 0};
            plat.sizes[win.id()] = {1000, 700};
        }
        ctx.setPlatform(&plat);
        ctx.update(0);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    void ptrIn(wb::Window& w, PointerAction a, Vec2 p, int button = 0) {
        ctx.queueEvent(w.id(), wb::PointerEvent{a, PointerType::Mouse, p, button, 0});
        ctx.update(0);
    }
    void ptr(PointerAction a, Vec2 p, int button = 0) { ptrIn(win, a, p, button); }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
    // Starts a dock drag of p's tab, in the window p is in.
    void startDrag(DockPanel& p) {
        ctx.update(1);  // a press after an earlier one is not a double click
        DockStack& s = stackOf(p);
        wb::Window* w = s.window();
        REQUIRE(w != nullptr);
        const std::size_t i = s.indexOfPage(p);
        REQUIRE(i != wb::Widget::npos);
        const Vec2 c = centre(s.bar().tabRect(i));
        ptrIn(*w, PointerAction::Down, c);
        ptrIn(*w, PointerAction::Move, {c.x, c.y + 40});
        REQUIRE(ctx.dragActive());
    }
    // Moves and releases the running drag at p, reported by window w.
    void dropIn(wb::Window& w, Vec2 p) {
        ptrIn(w, PointerAction::Move, p);
        ptrIn(w, PointerAction::Up, p);
    }
    void dropAt(Vec2 p) { dropIn(win, p); }
    // The OS window p was torn off into, with its position recorded on the platform (its
    // desktopPos, as a real platform would report it).
    wb::Window& osWindowOf(DockPanel& p) {
        wb::Window* w = p.window();
        REQUIRE(w != nullptr);
        REQUIRE(w != &win);
        if (positions) {
            const auto it = std::find(plat.created.begin(), plat.created.end(), w->id());
            REQUIRE(it != plat.created.end());
            const wb::WindowDesc& d = plat.createdDescs[static_cast<std::size_t>(it - plat.created.begin())];
            REQUIRE(d.desktopPos.has_value());
            plat.origins[w->id()] = *d.desktopPos;
            plat.sizes[w->id()] = d.size;
        }
        ctx.update(0);
        return *w;
    }
    // Tears p off by a drag released at the main window's point `at`.
    wb::Window& tearOff(DockPanel& p, Vec2 at = {1200, 300}) {
        startDrag(p);
        dropAt(at);
        REQUIRE_FALSE(ctx.dragActive());
        return osWindowOf(p);
    }
    // Opens p's tab menu (a context click on its tab, in p's window) and clicks the item `text`.
    void menuAction(DockPanel& p, const std::string& text) {
        ctx.update(1);  // not a double click of an earlier press
        DockStack& s = stackOf(p);
        wb::Window* w = s.window();
        REQUIRE(w != nullptr);
        wb::Menu* m = s.bar().contextMenu();
        REQUIRE(m != nullptr);
        const Vec2 c = centre(s.bar().tabRect(s.indexOfPage(p)));
        ptrIn(*w, PointerAction::Down, c, 2);
        ptrIn(*w, PointerAction::Up, c, 2);
        REQUIRE(m->isOpen());
        std::vector<wb::MenuItem*> items;
        collectItems(*m, items);
        wb::MenuItem* item = nullptr;
        for (wb::MenuItem* it : items)
            if (it->text() == text) item = it;
        REQUIRE(item != nullptr);
        REQUIRE(item->enabled());
        const Vec2 ic = centre(item->bounds());
        ptrIn(*w, PointerAction::Down, ic);
        ptrIn(*w, PointerAction::Up, ic);
    }
    std::string layoutText() const { return wb::serializeDockLayout(space.dockLayout()); }
    DockPanel& addHierarchy() {
        DockPanel& h = space.addPanel("hierarchy", "Hierarchy", {"scene", DockSide::Left, 0.2f});
        h.setDetachable(true);
        ctx.update(0);
        return h;
    }
    bool inMainTree(const DockPanel& p) const {
        const auto loc = wb::findDockPanel(space.dockLayout(), p.id());
        return loc && !loc->floatIndex;
    }
};

}  // namespace

TEST_CASE("a detachable panel released outside the window tears off into an OS window at the release point") {
    Fixture f;
    f.startDrag(f.inspector);
    f.dropAt({1200, 300});
    CHECK_FALSE(f.ctx.dragActive());
    REQUIRE_FALSE(f.plat.createdDescs.empty());
    const wb::WindowDesc& d = f.plat.createdDescs.back();
    CHECK(d.detached);
    CHECK(d.kind == wb::WindowKind::Normal);
    REQUIRE(d.desktopPos.has_value());
    CHECK(*d.desktopPos == Vec2{1180, 288});
    CHECK(d.title == "Inspector");
    CHECK(d.size == Size{320, 240});
    wb::Window* w = f.inspector.window();
    REQUIRE(w != nullptr);
    CHECK(w != &f.win);
    CHECK(w->id() == f.plat.created.back());
    CHECK(f.inspector.isFloating());
    for (const DockStack* s : f.space.stacks()) CHECK(s->indexOfPage(f.inspector) == wb::Widget::npos);
    CHECK(f.space.frames().empty());
    CHECK(f.space.floatWindows() == std::vector<wb::Window*>{w});
    REQUIRE(f.space.dockLayout().floats.size() == 1);
    CHECK(f.space.dockLayout().floats[0].osWindow);
    CHECK(f.space.dockLayout().floats[0].desktopPos == std::optional<Vec2>{Vec2{1180, 288}});
    // The window's root holds a floating DockArea of the space, filling it.
    auto* area = dynamic_cast<wb::DockArea*>(stackOf(f.inspector).parent());
    REQUIRE(area != nullptr);
    CHECK(area->isFloating());
    CHECK(area->space() == &f.space);
    CHECK(area->osWindow() == w);
    CHECK(f.space.osWindow() == nullptr);
    CHECK(area->parent() == &w->root());
    f.ctx.update(0);
    CHECK(area->bounds() == Rect{0, 0, 320, 240});
    // The ghost window of the drag is gone.
    CHECK_FALSE(previewLeft(f.ctx));
}

TEST_CASE("a detachable panel released over no target inside the window also gets an OS window") {
    Fixture f;
    f.startDrag(f.inspector);
    f.dropAt({500, 10});
    wb::Window* w = f.inspector.window();
    REQUIRE(w != nullptr);
    CHECK(w != &f.win);
    CHECK(f.space.frames().empty());
    const wb::WindowDesc& d = f.plat.createdDescs.back();
    CHECK(d.detached);
    CHECK(d.desktopPos == std::optional<Vec2>{Vec2{480, -2}});
}

TEST_CASE("a non-detachable panel released outside the window floats in a frame at the nearest edge") {
    Fixture f;
    const std::size_t created = f.plat.created.size();
    f.startDrag(f.console);
    f.dropAt({1200, 300});
    REQUIRE(f.space.frames().size() == 1);
    CHECK(f.space.frames()[0]->frameRect() == Rect{968, 288, 320, 240});
    CHECK(f.console.window() == &f.win);
    CHECK_FALSE(f.space.dockLayout().floats[0].osWindow);
    CHECK(f.space.floatWindows().empty());
    // Only the drag's ghost was created, and it is gone.
    for (std::size_t i = created; i < f.plat.createdDescs.size(); ++i)
        CHECK(f.plat.createdDescs[i].kind == wb::WindowKind::Preview);
    CHECK_FALSE(previewLeft(f.ctx));
}

TEST_CASE("a detachable panel released outside the window without multiple windows floats in a frame at the nearest edge") {
    Fixture f;
    f.plat.multi = false;
    f.startDrag(f.inspector);
    f.dropAt({1200, 300});
    REQUIRE(f.space.frames().size() == 1);
    CHECK(f.space.frames()[0]->frameRect() == Rect{968, 288, 320, 240});
    CHECK(f.inspector.window() == &f.win);
    CHECK_FALSE(f.space.dockLayout().floats[0].osWindow);
    CHECK(f.ctx.windows().size() == 1);
}

TEST_CASE("a non-detachable panel dragged out of an OS float lands in a frame at the mapped point") {
    Fixture f;
    wb::Window& fw = f.tearOff(f.inspector);  // at desktop (1180, 288), 320 x 240
    REQUIRE(f.space.dockPanel(f.console, f.inspector, DockSide::Center));
    f.ctx.update(0);
    REQUIRE(f.console.window() == &fw);
    f.startDrag(f.console);
    // Float-local (420, 212) is desktop (1600, 500): outside every window.
    f.dropIn(fw, {420, 212});
    CHECK_FALSE(f.ctx.dragActive());
    REQUIRE(f.space.frames().size() == 1);
    // From the desktop point through the main window's origin (not the float-local point):
    // (1580, 488) clamped to the window's reach.
    CHECK(f.space.frames()[0]->frameRect() == Rect{968, 488, 320, 240});
    CHECK(f.console.window() == &f.win);
    CHECK(f.inspector.window() == &fw);
}

TEST_CASE("a failed OS window floats the panel in a frame") {
    Fixture f;
    f.plat.throwOnCreate = true;
    f.startDrag(f.inspector);
    CHECK_NOTHROW(f.dropAt({1200, 300}));
    CHECK_FALSE(f.ctx.dragActive());
    REQUIRE(f.space.frames().size() == 1);
    CHECK(f.space.frames()[0]->frameRect() == Rect{968, 288, 320, 240});
    CHECK(f.inspector.window() == &f.win);
    CHECK(f.inspector.isFloating());
    REQUIRE(f.space.dockLayout().floats.size() == 1);
    CHECK_FALSE(f.space.dockLayout().floats[0].osWindow);
    CHECK(f.ctx.windows().size() == 1);
    SUBCASE("and so does floatPanel") {
        REQUIRE(f.space.dockBack(f.inspector));
        CHECK_NOTHROW(f.space.floatPanel(f.inspector, {100, 100, 300, 200}));
        f.ctx.update(0);
        CHECK(f.inspector.window() == &f.win);
        CHECK(f.space.frames().size() == 1);
    }
}

TEST_CASE("an OS float's tab menu opens in its window") {
    Fixture f;
    wb::Window& fw = f.tearOff(f.inspector);
    wb::Menu* mainMenu = stackOf(f.scene).bar().contextMenu();
    REQUIRE(mainMenu != nullptr);
    DockStack& s = stackOf(f.inspector);
    wb::Menu* menu = s.bar().contextMenu();
    REQUIRE(menu != nullptr);
    CHECK(menu != mainMenu);
    CHECK(menu->window() == &fw);
    const Vec2 c = centre(s.bar().tabRect(0));
    f.ptrIn(fw, PointerAction::Down, c, 2);
    f.ptrIn(fw, PointerAction::Up, c, 2);
    REQUIRE(menu->isOpen());
    CHECK_FALSE(mainMenu->isOpen());
    std::vector<wb::MenuItem*> items;
    collectItems(*menu, items);
    Strings texts;
    for (wb::MenuItem* it : items) texts.push_back(it->text());
    REQUIRE(texts == Strings{"Maximize", "Float", "Dock Back", "Dock To...", "Close"});
    CHECK(items[2]->enabled());
    CHECK(items[3]->enabled());
}

TEST_CASE("an OS float refuses a non-detachable panel") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);  // desktop (1180, 288)
    auto* area = dynamic_cast<wb::DockArea*>(stackOf(f.inspector).parent());
    REQUIRE(area != nullptr);
    const Vec2 local = centre(content(stackOf(f.inspector)));
    CHECK_FALSE(area->dropSpotAt(local, DockDragData{&f.space, {"console"}, false}).has_value());
    CHECK_FALSE(area->dropSpotAt(local, DockDragData{&f.space, {"hierarchy", "console"}, true}).has_value());
    CHECK(area->dropSpotAt(local, DockDragData{&f.space, {h.id()}, false}).has_value());
    // A drag of the console over it shows NotAllowed and drops nothing.
    f.startDrag(f.console);
    f.ptr(PointerAction::Move, centre(content(stackOf(f.scene))));
    CHECK(f.plat.cursor == Cursor::Arrow);
    const Vec2 over{1180 + local.x, 288 + local.y};
    f.ptr(PointerAction::Move, over);
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    f.ptr(PointerAction::Up, over);
    f.ctx.update(0);
    CHECK(f.console.window() == &f.win);
    CHECK(f.inspector.window() == &fw);
    CHECK(stackOf(f.inspector).pageCount() == 1);
}

TEST_CASE("tearing off keeps focus on the panel's focused widget in the new window and raises it") {
    Fixture f;
    // The second of two fields holds focus (not the panel's first focusable widget).
    f.inspector.add<wb::TextField>();
    auto& field = f.inspector.add<wb::TextField>();
    field.focus();
    f.ctx.update(0);
    REQUIRE(field.hasFocus());
    REQUIRE(f.space.floatPanel(f.inspector, {600, 100, 300, 200}));
    f.ctx.update(0);
    wb::Window* w = f.inspector.window();
    REQUIRE(w != nullptr);
    REQUIRE(w != &f.win);
    // floatPanel's rect through the main window's origin.
    CHECK(f.plat.createdDescs.back().desktopPos == std::optional<Vec2>{Vec2{600, 100}});
    CHECK(f.plat.createdDescs.back().size == Size{300, 200});
    CHECK(w->focusedWidget() == &field);
    CHECK(field.hasFocus());
    CHECK(holds(f.plat.raised, w->id()));
    REQUIRE_FALSE(f.plat.textInput.empty());
    CHECK(f.plat.textInput.back() == std::pair<wb::WindowId, bool>{w->id(), true});
    // activate() raises the float's window again.
    f.plat.raised.clear();
    f.inspector.activate();
    CHECK(f.plat.raised == std::vector<wb::WindowId>{w->id()});
}

TEST_CASE("the OS window's title follows its current panel") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
    f.ctx.update(0);
    DockStack& s = stackOf(f.inspector);
    REQUIRE(&stackOf(h) == &s);
    s.setCurrent(s.indexOfPage(f.inspector));
    f.ctx.update(0);
    CHECK(fw.title() == "Inspector");
    s.setCurrent(s.indexOfPage(h));
    f.ctx.update(0);
    CHECK(fw.title() == "Hierarchy");
    REQUIRE_FALSE(f.plat.titles.empty());
    CHECK(f.plat.titles.back() == std::pair<wb::WindowId, std::string>{fw.id(), "Hierarchy"});
    h.setTitle("Outline");
    f.ctx.update(0);
    CHECK(f.plat.titles.back() == std::pair<wb::WindowId, std::string>{fw.id(), "Outline"});
}

TEST_CASE("a dock drag outside every window shows a window-sized ghost") {
    Fixture f;
    f.startDrag(f.inspector);
    f.ptr(PointerAction::Move, {1200, 300});
    std::optional<Size> ghost;
    for (const wb::WindowDesc& d : f.plat.createdDescs)
        if (d.kind == wb::WindowKind::Preview) ghost = d.size;
    REQUIRE(ghost.has_value());
    CHECK(*ghost == Size{320, 240});
    f.ptr(PointerAction::Up, {1200, 300});
    CHECK(f.plat.createdDescs.back().kind == wb::WindowKind::Normal);
    CHECK(f.plat.createdDescs.back().size == *ghost);
    CHECK_FALSE(previewLeft(f.ctx));
    SUBCASE("a whole stack's ghost is the stack's size") {
        wb::Window& fw = f.osWindowOf(f.inspector);
        (void)fw;
        DockStack& s = stackOf(f.scene);
        const Rect was = s.bounds();
        const Vec2 q = stripPoint(s);
        f.ctx.update(1);
        f.ptr(PointerAction::Down, q);
        f.ptr(PointerAction::Move, {q.x, q.y + 40});
        REQUIRE(f.ctx.dragActive());
        f.ptr(PointerAction::Move, {1200, 650});
        CHECK(f.plat.createdDescs.back().kind == wb::WindowKind::Preview);
        CHECK(f.plat.createdDescs.back().size == Size{was.w, was.h});
        f.key(wb::Key::Escape);
    }
}

TEST_CASE("closing an OS float closes its panels, and with DockBack returns them") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
    f.ctx.update(0);
    REQUIRE(h.window() == &fw);
    const wb::WindowId id = fw.id();
    int closedI = 0, closedH = 0;
    f.inspector.onClosed([&] { ++closedI; });
    h.onClosed([&] { ++closedH; });
    SUBCASE("ClosePanels") {
        CHECK(f.space.floatCloseAction() == FloatClose::ClosePanels);
        CHECK(fw.requestClose());
        f.ctx.update(0);
        CHECK(closedI == 1);
        CHECK(closedH == 1);
        CHECK_FALSE(f.inspector.isOpen());
        CHECK_FALSE(h.isOpen());
        CHECK(holds(f.plat.destroyed, id));
        CHECK(f.ctx.windows().size() == 1);
        CHECK(f.space.floatWindows().empty());
        CHECK(f.space.dockLayout().floats.empty());
        // Shown again, they dock in the main window.
        REQUIRE(f.space.showPanel(f.inspector));
        f.ctx.update(0);
        CHECK(f.inspector.window() == &f.win);
    }
    SUBCASE("DockBack") {
        CHECK(&f.space.setFloatCloseAction(FloatClose::DockBack) == &f.space);
        CHECK(f.space.floatCloseAction() == FloatClose::DockBack);
        CHECK(fw.requestClose());
        f.ctx.update(0);
        CHECK(closedI == 0);
        CHECK(closedH == 0);
        CHECK(f.inMainTree(f.inspector));
        CHECK(f.inMainTree(h));
        CHECK(f.inspector.window() == &f.win);
        CHECK(h.window() == &f.win);
        CHECK(holds(f.plat.destroyed, id));
        CHECK(f.ctx.windows().size() == 1);
    }
}

TEST_CASE("a panel that refuses to close docks back and the OS window goes") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
    f.ctx.update(0);
    const wb::WindowId id = fw.id();
    f.inspector.setCanClose([] { return false; });
    CHECK(fw.requestClose());
    f.ctx.update(0);
    CHECK_FALSE(alive(f.ctx, &fw));
    CHECK(holds(f.plat.destroyed, id));
    CHECK(f.inMainTree(f.inspector));
    CHECK(f.inspector.window() == &f.win);
    CHECK_FALSE(h.isOpen());  // the other panel closed
}

TEST_CASE("removing the DockSpace destroys its OS windows") {
    Fixture f;
    wb::Window& fw = f.tearOff(f.inspector);
    const wb::WindowId id = fw.id();
    f.space.remove();
    f.ctx.update(0);
    CHECK(holds(f.plat.destroyed, id));
    REQUIRE(f.ctx.windows().size() == 1);
    CHECK(f.ctx.windows()[0] == &f.win);
}

TEST_CASE("without window positions a release outside the window still tears off and the platform places the window") {
    Fixture f(false);
    f.startDrag(f.inspector);
    f.dropAt({1200, 300});
    wb::Window* w = f.inspector.window();
    REQUIRE(w != nullptr);
    CHECK(w != &f.win);
    const wb::WindowDesc& d = f.plat.createdDescs.back();
    CHECK(d.detached);
    CHECK_FALSE(d.desktopPos.has_value());
    CHECK(d.size == Size{320, 240});
    CHECK(f.inspector.isFloating());
    REQUIRE(f.space.dockLayout().floats.size() == 1);
    CHECK(f.space.dockLayout().floats[0].osWindow);
    CHECK_FALSE(f.space.dockLayout().floats[0].desktopPos.has_value());
}

TEST_CASE("closing the OS window from its own handler while a drag is over it is safe") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);
    int finished = 0;
    auto counting = [&](DockPanel& p) {
        stackOf(p).bar().onDragStarting([&finished](std::size_t, wb::DragData&, wb::DragOptions& o) {
            auto inner = std::move(o.finished);
            o.finished = [&finished, inner](const wb::DragResult& r) {
                ++finished;
                if (inner) inner(r);
            };
        });
    };
    SUBCASE("a drag from the main window") {
        counting(h);
        f.startDrag(h);
        const Vec2 over{1180 + 100, 288 + 120};
        f.ptr(PointerAction::Move, over);
        REQUIRE(fw.overlay().children().size() >= 1);
        CHECK(fw.requestClose());
        f.ctx.update(0);
        CHECK_FALSE(alive(f.ctx, &fw));
        CHECK(f.ctx.dragActive());
        // Released on the scene's content: docked there.
        f.dropAt(centre(content(stackOf(f.scene))));
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(finished == 1);
        CHECK(&stackOf(h) == &stackOf(f.scene));
        CHECK_FALSE(f.inspector.isOpen());
    }
    SUBCASE("a drag from the float itself") {
        REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
        f.ctx.update(0);
        counting(h);
        f.startDrag(h);
        f.ptrIn(fw, PointerAction::Move, {500, 300});
        CHECK(fw.requestClose());
        f.ctx.update(0);
        CHECK_FALSE(alive(f.ctx, &fw));
        f.ptr(PointerAction::Up, {500, 300});
        f.ctx.update(0);
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(finished == 0);  // its source died with the window
        CHECK_FALSE(h.isOpen());
    }
    CHECK_FALSE(previewLeft(f.ctx));
    CHECK(f.ctx.windows().size() == 1);
}

TEST_CASE("destroying the Context with OS floats open is safe") {
    wb::test::FakePlatform plat;
    plat.caps.windowPositions = plat.caps.moveWindows = plat.caps.raiseWindows = true;
    auto ctx = std::make_unique<wb::Context>();
    wb::Window& win = ctx->createWindow({.size = {1000, 700}});
    plat.origins[win.id()] = {0, 0};
    plat.sizes[win.id()] = {1000, 700};
    auto& space = win.root().add<DockSpace>();
    space.addPanel("scene", "Scene");
    DockPanel& a = space.addPanel("a", "A", {"scene", DockSide::Right, 0.3f});
    DockPanel& b = space.addPanel("b", "B", {"scene", DockSide::Left, 0.3f});
    a.setDetachable(true);
    b.setDetachable(true);
    ctx->setPlatform(&plat);
    ctx->update(0);
    REQUIRE(space.floatPanel(a, {100, 100, 300, 200}));
    REQUIRE(space.floatPanel(b, {500, 100, 300, 200}));
    ctx->update(0);
    REQUIRE(space.floatWindows().size() == 2);
    int closed = 0;
    a.onClosed([&] { ++closed; });
    const auto created = plat.created.size(), destroyed = plat.destroyed.size(), raised = plat.raised.size(),
               titles = plat.titles.size(), inputs = plat.textInput.size();
    ctx.reset();
    CHECK(plat.created.size() == created);
    CHECK(plat.destroyed.size() == destroyed);
    CHECK(plat.raised.size() == raised);
    CHECK(plat.titles.size() == titles);
    CHECK(plat.textInput.size() == inputs);
    CHECK(closed == 0);
}

TEST_CASE("destroying a stack during its dock drag is safe") {
    Fixture f;
    f.space.addPanel("game", "Game", {"console", DockSide::Center});
    f.ctx.update(0);
    DockStack& s = stackOf(f.console);
    wb::TabBar& bar = s.bar();
    SUBCASE("a tab's drag") { f.startDrag(f.console); }
    SUBCASE("a whole stack's drag") {
        const Vec2 q = stripPoint(s);
        f.ctx.update(1);
        f.ptr(PointerAction::Down, q);
        f.ptr(PointerAction::Move, {q.x, q.y + 40});
        REQUIRE(f.ctx.dragActive());
    }
    // The host moves the bar (the drag's source) out, then the stack goes.
    REQUIRE(bar.moveTo(f.win.overlay()));
    s.remove();
    f.ctx.update(0);
    f.ptr(PointerAction::Move, {500, 10});
    f.ptr(PointerAction::Up, {500, 10});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.space.frames().empty());
    CHECK(f.space.floatWindows().empty());
    CHECK(f.space.panel("console") == nullptr);  // died with its stack
}

// ---- Task 4 review carry-overs.

TEST_CASE("a tear-off from an OS float offsets the window by the origin window's scale") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);  // desktop (1180, 288)
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
    f.plat.scales[fw.id()] = 2;  // 2 desktop units per unit in the float
    f.plat.sizes[fw.id()] = {640, 480};
    f.ctx.update(0);
    REQUIRE(h.window() == &fw);
    f.startDrag(h);
    // Released over the main window's header (no target), reported by the float: desktop (500, 10).
    f.dropIn(fw, {(500 - 1180) / 2.0f, (10 - 288) / 2.0f});
    CHECK_FALSE(f.ctx.dragActive());
    wb::Window* w = h.window();
    REQUIRE(w != nullptr);
    CHECK(w != &f.win);
    CHECK(w != &fw);
    const wb::WindowDesc& d = f.plat.createdDescs.back();
    CHECK(d.kind == wb::WindowKind::Normal);
    // The grab offset (20, 12) in the origin window's desktop units (2 per unit), not the main
    // window's (1 per unit), which reported the point.
    CHECK(d.desktopPos == std::optional<Vec2>{Vec2{460, -14}});
}

TEST_CASE("closing an OS float stops closing panels once a closed handler removes the DockSpace") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
    f.ctx.update(0);
    REQUIRE(h.window() == &fw);
    int closedH = 0;
    f.inspector.onClosed([&] { f.space.remove(); });
    h.onClosed([&] { ++closedH; });
    CHECK(fw.requestClose());
    f.ctx.update(0);
    CHECK(closedH == 0);
    CHECK(f.ctx.windows().size() == 1);
}

// ---- Re-docking across windows, raising, the pick mode (Dock To) and Wayland.

TEST_CASE("a tab dragged from an OS float docks into the main window and the float window goes") {
    Fixture f;
    wb::Window& fw = f.tearOff(f.inspector);  // desktop (1180, 288)
    const wb::WindowId fid = fw.id();
    f.startDrag(f.inspector);
    const Vec2 c = centre(content(stackOf(f.scene)));
    // Queued on the float window (it keeps the pointer), at the main window's scene centre.
    f.ptrIn(fw, PointerAction::Move, {c.x - 1180, c.y - 288});
    wb::detail::DockDropOverlay* o = wb::detail::DockDropOverlay::of(f.win);
    REQUIRE(o != nullptr);
    CHECK(o->area() == &f.space);
    CHECK(o->preview() == content(stackOf(f.scene)));
    f.ptrIn(fw, PointerAction::Up, {c.x - 1180, c.y - 288});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(&stackOf(f.inspector) == &stackOf(f.scene));
    CHECK(f.inspector.window() == &f.win);
    CHECK(f.inMainTree(f.inspector));
    CHECK(holds(f.plat.destroyed, fid));
    CHECK(f.space.floatWindows().empty());
    CHECK(f.ctx.windows().size() == 1);
    CHECK_FALSE(previewLeft(f.ctx));
}

TEST_CASE("re-docking into the main window focuses the panel's widget there") {
    Fixture f;
    f.inspector.add<wb::TextField>();
    auto& field = f.inspector.add<wb::TextField>();
    wb::Window& fw = f.tearOff(f.inspector);
    field.focus();
    f.ctx.update(0);
    REQUIRE(fw.focusedWidget() == &field);
    f.plat.raised.clear();
    f.startDrag(f.inspector);
    const Vec2 c = centre(content(stackOf(f.scene)));
    f.dropIn(fw, {c.x - 1180, c.y - 288});
    f.ctx.update(0);
    REQUIRE(f.inspector.window() == &f.win);
    CHECK(f.win.focusedWidget() == &field);
    CHECK(field.hasFocus());
    CHECK(holds(f.plat.raised, f.win.id()));
    REQUIRE_FALSE(f.plat.textInput.empty());
    CHECK(f.plat.textInput.back() == std::pair<wb::WindowId, bool>{f.win.id(), true});
}

TEST_CASE("a tab dragged between two OS floats docks into the other") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);    // desktop (1180, 288)
    wb::Window& hw = f.tearOff(h, {1200, 600});  // desktop (1180, 588)
    REQUIRE(&hw != &fw);
    const wb::WindowId hid = hw.id();
    f.startDrag(h);
    const Vec2 c = centre(content(stackOf(f.inspector)));  // in the inspector's window
    f.ptrIn(hw, PointerAction::Move, {c.x + 1180 - 1180, c.y + 288 - 588});
    wb::detail::DockDropOverlay* o = wb::detail::DockDropOverlay::of(fw);
    REQUIRE(o != nullptr);
    CHECK(o->preview() == content(stackOf(f.inspector)));
    f.ptrIn(hw, PointerAction::Up, {c.x + 1180 - 1180, c.y + 288 - 588});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(h.window() == &fw);
    CHECK(&stackOf(h) == &stackOf(f.inspector));
    CHECK(holds(f.plat.destroyed, hid));
    CHECK(f.space.floatWindows() == std::vector<wb::Window*>{&fw});
}

TEST_CASE("a dock drag resting over a window raises it after the delay") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    DockPanel& game = f.space.addPanel("game", "Game", {"console", DockSide::Center});
    game.setDetachable(true);
    f.ctx.update(0);
    wb::Window& fw = f.tearOff(f.inspector);    // desktop (1180, 288), 320 x 240
    REQUIRE(f.space.floatPanel(h, {1280, 388, 320, 240}));  // over fw's lower right, on top
    f.ctx.update(0);
    wb::Window& hw = f.osWindowOf(h);
    const Vec2 overlap{1400, 450};
    REQUIRE(f.plat.windowAt(overlap) == std::optional<wb::WindowId>{hw.id()});
    f.plat.raised.clear();
    f.startDrag(game);
    // A point of fw outside the overlap (main window units are desktop units here).
    f.ptr(PointerAction::Move, {1240, 438});
    f.ctx.update(0.3);
    CHECK(f.plat.raised.empty());
    f.ctx.update(0.2);
    CHECK(f.plat.raised == std::vector<wb::WindowId>{fw.id()});
    CHECK(f.plat.windowAt(overlap) == std::optional<wb::WindowId>{fw.id()});
    // Resting on: raised once.
    f.ctx.update(1);
    CHECK(f.plat.raised.size() == 1);
    CHECK(DockSpace::kDockRaiseDelay == 0.4);
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("Dock To docks the panel where the next click lands") {
    Fixture f;
    const std::size_t created = f.plat.created.size();
    f.menuAction(f.console, "Dock To...");
    CHECK(f.ctx.dragActive());
    CHECK(f.ctx.dragSticky());
    CHECK_FALSE(f.space.beginDockTo(f.inspector));  // a drag runs
    CHECK(&stackOf(f.console) != &stackOf(f.scene));
    // The scene stack's right zone.
    const Rect cr = content(stackOf(f.scene));
    const Rect sb = stackOf(f.scene).bounds();
    const Vec2 p{cr.x + cr.w * 0.95f, cr.y + cr.h * 0.5f};
    f.ptr(PointerAction::Move, p);
    wb::detail::DockDropOverlay* o = wb::detail::DockDropOverlay::of(f.win);
    REQUIRE(o != nullptr);
    CHECK(o->preview() == Rect{sb.x + sb.w * 0.5f, sb.y, sb.w * 0.5f, sb.h});
    f.ptr(PointerAction::Down, p);
    f.ptr(PointerAction::Up, p);
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    // Split beside the scene, to its right.
    const Rect a = stackOf(f.scene).bounds(), b = stackOf(f.console).bounds();
    CHECK(&stackOf(f.console) != &stackOf(f.scene));
    CHECK(b.x == doctest::Approx(a.x + a.w).epsilon(0.02));
    CHECK(b.y == doctest::Approx(a.y));
    CHECK(f.space.frames().empty());
    CHECK(f.plat.created.size() == created);
}

TEST_CASE("Dock To is cancelled by Escape and a click on no target and changes nothing") {
    Fixture f;
    const std::string before = f.layoutText();
    const std::size_t created = f.plat.created.size();
    f.menuAction(f.console, "Dock To...");
    REQUIRE(f.ctx.dragSticky());
    SUBCASE("Escape") {
        f.ptr(PointerAction::Move, centre(content(stackOf(f.scene))));
        f.key(wb::Key::Escape);
    }
    SUBCASE("a click on no target") {
        f.ptr(PointerAction::Move, {500, 10});  // the header
        f.ptr(PointerAction::Down, {500, 10});
        f.ptr(PointerAction::Up, {500, 10});
    }
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.layoutText() == before);
    CHECK(f.space.frames().empty());
    CHECK(f.plat.created.size() == created);
    CHECK(f.console.window() == &f.win);
}

TEST_CASE("Dock To from an OS float docks the panel into the main window") {
    Fixture f;
    wb::Window& fw = f.tearOff(f.inspector);
    const wb::WindowId fid = fw.id();
    f.menuAction(f.inspector, "Dock To...");
    REQUIRE(f.ctx.dragSticky());
    const Vec2 c = centre(content(stackOf(f.scene)));
    f.ptr(PointerAction::Move, c);
    f.ptr(PointerAction::Down, c);
    f.ptr(PointerAction::Up, c);
    f.ctx.update(0);
    CHECK(&stackOf(f.inspector) == &stackOf(f.scene));
    CHECK(holds(f.plat.destroyed, fid));
}

TEST_CASE("without window positions a tab released outside its float enters the pick mode") {
    Fixture f(false);
    f.plat.caps = {};  // caps none, no origins, multiple windows (Wayland-like)
    wb::Window& fw = f.tearOff(f.inspector);
    const wb::WindowId fid = fw.id();
    const std::size_t created = f.plat.created.size();
    f.startDrag(f.inspector);
    f.dropIn(fw, {500, 300});  // outside the 320 x 240 float
    CHECK(f.ctx.dragActive());
    CHECK(f.ctx.dragSticky());
    CHECK(f.plat.created.size() == created);
    CHECK(f.inspector.window() == &fw);
    CHECK(f.space.frames().empty());
    const Vec2 c = centre(content(stackOf(f.scene)));
    f.ptr(PointerAction::Move, c);
    wb::detail::DockDropOverlay* o = wb::detail::DockDropOverlay::of(f.win);
    REQUIRE(o != nullptr);
    CHECK(o->preview() == content(stackOf(f.scene)));
    f.ptr(PointerAction::Down, c);
    f.ptr(PointerAction::Up, c);
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(&stackOf(f.inspector) == &stackOf(f.scene));
    CHECK(holds(f.plat.destroyed, fid));
    CHECK(f.plat.created.size() == created);
}

TEST_CASE("without window positions the float's tab strip dragged out enters the pick mode and docks the whole stack") {
    Fixture f(false);
    f.plat.caps = {};  // caps none, no origins, multiple windows (Wayland-like)
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
    f.ctx.update(0);
    DockStack& s = stackOf(f.inspector);
    REQUIRE(&stackOf(h) == &s);
    s.setCurrent(s.indexOfPage(h));
    f.ctx.update(1);
    const Vec2 q = stripPoint(s);
    f.ptrIn(fw, PointerAction::Down, q);
    f.ptrIn(fw, PointerAction::Move, {q.x, q.y + 40});
    REQUIRE(f.ctx.dragActive());
    f.dropIn(fw, {500, 300});
    REQUIRE(f.ctx.dragSticky());
    const Vec2 c = centre(content(stackOf(f.scene)));
    f.ptr(PointerAction::Move, c);
    f.ptr(PointerAction::Down, c);
    f.ptr(PointerAction::Up, c);
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    DockStack& to = stackOf(f.scene);
    REQUIRE(&stackOf(f.inspector) == &to);
    REQUIRE(&stackOf(h) == &to);
    CHECK(to.indexOfPage(f.inspector) + 1 == to.indexOfPage(h));
    CHECK(to.currentPanel() == &h);
    CHECK(f.space.floatWindows().empty());
}

TEST_CASE("a click on no target in the pick mode creates no frame or window") {
    Fixture f(false);
    f.plat.caps = {};  // caps none, no origins, multiple windows (Wayland-like)
    wb::Window& fw = f.tearOff(f.inspector);
    const std::string before = f.layoutText();
    const std::size_t created = f.plat.created.size();
    f.startDrag(f.inspector);
    f.dropIn(fw, {500, 300});
    REQUIRE(f.ctx.dragSticky());
    f.ptr(PointerAction::Move, {500, 10});  // the main window's header
    f.ptr(PointerAction::Down, {500, 10});
    f.ptr(PointerAction::Up, {500, 10});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.layoutText() == before);
    CHECK(f.space.frames().empty());
    CHECK(f.plat.created.size() == created);
    CHECK(f.inspector.window() == &fw);
    CHECK(alive(f.ctx, &fw));
}

TEST_CASE("Dock Back from an OS float returns the panel and closes the emptied window") {
    Fixture f;
    wb::Window& fw = f.tearOff(f.inspector);
    const wb::WindowId fid = fw.id();
    f.menuAction(f.inspector, "Dock Back");
    f.ctx.update(0);
    CHECK_FALSE(f.inspector.isFloating());
    CHECK(f.inMainTree(f.inspector));
    CHECK(f.inspector.window() == &f.win);
    CHECK(holds(f.plat.destroyed, fid));
    CHECK_FALSE(alive(f.ctx, &fw));
    CHECK(f.space.floatWindows().empty());
}

TEST_CASE("dragging the only tab of an OS float out over no target moves its window to the release point") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);  // desktop (1180, 288)
    const wb::WindowId fid = fw.id();
    const std::size_t created = f.plat.created.size();
    SUBCASE("a single tab") { f.startDrag(f.inspector); }
    SUBCASE("the whole tab strip of a two-panel float") {
        REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
        f.ctx.update(0);
        REQUIRE(h.window() == &fw);
        const Vec2 q = stripPoint(stackOf(f.inspector));
        f.ctx.update(1);
        f.ptrIn(fw, PointerAction::Down, q);
        f.ptrIn(fw, PointerAction::Move, {q.x, q.y + 40});
        REQUIRE(f.ctx.dragActive());
    }
    f.plat.moves.clear();
    // Released at desktop (2000, 900): outside every window.
    f.dropIn(fw, {2000 - 1180, 900 - 288});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    // The same window, moved to the release point minus the grab offset; nothing re-created.
    CHECK(f.inspector.window() == &fw);
    CHECK(alive(f.ctx, &fw));
    CHECK_FALSE(holds(f.plat.destroyed, fid));
    std::size_t normal = 0;
    for (std::size_t i = created; i < f.plat.createdDescs.size(); ++i)
        if (f.plat.createdDescs[i].kind == wb::WindowKind::Normal) ++normal;
    CHECK(normal == 0);
    REQUIRE_FALSE(f.plat.moves.empty());
    CHECK(f.plat.moves.back() == std::pair<wb::WindowId, Vec2>{fid, Vec2{1980, 888}});
    REQUIRE(f.space.dockLayout().floats.size() == 1);
    const wb::DockFloatState& fl = f.space.dockLayout().floats[0];
    CHECK(fl.osWindow);
    CHECK(fl.desktopPos == std::optional<Vec2>{Vec2{1980, 888}});
    CHECK(fl.rect.w == 320);
    CHECK(fl.rect.h == 240);
    CHECK(f.space.saveLayout().find("desktop=1980,888") != std::string::npos);
}

TEST_CASE("without moving windows a whole OS float dragged over nothing keeps its window where it is") {
    Fixture f;
    wb::Window& fw = f.tearOff(f.inspector);
    f.plat.caps.moveWindows = false;
    f.plat.moves.clear();
    f.startDrag(f.inspector);
    f.dropIn(fw, {2000 - 1180, 900 - 288});
    f.ctx.update(0);
    CHECK(f.inspector.window() == &fw);
    for (const auto& m : f.plat.moves) CHECK(m.first != fw.id());
}

// ---- Final review fixes (2c-2).

TEST_CASE("closing an OS float docks back its non-closable panels and those that refuse, then the window goes") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    DockPanel& project = f.space.addPanel("project", "Project", {"scene", DockSide::Bottom, 0.3f});
    project.setDetachable(true);
    f.ctx.update(0);
    wb::Window& fw = f.tearOff(f.inspector);
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
    REQUIRE(f.space.dockPanel(project, f.inspector, DockSide::Center));
    f.ctx.update(0);
    REQUIRE(h.window() == &fw);
    REQUIRE(project.window() == &fw);
    const wb::WindowId id = fw.id();
    f.inspector.setClosable(false);
    int askedI = 0, askedP = 0, closedI = 0, closedH = 0, closedP = 0;
    f.inspector.setCanClose([&] {
        ++askedI;
        return true;
    });
    project.setCanClose([&] {
        ++askedP;
        return false;
    });
    f.inspector.onClosed([&] { ++closedI; });
    h.onClosed([&] { ++closedH; });
    project.onClosed([&] { ++closedP; });
    CHECK(fw.requestClose());
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(askedI == 0);  // not closable: never asked
    CHECK(askedP == 1);
    CHECK(closedH == 1);
    CHECK_FALSE(h.isOpen());
    CHECK(closedI == 0);
    CHECK(closedP == 0);
    CHECK(f.inMainTree(f.inspector));
    CHECK(f.inMainTree(project));
    CHECK(f.inspector.window() == &f.win);
    CHECK(project.window() == &f.win);
    CHECK(holds(f.plat.destroyed, id));
    CHECK(f.ctx.windows().size() == 1);
    CHECK(f.space.floatWindows().empty());
    CHECK(f.space.dockLayout().floats.empty());
}

TEST_CASE("a Leave a sticky drag takes still clears the hover of the window it leaves") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Right));
    f.ctx.update(0);
    REQUIRE(h.window() == &fw);
    auto& tf = f.inspector.add<wb::TextField>();
    tf.setTooltip("Name");
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.space.beginDockTo(h));
    // Across the float's text field and out of the float, into the main window, and a click on
    // the Scene stack: the float loses Hierarchy and lays out again.
    const Vec2 over = centre(tf.bounds());
    f.ptrIn(fw, PointerAction::Move, over);
    f.ptrIn(fw, PointerAction::Leave, over);
    const Vec2 c = centre(content(stackOf(f.scene)));
    f.ptr(PointerAction::Move, c);
    f.ptr(PointerAction::Down, c);
    f.ptr(PointerAction::Up, c);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE_FALSE(f.ctx.dragActive());
    REQUIRE(h.window() == &f.win);
    REQUIRE(f.inspector.window() == &fw);
    f.ctx.update(1);  // past the tooltip delay
    f.ctx.update(0);
    CHECK((tf.state() & wb::WidgetState::Hovered) == 0);
    CHECK(f.plat.cursor != Cursor::IBeam);
    std::size_t tips = 0;
    for (const auto& w : fw.overlay().children()) tips += w->typeName() == "Tooltip";
    CHECK(tips == 0);
}

TEST_CASE("destroying an OS float window directly parks its panels as closed") {
    Fixture f;
    DockPanel& h = f.addHierarchy();
    wb::Window& fw = f.tearOff(f.inspector);
    REQUIRE(f.space.dockPanel(h, f.inspector, DockSide::Center));
    f.ctx.update(0);
    REQUIRE(h.window() == &fw);
    auto& tf = f.inspector.add<wb::TextField>();
    f.ctx.update(0);
    DockPanel& held = f.inspector;  // a host's reference, as the editor shell's Window menu keeps
    bool gone = false;
    int closedI = 0, closedH = 0, asked = 0;
    held.destroyed.connect([&] { gone = true; });
    held.setCanClose([&] {
        ++asked;
        return false;
    });
    held.onClosed([&] { ++closedI; });
    h.onClosed([&] { ++closedH; });
    SUBCASE("outside a dispatch") { f.ctx.destroyWindow(fw); }
    SUBCASE("inside a dispatch") {
        wb::Context::DispatchGuard guard(f.ctx);
        f.ctx.destroyWindow(fw);
    }
    CHECK_FALSE(gone);
    CHECK(f.space.panel("inspector") == &held);
    CHECK(f.space.panel("hierarchy") == &h);
    CHECK_FALSE(held.isOpen());
    CHECK_FALSE(h.isOpen());
    CHECK(f.ctx.windows().size() == 1);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(asked == 0);  // the window is already gone: nothing to refuse
    CHECK(closedI == 1);
    CHECK(closedH == 1);
    CHECK(f.space.floatWindows().empty());
    CHECK(f.space.dockLayout().floats.empty());
    // The reference is still good: showing it brings the panel back into the main window.
    REQUIRE(f.space.showPanel(held));
    f.ctx.update(0);
    CHECK(held.isOpen());
    CHECK(held.window() == &f.win);
    CHECK(tf.window() == &f.win);
    held.activate();
    f.ctx.update(0);
    CHECK(f.space.activePanel() == &held);
}

TEST_CASE("a platform swapped for another with multiple windows puts the OS floats where they were") {
    Fixture f;
    wb::Window& fw = f.tearOff(f.inspector);
    const wb::WindowId id = fw.id();
    const Vec2 at = f.plat.origins[id];
    wb::test::FakePlatform other;
    other.caps = f.plat.caps;
    other.origins[f.win.id()] = {0, 0};
    other.sizes[f.win.id()] = {1000, 700};
    f.ctx.setPlatform(&other);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.inspector.window() == &fw);
    bool moved = false;
    for (const auto& m : other.moves) moved = moved || (m.first == id && m.second.x == at.x && m.second.y == at.y);
    CHECK(moved);
    f.ctx.setPlatform(&f.plat);
}

TEST_CASE("a preview window is not re-created on a platform without preview windows") {
    Fixture f;
    f.startDrag(f.inspector);
    f.ptr(PointerAction::Move, {1200, 300});
    REQUIRE(previewLeft(f.ctx));
    wb::test::FakePlatform other;
    other.caps = f.plat.caps;
    other.caps.previewWindows = false;
    other.origins[f.win.id()] = {0, 0};
    other.sizes[f.win.id()] = {1000, 700};
    f.ctx.setPlatform(&other);
    for (const wb::WindowDesc& d : other.createdDescs) CHECK(d.kind != wb::WindowKind::Preview);
    CHECK_FALSE(previewLeft(f.ctx));
    f.ctx.cancelDrag();
    f.ctx.setPlatform(&f.plat);
}

TEST_CASE("a restored OS float whose window cannot be created keeps os and desktop for the next save") {
    Fixture f;
    f.tearOff(f.inspector);
    const std::string saved = f.space.saveLayout();
    REQUIRE(saved.find("os desktop=1180,288") != std::string::npos);
    REQUIRE(f.space.closePanel(f.inspector));
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.space.floatWindows().empty());
    f.plat.throwOnCreate = true;
    REQUIRE(f.space.restoreLayout(saved));
    f.ctx.update(0);
    f.plat.throwOnCreate = false;
    f.ctx.update(0);
    // A frame for this session.
    CHECK(f.space.frames().size() == 1);
    CHECK(f.inspector.window() == &f.win);
    CHECK(f.space.floatWindows().empty());
    REQUIRE(f.space.dockLayout().floats.size() == 1);
    CHECK(f.space.dockLayout().floats[0].osWindow);
    CHECK(f.space.saveLayout().find("os desktop=1180,288") != std::string::npos);
    // Later changes do not retry the window in this session.
    f.addHierarchy();
    f.ctx.update(0);
    CHECK(f.space.floatWindows().empty());
    CHECK(f.space.frames().size() == 1);
    // A later restore shows it in an OS window again.
    REQUIRE(f.space.restoreLayout(saved));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.space.floatWindows().size() == 1);
    CHECK(f.inspector.window() != &f.win);
}
