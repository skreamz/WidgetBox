// Widgets that tick and are not drawn (Widget::ticksWhenHidden): the library's own ask for no frame
// and wake nobody, and shown again they look as if they had been awake all along.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/crosshair.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;

namespace {

constexpr double kFrame = 1.0 / 60;
constexpr wb::Ease kLinear = wb::Ease::Linear;

#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// W as it was before ticksWhenHidden: it keeps the app awake while hidden.
template <class W>
class Awake : public W {
public:
    using W::W;

protected:
    WB_TEST_NOINLINE bool ticksWhenHidden() const override { return true; }
};

struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& page = win.root().add<wb::Column>();
    wb::Column& menu = page.add<wb::Column>();
    wb::Panel& below = page.add<wb::Panel>();

    Rig() { ctx.setReducedMotionOverride(false); }
    // Whether an update that takes `dt` leaves a redraw asked for.
    bool asks(double dt) {
        wb::test::clearRedraw(ctx);
        ctx.update(dt);
        return ctx.needsRedraw();
    }
    // Whether `change` asks for a redraw by itself.
    bool asksFor(const std::function<void()>& change) {
        wb::test::clearRedraw(ctx);
        change();
        return ctx.needsRedraw();
    }
    bool wakes() const { return ctx.timeUntilNextTimer().has_value(); }
    // Runs `fn` inside an update that takes `dt`, where an app's event handlers run.
    void inUpdate(double dt, std::function<void()> fn) {
        ctx.post(std::move(fn));
        ctx.update(dt);
    }
    std::uint64_t picture() {
        ctx.paintWindow(win);
        return win.contentHash();
    }
};

wb::ValueBar& addBar(wb::Widget& to) {
    auto& b = to.add<wb::ValueBar>();
    b.setRange(0, 100).setTiming(0.2f, 0.4f, 0.4f).setEasing(kLinear).setValueImmediate(100);
    return b;
}
wb::Counter& addCounter(wb::Widget& to) {
    auto& c = to.add<wb::Counter>();
    c.setSeconds(1).setEasing(kLinear).setReserveDigits(4);
    return c;
}
wb::ScrollArea& addRefresh(wb::Widget& to) {
    auto& s = to.add<wb::ScrollArea>();
    s.layout().preferred.h = 150;
    s.add<wb::Panel>().layout().preferred.h = 600;
    s.setPullToRefresh(true);
    return s;
}
void refresh(wb::ScrollArea& s) { REQUIRE(wb::TestAccess::accessAction(s, wb::AccessAction::Refresh)); }

// The five widgets: made in a parent, and started.
struct Kind {
    const char* name;
    std::function<wb::Widget&(wb::Widget&)> make;
    std::function<void(wb::Widget&)> start;
};
const std::vector<Kind>& kinds() {
    static const std::vector<Kind> all{
        {"ValueBar", [](wb::Widget& p) -> wb::Widget& { return addBar(p); },
         [](wb::Widget& w) { static_cast<wb::ValueBar&>(w).setValue(40); }},
        {"Counter", [](wb::Widget& p) -> wb::Widget& { return addCounter(p); },
         [](wb::Widget& w) { static_cast<wb::Counter&>(w).setValue(1000); }},
        {"Crosshair, spread", [](wb::Widget& p) -> wb::Widget& { return p.add<wb::Crosshair>(); },
         [](wb::Widget& w) { static_cast<wb::Crosshair&>(w).setSpread(1); }},
        {"Crosshair, marker", [](wb::Widget& p) -> wb::Widget& { return p.add<wb::Crosshair>(); },
         [](wb::Widget& w) { static_cast<wb::Crosshair&>(w).hitMarker(); }},
        {"Switch", [](wb::Widget& p) -> wb::Widget& { return p.add<wb::Switch>("On"); },
         [](wb::Widget& w) { static_cast<wb::Switch&>(w).setChecked(true); }},
        {"ScrollArea", [](wb::Widget& p) -> wb::Widget& { return addRefresh(p); },
         [](wb::Widget& w) { refresh(static_cast<wb::ScrollArea&>(w)); }},
    };
    return all;
}

enum class Hide { Self, Parent, SelfToNothing, ParentToNothing };
constexpr Hide kHides[] = {Hide::Self, Hide::Parent, Hide::SelfToNothing, Hide::ParentToNothing};

void setHidden(Rig& f, wb::Widget& w, Hide how, bool hidden) {
    switch (how) {
    case Hide::Self: w.setVisible(!hidden); break;
    case Hide::Parent: f.menu.setVisible(!hidden); break;
    case Hide::SelfToNothing: w.setRenderTransform({.scale = hidden ? wb::Vec2{0, 0} : wb::Vec2{1, 1}}); break;
    case Hide::ParentToNothing: f.menu.setRenderTransform({.scale = hidden ? wb::Vec2{0, 1} : wb::Vec2{1, 1}}); break;
    }
}

}  // namespace

// ---- Quiet while hidden ----

TEST_CASE("hidden ticks: each of the five asks for no frame and wakes nobody") {
    for (const Kind& k : kinds())
        for (const Hide how : kHides) {
            CAPTURE(std::string(k.name));
            CAPTURE(static_cast<int>(how));
            Rig f;
            wb::Widget& w = k.make(f.menu);
            f.ctx.update(0);
            f.ctx.update(1);
            k.start(w);
            if (std::string_view(k.name) == "ScrollArea")
                for (int i = 0; i < 120; ++i) f.ctx.update(kFrame);  // its room has opened: the spinner alone
            CHECK(f.asks(0.03));  // drawn: it does
            CHECK(f.ctx.timeUntilNextTimer() == 0.0);
            setHidden(f, w, how, true);
            f.ctx.update(0.001);
            // It still ticks in the updates that run.
            for (int i = 0; i < 4; ++i) {
                REQUIRE(w.isTicking());
                CHECK_FALSE(f.asks(0.001));
                CHECK_FALSE(f.wakes());
            }
            // Shown: a frame at once, and it goes on.
            wb::test::clearRedraw(f.ctx);
            setHidden(f, w, how, false);
            CHECK(f.ctx.needsRedraw());
            CHECK(f.asks(0.001));
            CHECK(f.asks(0.001));
            CHECK(f.ctx.timeUntilNextTimer() == 0.0);
        }
}

TEST_CASE("hidden ticks: a change of a hidden widget asks for no frame, and shows once it is shown") {
    for (const Kind& k : kinds()) {
        if (std::string_view(k.name) == "ScrollArea") continue;  // a refresh moves its content
        for (const Hide how : kHides) {
            CAPTURE(std::string(k.name));
            CAPTURE(static_cast<int>(how));
            Rig f;
            wb::Widget& w = k.make(f.menu);
            f.ctx.update(0);
            f.ctx.update(1);
            setHidden(f, w, how, true);
            f.ctx.update(0);
            CHECK_FALSE(f.asksFor([&] { k.start(w); }));
            CHECK_FALSE(f.wakes());
            CHECK_FALSE(f.asks(0.01));
            // Shown in a handler: the frame is asked for, and shows the animation under way.
            wb::test::clearRedraw(f.ctx);
            f.inUpdate(0.01, [&] { setHidden(f, w, how, false); });
            CHECK(f.ctx.needsRedraw());
            CHECK(w.isTicking());
            const std::uint64_t first = f.picture();
            CHECK(f.asks(0.02));
            f.ctx.update(0.3);
            CHECK(f.picture() != first);
        }
    }
}

TEST_CASE("hidden ticks: the values set at once ask for no frame while hidden") {
    Rig f;
    auto& bar = addBar(f.menu);
    auto& counter = addCounter(f.menu);
    auto& cross = f.menu.add<wb::Crosshair>();
    f.ctx.update(0);
    // Drawn: they do.
    CHECK(f.asksFor([&] { bar.setValueImmediate(50); }));
    CHECK(f.asksFor([&] { counter.setValueImmediate(5); }));
    CHECK(f.asksFor([&] { counter.setNumberImmediate(6); }));
    CHECK(f.asksFor([&] { cross.setSpreadImmediate(0.5f); }));
    f.menu.setVisible(false);
    f.ctx.update(0);
    CHECK_FALSE(f.asksFor([&] { bar.setValueImmediate(80); }));
    CHECK_FALSE(f.asksFor([&] { counter.setValueImmediate(70); }));
    CHECK_FALSE(f.asksFor([&] { counter.setNumberImmediate(80); }));
    CHECK_FALSE(f.asksFor([&] { counter.setSeconds(0).setNumber(90); }));
    CHECK_FALSE(f.asksFor([&] { cross.setSpreadImmediate(1); }));
    CHECK(bar.displayedValue() == 80);
    CHECK(counter.displayedText() == "90");
    CHECK(cross.displayedSpread() == 1);
    CHECK_FALSE(f.wakes());
    // The first frame once shown is the one of a window that had these values all along.
    f.menu.setVisible(true);
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    Rig g;
    addBar(g.menu).setValueImmediate(80);
    addCounter(g.menu).setValueImmediate(90);
    g.menu.add<wb::Crosshair>().setSpreadImmediate(1);
    g.ctx.update(0);
    CHECK(f.picture() == g.picture());
}

TEST_CASE("hidden ticks: a widget in no window still jumps") {
    wb::ValueBar bar;
    bar.setRange(0, 100).setValue(70);
    CHECK(bar.displayedValue() == 70);
    CHECK(bar.trailingValue() == 70);
    wb::Counter counter;
    counter.setValue(12);
    CHECK(counter.displayedText() == "12");
    wb::Crosshair cross;
    cross.setSpread(1);
    CHECK(cross.displayedSpread() == 1);
    cross.hitMarker();
    CHECK_FALSE(cross.hitMarkerVisible());
}

// ---- A counter's room ----

TEST_CASE("hidden ticks: a hidden counter that needs more room lays out only when it counts") {
    Rig f;
    auto& c = addCounter(f.menu);
    c.setReserveDigits(1);
    c.layout().crossAlign = wb::Align::Start;
    f.menu.layout().crossAlign = wb::Align::Start;
    f.ctx.update(0);
    const float w = c.bounds().w;
    f.menu.setVisible(false);
    f.ctx.update(0);
    CHECK_FALSE(f.asksFor([&] { c.setValue(12345); }));
    CHECK_FALSE(f.asks(0.1));
    f.menu.setVisible(true);
    f.ctx.update(0);
    CHECK(c.bounds().w > w * 2);
    // Scaled to nothing it keeps its room: what is beside it moves.
    f.menu.setRenderTransform({.scale = {0, 0}});
    f.ctx.update(0);
    const float now = c.bounds().w;
    CHECK_FALSE(f.asksFor([&] { c.setValue(54321); }));
    CHECK(f.asksFor([&] { c.setValue(1234567); }));
    f.ctx.update(0);
    CHECK(c.bounds().w > now);
    CHECK_FALSE(f.asksFor([&] { c.setValueImmediate(7654321); }));
    CHECK(f.asksFor([&] { c.setValueImmediate(-7654321); }));
}

TEST_CASE("hidden ticks: flipping an undrawn switch asks for a frame only when its size or an animation needs one") {
    const auto grow = [] {
        auto a = std::make_shared<wb::Animation>();
        for (const auto p : {wb::AnimProperty::ScaleX, wb::AnimProperty::ScaleY})
            a->tracks.push_back({.property = p, .duration = 1,
                                 .keys = {wb::AnimationKey{.at = 0, .value = 0}, wb::AnimationKey{.at = 1, .value = 1}}});
        return a;
    }();
    const wb::StylePatch look{.background = wb::Color{1, 2, 3, 255}};
    const wb::StylePatch wide{.padding = wb::Insets{20, 20, 20, 20}};
    const wb::StylePatch grows{.onEnter = grow};
    struct Case {
        const char* name;
        wb::StylePatch checked;
        std::string_view part;
        bool toNothing, frame;
    };
    for (const Case& c : {Case{"hidden, a look", look, "", false, false},
                          Case{"hidden, a size", wide, "", false, false},
                          Case{"hidden, an animation", grows, "", false, false},
                          Case{"scaled to nothing, a look", look, "", true, false},
                          Case{"scaled to nothing, a size", wide, "", true, true},
                          Case{"scaled to nothing, a part's size", wide, "track", true, true},
                          Case{"scaled to nothing, an animation", grows, "", true, true}}) {
        CAPTURE(c.name);
        Rig f;
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({"Switch", "", wb::WidgetState::Checked, std::string(c.part)}, c.checked);
        f.ctx.setTheme(t);
        auto& s = f.menu.add<wb::Switch>("On");
        f.ctx.update(0);
        if (c.toNothing) s.setRenderTransform({.scale = {0, 0}});
        else s.setVisible(false);
        f.ctx.update(0);
        const float h = s.bounds().h, y = f.below.bounds().y;
        CHECK(f.asksFor([&] { s.setChecked(true); }) == c.frame);
        CHECK(s.checked());
        f.ctx.update(1);
        f.ctx.update(1);
        if (c.checked.onEnter && c.toNothing) CHECK(s.renderTransform().scale.x == 1);
        if (c.checked.padding && c.part.empty() && c.toNothing) CHECK(f.below.bounds().y > y);
        // Shown, it has the size of a checked switch.
        s.setVisible(true);
        s.setRenderTransform({});
        f.ctx.update(0);
        CHECK((s.bounds().h > h) == (c.checked.padding && c.part.empty()));
    }
}

// ---- Shown again ----

TEST_CASE("hidden ticks: shown midway and after the end, the first frame is right") {
    // The same script on a widget that keeps the app awake, in frames, and on one that rests.
    struct Shot {
        std::uint64_t first, later;
    };
    for (const Kind& k : kinds()) {
        // The spinner's angle adds up its steps: its own case below.
        if (std::string_view(k.name) == "ScrollArea") continue;
        // In frames of 1/64 s: 2 or 320 of them add up to the rest exactly, also in floats.
        for (const double rest : {2.0 / 64, 5.0}) {
            CAPTURE(std::string(k.name));
            CAPTURE(rest);
            auto run = [&](bool sleeps) {
                Rig f;
                wb::Widget& w = k.make(f.menu);
                f.ctx.update(0);
                f.ctx.update(1);
                f.menu.setVisible(false);
                f.ctx.update(0.0);
                f.inUpdate(0.0, [&] { k.start(w); });
                if (sleeps) {
                    f.inUpdate(rest, [&] { f.menu.setVisible(true); });
                } else {
                    for (int i = 1; i < rest * 64; ++i) f.ctx.update(1.0 / 64);
                    f.inUpdate(1.0 / 64, [&] { f.menu.setVisible(true); });
                }
                Shot s{};
                CHECK(f.ctx.needsRedraw());
                s.first = f.picture();
                f.ctx.update(2);
                s.later = f.picture();
                return s;
            };
            const Shot awake = run(false), slept = run(true);
            CHECK(slept.later == awake.later);
            CHECK(slept.first == awake.first);
            CHECK((slept.first != slept.later) == (rest < 1));  // midway, and after the end
        }
    }
}

TEST_CASE("hidden ticks: values midway through a rest are those of the time that passed") {
    Rig f;
    auto& bar = addBar(f.menu);
    auto& counter = addCounter(f.menu);
    auto& cross = f.menu.add<wb::Crosshair>();
    auto& sw = f.menu.add<wb::Switch>("On");
    f.ctx.update(0);
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.inUpdate(0, [&] {
        bar.setValue(50);
        counter.setValue(1000);
        cross.setSpread(1);
        cross.hitMarker();
        sw.setChecked(true);
    });
    // At rest: the values as they were, except value().
    CHECK(bar.value() == 50);
    CHECK(bar.displayedValue() == 100);
    CHECK(counter.value() == 1000);
    CHECK(counter.displayedText() == "0");
    f.inUpdate(0.1, [&] { f.menu.setVisible(true); });
    CHECK(bar.displayedValue() == Approx(75));
    CHECK(bar.trailingValue() == 100);
    CHECK(counter.displayedValue() == 100);
    CHECK(cross.displayedSpread() == 1);
    CHECK(cross.hitMarkerVisible());
    f.ctx.update(0.7);
    CHECK(bar.displayedValue() == 50);
    CHECK(bar.trailingValue() == Approx(75));
    CHECK(counter.displayedValue() == 800);
    CHECK_FALSE(cross.hitMarkerVisible());
}

// In an app that is awake: the update takes one frame.
TEST_CASE("hidden ticks: a value set and then shown in one handler still animates") {
    Rig f;
    auto& bar = addBar(f.menu);
    auto& counter = addCounter(f.menu);
    f.menu.setVisible(false);
    f.ctx.update(0);
    wb::test::clearRedraw(f.ctx);
    f.inUpdate(kFrame, [&] {
        bar.setValue(0);
        counter.setValue(6000);
        f.menu.setVisible(true);
    });
    CHECK(f.ctx.needsRedraw());
    CHECK(counter.displayedValue() == 100);
    CHECK(bar.displayedValue() > 90);
    CHECK(bar.displayedValue() < 100);
    CHECK(f.asks(0.5 - kFrame));
    CHECK(counter.displayedValue() == 3000);
    f.ctx.update(1);
    CHECK(counter.displayedValue() == 6000);
    CHECK(bar.displayedValue() == 0);
}

TEST_CASE("hidden ticks: a bar waiting out its delay wakes nobody while hidden") {
    Rig f;
    auto& bar = addBar(f.menu);
    f.ctx.update(0);
    bar.setValue(50);
    f.ctx.update(0.2);  // the fill is there, the lag holds until 0.6
    f.ctx.update(0.01);
    CHECK(f.wakes());
    f.menu.setVisible(false);
    f.ctx.update(0.01);
    CHECK_FALSE(f.wakes());
    CHECK_FALSE(f.asks(0.01));
    // Longer than the wait: it wakes in this update, unseen.
    CHECK_FALSE(f.asks(0.57));
    CHECK_FALSE(f.wakes());
    CHECK(bar.trailingValue() == Approx(25 + 50).epsilon(0.02));
    f.menu.setVisible(true);
    CHECK(f.asks(0.01));
    CHECK(f.ctx.timeUntilNextTimer() == 0.0);
}

// ---- Changed after a rest ----

namespace {

// Plays a script on hidden widgets the way an app's loop does: it draws in frames while a redraw or
// work is due, and otherwise sleeps until the next event, whose update takes the whole rest.
template <template <class> class As>
struct Play {
    Rig f;
    As<wb::ValueBar>& bar = f.menu.add<As<wb::ValueBar>>();
    As<wb::Counter>& counter = f.menu.add<As<wb::Counter>>();
    As<wb::Crosshair>& cross = f.menu.add<As<wb::Crosshair>>();
    As<wb::Switch>& sw = f.menu.add<As<wb::Switch>>("On");
    double time = 0;
    int updates = 0;

    Play() {
        bar.setRange(0, 100).setTiming(0.2f, 0.4f, 0.4f).setEasing(kLinear).setValueImmediate(100);
        counter.setSeconds(1).setEasing(kLinear).setReserveDigits(5);
        f.ctx.update(0);
        f.menu.setVisible(false);
        f.ctx.update(0);
        wb::test::clearRedraw(f.ctx);
    }
    // The loop up to an event at `t`, which runs `fn`.
    void at(double t, std::function<void()> fn) {
        while (time < t - 1e-9) {
            const std::optional<double> next = f.ctx.timeUntilNextTimer();
            const double wait = f.ctx.needsRedraw() ? kFrame : next ? std::max(kFrame, *next) : t - time;
            if (time + wait >= t - 1e-9) break;
            time += wait;
            wb::test::clearRedraw(f.ctx);
            f.ctx.update(wait);
            ++updates;
        }
        wb::test::clearRedraw(f.ctx);
        f.inUpdate(t - time, std::move(fn));
        time = t;
        ++updates;
    }
};
template <class W>
using Plain = W;

}  // namespace

TEST_CASE("hidden ticks: changes after a rest give the picture of an app that stayed awake") {
    struct Look {
        float fill, trail, spread;
        double number;
        bool marker;
    };
    std::vector<Look> looks[2];
    int updates[2] = {};
    auto record = [&](int which) {
        return [&looks, which](auto& p) {
            looks[which].push_back({p.bar.displayedValue(), p.bar.trailingValue(), p.cross.displayedSpread(),
                                    static_cast<double>(p.counter.displayedValue()), p.cross.hitMarkerVisible()});
        };
    };
    bool shownFirst = false;
    SUBCASE("set, then shown") {}
    SUBCASE("shown, then set") { shownFirst = true; }
    auto play = [&](auto& p, int which) {
        p.at(0.1, [&] {
            p.bar.setValue(60);
            p.counter.setValue(10000);
            p.cross.setSpread(1);
            p.sw.setChecked(true);
        });
        p.at(0.4, [&] {
            p.bar.setValue(30);
            p.counter.setValue(500);
            p.cross.hitMarker();
        });
        p.at(1.3, [&] {
            p.bar.setValue(70);
            p.counter.setValue(20000);
        });
        p.at(1.7, [&] {
            if (shownFirst) p.f.menu.setVisible(true);
            p.bar.setValue(20);
            p.counter.setNumber(100);
            p.cross.setSpread(0);
            p.sw.setChecked(false);
            if (!shownFirst) p.f.menu.setVisible(true);
        });
        updates[which] = p.updates;
        auto look = record(which);
        for (int i = 0; i < 100; ++i) {
            look(p);
            p.at(p.time + kFrame, [] {});
        }
    };
    Play<Awake> awake;
    Play<Plain> slept;
    play(awake, 0);
    play(slept, 1);
    CHECK(updates[0] > 60);
    CHECK(updates[1] == 4);  // the events alone
    REQUIRE(looks[0].size() == looks[1].size());
    // An event falls anywhere in a frame of the app that stays awake: two frames of slack.
    for (std::size_t i = 0; i < looks[0].size(); ++i) {
        CAPTURE(i);
        const Look &a = looks[0][i], &b = looks[1][i];
        CHECK(std::abs(a.fill - b.fill) < 9);     // 50 in 0.2 s
        CHECK(std::abs(a.trail - b.trail) < 5);   // 50 in 0.4 s
        CHECK(std::abs(a.number - b.number) < 700);  // 20,000 in 1 s
        CHECK(a.marker == b.marker);
    }
    CHECK(looks[1].front().number > 5000);  // from where the count was, not from its start or its end
    CHECK(looks[1].back().number == 100);
    CHECK(looks[1].back().fill == 20);
    CHECK(looks[1].back().trail == 20);
    CHECK(looks[1].back().spread == 0);
}

TEST_CASE("hidden ticks: with updates in every frame a hidden widget's values are what they were") {
    // An app that draws all the time (a game): bit for bit as when the widget kept it awake.
    Rig a, b;
    auto& barA = a.menu.add<Awake<wb::ValueBar>>();
    auto& barB = b.menu.add<wb::ValueBar>();
    auto& countA = a.menu.add<Awake<wb::Counter>>();
    auto& countB = b.menu.add<wb::Counter>();
    auto& crossA = a.menu.add<Awake<wb::Crosshair>>();
    auto& crossB = b.menu.add<wb::Crosshair>();
    for (Rig* r : {&a, &b}) {
        r->menu.setVisible(false);
        r->ctx.update(0);
    }
    barA.setRange(0, 100);
    barB.setRange(0, 100);
    for (int i = 0; i < 300; ++i) {
        const auto v = static_cast<float>((i * 37) % 100);
        const bool change = i % 7 == 0;
        a.inUpdate(kFrame, [&] {
            if (!change) return;
            barA.setValue(v);
            countA.setValue(i * 10);
            crossA.setSpread(v / 100);
        });
        b.inUpdate(kFrame, [&] {
            if (!change) return;
            barB.setValue(v);
            countB.setValue(i * 10);
            crossB.setSpread(v / 100);
        });
        REQUIRE(barA.displayedValue() == barB.displayedValue());
        REQUIRE(barA.trailingValue() == barB.trailingValue());
        REQUIRE(countA.displayedText() == countB.displayedText());
        REQUIRE(crossA.displayedSpread() == crossB.displayedSpread());
    }
}

TEST_CASE("hidden ticks: a change twice in one update after a rest counts the rest once") {
    Rig f;
    auto& c = addCounter(f.menu);
    auto& bar = addBar(f.menu);
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.inUpdate(0, [&] {
        c.setValue(1000);
        bar.setValue(50);
    });
    f.inUpdate(0.1 + kFrame, [&] {
        c.setValue(2000);
        CHECK(c.displayedValue() == 100);
        c.setValue(1100);
        CHECK(c.displayedValue() == 100);
        bar.setValue(40);
        CHECK(bar.displayedValue() == Approx(75));
        bar.setValue(30);
        CHECK(bar.displayedValue() == Approx(75));
        f.menu.setVisible(true);
    });
    CHECK(c.displayedValue() == Approx(100 + 1000.0 / 60).epsilon(0.01));
    f.ctx.update(0.5 - kFrame);
    CHECK(c.displayedValue() == 600);
    // A rest under a time scale counts scaled time.
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.menu.setTimeScale(0.5f);
    c.setValueImmediate(0);
    f.inUpdate(0, [&] { c.setValue(1000); });
    f.inUpdate(0.4 + kFrame, [&] {
        c.setValue(5000);
        CHECK(c.displayedValue() == 200);
    });
}

// What two changes of an idle hidden widget, in one update that takes `rest`, lead to: after that
// update and one frame later.
template <template <class> class As>
std::vector<float> changedTwice(int which, double rest) {
    Rig f;
    auto& bar = f.menu.add<As<wb::ValueBar>>();
    bar.setRange(0, 100).setTiming(0.2f, 0.4f, 0.4f).setEasing(kLinear).setValueImmediate(100);
    auto& counter = f.menu.add<As<wb::Counter>>();
    counter.setSeconds(1).setEasing(kLinear).setValueImmediate(500);
    auto& cross = f.menu.add<As<wb::Crosshair>>();
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.inUpdate(rest, [&] {
        switch (which) {
        case 0: bar.setValue(60).setValue(30); break;
        case 1:
            counter.setValue(0);
            counter.setValue(800);
            break;
        case 2:
            cross.setSpread(1);
            cross.hitMarker();
            break;
        case 3:
            cross.hitMarker();
            cross.setSpread(1);
            break;
        // Ended by a jump, and started again.
        case 4: bar.setValue(60).setValueImmediate(90).setValue(30); break;
        case 5:
            counter.setValue(0);
            counter.setValueImmediate(100);
            counter.setValue(800);
            break;
        default:
            cross.setSpread(1);
            cross.setSpreadImmediate(0);
            cross.setSpread(1);
            break;
        }
    });
    std::vector<float> seen;
    for (int i = 0; i < 2; ++i) {
        for (const float v : {bar.displayedValue(), bar.trailingValue(), static_cast<float>(counter.displayedValue()),
                              cross.displayedSpread(), cross.hitMarkerVisible() ? 1.f : 0.f})
            seen.push_back(v);
        f.ctx.update(kFrame);
    }
    return seen;
}

TEST_CASE("hidden ticks: an animation begun in the update that ends a rest has not lived through it") {
    for (const double rest : {10.0, 0.2, 1.0 / 30})
        for (int which = 0; which < 7; ++which) {
            CAPTURE(rest);
            CAPTURE(which);
            const std::vector<float> awake = changedTwice<Awake>(which, rest), slept = changedTwice<Plain>(which, rest);
            REQUIRE(awake.size() == slept.size());
            for (std::size_t i = 0; i < awake.size(); ++i) {
                CAPTURE(i);
                CHECK(slept[i] == awake[i]);
            }
        }
}

TEST_CASE("hidden ticks: an animation that ran through a rest, ended and begun again, starts at its end") {
    Rig f;
    auto& c = addCounter(f.menu);
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.inUpdate(0, [&] { c.setValue(1000); });
    f.inUpdate(0.2, [&] {
        c.setValueImmediate(0);
        c.setValue(3000);
        CHECK(c.displayedValue() == 0);
        c.setValue(6000);
        CHECK(c.displayedValue() == 0);
    });
    CHECK(c.displayedValue() == 100);  // one frame, as in an app that stayed awake
}

TEST_CASE("hidden ticks: a crosshair changed after a rest goes on from where it would be") {
    Rig f;
    auto& c = f.menu.add<wb::Crosshair>();
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.inUpdate(0, [&] {
        c.setSpread(1);
        c.hitMarker();
    });
    f.inUpdate(0.04 + kFrame, [&] {
        c.setSpread(0);
        CHECK(c.displayedSpread() > 0.4f);  // half way in time
        CHECK(c.displayedSpread() < 1);
        f.menu.setVisible(true);
    });
    CHECK(c.displayedSpread() > 0.3f);  // one frame on
    CHECK(c.hitMarkerVisible());
    f.ctx.update(0.18);
    CHECK(c.displayedSpread() == 0);
    CHECK(c.hitMarkerVisible());  // 0.25 s in all
    f.ctx.update(0.03);
    CHECK_FALSE(c.hitMarkerVisible());
    // Hit again after a rest: the marker has its whole time from there.
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.inUpdate(0, [&] { c.hitMarker(); });
    f.inUpdate(0.2, [&] { c.hitMarker(); });
    f.ctx.update(0.2);
    CHECK(c.hitMarkerVisible());
    f.ctx.update(0.05);
    CHECK_FALSE(c.hitMarkerVisible());
}

TEST_CASE("hidden ticks: a rest counts from a change made between updates, and is dropped with a failed one") {
    Rig f;
    auto& c = addCounter(f.menu);
    f.menu.setVisible(false);
    f.ctx.update(0);
    c.setValue(1000);
    f.inUpdate(0.1 + kFrame, [&] {
        c.setValue(2000);
        CHECK(c.displayedValue() == 100);
    });
    c.setValueImmediate(0);
    f.inUpdate(0, [&] { c.setValue(1000); });
    CHECK_THROWS(f.inUpdate(0.5, [] { throw std::runtime_error("a handler"); }));
    c.setValue(2000);
    CHECK(c.displayedValue() == 0);
    // Drawn, a change starts where the last frame left it, as ever.
    c.setValueImmediate(0);
    f.menu.setVisible(true);
    f.ctx.update(0);
    f.inUpdate(0, [&] { c.setValue(1000); });
    f.inUpdate(0.2, [&] {
        c.setValue(2000);
        CHECK(c.displayedValue() == 0);
    });
    CHECK(c.displayedValue() == 400);
}

TEST_CASE("hidden ticks: a value changed several times while hidden, with rests between, ends right") {
    Rig f;
    auto& bar = addBar(f.menu);
    auto& counter = addCounter(f.menu);
    f.menu.setVisible(false);
    f.ctx.update(0);
    // Set between updates too, and with rests short and long.
    for (const double rest : {0.05, 3.0, 0.3, 0.7}) {
        for (const float v : {80.f, 20.f, 65.f}) {
            bar.setValue(v);
            counter.setValue(static_cast<std::int64_t>(v) * 10);
            f.inUpdate(rest, [&] { bar.setValue(v - 10); });
            CHECK_FALSE(f.wakes());
        }
    }
    f.menu.setVisible(true);
    f.ctx.update(0.01);
    CHECK(bar.value() == 55);
    CHECK(counter.value() == 650);
    f.ctx.update(1);
    f.ctx.update(1);
    CHECK(bar.displayedValue() == 55);
    CHECK(bar.trailingValue() == 55);
    CHECK(counter.displayedText() == "650");
    CHECK_FALSE(f.asks(0.1));
}

// ---- What keeps ticking ----

namespace {
struct Timer : wb::Widget {
    int ticks = 0, limit = 1000;
    void go() { startTicking(); }
    WB_TEST_NOINLINE bool tick(float) override { return ++ticks < limit; }
};
// Shows itself, or another, from its tick; only for show otherwise.
struct Shower : wb::Widget {
    wb::Widget* show = nullptr;
    int ticks = 0;
    void go() { startTicking(); }
    WB_TEST_NOINLINE bool tick(float) override {
        ++ticks;
        if (show) show->setVisible(true);
        return false;
    }

protected:
    WB_TEST_NOINLINE bool ticksWhenHidden() const override { return false; }
};
}  // namespace

TEST_CASE("hidden ticks: a widget that does not opt in, and an onTick handler, keep the app awake") {
    for (const Hide how : kHides) {
        Rig f;
        auto& timer = f.menu.add<Timer>();
        f.ctx.update(0);
        setHidden(f, timer, how, true);
        f.ctx.update(0);
        timer.go();
        CHECK(f.ctx.timeUntilNextTimer() == 0.0);
        CHECK(f.asks(0.1));
        CHECK(timer.ticks == 1);
        timer.limit = 2;
        CHECK(f.asks(0.1));  // the last tick too
        CHECK_FALSE(f.wakes());
        int calls = 0;
        timer.wb::Widget::onTick([](float) { return false; });
        auto& plain = f.menu.add<wb::Panel>();
        plain.onTick([&](float) { return ++calls < 2; });
        CHECK(f.asks(0.1));
        CHECK(f.ctx.timeUntilNextTimer() == 0.0);
        CHECK(f.asks(0.1));
        CHECK(calls == 2);
        CHECK_FALSE(f.wakes());
    }
}

TEST_CASE("hidden ticks: a Switch or a ScrollArea with an onTick handler keeps the app awake") {
    Rig f;
    auto& sw = f.menu.add<wb::Switch>("On");
    auto& sa = addRefresh(f.menu);
    f.menu.setVisible(false);
    f.ctx.update(0);
    for (wb::Widget* w : {static_cast<wb::Widget*>(&sw), static_cast<wb::Widget*>(&sa)}) {
        int calls = 0;
        w->onTick([&](float) { return ++calls < 3; });
        for (int i = 0; i < 3; ++i) {
            CHECK(f.ctx.timeUntilNextTimer() == 0.0);
            CHECK(f.asks(0.01));  // the last call too
        }
        CHECK(calls == 3);
        CHECK_FALSE(f.wakes());
        CHECK_FALSE(f.asks(0.01));
    }
}

TEST_CASE("hidden ticks: a last tick that shows its widget is painted") {
    Rig f;
    auto& s = f.menu.add<Shower>();
    f.ctx.update(0);
    s.setVisible(false);
    f.ctx.update(0);
    s.show = &s;
    s.go();
    CHECK_FALSE(f.wakes());
    CHECK(f.asks(0.1));  // the show asks
    CHECK(s.ticks == 1);
    CHECK(s.visible());
    // Its last tick in the update that shows it.
    s.show = nullptr;
    s.setVisible(false);
    f.ctx.update(0);
    s.go();
    wb::test::clearRedraw(f.ctx);
    f.inUpdate(0.1, [&] { s.setVisible(true); });
    CHECK(s.ticks == 2);
    CHECK(f.ctx.needsRedraw());
}

TEST_CASE("hidden ticks: at opacity 0, in an exit and frozen, as before") {
    Rig f;
    auto& c = addCounter(f.menu);
    f.ctx.update(0);
    f.menu.setOpacity(0);
    c.setValue(1000);
    f.ctx.update(0.1);
    CHECK(f.asks(0.1));
    CHECK(f.wakes());
    f.menu.setOpacity(1);
    auto out = std::make_shared<wb::Animation>();
    out->delay = 5;  // so that the redraws are the counter's
    out->tracks.push_back({.property = wb::AnimProperty::Opacity, .duration = 1,
                           .keys = {wb::AnimationKey{.at = 0, .value = 1}, wb::AnimationKey{.at = 1, .value = 0}}});
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Column"}, {.onDisappear = out});
    f.ctx.setTheme(t);
    f.ctx.update(0.1);
    f.menu.setVisible(false);
    REQUIRE(f.menu.exiting());
    f.ctx.update(0.01);
    CHECK(f.asks(0.01));
    f.menu.setVisible(true);
    f.menu.setTimeScale(0);
    f.ctx.update(0.01);
    CHECK_FALSE(f.asks(0.1));
    CHECK_FALSE(f.wakes());
}

// ---- ScrollArea ----

TEST_CASE("hidden ticks: a refresh spinner rests while hidden and turns when shown") {
    Rig f;
    auto& s = addRefresh(f.menu);
    f.ctx.update(0);
    refresh(s);
    for (int i = 0; i < 120; ++i) f.ctx.update(kFrame);  // the room has opened
    REQUIRE(s.refreshing());
    const float content = s.children()[0]->bounds().y;
    f.menu.setVisible(false);
    f.ctx.update(kFrame);
    for (int i = 0; i < 3; ++i) {
        CHECK_FALSE(f.asks(kFrame));
        CHECK_FALSE(f.wakes());
    }
    CHECK_FALSE(f.asks(100));
    f.menu.setVisible(true);
    f.ctx.update(0.1);
    const std::uint64_t first = f.picture();
    CHECK(f.asks(0.1));
    CHECK(f.picture() != first);
    CHECK(f.ctx.timeUntilNextTimer() == 0.0);
    // The refresh ends while hidden: its room closes.
    f.menu.setVisible(false);
    f.ctx.update(kFrame);
    s.endRefresh();
    for (int i = 0; i < 5; ++i) f.ctx.update(kFrame);
    CHECK_FALSE(f.wakes());
    CHECK_FALSE(f.asks(kFrame));
    CHECK_FALSE(s.isTicking());
    CHECK(s.children()[0]->bounds().y < content);
    f.menu.setVisible(true);
    f.ctx.update(0);
    CHECK(s.children()[0]->bounds().y == s.bounds().y);
    CHECK_FALSE(f.asks(kFrame));
}

TEST_CASE("hidden ticks: a running scroll of a hidden area still wakes the app and lands") {
    Rig f;
    auto& s = addRefresh(f.menu);
    f.ctx.update(0);
    bool turning = false;
    SUBCASE("alone") {}
    SUBCASE("while its spinner turns") { turning = true; }
    if (turning) {
        refresh(s);
        for (int i = 0; i < 120; ++i) f.ctx.update(kFrame);
    }
    f.menu.setVisible(false);
    f.ctx.update(kFrame);
    s.scrollTo(wb::Vec2{0, 200}, wb::ScrollAnimation{});
    CHECK(f.ctx.timeUntilNextTimer() == 0.0);
    CHECK(f.asks(kFrame));
    CHECK(s.scrollOffset().y == 200);
    f.ctx.update(kFrame);
    CHECK_FALSE(f.wakes());
    CHECK_FALSE(f.asks(kFrame));
}

// ---- Subclasses ----

TEST_CASE("hidden ticks: a subclass inherits the rest, and opts out again") {
    Rig f;
    auto& c = f.menu.add<Awake<wb::Counter>>();
    c.setSeconds(1).setEasing(kLinear);
    f.menu.setVisible(false);
    f.ctx.update(0);
    c.setValue(1000);
    CHECK(f.ctx.timeUntilNextTimer() == 0.0);
    CHECK(f.asks(0.5));
    CHECK(c.displayedValue() == 500);
}

namespace {

// W with a glow of its own that fades in 1 s, only for show.
template <class W, bool kAwake>
struct Glowing : W {
    float glow = 0, total = 0;
    void light() {
        glow = 1;
        this->startTicking();
    }

protected:
    WB_TEST_NOINLINE bool tick(float dt) override {
        total += dt;
        glow = std::max(0.f, glow - dt);
        const bool more = W::tick(dt);
        return more || glow > 0;
    }
    WB_TEST_NOINLINE bool ticksWhenHidden() const override { return kAwake; }
};
void change(wb::ValueBar& w) { w.setValue(40); }
void change(wb::Counter& w) { w.setValue(1000); }
void change(wb::Crosshair& w) {
    w.setSpread(1);
    w.hitMarker();
}

template <class W>
void checkGlow() {
    for (const double rest : {10.0, 0.5, 1.0 / 30})
        for (const bool changed : {false, true}) {
            CAPTURE(rest);
            CAPTURE(changed);
            auto run = [&](auto& f, auto& w) {
                f.menu.setVisible(false);
                f.ctx.update(0);
                w.light();
                f.ctx.update(0.25);
                f.inUpdate(rest, [&] {
                    if (changed) change(w);
                    f.menu.setVisible(true);
                });
            };
            Rig a, b;
            auto& awake = a.menu.add<Glowing<W, true>>();
            auto& slept = b.menu.add<Glowing<W, false>>();
            run(a, awake);
            run(b, slept);
            CHECK(slept.total == awake.total);
            CHECK(slept.glow == awake.glow);
            CHECK(slept.total == Approx(0.25 + rest));
        }
}

// A Counter whose tick calls the base in different ways.
struct Odd : wb::Counter {
    enum class How { Never, Once, InHalves, DoubleSpeed, SetFirst, SetAfter } how = How::Once;
    int throwing = 0;

protected:
    WB_TEST_NOINLINE bool tick(float dt) override {
        if (throwing > 0) {
            --throwing;
            throw std::runtime_error("a tick");
        }
        switch (how) {
        case How::Never: return true;
        case How::Once: return wb::Counter::tick(dt);
        case How::InHalves: wb::Counter::tick(dt / 2); return wb::Counter::tick(dt / 2);
        case How::DoubleSpeed: return wb::Counter::tick(dt * 2);
        case How::SetFirst: setValue(1100); return wb::Counter::tick(dt);
        case How::SetAfter:
            wb::Counter::tick(dt);
            setValue(1100);
            return true;
        }
        return false;
    }
};

}  // namespace

TEST_CASE("hidden ticks: a subclass's own tick has the whole rest, also when a value is set after it") {
    SUBCASE("ValueBar") { checkGlow<wb::ValueBar>(); }
    SUBCASE("Counter") { checkGlow<wb::Counter>(); }
    SUBCASE("Crosshair") { checkGlow<wb::Crosshair>(); }
}

TEST_CASE("hidden ticks: however a subclass's tick calls the base, a value set after a rest gets one frame") {
    using How = Odd::How;
    // The count after the update that ends the rest, and one frame later.
    struct Want {
        How how;
        double first, next;
    };
    const Want wants[] = {
        {How::Never, 100, 100 + 1900.0 / 60},  // called again from the next update on
        {How::Once, 100 + 1900.0 / 60, 100 + 2 * 1900.0 / 60},
        {How::InHalves, 100 + 1900.0 / 60, 100 + 2 * 1900.0 / 60},
        {How::DoubleSpeed, 100 + 2 * 1900.0 / 60, 100 + 3 * 1900.0 / 60},
        {How::SetFirst, 100 + 1000.0 / 60, 100 + 2 * 1000.0 / 60},
        {How::SetAfter, 100 + 1900.0 / 60, 132 + 968.0 / 60},
    };
    for (const Want& want : wants) {
        CAPTURE(static_cast<int>(want.how));
        Rig f;
        auto& c = f.menu.add<Odd>();
        c.setSeconds(1).setEasing(kLinear);
        f.menu.setVisible(false);
        f.ctx.update(0);
        f.inUpdate(0, [&] { c.setValue(1000); });
        c.how = want.how;
        f.inUpdate(0.1 + kFrame, [&] {
            c.setValue(2000);
            f.menu.setVisible(true);
        });
        CHECK(std::abs(static_cast<double>(c.displayedValue()) - want.first) <= 1);
        c.how = How::Once;
        f.ctx.update(kFrame);
        CHECK(std::abs(static_cast<double>(c.displayedValue()) - want.next) <= 1.5);
    }
}

TEST_CASE("hidden ticks: what a tick that throws was given is not left for later") {
    Rig f;
    auto& c = f.menu.add<Odd>();
    c.setSeconds(1).setEasing(kLinear);
    f.menu.setVisible(false);
    f.ctx.update(0);
    f.inUpdate(0, [&] { c.setValue(1000); });
    c.throwing = 1;
    CHECK_THROWS(f.inUpdate(0.1 + kFrame, [&] { c.setValue(2000); }));
    CHECK(c.displayedValue() == 100);
    // The next rest is caught up in full.
    f.inUpdate(0.5 + kFrame, [&] {
        c.setValue(2000 + 1);
        CHECK(c.displayedValue() == 1050);
    });
}
