// Idle pacing (Layer 4d, Task 4): the rest rule. After the last input and the last animation
// start, a window goes to rest within 600 updates of 1/60 s (10 s of frame clock): needsRedraw()
// is false and timeUntilNextTimer() is nullopt, so a host loop blocks until the next event. The
// only exceptions, each documented on its widget, are a focused text widget's caret blink, an
// animated skin on screen, an indeterminate ProgressBar and an endless animation the app started
// (a time-driven effect, which ticks while drawn, counts as one).
#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

constexpr double kFrame = 1.0 / 60;
constexpr int kRestBound = 600;  // updates of 1/60 s: 10 s of frame clock

// A host loop on the frame clock: each frame updates by 1/60 s and renders when a redraw is
// requested, as wb::App does; rest is what the App checks before it blocks for good.
struct Rig {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    wb::Window& win;
    wb::Column* page = nullptr;

    Rig() : win(ctx.createWindow({.size{1200, 2400}})) {
        renderer.recordFrames = false;
        ctx.setRenderer(&renderer);
        // Whatever the host reports: the animations under test run.
        ctx.setReducedMotionOverride(false);
        page = &win.root().add<wb::Column>();
        page->setSpacing(4);
    }
    void frame(double dt = kFrame) {
        ctx.update(dt);
        if (ctx.needsRedraw()) ctx.render();
    }
    bool atRest() const { return !ctx.needsRedraw() && !ctx.timeUntilNextTimer(); }
    // Frames until rest (1 .. kRestBound), or -1 when still awake after kRestBound frames.
    int settle() {
        for (int i = 1; i <= kRestBound; ++i) {
            frame();
            if (atRest()) return i;
        }
        return -1;
    }
    // Rest that holds: settles, then stays at rest over a few more updates (a host woken for
    // something else, such as an unrelated event, finds nothing to do).
    bool restsAndStays() {
        if (settle() < 0) return false;
        for (int i = 0; i < 3; ++i) {
            frame();
            if (!atRest()) return false;
        }
        return true;
    }
    void pointer(PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse, double dt = kFrame) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, t == PointerType::Touch ? 1u : 0u});
        frame(dt);
    }
    // What keeps the window awake, for a failure message.
    std::string awake() const {
        std::string s = ctx.needsRedraw() ? "needsRedraw " : "";
        if (const auto next = ctx.timeUntilNextTimer()) s += "timer in " + std::to_string(*next) + " s";
        return s;
    }
};

// A model of `n` rows.
std::shared_ptr<wb::StringListModel> rows(int n) {
    std::vector<std::string> r;
    for (int i = 0; i < n; ++i) r.push_back("Row " + std::to_string(i));
    return std::make_shared<wb::StringListModel>(std::move(r));
}

// One property: a float.
struct Thing {
    double speed = 1.5;
};

// A looping 4-frame sheet in texture 9001.
wb::PartSkin loopingSkin() {
    wb::NineSlice n;
    n.texture = static_cast<wb::TextureId>(9001);
    n.textureSize = {64, 16};
    n.region = {0, 0, 16, 16};
    n.frames = {.count = 4, .fps = 12, .loop = true};
    return {.skin = n};
}

// Every built-in widget, each in the state it is built in. Built into `r.page` (and the
// window's overlay for the overlay widgets). Hosts outlive the widgets: `keep` holds the models,
// file systems and things the widgets read from.
struct Gallery {
    std::vector<std::shared_ptr<void>> keep;
    Thing thing;

    using Build = std::function<void(Rig&, Gallery&)>;
    struct Entry {
        std::string name;
        Build build;
    };

    static std::vector<Entry> entries() {
        return {
            {"Label", [](Rig& r, Gallery&) { r.page->add<wb::Label>("Label"); }},
            {"Button", [](Rig& r, Gallery&) { r.page->add<wb::Button>("Button"); }},
            {"Checkbox", [](Rig& r, Gallery&) { r.page->add<wb::Checkbox>("Checkbox", true); }},
            {"Radio", [](Rig& r, Gallery&) { r.page->add<wb::Radio>("Radio"); }},
            {"Spacer", [](Rig& r, Gallery&) { r.page->add<wb::Spacer>(8.f); }},
            {"Separator", [](Rig& r, Gallery&) { r.page->add<wb::Separator>(); }},
            {"Image", [](Rig& r, Gallery&) { r.page->add<wb::Image>(static_cast<wb::TextureId>(77), wb::Size{16, 16}); }},
            {"Slider", [](Rig& r, Gallery&) { r.page->add<wb::Slider>(0.f, 1.f, 0.5f); }},
            {"ProgressBar", [](Rig& r, Gallery&) { r.page->add<wb::ProgressBar>().setValue(0.5f); }},
            {"Dropdown", [](Rig& r, Gallery&) { r.page->add<wb::Dropdown>(std::vector<std::string>{"a", "b"}); }},
            {"ComboBox", [](Rig& r, Gallery&) { r.page->add<wb::ComboBox>(std::vector<std::string>{"a", "b"}, "a"); }},
            {"NumberField", [](Rig& r, Gallery&) { r.page->add<wb::NumberField>(1.5); }},
            {"TextField", [](Rig& r, Gallery&) { r.page->add<wb::TextField>("text"); }},
            {"TextEdit", [](Rig& r, Gallery&) { r.page->add<wb::TextEdit>("one\ntwo\nthree").setHeightInLines(3, 3); }},
            {"DragLabel", [](Rig& r, Gallery&) { r.page->add<wb::DragLabel>("X"); }},
            {"ColorButton", [](Rig& r, Gallery&) { r.page->add<wb::ColorButton>(wb::ColorF{0.2f, 0.6f, 0.9f, 1}); }},
            {"ColorPicker", [](Rig& r, Gallery&) { r.page->add<wb::ColorPicker>(); }},
            {"TabBar",
             [](Rig& r, Gallery&) {
                 auto& t = r.page->add<wb::TabBar>();
                 t.addTab({.text = "One"});
                 t.addTab({.text = "Two", .closable = true});
             }},
            {"TabView",
             [](Rig& r, Gallery&) {
                 auto& t = r.page->add<wb::TabView>();
                 t.addPage<wb::Label>({.text = "One"}, "page one");
                 t.addPage<wb::Label>({.text = "Two"}, "page two");
             }},
            {"Splitter",
             [](Rig& r, Gallery&) {
                 auto& s = r.page->add<wb::Splitter>();
                 s.add<wb::Label>("left");
                 s.add<wb::Label>("right");
             }},
            {"ScrollArea",
             [](Rig& r, Gallery&) {
                 auto& s = r.page->add<wb::ScrollArea>();
                 s.layout().preferred.h = 60;
                 for (int i = 0; i < 10; ++i) s.add<wb::Label>("line");
             }},
            {"ListView",
             [](Rig& r, Gallery&) {
                 auto& l = r.page->add<wb::ListView>();
                 l.setModel(rows(100));
                 l.layout().preferred.h = 80;
             }},
            {"GridView",
             [](Rig& r, Gallery&) {
                 auto& g = r.page->add<wb::GridView>();
                 g.setModel(rows(40));
                 g.layout().preferred.h = 80;
             }},
            {"TreeView",
             [](Rig& r, Gallery& g) {
                 auto store = std::make_shared<wb::TreeStore>();
                 const wb::ItemKey top = store->add(wb::kRootItem, "top");
                 store->add(top, "child");
                 g.keep.push_back(store);
                 auto& t = r.page->add<wb::TreeView>();
                 t.setModel(store);
                 t.layout().preferred.h = 80;
             }},
            {"TableView",
             [](Rig& r, Gallery&) {
                 auto& t = r.page->add<wb::TableView>();
                 t.setModel(rows(20));
                 t.layout().preferred.h = 80;
             }},
            {"PropertyGrid",
             [](Rig& r, Gallery& g) {
                 wb::PropertyDesc d;
                 d.id = "speed";
                 d.type = wb::PropertyType::Float;
                 Thing* target = &g.thing;
                 d.get = [target](std::size_t) -> wb::PropertyValue { return target->speed; };
                 d.set = [target](std::size_t, const wb::PropertyValue& v) { target->speed = std::get<double>(v); };
                 wb::PropertySet set;
                 set.objects = 1;
                 set.properties.push_back(std::move(d));
                 auto& p = r.page->add<wb::PropertyGrid>();
                 p.setProperties(std::move(set));
                 p.layout().preferred.h = 80;
             }},
            {"Toolbar",
             [](Rig& r, Gallery&) {
                 auto& t = r.page->add<wb::Toolbar>();
                 t.addCommand(r.ctx.commands().add("idle.tool", "Tool"));
             }},
            {"MenuBar",
             [](Rig& r, Gallery&) {
                 auto& m = r.page->add<wb::MenuBar>();
                 m.addMenu("&File").addAction("Open", [] {});
             }},
            {"Menu",
             [](Rig& r, Gallery&) {
                 auto& anchor = r.page->add<wb::Button>("menu anchor");
                 auto& m = r.win.overlay().add<wb::Menu>();
                 m.addAction("Item", [] {});
                 r.frame(0);
                 m.open(anchor);
                 r.frame();
                 m.close();
             }},
            {"Dialog",
             [](Rig& r, Gallery&) {
                 auto& d = r.win.overlay().add<wb::Dialog>("Dialog");
                 d.addButton("OK", 1, true);
                 d.open();
                 r.frame();
                 d.close(1);
             }},
            {"FileDialog",
             [](Rig& r, Gallery&) {
                 auto& d = r.win.overlay().add<wb::FileDialog>(std::make_shared<wb::MemoryFileSystem>(),
                                                                wb::FileDialogOptions{});
                 d.open();
                 r.frame();
                 d.close(0);
             }},
            {"ScreenStack",
             [](Rig& r, Gallery&) {
                 auto& s = r.page->add<wb::ScreenStack>();
                 s.layout().preferred.h = 60;
                 s.push<wb::Label>("first");
                 r.frame();
                 s.push<wb::Label>("second");
             }},
            {"DockSpace",
             [](Rig& r, Gallery&) {
                 auto& d = r.page->add<wb::DockSpace>();
                 d.layout().preferred.h = 120;
                 d.addPanel("a", "Panel A").add<wb::Label>("A");
                 d.addPanel("b", "Panel B", {"a", wb::DockSide::Center}).add<wb::Label>("B");
             }},
            {"Compass", [](Rig& r, Gallery&) { r.page->add<wb::Compass>(); }},
            {"Crosshair", [](Rig& r, Gallery&) { r.page->add<wb::Crosshair>(); }},
            {"ValueBar", [](Rig& r, Gallery&) { r.page->add<wb::ValueBar>().setValue(0.5f); }},
            {"Counter", [](Rig& r, Gallery&) { r.page->add<wb::Counter>(42).setValue(43); }},
            {"Minimap",
             [](Rig& r, Gallery&) {
                 auto& m = r.page->add<wb::Minimap>();
                 m.layout().preferred.w = 32;
                 m.layout().preferred.h = 32;
                 m.setMap(static_cast<wb::TextureId>(78), {0, 0, 100, 100}).setView({50, 50}, 0).setRange(50);
             }},
            {"TransientLayer",
             [](Rig& r, Gallery&) {
                 auto& t = r.page->add<wb::TransientLayer>();
                 t.layout().preferred.h = 60;
                 r.frame(0);
                 t.spawnNumber(t.bounds().center(), 42);
             }},
            {"WorldAnchorLayer",
             [](Rig& r, Gallery&) {
                 auto& w = r.page->add<wb::WorldAnchorLayer>();
                 w.layout().preferred.h = 60;
                 w.setProjector([](wb::Vec3 p) { return std::optional<wb::Projection>(wb::Projection{{p.x, p.y}, false, 1}); });
                 w.addAnchored<wb::Label>({.position{20, 20, 0}}, "anchored");
             }},
            {"ButtonPrompt", [](Rig& r, Gallery&) { r.page->add<wb::ButtonPrompt>(wb::GamepadButton::A, "Jump"); }},
            {"TouchControls",
             [](Rig& r, Gallery&) {
                 auto& t = r.page->add<wb::TouchControls>();
                 t.setAlwaysVisible(true);
                 t.layout().preferred.h = 120;
                 auto& stick = t.add<wb::VirtualStick>();
                 stick.layout().offsets = {0, 0, 60, 60};
                 auto& button = t.add<wb::TouchButton>("A");
                 button.layout().offsets = {80, 0, 120, 40};
             }},
            {"Grid",
             [](Rig& r, Gallery&) {
                 auto& g = r.page->add<wb::Grid>();
                 g.add<wb::Label>("cell");
             }},
            {"Panel", [](Rig& r, Gallery&) { r.page->add<wb::Panel>().add<wb::Label>("in a panel"); }},
            {"Toast",
             [](Rig& r, Gallery&) { wb::notify(r.win, "Saved", {.seconds = 1}); }},
            {"Canvas",
             [](Rig& r, Gallery&) {
                 auto& c = r.page->add<wb::Canvas>();
                 c.layout().preferred.h = 40;
                 c.add<wb::Label>("on a canvas").layout().offsets = {4, 4, 120, 24};
             }},
            {"Popup",
             [](Rig& r, Gallery&) {
                 auto& anchor = r.page->add<wb::Button>("popup anchor");
                 auto& p = r.win.overlay().add<wb::Popup>();
                 p.add<wb::Label>("in a popup");
                 r.frame(0);
                 p.open(anchor);
                 r.frame();
                 p.close();
             }},
            {"TextFindBar",
             [](Rig& r, Gallery&) {
                 // The bar is TextEdit's (Passkey): opened, then closed. Closing gives the focus
                 // back to the editor, whose caret blink is an exception: blurred after.
                 auto& e = r.page->add<wb::TextEdit>("find me\nfind me too");
                 e.setHeightInLines(2, 2);
                 r.frame(0);
                 e.openFind();
                 r.frame();
                 REQUIRE(e.findBar() != nullptr);
                 e.closeFind();
                 r.win.clearFocus();
             }},
        };
    }
};

// The Review Focus 5 cases that are not exceptions, each driven through to its end.
struct Driven {
    std::string name;
    std::function<void(Rig&)> run;
};

std::vector<Driven> drivenCases() {
    return {
        {"hover then leave",
         [](Rig& r) {
             auto& b = r.page->add<wb::Button>("hover me");
             r.frame(0);
             r.pointer(PointerAction::Move, b.bounds().center());
             for (int i = 0; i < 30; ++i) r.frame();
             r.pointer(PointerAction::Move, {1100, 2300});
         }},
        {"fling then release",
         [](Rig& r) {
             r.ctx.setGestureSettings({.overscroll = wb::Overscroll::Bounce});
             auto& l = r.page->add<wb::ListView>();
             l.setModel(rows(200));
             l.layout().preferred.h = 300;
             r.frame(0);
             const wb::Vec2 c = l.bounds().center();
             r.pointer(PointerAction::Down, c, PointerType::Touch, 0.01);
             for (float dy : {-20.f, -60.f, -120.f}) r.pointer(PointerAction::Move, {c.x, c.y + dy}, PointerType::Touch, 0.01);
             r.pointer(PointerAction::Up, {c.x, c.y - 120}, PointerType::Touch, 0.01);
             REQUIRE(l.flinging());
         }},
        {"fling into the edge with a bounce",
         [](Rig& r) {
             r.ctx.setGestureSettings({.overscroll = wb::Overscroll::Bounce});
             auto& l = r.page->add<wb::ListView>();
             l.setModel(rows(200));
             l.layout().preferred.h = 300;
             r.frame(0);
             const wb::Vec2 c = l.bounds().center();
             // Down the list from the top: past the start at once.
             r.pointer(PointerAction::Down, c, PointerType::Touch, 0.01);
             for (float dy : {20.f, 60.f, 120.f}) r.pointer(PointerAction::Move, {c.x, c.y + dy}, PointerType::Touch, 0.01);
             r.pointer(PointerAction::Up, {c.x, c.y + 120}, PointerType::Touch, 0.01);
         }},
        {"toast shown then expired",
         [](Rig& r) {
             bool closed = false;
             wb::notify(r.win, "Saved", {.seconds = 1}).onClosed([&closed] { closed = true; });
             for (int i = 0; i < 120 && !closed; ++i) r.frame();
             REQUIRE(closed);
         }},
        {"tooltip shown then hidden",
         [](Rig& r) {
             auto& b = r.page->add<wb::Button>("tip");
             b.setTooltip("A tooltip");
             r.frame(0);
             r.pointer(PointerAction::Move, b.bounds().center());
             for (int i = 0; i < 60; ++i) r.frame();
             bool shown = false;
             for (auto& c : r.win.overlay().children())
                 if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && c->typeName() == "Tooltip" && p->isOpen()) shown = true;
             REQUIRE(shown);
             r.pointer(PointerAction::Move, {1100, 2300});
         }},
        {"toggle a checkbox and a radio",
         [](Rig& r) {
             // detail::Toggle is the base of both (there is no public switch widget): each is
             // clicked on, a state change with its own style transition.
             auto& box = r.page->add<wb::Checkbox>("check me");
             auto& radio = r.page->add<wb::Radio>("pick me");
             r.frame(0);
             for (wb::Widget* w : {static_cast<wb::Widget*>(&box), static_cast<wb::Widget*>(&radio)}) {
                 r.pointer(PointerAction::Down, w->bounds().center());
                 r.pointer(PointerAction::Up, w->bounds().center());
             }
             REQUIRE(box.checked());
             REQUIRE(radio.checked());
             // Off again (a radio stays on: a second click does not clear it).
             r.pointer(PointerAction::Down, box.bounds().center());
             r.pointer(PointerAction::Up, box.bounds().center());
             REQUIRE_FALSE(box.checked());
             // Clicking moved the focus to the toggles: a toggle has no caret, but blur anyway so
             // only the toggles' own transitions are left.
             r.win.clearFocus();
         }},
        {"a press and release",
         [](Rig& r) {
             auto& b = r.page->add<wb::Button>("press me");
             r.frame(0);
             r.pointer(PointerAction::Down, b.bounds().center());
             r.pointer(PointerAction::Up, b.bounds().center());
         }},
    };
}

}  // namespace

TEST_CASE("every built-in widget goes to rest") {
    // Each widget alone, so a failure names it.
    for (const Gallery::Entry& e : Gallery::entries()) {
        CAPTURE(e.name);
        Rig r;
        Gallery g;
        e.build(r, g);
        const int frames = r.settle();
        CHECK_MESSAGE(frames > 0, e.name, " is still awake after 600 updates: ", r.awake());
        if (frames > 0) CHECK_MESSAGE(r.restsAndStays(), e.name, " woke again: ", r.awake());
    }
    // The Review Focus 5 cases, each driven through to its end.
    for (const Driven& d : drivenCases()) {
        CAPTURE(d.name);
        Rig r;
        d.run(r);
        const int frames = r.settle();
        CHECK_MESSAGE(frames > 0, d.name, " is still awake after 600 updates: ", r.awake());
        if (frames > 0) CHECK_MESSAGE(r.restsAndStays(), d.name, " woke again: ", r.awake());
    }
    // All of it in one window.
    Rig r;
    Gallery g;
    for (const Gallery::Entry& e : Gallery::entries()) e.build(r, g);
    for (const Driven& d : drivenCases()) d.run(r);
    CHECK_MESSAGE(r.restsAndStays(), "the gallery is still awake: ", r.awake());
}

TEST_CASE("the documented exceptions are the only things awake") {
    // The whole gallery at rest, then each exception alone: it keeps the window awake for as
    // long as it lasts, and once it ends the window rests again.
    Rig r;
    Gallery g;
    for (const Gallery::Entry& e : Gallery::entries()) e.build(r, g);
    REQUIRE(r.restsAndStays());

    SUBCASE("a focused text widget's caret blink") {
        auto& field = r.page->add<wb::TextField>("caret");
        auto& edit = r.page->add<wb::TextEdit>("caret");
        for (wb::Widget* w : {static_cast<wb::Widget*>(&field), static_cast<wb::Widget*>(&edit)}) {
            CAPTURE(w->typeName());
            w->focus();
            CHECK(r.settle() < 0);
            // Only the blink: a timer, never a redraw every frame.
            REQUIRE(r.ctx.timeUntilNextTimer());
            CHECK(*r.ctx.timeUntilNextTimer() > kFrame);
            r.win.clearFocus();
            CHECK(r.restsAndStays());
        }
    }
    SUBCASE("an animated skin on screen") {
        auto& b = r.page->add<wb::Button>("skinned");
        b.setSkin("", wb::WidgetState::Normal, loopingSkin());
        CHECK(r.settle() < 0);
        b.setVisible(false, wb::Transition::Immediate);
        CHECK(r.restsAndStays());
    }
    SUBCASE("an indeterminate ProgressBar") {
        auto& bar = r.page->add<wb::ProgressBar>();
        bar.setIndeterminate(true);
        CHECK(r.settle() < 0);
        bar.setIndeterminate(false);
        CHECK(r.restsAndStays());
    }
    SUBCASE("an endless animation the app started") {
        auto& box = r.page->add<wb::Label>("spinning");
        wb::AnimationHandle h = wb::animate(box).duration(1).ease(wb::Ease::Linear).fade(0, 1).repeat(-1).start();
        CHECK(r.settle() < 0);
        h.stop();
        CHECK(r.restsAndStays());
        // A time-driven effect (a deform with a speed) ticks while drawn: the same exception.
        box.setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Wobble, .amplitude = 2}});
        CHECK(r.settle() < 0);
        box.setEffects(wb::Effects{});
        CHECK(r.restsAndStays());
    }
}
