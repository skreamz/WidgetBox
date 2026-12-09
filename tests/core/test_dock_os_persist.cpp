#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/text_field.hpp"

namespace {

using wb::DockPanel;
using wb::DockSide;
using wb::DockSpace;
using wb::Rect;
using wb::Size;
using wb::Vec2;

bool holds(const std::vector<wb::WindowId>& v, wb::WindowId id) {
    return std::find(v.begin(), v.end(), id) != v.end();
}

bool alive(const wb::Context& ctx, const wb::Window* w) {
    const auto ws = ctx.windows();
    return std::find(ws.begin(), ws.end(), w) != ws.end();
}

// A layout of scene in the main area and the inspector in an OS float at `floatLine` (the
// "float ..." line without its newline).
std::string withFloat(std::string_view floatLine) {
    std::string s = "dock 1\nmain\n  tabs current=scene\n    panel scene\n";
    s += floatLine;
    s += "\n  tabs current=inspector\n    panel inspector\n";
    return s;
}

// A 1000 x 700 main window at desktop (0, 0) whose root holds a DockSpace with scene and the
// detachable inspector (Right 0.25). The platform has multiple windows (unless `multi` is false),
// window positions, moves, raising and two displays: (0, 0, 1920, 1080) and (1920, 0, 2560, 1440).
struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    DockSpace& space;
    DockPanel& scene;
    DockPanel& inspector;

    explicit Fixture(bool multi = true)
        : win(ctx.createWindow({.size = {1000, 700}})), space(win.root().add<DockSpace>()),
          scene(space.addPanel("scene", "Scene")),
          inspector(space.addPanel("inspector", "Inspector", {"scene", DockSide::Right, 0.25f})) {
        inspector.setDetachable(true);
        plat.multi = multi;
        plat.caps.windowPositions = true;
        plat.caps.moveWindows = true;
        plat.caps.raiseWindows = true;
        plat.caps.displays = true;
        plat.displayRects = {Rect{0, 0, 1920, 1080}, Rect{1920, 0, 2560, 1440}};
        plat.origins[win.id()] = {0, 0};
        plat.sizes[win.id()] = {1000, 700};
        ctx.setPlatform(&plat);
        ctx.update(0);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    // The desc the platform created window w with.
    const wb::WindowDesc& descOf(const wb::Window& w) const {
        const auto it = std::find(plat.created.begin(), plat.created.end(), w.id());
        REQUIRE(it != plat.created.end());
        return plat.createdDescs[static_cast<std::size_t>(it - plat.created.begin())];
    }
    // The OS window p floats in, with its position recorded on the platform (its desktopPos, as
    // a real platform would report it; none when the platform placed it).
    wb::Window& osWindowOf(const DockPanel& p) {
        wb::Window* w = p.window();
        REQUIRE(w != nullptr);
        REQUIRE(w != &win);
        const wb::WindowDesc& d = descOf(*w);
        if (d.desktopPos) plat.origins[w->id()] = *d.desktopPos;
        plat.sizes[w->id()] = d.size;
        ctx.update(0);
        return *w;
    }
    void restore(const std::string& text) {
        std::vector<wb::DockParseError> errors;
        REQUIRE(space.restoreLayout(text, &errors));
        CHECK(errors.empty());
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("saveLayout writes OS floats with their position, size and desktop point") {
    Fixture f;
    REQUIRE(f.space.floatPanel(f.inspector, {2100, 200, 400, 500}));
    f.ctx.update(0);
    f.osWindowOf(f.inspector);
    CHECK(f.space.saveLayout() == withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
}

TEST_CASE("saveLayout writes an OS float where the user moved and resized it") {
    Fixture f;
    f.plat.origins[f.win.id()] = {100, 50};
    REQUIRE(f.space.floatPanel(f.inspector, {2000, 150, 400, 500}));
    f.ctx.update(0);
    wb::Window& fw = f.osWindowOf(f.inspector);
    REQUIRE(f.descOf(fw).desktopPos == std::optional<Vec2>{Vec2{2100, 200}});
    // The user moves and resizes it through the OS.
    f.plat.origins[fw.id()] = {2300, 400};
    fw.resize({450, 520});
    f.ctx.update(0);
    SUBCASE("at user scale 1") {
        CHECK(f.space.saveLayout() == withFloat("float x=2200 y=350 w=450 h=520 os desktop=2300,400"));
    }
    SUBCASE("at user scale 2 the size and position are in layout units") {
        f.ctx.setUserScale(2);
        f.ctx.update(0);
        CHECK(f.space.saveLayout() == withFloat("float x=1100 y=175 w=225 h=260 os desktop=2300,400"));
    }
}

TEST_CASE("saveLayout writes an OS float without window positions at 0, 0 and no desktop point") {
    Fixture f;
    f.plat.origins.clear();
    f.plat.caps.windowPositions = false;
    f.plat.caps.moveWindows = false;
    REQUIRE(f.space.floatPanel(f.inspector, {300, 200, 400, 500}));
    f.ctx.update(0);
    wb::Window& fw = f.osWindowOf(f.inspector);
    CHECK_FALSE(f.descOf(fw).desktopPos.has_value());
    CHECK(f.space.saveLayout() == withFloat("float x=0 y=0 w=400 h=500 os"));
}

TEST_CASE("restoreLayout re-creates OS floats at their desktop positions") {
    Fixture f;
    f.restore(withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
    wb::Window* fw = f.inspector.window();
    REQUIRE(fw != nullptr);
    REQUIRE(fw != &f.win);
    const wb::WindowDesc& d = f.descOf(*fw);
    CHECK(d.detached);
    CHECK(d.kind == wb::WindowKind::Normal);
    CHECK(d.desktopPos == std::optional<Vec2>{Vec2{2100, 200}});
    CHECK(d.size == Size{400, 500});
    CHECK(f.space.floatWindows() == std::vector<wb::Window*>{fw});
    CHECK(f.space.frames().empty());
    f.osWindowOf(f.inspector);
    CHECK(f.space.saveLayout() == withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
}

TEST_CASE("a float saved on a display that is gone is moved onto the nearest display") {
    Fixture f;
    f.plat.displayRects = {Rect{0, 0, 1920, 1080}};
    SUBCASE("main window at scale 1") {
        f.restore(withFloat("float x=2000 y=100 w=2400 h=1300 os desktop=2000,100"));
        wb::Window* fw = f.inspector.window();
        REQUIRE(fw != nullptr);
        REQUIRE(fw != &f.win);
        const wb::WindowDesc& d = f.descOf(*fw);
        CHECK(d.desktopPos == std::optional<Vec2>{Vec2{32, 32}});
        CHECK(d.size == Size{1856, 1016});
        f.osWindowOf(f.inspector);
        CHECK(f.space.saveLayout() == withFloat("float x=32 y=32 w=1856 h=1016 os desktop=32,32"));
    }
    SUBCASE("main window at scale 2: the strip and the inset are in desktop units") {
        f.plat.scales[f.win.id()] = 2;
        f.restore(withFloat("float x=2000 y=100 w=2400 h=1300 os desktop=4000,100"));
        wb::Window* fw = f.inspector.window();
        REQUIRE(fw != nullptr);
        REQUIRE(fw != &f.win);
        // At the display's top-left plus 32 units (64 desktop units), its size clamped to
        // (1920 - 128) / 2 x (1080 - 128) / 2.
        const wb::WindowDesc& d = f.descOf(*fw);
        CHECK(d.desktopPos == std::optional<Vec2>{Vec2{64, 64}});
        CHECK(d.size == Size{896, 476});
    }
    SUBCASE("main window at scale 2: a strip that meets the display only in desktop units stays") {
        f.plat.scales[f.win.id()] = 2;
        // Its top strip, 400 units wide at desktop (-500, 100), spans -500..300 there.
        f.restore(withFloat("float x=0 y=50 w=400 h=300 os desktop=-500,100"));
        wb::Window* fw = f.inspector.window();
        REQUIRE(fw != nullptr);
        REQUIRE(fw != &f.win);
        CHECK(f.descOf(*fw).desktopPos == std::optional<Vec2>{Vec2{-500, 100}});
        CHECK(f.descOf(*fw).size == Size{400, 300});
    }
}

TEST_CASE("a float on a second display with another scale restores at its desktop position") {
    Fixture f;
    f.restore(withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
    wb::Window* fw = f.inspector.window();
    REQUIRE(fw != nullptr);
    REQUIRE(fw != &f.win);
    const wb::WindowDesc& d = f.descOf(*fw);
    CHECK(d.desktopPos == std::optional<Vec2>{Vec2{2100, 200}});
    CHECK(d.size == Size{400, 500});  // logical units, as saved: the display's scale is the platform's
    // The platform reports the window at scale 2 on that display: it saves back unchanged.
    f.plat.scales[fw->id()] = 2;
    f.osWindowOf(f.inspector);
    CHECK(f.space.saveLayout() == withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
}

TEST_CASE("without moveWindows the platform places restored windows") {
    Fixture f;
    f.plat.caps.moveWindows = false;
    f.restore(withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
    wb::Window* fw = f.inspector.window();
    REQUIRE(fw != nullptr);
    REQUIRE(fw != &f.win);
    CHECK_FALSE(f.descOf(*fw).desktopPos.has_value());
    CHECK(f.descOf(*fw).size == Size{400, 500});
}

TEST_CASE("without displays restored OS floats are placed as saved") {
    Fixture f;
    f.plat.caps.displays = false;
    f.plat.displayRects = {Rect{0, 0, 1920, 1080}};
    f.restore(withFloat("float x=4000 y=100 w=400 h=500 os desktop=4000,100"));
    wb::Window* fw = f.inspector.window();
    REQUIRE(fw != nullptr);
    CHECK(f.descOf(*fw).desktopPos == std::optional<Vec2>{Vec2{4000, 100}});
}

TEST_CASE("without multiple windows OS floats restore as frames inside the window") {
    Fixture f(false);
    SUBCASE("inside the window") {
        const std::string text = withFloat("float x=300 y=100 w=400 h=300 os desktop=2100,200");
        f.restore(text);
        CHECK(f.plat.created.empty());
        CHECK(f.space.floatWindows().empty());
        REQUIRE(f.space.frames().size() == 1);
        CHECK(f.space.frames()[0]->frameRect() == Rect{300, 100, 400, 300});
        CHECK(f.inspector.window() == &f.win);
        CHECK(f.space.saveLayout() == text);
    }
    SUBCASE("outside the window: clamped") {
        f.restore(withFloat("float x=2100 y=200 w=400 h=300 os desktop=2100,200"));
        CHECK(f.plat.created.empty());
        REQUIRE(f.space.frames().size() == 1);
        const Rect r = f.space.frames()[0]->frameRect();
        CHECK(r.x == 1000 - wb::DockFrame::kKeepVisible);
        CHECK(r.y == 200);
        CHECK(f.space.saveLayout() == withFloat("float x=968 y=200 w=400 h=300 os desktop=2100,200"));
    }
}

TEST_CASE("restoring the same layout again keeps the same OS windows") {
    Fixture f;
    f.restore(withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
    wb::Window& fw = f.osWindowOf(f.inspector);
    const std::string text = f.space.saveLayout();
    const std::size_t created = f.plat.created.size(), destroyed = f.plat.destroyed.size();
    f.plat.moves.clear();
    f.restore(text);
    f.restore(text);
    CHECK(f.plat.created.size() == created);
    CHECK(f.plat.destroyed.size() == destroyed);
    CHECK(f.plat.moves.empty());
    CHECK(f.inspector.window() == &fw);
    CHECK(f.space.floatWindows() == std::vector<wb::Window*>{&fw});
    CHECK(f.space.saveLayout() == text);
}

TEST_CASE("restoring a kept OS float at another desktop point moves its window there") {
    Fixture f;
    f.restore(withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
    wb::Window& fw = f.osWindowOf(f.inspector);
    const std::size_t created = f.plat.created.size();
    f.plat.moves.clear();
    f.restore(withFloat("float x=2300 y=300 w=400 h=500 os desktop=2300,300"));
    CHECK(f.plat.created.size() == created);
    CHECK(f.inspector.window() == &fw);
    REQUIRE(f.plat.moves.size() == 1);
    CHECK(f.plat.moves[0] == std::pair<wb::WindowId, Vec2>{fw.id(), Vec2{2300, 300}});
    CHECK(f.space.saveLayout() == withFloat("float x=2300 y=300 w=400 h=500 os desktop=2300,300"));
}

TEST_CASE("restoring a layout without a float closes that float's window and its panels follow the layout") {
    Fixture f;
    f.restore(withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
    wb::Window& fw = f.osWindowOf(f.inspector);
    const wb::WindowId fid = fw.id();
    SUBCASE("docked in the main area") {
        f.restore("dock 1\nmain\n  split horizontal 0.7500 0.2500\n    tabs current=scene\n      panel scene\n"
                  "    tabs current=inspector\n      panel inspector\n");
        CHECK(f.inspector.window() == &f.win);
        const auto loc = wb::findDockPanel(f.space.dockLayout(), "inspector");
        REQUIRE(loc);
        CHECK_FALSE(loc->floatIndex);
    }
    SUBCASE("not named: closed") {
        int closed = 0;
        f.inspector.closed.connect([&] { ++closed; });
        f.restore("dock 1\nmain\n  tabs current=scene\n    panel scene\n");
        CHECK(closed == 1);
        CHECK(f.space.dockLayout().closed == std::vector<std::string>{"inspector"});
        CHECK(f.inspector.window() == &f.win);  // parked
    }
    f.ctx.update(0);
    CHECK(f.space.floatWindows().empty());
    CHECK(holds(f.plat.destroyed, fid));
    CHECK_FALSE(alive(f.ctx, &fw));
}

TEST_CASE("a platform without multiple windows swapped in shows OS floats as frames at the next update") {
    wb::test::FakePlatform single;  // outlives the fixture's Context
    single.multi = false;
    Fixture f;
    REQUIRE(f.space.floatPanel(f.inspector, {300, 100, 400, 300}));
    f.ctx.update(0);
    wb::Window& fw = f.osWindowOf(f.inspector);
    REQUIRE(f.space.floatWindows().size() == 1);
    f.ctx.setPlatform(&single);
    f.ctx.update(0);
    CHECK(f.space.floatWindows().empty());
    REQUIRE(f.space.frames().size() == 1);
    CHECK(f.inspector.window() == &f.win);
    f.ctx.update(0);
    CHECK_FALSE(alive(f.ctx, &fw));
    // The float stays an OS float in the layout: the multi-window platform shows it in a window
    // again.
    CHECK(f.space.dockLayout().floats.at(0).osWindow);
    f.ctx.setPlatform(&f.plat);
    f.ctx.update(0);
    CHECK(f.space.frames().empty());
    REQUIRE(f.space.floatWindows().size() == 1);
    CHECK(f.inspector.window() == f.space.floatWindows()[0]);
}

TEST_CASE("an OS float the user moved shows its frame at the moved point after a swap to one window") {
    wb::test::FakePlatform single;  // outlives the fixture's Context
    single.multi = false;
    Fixture f;
    REQUIRE(f.space.floatPanel(f.inspector, {300, 100, 400, 300}));
    f.ctx.update(0);
    wb::Window& fw = f.osWindowOf(f.inspector);
    // The user moves it through the OS (partly past the main window's right edge) and resizes it.
    f.plat.origins[fw.id()] = {2600, 400};
    fw.resize({450, 320});
    f.ctx.update(0);
    f.ctx.setPlatform(&single);
    f.ctx.update(0);
    REQUIRE(f.space.frames().size() == 1);
    // At the moved point, clamped into the window as a frame is.
    CHECK(f.space.frames()[0]->frameRect() == Rect{1000 - wb::DockFrame::kKeepVisible, 400, 450, 320});
    const wb::DockFloatState& fl = f.space.dockLayout().floats.at(0);
    CHECK(fl.osWindow);
    CHECK(fl.desktopPos == std::optional<Vec2>{Vec2{2600, 400}});
}

TEST_CASE("a float moved onto another display on restore gets its x, y from the new desktop point") {
    Fixture f;
    f.plat.origins[f.win.id()] = {100, 50};
    f.plat.displayRects = {Rect{0, 0, 1920, 1080}};
    f.restore(withFloat("float x=1900 y=50 w=400 h=300 os desktop=4000,100"));
    const wb::DockFloatState& fl = f.space.dockLayout().floats.at(0);
    CHECK(fl.desktopPos == std::optional<Vec2>{Vec2{32, 32}});
    CHECK(fl.rect == Rect{-68, -18, 400, 300});
}

TEST_CASE("a window the restore keeps takes the restored size") {
    Fixture f;
    f.restore(withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200"));
    wb::Window& fw = f.osWindowOf(f.inspector);
    const std::size_t created = f.plat.created.size();
    SUBCASE("at window scale 1") {
        f.restore(withFloat("float x=2100 y=200 w=600 h=300 os desktop=2100,200"));
        REQUIRE_FALSE(f.plat.rects.empty());
        CHECK(f.plat.rects.back() == std::pair<wb::WindowId, Rect>{fw.id(), Rect{2100, 200, 600, 300}});
    }
    SUBCASE("at window scale 2 its point is in its screen logical units") {
        f.plat.scales[fw.id()] = 2;
        f.restore(withFloat("float x=2100 y=200 w=600 h=300 os desktop=2100,200"));
        REQUIRE_FALSE(f.plat.rects.empty());
        CHECK(f.plat.rects.back() == std::pair<wb::WindowId, Rect>{fw.id(), Rect{1050, 100, 600, 300}});
    }
    CHECK(f.plat.created.size() == created);
    CHECK(f.inspector.window() == &fw);
    CHECK(fw.size() == Size{600, 300});
    CHECK(f.space.saveLayout() == withFloat("float x=2100 y=200 w=600 h=300 os desktop=2100,200"));
}

TEST_CASE("a window the restore keeps on a display that is gone is resized to the clamp") {
    Fixture f;
    const std::string text = withFloat("float x=2000 y=100 w=2400 h=1300 os desktop=2000,100");
    f.restore(text);
    wb::Window& fw = f.osWindowOf(f.inspector);
    REQUIRE(fw.size() == Size{2400, 1300});
    const std::size_t created = f.plat.created.size();
    f.plat.displayRects = {Rect{0, 0, 1920, 1080}};
    f.restore(text);
    CHECK(f.plat.created.size() == created);
    CHECK(f.inspector.window() == &fw);
    REQUIRE_FALSE(f.plat.rects.empty());
    CHECK(f.plat.rects.back() == std::pair<wb::WindowId, Rect>{fw.id(), Rect{32, 32, 1856, 1016}});
    CHECK(fw.size() == Size{1856, 1016});
}

TEST_CASE("a restore run during a reconcile moves the kept window at the next update") {
    Fixture f;
    DockPanel& game = f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    wb::TextField& sceneField = f.scene.add<wb::TextField>();
    wb::TextField& gameField = game.add<wb::TextField>();
    f.restore("dock 1\nmain\n  tabs current=scene\n    panel scene\n    panel game\n"
              "float x=2100 y=200 w=400 h=500 os desktop=2100,200\n  tabs current=inspector\n    panel inspector\n");
    wb::Window& fw = f.osWindowOf(f.inspector);
    sceneField.focus();
    f.ctx.update(0);
    REQUIRE(f.win.focusedWidget() == &sceneField);
    // Closing scene moves focus to game's field inside the reconcile; its handler restores.
    bool restored = false;
    gameField.focused.connect([&] {
        if (std::exchange(restored, true)) return;
        CHECK(f.space.restoreLayout("dock 1\nmain\n  tabs current=game\n    panel game\n"
                                    "float x=2300 y=300 w=400 h=500 os desktop=2300,300\n"
                                    "  tabs current=inspector\n    panel inspector\n"
                                    "closed scene\n"));
    });
    f.plat.moves.clear();
    REQUIRE(f.space.closePanel(f.scene));
    f.ctx.update(0);
    REQUIRE(restored);
    CHECK(f.inspector.window() == &fw);
    REQUIRE_FALSE(f.plat.moves.empty());
    CHECK(f.plat.moves.back() == std::pair<wb::WindowId, Vec2>{fw.id(), Vec2{2300, 300}});
}

TEST_CASE("an OS float holding a panel that is not detachable restores as a frame") {
    Fixture f;
    f.inspector.setDetachable(false);
    const std::string text = withFloat("float x=300 y=100 w=400 h=300 os desktop=2100,200");
    f.restore(text);
    CHECK(f.plat.created.empty());
    CHECK(f.space.floatWindows().empty());
    REQUIRE(f.space.frames().size() == 1);
    CHECK(f.inspector.window() == &f.win);
    CHECK(f.space.saveLayout() == text);
}

TEST_CASE("a kept window whose origin rounds to the restored desktop point is not moved") {
    Fixture f;
    const std::string text = withFloat("float x=2100 y=200 w=400 h=500 os desktop=2100,200");
    f.restore(text);
    wb::Window& fw = f.osWindowOf(f.inspector);
    f.plat.origins[fw.id()] = {2100.4f, 199.6f};
    f.plat.moves.clear();
    f.restore(text);
    CHECK(f.plat.moves.empty());
    CHECK(f.inspector.window() == &fw);
}
