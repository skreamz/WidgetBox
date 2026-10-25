#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::DockFrame;
using wb::DockPanel;
using wb::DockSide;
using wb::DockSpace;
using wb::DockStack;
using wb::Rect;
using Strings = std::vector<std::string>;

// The golden layout of test_dock_layout.cpp: hierarchy | (scene, game over console) | inspector,
// a profiler float and a closed animator.
constexpr std::string_view kGolden =
    "dock 1\n"
    "main\n"
    "  split horizontal 0.2000 0.6000 0.2000\n"
    "    tabs current=hierarchy\n"
    "      panel hierarchy\n"
    "    split vertical 0.7000 0.3000\n"
    "      tabs current=scene\n"
    "        panel scene\n"
    "        panel game\n"
    "      tabs current=console\n"
    "        panel console\n"
    "    tabs current=inspector\n"
    "      panel inspector\n"
    "float x=820 y=120 w=360 h=480\n"
    "  tabs current=profiler\n"
    "    panel profiler\n"
    "closed animator\n";

const Strings kIds = {"hierarchy", "scene", "game", "console", "inspector", "profiler", "animator"};

template <class T>
void collect(const wb::Widget& w, std::vector<T*>& out) {
    if (auto* t = dynamic_cast<T*>(const_cast<wb::Widget*>(&w))) out.push_back(t);
    for (const auto& c : w.children()) collect(*c, out);
}

std::vector<wb::Splitter*> dockSplitters(const wb::Widget& root) {
    std::vector<wb::Splitter*> all, out;
    collect(root, all);
    for (wb::Splitter* sp : all)
        if (sp->tag() == "dock") out.push_back(sp);
    return out;
}

DockStack* stackOfPanel(const DockPanel& p) { return dynamic_cast<DockStack*>(p.parent()); }

// A window (1280 x 800 by default) whose root holds a DockSpace.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    DockSpace& space;
    int changes = 0;

    explicit Fixture(wb::Size size = {1280, 800})
        : win(ctx.createWindow({.size = size})), space(win.root().add<DockSpace>()) {
        space.onLayoutChanged([this] { ++changes; });
        ctx.update(0);
    }
    // Registers every golden panel (all in one stack).
    void addAll() {
        for (const auto& id : kIds) space.addPanel(id, id);
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("saveLayout writes the documented format") {
    Fixture f;
    DockPanel& hierarchy = f.space.addPanel("hierarchy", "Hierarchy");
    DockPanel& scene = f.space.addPanel("scene", "Scene", {"hierarchy", DockSide::Right, 0.8f});
    DockPanel& inspector = f.space.addPanel("inspector", "Inspector");
    REQUIRE(f.space.dockPanel(inspector, scene, DockSide::Right, 0.25f));
    DockPanel& console = f.space.addPanel("console", "Console");
    REQUIRE(f.space.dockPanel(console, scene, DockSide::Bottom, 0.3f));
    f.space.addPanel("game", "Game", {"scene", DockSide::Center});
    DockPanel& profiler = f.space.addPanel("profiler", "Profiler");
    REQUIRE(f.space.floatPanel(profiler, {820, 120, 360, 480}));
    DockPanel& animator = f.space.addPanel("animator", "Animator");
    REQUIRE(animator.close());
    f.ctx.update(0);
    f.ctx.update(0);
    (void)hierarchy;
    CHECK(f.space.saveLayout() == kGolden);
}

TEST_CASE("restoreLayout rebuilds splits, tabs, current, frames and weights") {
    Fixture f;
    f.addAll();
    f.changes = 0;
    std::vector<wb::DockParseError> errors;
    REQUIRE(f.space.restoreLayout(kGolden, &errors));
    CHECK(errors.empty());
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.changes == 1);
    CHECK(f.space.saveLayout() == kGolden);
    // The widgets follow: three stacks in the main area, the profiler in a frame, animator closed.
    CHECK(f.space.stacks().size() == 4);
    REQUIRE(f.space.frames().size() == 1);
    CHECK(f.space.frames()[0]->frameRect() == Rect{820, 120, 360, 480});
    CHECK(f.space.panel("profiler")->isFloating());
    CHECK_FALSE(f.space.panel("animator")->isOpen());
    DockStack* sceneStack = stackOfPanel(*f.space.panel("scene"));
    REQUIRE(sceneStack != nullptr);
    CHECK(sceneStack == stackOfPanel(*f.space.panel("game")));
    CHECK(sceneStack->currentPanel() == f.space.panel("scene"));
    const auto splitters = dockSplitters(f.space);
    REQUIRE(splitters.size() == 2);
    // The horizontal splitter's panes follow the weights 0.2 0.6 0.2.
    const std::vector<float> sizes = splitters[0]->sizes();
    REQUIRE(sizes.size() == 3);
    CHECK(sizes[0] == doctest::Approx(sizes[2]).epsilon(0.02));
    CHECK(sizes[1] == doctest::Approx(sizes[0] * 3).epsilon(0.02));
}

TEST_CASE("an unknown panel id is kept as a placeholder and a later addPanel lands there") {
    Fixture f;
    f.space.addPanel("scene", "Scene");
    f.space.addPanel("console", "Console");
    f.ctx.update(0);
    constexpr std::string_view text = "dock 1\n"
                                      "main\n"
                                      "  split horizontal 0.5000 0.5000\n"
                                      "    tabs current=scene\n"
                                      "      panel scene\n"
                                      "      panel ghost state=boo\n"
                                      "    tabs current=console\n"
                                      "      panel console\n";
    REQUIRE(f.space.restoreLayout(text));
    f.ctx.update(0);
    CHECK(f.space.saveLayout() == text);
    CHECK(f.space.panel("ghost") == nullptr);
    CHECK(stackOfPanel(*f.space.panel("scene"))->pageCount() == 1);
    // A later addPanel lands at the placeholder's place, ignoring its placement.
    std::string restored;
    DockPanel& ghost = f.space.addPanel("ghost", "Ghost", {"console", DockSide::Bottom});
    ghost.setStateSaver([] { return std::string("again"); }, [&](std::string_view s) { restored = s; });
    f.ctx.update(0);
    CHECK(stackOfPanel(ghost) == stackOfPanel(*f.space.panel("scene")));
    CHECK(stackOfPanel(ghost)->indexOfPage(ghost) == 1);
    CHECK(f.space.saveLayout().find("      panel ghost state=again\n") != std::string::npos);
    // forgetPanel drops a placeholder and its state.
    REQUIRE(f.space.restoreLayout("dock 1\nmain\n  tabs\n    panel scene\n    panel console\n    panel ghost\n"
                                  "closed phantom state=x\n"));
    f.ctx.update(0);
    CHECK(f.space.saveLayout().find("closed phantom state=x\n") != std::string::npos);
    f.space.forgetPanel("phantom");
    CHECK(f.space.saveLayout().find("phantom") == std::string::npos);
}

TEST_CASE("panels the layout does not name are closed and showPanel brings them back at their default placement") {
    Fixture f;
    DockPanel& scene = f.space.addPanel("scene", "Scene");
    DockPanel& console = f.space.addPanel("console", "Console", {"scene", DockSide::Bottom, 0.3f});
    DockPanel& tools = f.space.addPanel("tools", "Tools");
    f.space.setDefaultPlacement("tools", {"scene", DockSide::Left, 0.2f});
    f.ctx.update(0);
    int consoleClosed = 0, toolsClosed = 0, toolsOpened = 0;
    console.onClosed([&] { ++consoleClosed; });
    tools.onClosed([&] { ++toolsClosed; }).onOpened([&] { ++toolsOpened; });
    f.changes = 0;
    REQUIRE(f.space.restoreLayout("dock 1\nmain\n  tabs current=scene\n    panel scene\n"));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.changes == 1);
    CHECK_FALSE(console.isOpen());
    CHECK_FALSE(tools.isOpen());
    CHECK(consoleClosed == 1);
    CHECK(toolsClosed == 1);
    CHECK(f.space.saveLayout() == "dock 1\nmain\n  tabs current=scene\n    panel scene\nclosed console\nclosed tools\n");
    // tools: its default placement (setDefaultPlacement), left of scene.
    REQUIRE(f.space.showPanel(tools));
    f.ctx.update(0);
    CHECK(toolsOpened == 1);
    CHECK(f.space.saveLayout() == "dock 1\nmain\n  split horizontal 0.2000 0.8000\n    tabs current=tools\n"
                                  "      panel tools\n    tabs current=scene\n      panel scene\nclosed console\n");
    // console: the placement addPanel recorded, below scene.
    REQUIRE(f.space.showPanel(console));
    f.ctx.update(0);
    const wb::DockLayout& l = f.space.dockLayout();
    const auto sl = wb::findDockPanel(l, "scene"), cl = wb::findDockPanel(l, "console");
    REQUIRE(sl.has_value());
    REQUIRE(cl.has_value());
    CHECK(sl->stack != cl->stack);
    CHECK(stackOfPanel(console)->bounds().y > stackOfPanel(scene)->bounds().y);
}

TEST_CASE("a malformed layout is refused with line numbers and leaves the current layout") {
    Fixture f;
    f.addAll();
    REQUIRE(f.space.restoreLayout(kGolden));
    f.ctx.update(0);
    f.ctx.update(0);
    f.changes = 0;
    int restorerCalls = 0;
    for (DockPanel* p : f.space.panels())
        p->setStateSaver(nullptr, [&](std::string_view) { ++restorerCalls; });
    const std::vector<DockStack*> stacks = f.space.stacks();
    std::vector<wb::DockParseError> errors;
    CHECK_FALSE(f.space.restoreLayout("dock 1\n"
                                      "main\n"
                                      "  split horizontal 0.5\n"
                                      "    tabs\n"
                                      "      panel scene\n"
                                      "    tabs\n"
                                      "      panel game\n"
                                      "float x=1 y=2 w=oops h=4\n"
                                      "  tabs\n"
                                      "    panel console\n",
                                      &errors));
    std::vector<int> lines;
    for (const auto& e : errors)
        if (!e.warning) lines.push_back(e.line);
    CHECK(lines == std::vector<int>{3, 8});
    f.ctx.update(0);
    CHECK(f.changes == 0);
    CHECK(f.space.saveLayout() == kGolden);
    CHECK(f.space.stacks() == stacks);
    // Garbage and an empty text too.
    CHECK_FALSE(f.space.restoreLayout("\x01\x02 not a layout"));
    CHECK_FALSE(f.space.restoreLayout(""));
    // Every panel with a state, but a bad line: no restorer runs.
    CHECK_FALSE(f.space.restoreLayout("dock 1\nmain\n  tabs\n    panel scene state=a\n    panel game state=b\n"
                                      "float x=1 y=2 w=3\n  tabs\n    panel console state=c\n"));
    f.ctx.update(0);
    CHECK(f.changes == 0);
    CHECK(restorerCalls == 0);
    CHECK(f.space.saveLayout() == kGolden);
}

TEST_CASE("panel state strings round-trip through the saver and restorer") {
    const std::string state = "say \"hi\"\nthen \\ leave";
    std::string text;
    {
        Fixture f;
        DockPanel& scene = f.space.addPanel("scene", "Scene");
        scene.setStateSaver([&] { return state; }, [](std::string_view) {});
        f.space.addPanel("plain", "Plain");
        f.ctx.update(0);
        text = f.space.saveLayout();
        CHECK(text.find("    panel scene state=\"say \\\"hi\\\"\\nthen \\\\ leave\"\n") != std::string::npos);
        CHECK(text.find("    panel plain\n") != std::string::npos);
    }
    Fixture f;
    std::vector<std::string> got;
    int plainCalls = 0;
    f.space.addPanel("scene", "Scene").setStateSaver([] { return std::string(); },
                                                     [&](std::string_view s) { got.emplace_back(s); });
    f.space.addPanel("plain", "Plain").setStateSaver([] { return std::string(); },
                                                     [&](std::string_view) { ++plainCalls; });
    f.ctx.update(0);
    REQUIRE(f.space.restoreLayout(text));
    CHECK(got == Strings{state});
    CHECK(plainCalls == 0);  // no state in the text: its restorer is not called
}

TEST_CASE("a layout saved in a larger window restores frames clamped into a smaller one") {
    std::string text;
    {
        Fixture big({1600, 1000});
        big.addAll();
        REQUIRE(big.space.floatPanel(*big.space.panel("profiler"), {1400, 900, 300, 200}));
        big.ctx.update(0);
        big.ctx.update(0);
        REQUIRE(big.space.frames().size() == 1);
        CHECK(big.space.frames()[0]->frameRect() == Rect{1400, 900, 300, 200});
        text = big.space.saveLayout();
        CHECK(text.find("float x=1400 y=900 w=300 h=200\n") != std::string::npos);
    }
    Fixture f({800, 600});
    f.addAll();
    f.changes = 0;
    REQUIRE(f.space.restoreLayout(text));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.changes == 1);
    REQUIRE(f.space.frames().size() == 1);
    const Rect r = f.space.frames()[0]->frameRect();
    CHECK(r == Rect{800 - DockFrame::kKeepVisible, 600 - DockFrame::kKeepVisible, 300, 200});
    CHECK(f.space.saveLayout().find("float x=768 y=568 w=300 h=200\n") != std::string::npos);
}

TEST_CASE("restore keeps focus on a still-shown panel's focused widget") {
    Fixture f;
    f.addAll();
    auto& field = f.space.panel("scene")->add<wb::TextField>();
    f.space.panel("console")->add<wb::TextField>();
    f.ctx.update(0);
    f.space.panel("scene")->activate();
    field.focus();
    f.ctx.update(0);
    REQUIRE(field.hasFocus());
    REQUIRE(f.space.restoreLayout(kGolden));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(field.hasFocus());
    CHECK(f.space.activePanel() == f.space.panel("scene"));
    // Moved again (scene into a frame of its own): focus stays.
    REQUIRE(f.space.restoreLayout("dock 1\nmain\n  tabs\n    panel hierarchy\n"
                                  "float x=100 y=100 w=400 h=300\n  tabs\n    panel scene\n"));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.space.panel("scene")->isFloating());
    CHECK(field.hasFocus());
}

TEST_CASE("restoring the same layout again reuses every stack, splitter and frame") {
    Fixture f;
    f.addAll();
    REQUIRE(f.space.restoreLayout(kGolden));
    f.ctx.update(0);
    f.ctx.update(0);
    const std::vector<DockStack*> stacks = f.space.stacks();
    const std::vector<wb::Splitter*> splitters = dockSplitters(f.space);
    const std::vector<DockFrame*> frames = f.space.frames();
    REQUIRE(stacks.size() == 4);
    REQUIRE(splitters.size() == 2);
    REQUIRE(frames.size() == 1);
    const std::vector<DockStack*> frameStacks = frames[0]->area().stacks();
    int destroyed = 0;
    std::vector<wb::ScopedConnection> conns;
    for (wb::Widget* w : stacks) conns.push_back(w->destroyed.connect([&] { ++destroyed; }));
    for (wb::Widget* w : splitters) conns.push_back(w->destroyed.connect([&] { ++destroyed; }));
    for (wb::Widget* w : frames) conns.push_back(w->destroyed.connect([&] { ++destroyed; }));
    for (wb::Widget* w : frameStacks) conns.push_back(w->destroyed.connect([&] { ++destroyed; }));

    REQUIRE(f.space.restoreLayout(kGolden));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(destroyed == 0);
    CHECK(f.space.stacks() == stacks);
    CHECK(dockSplitters(f.space) == splitters);
    CHECK(f.space.frames() == frames);
    CHECK(frames[0]->area().stacks() == frameStacks);
    CHECK(f.space.saveLayout() == kGolden);

    // Its own saved text after a change (a tab switch) too.
    REQUIRE(f.space.showPanel(*f.space.panel("game")));
    f.ctx.update(0);
    const std::string saved = f.space.saveLayout();
    REQUIRE(f.space.restoreLayout(saved));
    f.ctx.update(0);
    CHECK(destroyed == 0);
    CHECK(f.space.stacks() == stacks);
    CHECK(f.space.saveLayout() == saved);
}

TEST_CASE("an os float restores as a frame and saves back with os and desktop kept") {
    Fixture f;
    f.addAll();
    const std::string text = "dock 1\n"
                             "main\n"
                             "  tabs current=scene\n"
                             "    panel scene\n"
                             "float x=820 y=120 w=360 h=480 os desktop=2100,200\n"
                             "  tabs current=profiler\n"
                             "    panel profiler\n";
    REQUIRE(f.space.restoreLayout(text));
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.space.frames().size() == 1);
    CHECK(f.space.frames()[0]->frameRect() == Rect{820, 120, 360, 480});
    const std::string closed = "closed hierarchy\nclosed game\nclosed console\nclosed inspector\nclosed animator\n";
    CHECK(f.space.saveLayout() == text + closed);
    f.space.frames()[0]->setFrameRect({700, 100, 360, 480});
    f.ctx.update(0);
    const std::string saved = f.space.saveLayout();
    CHECK(saved.find("float x=700 y=100 w=360 h=480 os desktop=2100,200\n") != std::string::npos);
}

TEST_CASE("a closed panel's state survives save and restore") {
    std::string text;
    {
        Fixture f;
        f.space.addPanel("scene", "Scene");
        DockPanel& animator = f.space.addPanel("animator", "Animator");
        animator.setStateSaver([] { return std::string("frame 12"); }, [](std::string_view) {});
        REQUIRE(animator.close());
        f.ctx.update(0);
        text = f.space.saveLayout();
        CHECK(text.find("closed animator state=\"frame 12\"\n") != std::string::npos);
    }
    Fixture f;
    f.space.addPanel("scene", "Scene");
    std::string got = "-";
    DockPanel& animator = f.space.addPanel("animator", "Animator");
    animator.setStateSaver([&] { return got; }, [&](std::string_view s) { got = s; });
    f.ctx.update(0);
    REQUIRE(f.space.restoreLayout(text));
    CHECK(got == "frame 12");
    CHECK_FALSE(animator.isOpen());
    CHECK(f.space.saveLayout() == text);
}

TEST_CASE("restoring from a layoutChanged handler is safe") {
    Fixture f;
    f.addAll();
    const std::string second = "dock 1\nmain\n  split vertical 0.5000 0.5000\n    tabs current=scene\n      panel scene\n"
                               "    tabs current=console\n      panel console\n"
                               "closed hierarchy\nclosed game\nclosed inspector\nclosed profiler\nclosed animator\n";
    int calls = 0;
    f.space.onLayoutChanged([&] {
        if (++calls == 1) CHECK(f.space.restoreLayout(second));
    });
    f.changes = 0;
    REQUIRE(f.space.restoreLayout(kGolden));
    for (int i = 0; i < 4; ++i) f.ctx.update(0);
    CHECK(f.changes == 2);  // the first restore, then the handler's at the next update
    CHECK(f.space.saveLayout() == second);
    CHECK(f.space.frames().empty());
    CHECK(f.space.stacks().size() == 2);

    SUBCASE("and from a restorer, which ends the outer restore") {
        int sceneCalls = 0, consoleCalls = 0;
        f.space.panel("scene")->setStateSaver([] { return std::string(); }, [&](std::string_view) {
            if (++sceneCalls == 1) CHECK(f.space.restoreLayout(kGolden));
        });
        f.space.panel("console")->setStateSaver([] { return std::string(); },
                                                [&](std::string_view) { ++consoleCalls; });
        REQUIRE(f.space.restoreLayout("dock 1\nmain\n  tabs\n    panel scene state=a\n    panel console state=b\n"));
        for (int i = 0; i < 4; ++i) f.ctx.update(0);
        CHECK(sceneCalls == 1);
        CHECK(consoleCalls == 0);  // the inner restore won (kGolden has no state for it)
        // Savers now write state: compare without them.
        f.space.panel("scene")->setStateSaver(nullptr, nullptr);
        f.space.panel("console")->setStateSaver(nullptr, nullptr);
        CHECK(f.space.saveLayout() == kGolden);
    }

    SUBCASE("and removing the DockSpace from a restorer") {
        f.space.panel("scene")->setStateSaver([] { return std::string(); },
                                              [&](std::string_view) { f.space.remove(); });
        CHECK(f.space.restoreLayout("dock 1\nmain\n  tabs\n    panel scene state=a\n"));
        for (int i = 0; i < 3; ++i) f.ctx.update(0);
        CHECK(f.win.root().children().empty());
    }
}

TEST_CASE("an explicit default placement wins over the one addPanel records, in either order") {
    Fixture f;
    DockPanel& scene = f.space.addPanel("scene", "Scene");
    // Before addPanel: kept (addPanel's Right placement is not recorded).
    f.space.setDefaultPlacement("tools", {"scene", DockSide::Left, 0.2f});
    DockPanel& tools = f.space.addPanel("tools", "Tools", {"scene", DockSide::Right, 0.3f});
    // After addPanel: replaces addPanel's Center.
    DockPanel& log = f.space.addPanel("log", "Log");
    f.space.setDefaultPlacement("log", {"scene", DockSide::Bottom, 0.25f});
    f.ctx.update(0);
    REQUIRE(f.space.restoreLayout("dock 1\nmain\n  tabs current=scene\n    panel scene\n"));
    f.ctx.update(0);
    REQUIRE(f.space.showPanel(tools));
    REQUIRE(f.space.showPanel(log));
    f.ctx.update(0);
    CHECK(f.space.saveLayout() == "dock 1\nmain\n"
                                  "  split horizontal 0.2000 0.8000\n"
                                  "    tabs current=tools\n      panel tools\n"
                                  "    split vertical 0.7500 0.2500\n"
                                  "      tabs current=scene\n        panel scene\n"
                                  "      tabs current=log\n        panel log\n");
    (void)scene;
}

TEST_CASE("a restored frame smaller than its content's minimum grows within the same layoutChanged") {
    class MinPanel : public DockPanel {
    public:
        MinPanel(std::string id, std::string title) : DockPanel(std::move(id), std::move(title)) {
            layout().minSize = wb::Size{500, 400};
        }
    };
    Fixture f;
    f.space.addPanel("scene", "Scene");
    f.space.addPanel<MinPanel>("big", "Big");
    f.ctx.update(0);
    f.changes = 0;
    REQUIRE(f.space.restoreLayout("dock 1\nmain\n  tabs\n    panel scene\n"
                                  "float x=100 y=100 w=100 h=100\n  tabs\n    panel big\n"));
    for (int i = 0; i < 4; ++i) f.ctx.update(0);
    CHECK(f.changes == 1);
    REQUIRE(f.space.frames().size() == 1);
    const Rect r = f.space.frames()[0]->frameRect();
    CHECK(r.w >= 500);
    CHECK(r.h > 400);
    CHECK(f.space.dockLayout().floats[0].rect == r);
}

TEST_CASE("restoring a maximised layout and restoring over a maximised one") {
    Fixture f;
    f.addAll();
    std::string maxText(kGolden);
    maxText += "maximized scene\n";
    f.changes = 0;
    REQUIRE(f.space.restoreLayout(maxText));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.changes == 1);
    CHECK(f.space.maximized() == f.space.panel("scene"));
    REQUIRE(f.space.stacks().size() == 1);
    CHECK(f.space.stacks()[0] == stackOfPanel(*f.space.panel("scene")));
    CHECK(stackOfPanel(*f.space.panel("hierarchy")) == nullptr);
    CHECK(dockSplitters(f.space).empty());
    CHECK(f.space.saveLayout() == maxText);
    // Back to the whole tree, with its weights.
    REQUIRE(f.space.restoreLayout(kGolden));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.space.maximized() == nullptr);
    CHECK(f.space.stacks().size() == 4);
    const auto splitters = dockSplitters(f.space);
    REQUIRE(splitters.size() == 2);
    const std::vector<float> sizes = splitters[0]->sizes();
    REQUIRE(sizes.size() == 3);
    CHECK(sizes[1] == doctest::Approx(sizes[0] * 3).epsilon(0.02));
    CHECK(f.space.saveLayout() == kGolden);
}

TEST_CASE("a closed panel keeps its remembered place across a restore of the same layout") {
    Fixture f;
    f.addAll();
    REQUIRE(f.space.restoreLayout(kGolden));
    f.ctx.update(0);
    DockPanel& game = *f.space.panel("game");
    DockStack* sceneStack = stackOfPanel(*f.space.panel("scene"));
    f.space.setDefaultPlacement("game", {"hierarchy", DockSide::Center});
    REQUIRE(game.close());
    f.ctx.update(0);
    REQUIRE(f.space.restoreLayout(f.space.saveLayout()));
    f.ctx.update(0);
    REQUIRE(f.space.showPanel(game));
    f.ctx.update(0);
    CHECK(stackOfPanel(game) == sceneStack);
    CHECK(sceneStack->indexOfPage(game) == 1);
    const auto loc = wb::findDockPanel(f.space.dockLayout(), "game");
    REQUIRE(loc.has_value());
    CHECK(loc->index == 1);
}

TEST_CASE("a placeholder's restored state reaches the panel registered later, once") {
    class SelfRestoring : public DockPanel {
    public:
        SelfRestoring(std::string id, std::string title, std::string& got) : DockPanel(std::move(id), std::move(title)) {
            setStateSaver([] { return std::string("s"); }, [&got](std::string_view s) { got = s; });
        }
    };
    Fixture f;
    f.space.addPanel("scene", "Scene");
    f.ctx.update(0);
    REQUIRE(f.space.restoreLayout("dock 1\nmain\n  tabs\n    panel scene\n    panel ghost state=boo\n"
                                  "closed lazy state=\"later on\"\n"));
    f.ctx.update(0);
    // A restorer set after addPanel gets it at setStateSaver, once.
    std::vector<std::string> got;
    DockPanel& ghost = f.space.addPanel("ghost", "Ghost");
    CHECK(got.empty());
    ghost.setStateSaver([] { return std::string("x"); }, [&](std::string_view s) { got.emplace_back(s); });
    CHECK(got == Strings{"boo"});
    ghost.setStateSaver([] { return std::string("x"); }, [&](std::string_view s) { got.emplace_back(s); });
    CHECK(got == Strings{"boo"});
    // A panel whose restorer is set in its constructor gets it at addPanel.
    std::string lazy;
    f.space.addPanel<SelfRestoring>("lazy", "Lazy", {}, lazy);
    CHECK(lazy == "later on");
}

TEST_CASE("reordered floats reuse their frames") {
    Fixture f;
    f.addAll();
    constexpr std::string_view a = "dock 1\nmain\n  tabs\n    panel scene\n"
                                   "float x=100 y=100 w=300 h=200\n  tabs current=profiler\n    panel profiler\n"
                                   "float x=500 y=100 w=300 h=200\n"
                                   "  split vertical 0.5000 0.5000\n    tabs current=console\n      panel console\n"
                                   "    tabs current=game\n      panel game\n";
    constexpr std::string_view b = "dock 1\nmain\n  tabs\n    panel scene\n"
                                   "float x=500 y=100 w=300 h=200\n"
                                   "  split vertical 0.5000 0.5000\n    tabs current=console\n      panel console\n"
                                   "    tabs current=game\n      panel game\n"
                                   "float x=100 y=100 w=300 h=200\n  tabs current=profiler\n    panel profiler\n";
    REQUIRE(f.space.restoreLayout(a));
    f.ctx.update(0);
    f.ctx.update(0);
    const std::vector<DockFrame*> frames = f.space.frames();
    REQUIRE(frames.size() == 2);
    const std::vector<wb::Splitter*> splitters = dockSplitters(frames[1]->area());
    REQUIRE(splitters.size() == 1);
    int destroyed = 0;
    std::vector<wb::ScopedConnection> conns;
    for (wb::Widget* w : frames) conns.push_back(w->destroyed.connect([&] { ++destroyed; }));
    conns.push_back(splitters[0]->destroyed.connect([&] { ++destroyed; }));
    REQUIRE(f.space.restoreLayout(b));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(destroyed == 0);
    CHECK(f.space.frames() == std::vector<DockFrame*>{frames[1], frames[0]});
    CHECK(dockSplitters(frames[1]->area()) == splitters);
    CHECK(frames[0]->frameRect() == Rect{100, 100, 300, 200});
    CHECK(frames[1]->frameRect() == Rect{500, 100, 300, 200});
}
