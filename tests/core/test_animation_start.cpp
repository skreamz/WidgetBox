// What an event, job or timer starts in an update that took long (the app rested) has not lived
// through that time: it gets one frame of the update's dt at most. What ran before gets all of it.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/crosshair.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/transients.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;
using wb::detail::UpdateHook;

namespace {

constexpr double kFrame = 1.0 / 60;
constexpr wb::Ease kLinear = wb::Ease::Linear;
constexpr double kRests[] = {0.2, 10.0};

#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// Counts its time for `length` seconds.
struct Clock : wb::Widget {
    float total = 0, length = 0.5f;
    int ticks = 0;
    void go() { startTicking(); }
    void nap(float s) { sleepTicking(s); }
    WB_TEST_NOINLINE bool tick(float dt) override {
        ++ticks;
        total += dt;
        return total < length;
    }
};

std::shared_ptr<wb::Animation> opacity(float from, float to, float seconds, float delay = 0) {
    auto a = std::make_shared<wb::Animation>();
    a->delay = delay;
    a->tracks.push_back({.property = wb::AnimProperty::Opacity, .duration = seconds,
                         .keys = {wb::AnimationKey{.at = 0, .value = from, .easing = kLinear},
                                  wb::AnimationKey{.at = 1, .value = to}}});
    return a;
}

std::shared_ptr<wb::Theme> theme(wb::Color rest, wb::Color off) {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Panel", "blend"}, {.background = rest, .transitionSeconds = 0.4f, .transitionEase = wb::Easing{kLinear}});
    t->rule({"Panel", "blend", wb::WidgetState::Disabled}, {.background = off});
    t->rule({"Panel", "trigger"}, {.onDisappear = opacity(1, 0, 0.4f)});
    t->rule({"Panel", "trigger", wb::WidgetState::Disabled}, {.onEnter = opacity(0.25f, 0.75f, 0.4f)});
    return t;
}
constexpr wb::Color kBlack{0, 0, 0, 255}, kWhite{240, 240, 240, 255};

struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 600}});
    wb::Column& page = win.root().add<wb::Column>();
    wb::Column& menu = page.add<wb::Column>();

    Rig() {
        ctx.setReducedMotionOverride(false);
        ctx.setTheme(theme(kBlack, kWhite));
    }
    void inUpdate(double dt, std::function<void()> fn) {
        ctx.post(std::move(fn));
        ctx.update(dt);
    }
};

wb::ValueBar& addBar(wb::Widget& to) {
    auto& b = to.add<wb::ValueBar>();
    b.setRange(0, 100).setTiming(0.2f, 0.4f, 0.4f).setEasing(kLinear).setValueImmediate(100);
    return b;
}

// One of everything that animates.
struct Stage : Rig {
    wb::Counter& counter = menu.add<wb::Counter>();
    wb::ValueBar& bar = addBar(menu);
    wb::Crosshair& cross = menu.add<wb::Crosshair>();
    wb::Switch& sw = menu.add<wb::Switch>("On");
    wb::ScrollArea& area = menu.add<wb::ScrollArea>();
    Clock& clock = menu.add<Clock>();
    wb::Panel& handler = menu.add<wb::Panel>();
    wb::Panel& panel = menu.add<wb::Panel>();
    wb::Panel& blend = menu.add<wb::Panel>();
    wb::Panel& trigger = menu.add<wb::Panel>();
    wb::TransientLayer& layer = menu.add<wb::TransientLayer>();
    float handled = 0;
    int finished = 0;

    explicit Stage(bool hidden) {
        counter.setSeconds(0.5f).setEasing(kLinear).setReserveDigits(5);
        area.layout().preferred.h = 100;
        area.add<wb::Panel>().layout().preferred.h = 1000;
        blend.setTag("blend");
        trigger.setTag("trigger");
        ctx.update(0);
        ctx.update(1);
        ctx.update(1);
        menu.setVisible(!hidden);
        ctx.update(0);
    }
    std::vector<float> values() {
        return {static_cast<float>(counter.displayedValue()), bar.displayedValue(), bar.trailingValue(),
                100 * cross.displayedSpread(), cross.hitMarkerVisible() ? 1.f : 0.f, area.scrollOffset().y,
                100 * clock.total, 100 * handled, 100 * panel.opacity(),
                static_cast<float>(blend.style().background.r), 100 * trigger.opacity(),
                trigger.exiting() ? 1.f : 0.f, static_cast<float>(finished),
                layer.liveCount() ? static_cast<float>(100 * wb::TestAccess::transientAt(layer, 0).age) : -1.f};
    }
};

struct Route {
    const char* name;
    std::function<void(Stage&)> start;
    bool hidden = true;  // whether it runs on hidden widgets as well
};
const std::vector<Route>& routes() {
    static const std::vector<Route> all{
        {"Counter", [](Stage& s) { s.counter.setValue(30000); }},
        {"ValueBar", [](Stage& s) { s.bar.setValue(0); }},
        {"Crosshair", [](Stage& s) {
             s.cross.setSpread(1);
             s.cross.hitMarker();
         }},
        {"scrollTo", [](Stage& s) { s.area.scrollTo({0, 600}, {.seconds = 0.5f, .ease = kLinear}); }, false},
        {"a widget's own tick", [](Stage& s) { s.clock.go(); }},
        {"an onTick handler", [](Stage& s) {
             s.handler.onTick([&s](float dt) { return (s.handled += dt) < 0.5f; });
         }},
        {"start", [](Stage& s) {
             s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f), {.onFinish = [&s](wb::AnimationEnd) { ++s.finished; }});
         }},
        {"start, delayed", [](Stage& s) {
             s.ctx.animator().start(s.panel, opacity(0, 1, 0.3f, 0.2f),
                                    {.onFinish = [&s](wb::AnimationEnd) { ++s.finished; }});
         }},
        {"animate", [](Stage& s) { wb::animate(s.panel).duration(0.5f).ease(kLinear).fade(0, 1); }},
        {"an enter trigger", [](Stage& s) { s.trigger.setEnabled(false); }, false},
        {"an exit", [](Stage& s) { s.trigger.setVisible(false); }, false},
        {"a state's transition", [](Stage& s) { s.blend.setEnabled(false); }},
        {"a theme's transition", [](Stage& s) { s.ctx.setTheme(theme(kWhite, kBlack), 0.4f); }},
        {"a transient", [](Stage& s) { s.layer.spawnNumber(wb::Vec2{10, 10}, 5); }, false},
    };
    return all;
}

// The values of a second after an update that takes `dt`. `start` runs in it, or ahead of it in one of
// wb::App's handlers, which announces the update.
std::vector<std::vector<float>> played(const Route& r, double dt, bool hidden, bool ahead = false) {
    Stage s(hidden);
    if (ahead) {
        UpdateHook::announce(s.ctx, dt);
        r.start(s);
        s.ctx.update(dt);
        UpdateHook::done(s.ctx);
    } else {
        s.inUpdate(dt, [&] { r.start(s); });
    }
    std::vector<std::vector<float>> out;
    for (int i = 0; i < 60; ++i) {
        out.push_back(s.values());
        s.ctx.update(kFrame);
    }
    out.push_back(s.values());
    return out;
}

void checkSame(const std::vector<std::vector<float>>& a, const std::vector<std::vector<float>>& b) {
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i)
        for (std::size_t k = 0; k < a[i].size(); ++k) {
            CAPTURE(i);
            CAPTURE(k);
            REQUIRE(std::abs(a[i][k] - b[i][k]) < 0.01f);
        }
}

}  // namespace

// ---- What begins ----

TEST_CASE("animation start: after a rest it plays from its start, as in an app that is awake") {
    for (const bool hidden : {false, true})
        for (const Route& r : routes()) {
            if (hidden && !r.hidden) continue;
            CAPTURE(hidden);
            CAPTURE(std::string(r.name));
            const auto awake = played(r, kFrame, hidden);
            CHECK(awake.front() != awake.back());  // it does animate
            for (const double rest : kRests) {
                CAPTURE(rest);
                checkSame(played(r, rest, hidden), awake);
                checkSame(played(r, rest, hidden, true), awake);
            }
        }
}

TEST_CASE("animation start: a switch slides for its whole time") {
    for (const bool hidden : {false, true}) {
        const auto frames = [&](double rest, bool ahead) {
            Stage s(hidden);
            if (ahead) {
                UpdateHook::announce(s.ctx, rest);
                s.sw.setChecked(true);
                s.ctx.update(rest);
                UpdateHook::done(s.ctx);
            } else {
                s.inUpdate(rest, [&] { s.sw.setChecked(true); });
            }
            int n = 0;
            for (; s.sw.isTicking() && n < 100; ++n) s.ctx.update(kFrame);
            return n;
        };
        const int awake = frames(kFrame, false);
        CHECK(awake > 5);
        for (const double rest : kRests)
            for (const bool ahead : {false, true}) CHECK(std::abs(frames(rest, ahead) - awake) <= 1);
    }
}

TEST_CASE("animation start: from a timer, and on a widget that is shown in the same update") {
    for (const double rest : kRests) {
        Stage s(true);
        s.ctx.addTimer(rest, [&] {
            s.menu.setVisible(true);
            s.counter.setValue(30000);
            s.bar.setValue(0);
        });
        s.ctx.update(rest);
        CHECK(s.counter.displayedValue() == 1000);
        CHECK(s.bar.displayedValue() == Approx(100 - 100 * kFrame / 0.2));
    }
}

TEST_CASE("animation start: an update of a frame or less gives it all of its time") {
    for (const double dt : {kFrame, 1.0 / 144, 0.001}) {
        Stage s(false);
        wb::AnimationHandle h;
        s.inUpdate(dt, [&] {
            s.clock.go();
            h = s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f));
            s.blend.setEnabled(false);
        });
        CHECK(s.clock.total == static_cast<float>(dt));
        CHECK(h.elapsed() == static_cast<float>(dt));
    }
}

TEST_CASE("animation start: what ran before a long update gets all of its time") {
    for (const bool hidden : {false, true}) {
        Stage s(hidden);
        wb::AnimationHandle h;
        s.inUpdate(kFrame, [&] {
            s.clock.go();
            s.counter.setValue(30000);
            s.blend.setEnabled(false);
            h = s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f));
        });
        s.ctx.update(0.2);
        CHECK(s.clock.total == Approx(0.2 + kFrame));
        CHECK(s.counter.displayedValue() == Approx(30000 * (0.2 + kFrame) / 0.5).epsilon(0.001));
        CHECK(h.elapsed() == Approx(0.2 + kFrame));
        CHECK(std::abs(s.blend.style().background.r - 240 * (0.2 + kFrame) / 0.4) <= 1);
    }
}

TEST_CASE("animation start: between updates the next dt counts in full") {
    Stage s(false);
    s.clock.go();
    s.counter.setValue(30000);
    s.blend.setEnabled(false);
    const wb::AnimationHandle h = s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f));
    s.ctx.update(0.2);
    CHECK(s.clock.total == Approx(0.2));
    CHECK(s.counter.displayedValue() == 12000);
    CHECK(h.elapsed() == Approx(0.2));
    CHECK(s.blend.style().background.r == 120);
    s.ctx.setTheme(theme(kWhite, kBlack), 0.4f);
    s.ctx.update(0.4);
    CHECK(s.blend.style().background.r == 0);
}

// ---- What changes course ----

TEST_CASE("animation start: one that changes course is first where it would be") {
    for (const bool hidden : {false, true}) {
        CAPTURE(hidden);
        Stage s(hidden);
        wb::AnimationHandle first, second;
        s.inUpdate(0, [&] {
            s.counter.setValue(30000);
            s.bar.setValue(0);
            s.cross.setSpread(1);
            s.blend.setEnabled(false);
            s.trigger.setEnabled(false);
            first = s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f));
        });
        s.inUpdate(0.1 + kFrame, [&] {
            s.counter.setValue(0);
            CHECK(s.counter.displayedValue() == 6000);
            s.bar.setValue(100);
            CHECK(s.bar.displayedValue() == Approx(50));
            s.cross.setSpread(0);
            CHECK(s.cross.displayedSpread() == 1);
            s.blend.setEnabled(true);
            second = wb::animate(s.panel).duration(0.5f).ease(kLinear).fadeTo(0).start();
            CHECK(s.panel.opacity() == Approx(0.2));
            CHECK_FALSE(first.running());
        });
        CHECK(s.counter.displayedValue() == Approx(6000 * (1 - kFrame / 0.5)).epsilon(0.001));
        CHECK(s.panel.opacity() == Approx(0.2 * (1 - kFrame / 0.5)));
        CHECK(second.elapsed() == Approx(kFrame));
        CHECK(std::abs(s.blend.style().background.r - 60 * (1 - kFrame / 0.4)) <= 1.5);
    }
}

TEST_CASE("animation start: a theme's blend that a state or another theme interrupts after a rest") {
    for (const bool hidden : {false, true})
        for (const bool byTheme : {false, true}) {
            Stage s(hidden);
            s.inUpdate(0, [&] { s.ctx.setTheme(theme(kWhite, kBlack), 10.f); });
            s.inUpdate(5 + kFrame, [&] {
                if (byTheme) s.ctx.setTheme(theme(kBlack, kBlack), 0.4f);
                else s.blend.setEnabled(false);
            });
            // OutCubic, half way: 7/8. Then one frame towards black.
            const float shown = s.blend.style().background.r;
            CHECK(shown > 180);
            CHECK(shown < 211);
            s.ctx.update(0.4);
            CHECK(s.blend.style().background.r == 0);
        }
}

TEST_CASE("animation start: an instance that ended in the rest ends before another takes its property") {
    for (const auto fill : {wb::AnimFill::Hold, wb::AnimFill::Revert}) {
        Stage s(true);
        auto a = opacity(0, 0.5f, 0.3f);
        a->fill = fill;
        wb::AnimationEnd how = wb::AnimationEnd::Stopped;
        int ends = 0;
        s.inUpdate(0, [&] {
            s.ctx.animator().start(s.panel, a, {.onFinish = [&](wb::AnimationEnd e) {
                                       how = e;
                                       ++ends;
                                   }});
        });
        s.inUpdate(10, [&] {
            wb::animate(s.panel).duration(0.5f).ease(kLinear).fadeTo(0);
            CHECK(s.panel.opacity() == (fill == wb::AnimFill::Hold ? 0.5f : 1.f));
        });
        CHECK(ends == 1);
        CHECK(how == wb::AnimationEnd::Completed);
    }
}

TEST_CASE("animation start: every way into another state counts from the update it happens in") {
    enum class Way { Self, Parent, Inherited, Hover, Move, Checked };
    for (const Way way : {Way::Self, Way::Parent, Way::Inherited, Way::Hover, Way::Move, Way::Checked})
        for (const double rest : kRests) {
            CAPTURE(static_cast<int>(way));
            CAPTURE(rest);
            Rig f;
            auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
            t->rule({"", "blend"}, {.background = kBlack, .transitionSeconds = 0.4f, .transitionEase = wb::Easing{kLinear}});
            for (const auto state : {wb::WidgetState::Disabled, wb::WidgetState::Hovered, wb::WidgetState::Checked})
                t->rule({"", "blend", state}, {.background = kWhite});
            f.ctx.setTheme(t);
            auto& off = f.page.add<wb::Column>();
            off.setEnabled(false);
            auto& inner = f.menu.add<wb::Column>();
            auto& sw = inner.add<wb::Switch>("On");
            auto& host = f.menu.add<wb::Button>("Like");
            host.setCheckable(true).setChecked(true);
            wb::Widget& w = way == Way::Inherited ? static_cast<wb::Widget&>(host.add<wb::Panel>()) : sw;
            w.setTag("blend");
            f.ctx.update(0);
            f.ctx.update(1);
            f.ctx.render();
            REQUIRE(w.style().background == kBlack);
            if (way == Way::Checked) f.menu.setVisible(false);
            f.ctx.update(0);
            if (way == Way::Hover)
                f.ctx.queueEvent(f.win.id(), wb::PointerEvent{.action = wb::PointerAction::Move, .pos = sw.bounds().center()});
            f.inUpdate(rest, [&] {
                if (way == Way::Self) sw.setEnabled(false);
                if (way == Way::Parent) f.menu.setEnabled(false);
                if (way == Way::Inherited) w.setInheritedStates(wb::WidgetState::Checked);
                if (way == Way::Move) sw.moveTo(off);
                if (way == Way::Checked) sw.setChecked(true);
            });
            CHECK(w.style().background.r == 10);  // 240 in 0.4 s
            f.ctx.update(0.4 - 2 * kFrame);
            CHECK(w.style().background.r == 230);
            f.ctx.update(kFrame);
            CHECK(w.style().background.r == 240);
        }
}

TEST_CASE("animation start: two themes, or two animations, in one update") {
    Stage s(false);
    s.inUpdate(5, [&] {
        s.ctx.setTheme(theme(kWhite, kWhite), 10.f);
        s.ctx.setTheme(theme(kBlack, kBlack), 0.4f);  // from black still: the first was never seen
    });
    CHECK(s.blend.style().background.r == 0);
    s.inUpdate(5, [&] {
        s.ctx.animator().start(s.panel, opacity(1, 0, 5));
        CHECK(wb::animate(s.panel).duration(0.5f).ease(kLinear).fadeTo(0.5f).start().running());
        CHECK(s.panel.opacity() == 1);
    });
}

TEST_CASE("animation start: what another animation takes over: scaled, held, and in part") {
    Stage s(false);
    auto& scaled = s.menu.add<wb::Panel>();
    auto& held = s.menu.add<wb::Panel>();
    auto& part = s.menu.add<wb::Panel>();
    s.ctx.update(0);
    s.ctx.animator().setTimeScale(0.5f);
    wb::AnimationHandle h, two;
    s.inUpdate(0, [&] {
        scaled.setTimeScale(0.5f);
        s.ctx.animator().start(scaled, opacity(0, 1, 1));
        h = s.ctx.animator().start(held, opacity(0, 1, 1));
        h.pause();
        two = wb::animate(part).duration(1).ease(kLinear).fade(0, 1).slideFrom(wb::Edge::Left, 100).start();
    });
    s.inUpdate(0.4 + kFrame, [&] {
        for (wb::Widget* w : {&scaled, &held, &part}) wb::animate(*w).duration(1).ease(kLinear).fadeTo(0);
        CHECK(scaled.opacity() == Approx(0.1));
        CHECK(held.opacity() == 0);
        CHECK(part.opacity() == Approx(0.2));
    });
    // What it kept has the whole update once.
    REQUIRE(two.running());
    CHECK(two.elapsed() == Approx(0.2 + kFrame / 2));
}

TEST_CASE("animation start: from onFinish, what runs has had the update already") {
    Stage s(false);
    s.inUpdate(0, [&] {
        s.counter.setValue(30000);
        s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f));
        s.ctx.animator().start(s.handler, opacity(0, 1, 0.1f), {.onFinish = [&](wb::AnimationEnd) {
                                   s.counter.setValue(0);
                                   wb::animate(s.panel).duration(1).fadeTo(0);
                               }});
    });
    s.ctx.update(0.2);
    CHECK(s.counter.displayedValue() == 12000);
    CHECK(s.panel.opacity() == Approx(0.4));
}

TEST_CASE("animation start: a heal keeps the hold that a bar slept through") {
    const auto after = [](std::vector<double> steps) {
        Rig f;
        auto& bar = addBar(f.menu);
        f.ctx.update(0);
        f.inUpdate(0, [&] { bar.setValue(20); });
        for (const double dt : steps) f.ctx.update(dt);
        f.inUpdate(0, [&] { bar.setValue(40); });
        f.ctx.update(0.35);
        return bar.trailingValue();
    };
    const float awake = after(std::vector<double>(27, kFrame));  // 0.45 s, then 0.35: 0.2 s of drain
    CHECK(awake < 80);
    CHECK(after({0.25, 0.1, 0.1}) == Approx(awake).epsilon(0.01));
}

TEST_CASE("animation start: a bar that sleeps through its hold, in sight") {
    for (const bool slept : {false, true}) {
        CAPTURE(slept);
        Rig f;
        auto& bar = addBar(f.menu);
        f.ctx.update(0);
        f.inUpdate(0, [&] { bar.setValue(50); });
        f.ctx.update(0.25);  // the fill is there, the lag holds until 0.6
        if (slept) f.ctx.update(0.1);
        REQUIRE(f.ctx.timeUntilNextTimer().value_or(0) > 0.2);
        const double rest = 0.2;
        f.inUpdate(rest, [&] { bar.setValue(0); });
        CHECK(bar.displayedValue() == Approx(50 - 50 * kFrame / 0.2));
        CHECK(bar.trailingValue() == 100);
        f.ctx.update(0.6 - kFrame);
        CHECK(bar.displayedValue() == 0);
        CHECK(bar.trailingValue() == Approx(100).epsilon(0.001));
        f.ctx.update(0.2);
        CHECK(bar.trailingValue() == Approx(50).epsilon(0.001));
        // The lag had begun to drain when the next hit came: it holds where it was by then.
        f.inUpdate(0, [&] { bar.setValueImmediate(100).setValue(50); });
        f.ctx.update(0.25);
        f.inUpdate(0.55 + kFrame, [&] { bar.setValue(0); });
        CHECK(bar.trailingValue() == Approx(75).epsilon(0.001));
    }
}

TEST_CASE("animation start: changed in every update of a slow app, it loses no time") {
    // 20 updates a second, and a target that keeps moving away.
    Rig f;
    auto& bar = addBar(f.menu);
    bar.setTiming(0.2f, 0, 1).setValueImmediate(0);
    f.ctx.update(0);
    f.inUpdate(0, [&] { bar.setValue(50); });
    for (int i = 1; i <= 10; ++i) f.inUpdate(0.05, [&] { bar.setValue(50 + static_cast<float>(i) * 0.001f); });
    CHECK(bar.displayedValue() == Approx(25).epsilon(0.01));  // half of its second
}

TEST_CASE("animation start: a scroll begun while the area ticks for another reason") {
    for (const double rest : kRests) {
        Stage s(false);
        float seen = 0;
        s.area.onTick([&](float dt) { return (seen += dt) < 100; });
        s.ctx.update(kFrame);
        s.inUpdate(rest, [&] { s.area.scrollTo({0, 600}, {.seconds = 0.5f, .ease = kLinear}); });
        CHECK(s.area.scrollOffset().y == Approx(600 * kFrame / 0.5));
        CHECK(seen == Approx(rest + kFrame));  // the handler ran before
        // And a handler set while the scroll runs.
        float late = 0;
        s.inUpdate(0.1, [&] {
            s.area.onTick([&](float dt) {
                late += dt;
                return true;
            });
        });
        CHECK(late == Approx(kFrame));
        CHECK(s.area.scrollOffset().y == Approx(600 * (kFrame + 0.1) / 0.5));
    }
}

TEST_CASE("animation start: a transient spawned among others is not aged by the update") {
    Stage s(false);
    s.layer.spawnNumber(wb::Vec2{10, 10}, 1);
    s.ctx.update(kFrame);
    s.inUpdate(0.2, [&] {
        s.layer.spawnNumber(wb::Vec2{10, 10}, 2);
        s.layer.spawnNumber(wb::Vec2{10, 10}, 3);
    });
    REQUIRE(s.layer.liveCount() == 3);
    CHECK(wb::TestAccess::transientAt(s.layer, 0).age == Approx(0.2 + kFrame));
    CHECK(wb::TestAccess::transientAt(s.layer, 1).age == Approx(kFrame));
    CHECK(wb::TestAccess::transientAt(s.layer, 2).age == Approx(kFrame));
}

// ---- Set from a tick ----

TEST_CASE("animation start: a value set from another widget's tick, whichever ticks first") {
    for (const double rest : kRests)
        for (const bool hidden : {false, true})
            for (const bool setterFirst : {false, true})
                for (const bool running : {false, true}) {
                    CAPTURE(rest);
                    CAPTURE(hidden);
                    CAPTURE(setterFirst);
                    CAPTURE(running);
                    Rig f;
                    auto& setter = f.page.add<wb::Panel>();
                    auto& c = f.menu.add<wb::Counter>();
                    c.setSeconds(20).setEasing(kLinear);
                    bool set = false;
                    const auto listen = [&] {
                        setter.onTick([&](float) {
                            if (set) c.setValue(0);
                            return true;
                        });
                    };
                    c.setValueImmediate(20000);
                    f.menu.setVisible(!hidden);
                    f.ctx.update(0);
                    if (setterFirst) listen();
                    if (running) c.setValue(40000);
                    if (!setterFirst) listen();
                    f.ctx.update(0);
                    set = true;
                    f.ctx.update(rest);
                    set = false;
                    const double from = running ? 20000 + 1000 * rest : 20000;
                    // Where it would be, less the frame that is the new count's; no more than that.
                    CHECK(static_cast<double>(c.displayedValue()) <= from + 1);
                    CHECK(static_cast<double>(c.displayedValue()) >= from - (1000 + from / 20) * kFrame - 1);
                    const auto shown = static_cast<double>(c.displayedValue());
                    f.ctx.update(10);  // and then all of its time
                    CHECK(static_cast<double>(c.displayedValue()) == Approx(shown - from / 2).epsilon(0.01));
                }
}

namespace {
// Sets its value from its own tick.
struct Self : wb::Counter {
    enum class When { No, Before, After, Between } when = When::No;
    float total = 0;

protected:
    WB_TEST_NOINLINE bool tick(float dt) override {
        total += dt;
        const When w = when;
        when = When::No;
        if (w == When::Before) setValue(0);
        if (w == When::Between) {
            wb::Counter::tick(dt / 2);
            setValue(0);
            return wb::Counter::tick(dt / 2);
        }
        const bool more = wb::Counter::tick(dt);
        if (w == When::After) setValue(0);
        return more || w == When::After;
    }
};
}  // namespace

TEST_CASE("animation start: a value set from the widget's own tick") {
    using When = Self::When;
    for (const bool hidden : {false, true})
        for (const When when : {When::Before, When::After, When::Between}) {
            CAPTURE(hidden);
            CAPTURE(static_cast<int>(when));
            Rig f;
            auto& c = f.menu.add<Self>();
            c.setSeconds(20).setEasing(kLinear);
            f.menu.setVisible(!hidden);
            f.ctx.update(0);
            c.setValue(20000);
            f.ctx.update(0);
            c.when = when;
            f.ctx.update(10);
            CHECK(c.total == Approx(10));  // its own part has all of the time
            const double from = when == When::Between ? 5000 : 10000;
            CHECK(static_cast<double>(c.displayedValue()) <= from + 1);
            CHECK(static_cast<double>(c.displayedValue()) >= from - (1000 + from / 20) * kFrame - 1);
        }
}

// ---- Traps ----

TEST_CASE("animation start: what was given ahead counts only in its own update") {
    // The setter's update never reaches the counter's tick.
    for (const int how : {0, 1, 2}) {
        CAPTURE(how);
        Rig f;
        auto& bad = f.page.add<wb::Panel>();
        auto& c = f.menu.add<wb::Counter>();
        c.setSeconds(20).setEasing(kLinear);
        bool broken = false;
        bad.onTick([&](float) {
            if (broken) throw std::runtime_error("a tick");
            return true;
        });
        f.menu.setVisible(false);
        f.ctx.update(0);
        f.inUpdate(0, [&] { c.setValue(20000); });
        const auto change = [&] {
            c.setValue(20001);
            CHECK(c.displayedValue() == Approx(5000 - 1000 * kFrame).epsilon(0.001));
            if (how == 0) broken = true;
            if (how == 1) f.ctx.animator().setTimeScale(0);
            if (how == 2) throw std::runtime_error("a handler");
        };
        if (how == 1) f.inUpdate(5, change);
        else CHECK_THROWS(f.inUpdate(5, change));
        broken = false;
        f.ctx.animator().setTimeScale(1);
        const auto from = static_cast<double>(c.displayedValue());
        f.ctx.update(5);
        CHECK(static_cast<double>(c.displayedValue()) == Approx(from + (20001 - from) / 4).epsilon(0.001));
    }
}

TEST_CASE("animation start: an update that throws, then a long one") {
    Stage s(false);
    wb::AnimationHandle h;
    CHECK_THROWS(s.inUpdate(10, [&] {
        s.counter.setValue(30000);
        s.clock.go();
        s.blend.setEnabled(false);
        h = s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f));
        throw std::runtime_error("a handler");
    }));
    CHECK(s.counter.displayedValue() == 0);
    // Begun before this one: they get all of it.
    s.ctx.update(0.25);
    CHECK(s.counter.displayedValue() == 15000);
    CHECK(s.clock.total == Approx(0.25));
    CHECK(h.elapsed() == Approx(0.25));
}

TEST_CASE("animation start: times that are no times, and time scales") {
    for (const double dt : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        Stage s(false);
        s.inUpdate(dt, [&] { s.counter.setValue(30000); });
        CHECK(s.counter.displayedValue() == 0);
        s.ctx.update(0.1);
        CHECK(s.counter.displayedValue() == 6000);
    }
    Stage s(false);
    wb::AnimationHandle h;
    const auto start = [&] {
        s.counter.setValueImmediate(0);
        s.counter.setValue(30000);
        h = s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f));
    };
    // One frame of real time, scaled: also a subtree's scale.
    s.ctx.animator().setTimeScale(3);
    s.menu.setTimeScale(2);
    s.inUpdate(10, start);
    CHECK(s.counter.displayedValue() == Approx(30000 * 6 * kFrame / 0.5));
    CHECK(h.elapsed() == Approx(6 * kFrame));
    // The style transitions follow the subtree's alone.
    s.inUpdate(10, [&] { s.blend.setEnabled(false); });
    CHECK(std::abs(s.blend.style().background.r - 240 * 2 * kFrame / 0.4) <= 1);
    // Frozen: nothing, and nothing banked.
    s.ctx.animator().setTimeScale(0);
    s.inUpdate(10, start);
    CHECK(s.counter.displayedValue() == 0);
    CHECK_FALSE(s.ctx.timeUntilNextTimer().has_value());
    // So large that one frame is its whole length.
    s.ctx.animator().setTimeScale(1e30f);
    s.inUpdate(10, start);
    CHECK(s.counter.displayedValue() == 30000);
    CHECK_FALSE(h.running());
    // Changed in the handler that starts it: the new scale counts.
    s.ctx.animator().setTimeScale(1);
    s.menu.setTimeScale(1);
    s.ctx.update(0);
    s.inUpdate(10, [&] {
        start();
        s.menu.setTimeScale(0.5f);
    });
    CHECK(s.counter.displayedValue() == Approx(30000 * 0.5 * kFrame / 0.5));
}

TEST_CASE("animation start: under reduced motion it still ends at once") {
    Stage s(false);
    s.ctx.setReducedMotionOverride(true);
    wb::AnimationHandle h;
    s.inUpdate(10, [&] {
        h = s.ctx.animator().start(s.panel, opacity(0, 0.5f, 0.5f));
        s.blend.setEnabled(false);
    });
    CHECK_FALSE(h.running());
    CHECK(s.panel.opacity() == 0.5f);
    CHECK(s.blend.style().background.r == 240);
}

TEST_CASE("animation start: a slot used again, seek, pause, and starts from a callback") {
    Stage s(false);
    wb::AnimationHandle a, b, c;
    s.inUpdate(10, [&] {
        a = s.ctx.animator().start(s.panel, opacity(0, 1, 1));
        a.stop();
    });
    s.ctx.update(0);
    s.inUpdate(10, [&] { b = s.ctx.animator().start(s.panel, opacity(0, 1, 1)); });  // a's slot
    CHECK(b.elapsed() == Approx(kFrame));
    s.ctx.update(0.25);
    CHECK(b.elapsed() == Approx(0.25 + kFrame));
    s.inUpdate(10, [&] {
        c = s.ctx.animator().start(s.panel, opacity(0, 1, 1));
        c.seek(0.5f);
    });
    CHECK(c.elapsed() == Approx(0.5 + kFrame));
    c.pause();
    s.ctx.update(10);
    CHECK(c.elapsed() == Approx(0.5 + kFrame));
    c.resume();
    s.ctx.update(0.1);
    CHECK(c.elapsed() == Approx(0.6 + kFrame));
    // From onFinish and from a tick: from the next update on, with all of its time.
    wb::AnimationHandle next, ticked;
    s.inUpdate(kFrame, [&] {
        s.ctx.animator().start(s.panel, opacity(0, 1, 0.01f), {.onFinish = [&](wb::AnimationEnd) {
                                   next = s.ctx.animator().start(s.panel, opacity(0, 1, 5));
                               }});
        s.handler.onTick([&](float) {
            ticked = s.ctx.animator().start(s.handler, opacity(0, 1, 5));
            return false;
        });
    });
    REQUIRE(next.running());
    CHECK(next.elapsed() == 0);
    CHECK(ticked.elapsed() == 0);
    s.ctx.update(2);
    CHECK(next.elapsed() == 2);
    CHECK(ticked.elapsed() == 2);
}

TEST_CASE("animation start: the wait after such an update is the animation's own") {
    Rig f;
    auto& p = f.menu.add<wb::Panel>();
    auto& clock = f.menu.add<Clock>();
    f.ctx.update(1);
    f.ctx.update(1);
    wb::AnimationHandle h;
    f.inUpdate(10, [&] { h = f.ctx.animator().start(p, opacity(0, 1, 0.5f, 2)); });
    CHECK(f.ctx.timeUntilNextTimer().value() == Approx(2 - kFrame));
    f.ctx.update(f.ctx.timeUntilNextTimer().value());
    CHECK(p.opacity() < 0.01f);
    CHECK(f.ctx.timeUntilNextTimer() == 0.0);
    h.stop();
    f.ctx.update(0);
    // A ticker put to sleep in the handler that starts it.
    f.inUpdate(10, [&] {
        clock.go();
        clock.nap(1);
    });
    CHECK(clock.ticks == 0);
    CHECK(f.ctx.timeUntilNextTimer().value() == Approx(1 - kFrame));
    f.ctx.update(f.ctx.timeUntilNextTimer().value());
    CHECK(clock.ticks == 1);
    CHECK(clock.total == Approx(1));
    // An endless one starts at its first values, whatever the rest.
    auto loop = opacity(0, 1, 1);
    loop->repeat = -1;
    f.inUpdate(10.5, [&] { h = f.ctx.animator().start(p, loop); });
    CHECK(p.opacity() == Approx(kFrame));
    f.ctx.update(2.5);
    CHECK(p.opacity() == Approx(0.5 + kFrame));
}

TEST_CASE("animation start: a theme change that restarts an animation by name keeps its time") {
    Stage s(false);
    const auto named = [](float to) {
        auto t = theme(kBlack, kWhite);
        auto a = opacity(0, to, 4);
        a->name = "in";
        t->setAnimation(a);
        t->rule({"Panel", "trigger", wb::WidgetState::Disabled}, {.onEnter = a});
        return t;
    };
    s.ctx.setTheme(named(1));
    s.ctx.update(0);
    s.inUpdate(kFrame, [&] { s.trigger.setEnabled(false); });
    s.ctx.update(1);
    const float before = s.trigger.opacity();
    CHECK(before == Approx(0.25).epsilon(0.1));
    s.inUpdate(1, [&] { s.ctx.setTheme(named(0.5f)); });
    CHECK(s.trigger.opacity() == Approx((before + 0.25) / 2).epsilon(0.02));
}

// ---- Ahead of an announced update (wb::App's handlers) ----

TEST_CASE("animation start: a handler ahead of the update finds the time that has passed") {
    for (const bool hidden : {false, true}) {
        Stage s(hidden);
        s.inUpdate(0, [&] { s.counter.setValue(30000); });
        const double time = s.ctx.time();
        UpdateHook::announce(s.ctx, 0.1 + kFrame);
        CHECK(s.ctx.time() == time);
        s.counter.setValue(0);
        CHECK(s.counter.displayedValue() == 6000);
        s.counter.setValue(6001);
        CHECK(s.counter.displayedValue() == 6000);  // once
        s.ctx.update(0.1 + kFrame);
        UpdateHook::done(s.ctx);
        CHECK(s.counter.displayedValue() == 6000);
        s.ctx.update(1);
        CHECK(s.counter.displayedValue() == 6001);
    }
}

TEST_CASE("animation start: an announced update that comes late, or with more time") {
    // The handler threw: the next step says more time, and its update takes it.
    Stage s(false);
    UpdateHook::announce(s.ctx, 10);
    s.counter.setValue(30000);
    s.clock.go();
    CHECK(s.ctx.timeUntilNextTimer() == 0.0);
    UpdateHook::announce(s.ctx, 10.5);
    const wb::AnimationHandle h = s.ctx.animator().start(s.panel, opacity(0, 1, 0.5f));
    s.ctx.update(10.5);
    UpdateHook::done(s.ctx);
    CHECK(s.counter.displayedValue() == 1000);
    CHECK(s.clock.total == Approx(kFrame));
    CHECK(h.elapsed() == Approx(kFrame));
    // It is over: between updates as ever.
    s.ctx.update(0.1);
    CHECK(s.clock.total == Approx(0.1 + kFrame));
    s.ctx.update(1);
    s.clock.total = 0;
    s.clock.go();
    s.ctx.update(0.1);
    CHECK(s.clock.total == Approx(0.1));
}

TEST_CASE("animation start: an update inside the handler, and an announcement inside an update") {
    Stage s(false);
    UpdateHook::announce(s.ctx, 10);
    s.counter.setValue(30000);
    s.ctx.update(kFrame);  // the handler's own
    CHECK(s.counter.displayedValue() == 1000);
    s.clock.go();
    s.ctx.update(10);
    UpdateHook::done(s.ctx);
    CHECK(s.counter.displayedValue() == 2000);
    CHECK(s.clock.total == Approx(kFrame));
    s.ctx.update(0.1);
    CHECK(s.counter.displayedValue() == 8000);
    // An App's iterate inside a handler of an update: that update goes on as it was.
    s.clock.total = 0;
    s.inUpdate(0.25, [&] {
        UpdateHook::announce(s.ctx, 0);
        UpdateHook::done(s.ctx);
        s.counter.setValue(0);  // it still finds the time that has passed
        CHECK(s.counter.displayedValue() == 22000);
        s.handler.onTick([&](float dt) {
            s.handled += dt;
            return true;
        });
    });
    CHECK(s.clock.total == Approx(0.25));
    CHECK(s.handled == Approx(kFrame));
}

TEST_CASE("animation start: a flipbook set ahead of the update starts at its first frame") {
    for (const double rest : kRests) {
        Rig f;
        auto& b = f.menu.add<wb::Panel>();
        b.layout().preferred.h = 40;
        wb::NineSlice n;
        n.texture = static_cast<wb::TextureId>(9001);
        n.textureSize = {64, 16};
        n.region = {0, 0, 16, 16};
        n.frames = {.count = 4, .fps = 20, .loop = false};
        f.ctx.update(0);
        UpdateHook::announce(f.ctx, rest);
        b.setSkin("", wb::WidgetState::Normal, wb::PartSkin{.skin = n});
        f.ctx.update(rest);
        UpdateHook::done(f.ctx);
        f.ctx.paintWindow(f.win);
        REQUIRE(f.ctx.timeUntilNextTimer().has_value());
        CHECK(f.ctx.timeUntilNextTimer().value() == Approx(0.05 - kFrame).epsilon(0.02));
    }
}

// ---- A subclass of a bar that sleeps ----

namespace {
struct Counting : wb::ValueBar {
    float total = 0;

protected:
    WB_TEST_NOINLINE bool tick(float dt) override {
        total += dt;
        return wb::ValueBar::tick(dt);
    }
    WB_TEST_NOINLINE bool ticksWhenHidden() const override { return true; }
};
}  // namespace

TEST_CASE("animation start: a subclass's tick has the time a bar slept, also after a hit") {
    for (const bool inside : {false, true}) {
        CAPTURE(inside);
        Rig f;
        auto& bar = f.menu.add<Counting>();
        bar.setRange(0, 100).setTiming(0.2f, 2, 0.4f).setEasing(kLinear).setValueImmediate(100);
        f.ctx.update(0);
        bar.setValue(50);
        f.ctx.update(0.25);
        f.ctx.update(1);  // asleep
        if (inside) {
            f.inUpdate(0.5, [&] { bar.setValue(20).setValue(0); });
            CHECK(bar.displayedValue() == Approx(50 - 50 * kFrame / 0.2));
        } else {
            bar.setValue(0);
            f.ctx.update(0.1);
            f.ctx.update(0.4);
            CHECK(bar.displayedValue() == 0);
        }
        f.ctx.update(5);
        CHECK(bar.total == Approx(0.25 + 1 + 0.5 + 5));
    }
}

// ---- A running scroll that gets a new target ----

namespace {
struct Scrolls : Rig {
    wb::ScrollArea& area = menu.add<wb::ScrollArea>();
    wb::Column& column = area.add<wb::Column>();
    wb::Panel& a = column.add<wb::Panel>();
    wb::Panel& b = column.add<wb::Panel>();
    int emitted = 0;
    wb::ScopedConnection count = area.scrolled.connect([this](wb::Vec2) { ++emitted; });
    explicit Scrolls(bool smooth = false) {
        area.layout().preferred.h = 100;
        a.layout().preferred.h = 50000;
        b.layout().preferred.h = 50000;
        area.setSmoothScrolling(smooth).setKeyboardScroll(wb::KeyboardScroll::Always);
        ctx.update(0);
        ctx.update(1);
        area.focus();
        ctx.update(1);
    }
    float y() const { return area.scrollOffset().y; }
};
}  // namespace

TEST_CASE("animation start: a scroll that gets a new target in every update of a slow app loses no time") {
    const auto after = [](int fps) {
        Scrolls s;
        for (int i = 1; i <= fps; ++i)
            s.inUpdate(1.0 / fps, [&] { s.area.scrollTo({0, 50000.f + static_cast<float>(i)}, {.seconds = 1, .ease = kLinear}); });
        CHECK(s.emitted == fps);  // once a frame: not from the setter
        return s.y();
    };
    const float awake = after(60);
    CHECK(awake > 31000);
    for (const int fps : {30, 20, 10}) {
        CAPTURE(fps);
        CHECK(after(fps) == Approx(awake).epsilon(0.03));
    }
}

TEST_CASE("animation start: a page key held down, and reveals, go as far in a slow app") {
    for (const bool key : {true, false}) {
        CAPTURE(key);
        const auto after = [&](int fps) {
            Scrolls s(true);
            for (int i = 0; i < fps; ++i) {
                // Ten times a second, whatever the rate.
                const bool now = i % (fps / 10) == 0;
                if (now && key) s.ctx.queueEvent(s.win.id(), wb::KeyEvent{wb::Key::PageDown, true, false, {}});
                s.inUpdate(1.0 / fps, [&] {
                    if (now && !key) s.area.scrollToChild(s.b, i / (fps / 10) % 2 ? wb::RevealAlign::Start : wb::RevealAlign::End);
                });
            }
            s.ctx.update(1.0 / fps - kFrame);  // as long after each press as at 60 a second
            return s.y();
        };
        const float awake = after(60);
        CHECK(awake > 100);
        for (const int fps : {30, 20, 10}) {
            CAPTURE(fps);
            CHECK(after(fps) == Approx(awake).epsilon(0.001));
        }
    }
}

TEST_CASE("animation start: a running scroll with a new target goes on from where it is by now") {
    for (const bool hidden : {false, true})
        for (const bool ahead : {false, true}) {
            CAPTURE(hidden);
            CAPTURE(ahead);
            Scrolls s;
            s.inUpdate(0, [&] { s.area.scrollTo({0, 1000}, {.seconds = 1, .ease = kLinear}); });
            s.menu.setVisible(!hidden);
            const auto change = [&] {
                s.area.scrollTo({0, 1500}, {.seconds = 1, .ease = kLinear});
                s.area.scrollTo({0, 2000}, {.seconds = 1, .ease = kLinear});  // the second goes on from there too
                CHECK(s.y() == 0);
            };
            if (ahead) {
                UpdateHook::announce(s.ctx, 0.2 + kFrame);
                change();
                s.ctx.update(0.2 + kFrame);
                UpdateHook::done(s.ctx);
            } else {
                s.inUpdate(0.2 + kFrame, change);
            }
            if (hidden) {  // it lands at once, as ever
                CHECK(s.y() == 2000);
                continue;
            }
            CHECK(s.y() == Approx(200 + 1800 * kFrame));
            s.ctx.update(0.5);
            CHECK(s.y() == Approx(1100 + 1800 * kFrame));
            // One that had arrived meanwhile: from its end.
            s.inUpdate(10, [&] { s.area.scrollTo({0, 1000}, {.seconds = 1, .ease = kLinear}); });
            CHECK(s.y() == Approx(2000 - 1000 * kFrame));
            s.ctx.update(1);
            CHECK(s.y() == 1000);
            CHECK_FALSE(s.area.scrollAnimating());
        }
}

// ---- Resumed, sought, thawed, and held still ----

namespace {
// Everything that a pause or a time scale holds, on its way: 20 s each, linear.
struct Held : Rig {
    enum class By { Handle, Animator, Subtree, Ancestor };
    wb::Column& held = menu.add<wb::Column>();
    wb::Panel& panel = held.add<wb::Panel>();
    wb::Panel& blend = held.add<wb::Panel>();
    wb::Counter& counter = held.add<wb::Counter>();
    Clock& clock = held.add<Clock>();
    wb::Panel& free = menu.add<wb::Panel>();
    Clock& freeClock = menu.add<Clock>();
    wb::AnimationHandle h, freeH;
    By by;
    int ends = 0;
    explicit Held(By b, bool hidden) : by(b) {
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({"Panel", "blend"}, {.background = kBlack, .transitionSeconds = 20, .transitionEase = wb::Easing{kLinear}});
        t->rule({"Panel", "blend", wb::WidgetState::Disabled}, {.background = wb::Color{200, 200, 200, 255}});
        ctx.setTheme(t);
        blend.setTag("blend");
        counter.setSeconds(20).setEasing(kLinear);
        clock.length = freeClock.length = 1000;
        ctx.update(0);
        ctx.update(1);
        menu.setVisible(!hidden);
        ctx.update(0);
        inUpdate(0, [&] {
            h = ctx.animator().start(panel, opacity(0, 1, 20), {.onFinish = [this](wb::AnimationEnd) { ++ends; }});
            freeH = ctx.animator().start(free, opacity(0, 1, 20));
            blend.setEnabled(false);
            counter.setValue(20000);
            clock.go();
            freeClock.go();
        });
    }
    void hold(bool on) {
        switch (by) {
        case By::Handle:
            if (on) h.pause();
            else h.resume();
            break;
        case By::Animator: ctx.animator().setTimeScale(on ? 0.f : 1.f); break;
        case By::Subtree: held.setTimeScale(on ? 0.f : 1.f); break;
        case By::Ancestor: menu.setTimeScale(on ? 0.f : 1.f); break;
        }
    }
    // What is held has lived `s` seconds; everything else `all`.
    void check(double s, double all) {
        CAPTURE(static_cast<int>(by));
        const bool subtree = by == By::Subtree || by == By::Ancestor;
        const double ticks = by == By::Handle ? all : s, style = subtree ? s : all;
        CHECK(panel.opacity() == Approx(s / 20));
        CHECK(h.elapsed() == Approx(s));
        CHECK(static_cast<double>(clock.total) == Approx(ticks));
        CHECK(std::abs(static_cast<double>(counter.displayedValue()) - 1000 * ticks) <= 1);
        CHECK(std::abs(static_cast<double>(blend.style().background.r) - 10 * style) <= 1);
        const double other = by == By::Animator || by == By::Ancestor ? s : all;
        CHECK(free.opacity() == Approx(other / 20));
        CHECK(static_cast<double>(freeClock.total) == Approx(other));
    }
};
constexpr Held::By kBys[] = {Held::By::Handle, Held::By::Animator, Held::By::Subtree, Held::By::Ancestor};
}  // namespace

TEST_CASE("animation start: what is resumed or thawed after a rest goes on from where it stood") {
    for (const Held::By by : kBys)
        for (const bool hidden : {false, true})
            for (const bool ahead : {false, true})
                for (const double rest : kRests) {
                    CAPTURE(hidden);
                    CAPTURE(ahead);
                    CAPTURE(rest);
                    Held s(by, hidden);
                    s.ctx.update(2);
                    s.hold(true);
                    s.ctx.update(1);
                    s.check(2, 3);
                    if (ahead) {
                        UpdateHook::announce(s.ctx, rest);
                        s.hold(false);
                        s.ctx.update(rest);
                        UpdateHook::done(s.ctx);
                    } else {
                        s.inUpdate(rest, [&] { s.hold(false); });
                    }
                    s.check(2 + kFrame, 3 + rest);
                    s.ctx.update(4);
                    s.check(6 + kFrame, 7 + rest);
                    // Between updates, and in one of a frame: as ever.
                    s.hold(true);
                    s.ctx.update(0.5);
                    s.hold(false);
                    s.ctx.update(0.5);
                    s.check(6.5 + kFrame, 8 + rest);
                    s.hold(true);
                    s.inUpdate(kFrame / 2, [&] { s.hold(false); });
                    s.check(6.5 + 1.5 * kFrame, 8 + rest + kFrame / 2);
                }
}

TEST_CASE("animation start: what is paused or frozen after a rest is brought up to it first") {
    for (const Held::By by : kBys)
        for (const bool hidden : {false, true})
            for (const bool ahead : {false, true})
                for (const double rest : kRests) {
                    CAPTURE(hidden);
                    CAPTURE(ahead);
                    CAPTURE(rest);
                    Held s(by, hidden);
                    s.ctx.update(2);
                    if (ahead) {
                        UpdateHook::announce(s.ctx, rest);
                        s.hold(true);
                        s.ctx.update(rest);
                        UpdateHook::done(s.ctx);
                    } else {
                        s.inUpdate(rest, [&] { s.hold(true); });
                    }
                    const double stood = 2 + rest - kFrame;
                    s.check(stood, 2 + rest);
                    const int ticks = s.clock.ticks;
                    s.ctx.update(1);
                    s.check(stood, 3 + rest);
                    if (by != Held::By::Handle) CHECK(s.clock.ticks == ticks);
                    s.hold(false);
                    s.ctx.update(1);
                    s.check(stood + 1, 4 + rest);
                    // Held and let go in one update: nothing is lost, nor counted twice.
                    s.inUpdate(1, [&] {
                        s.hold(true);
                        s.hold(false);
                        s.hold(true);
                        s.hold(false);
                    });
                    s.check(stood + 2, 5 + rest);
                    // Let go and held again: it does not move.
                    s.hold(true);
                    s.ctx.update(1);
                    s.inUpdate(1, [&] {
                        s.hold(false);
                        s.hold(true);
                    });
                    s.check(stood + 2, 7 + rest);
                }
}

TEST_CASE("animation start: held still in an update that fails, it still gets the time before") {
    for (const Held::By by : {Held::By::Handle, Held::By::Animator}) {
        Held s(by, false);
        s.ctx.update(2);
        CHECK_THROWS(s.inUpdate(1 + kFrame, [&] {
            s.hold(true);
            throw std::runtime_error("a handler");
        }));
        s.ctx.update(1);
        CHECK(s.h.elapsed() == Approx(3));
        CHECK(s.panel.opacity() == Approx(3.0 / 20));
        s.ctx.update(1);
        CHECK(s.h.elapsed() == Approx(3));
    }
}

TEST_CASE("animation start: paused after its end has passed, an instance ends") {
    Held s(Held::By::Handle, true);
    s.inUpdate(30, [&] {
        s.h.pause();
        CHECK(s.h.elapsed() == Approx(20));
    });
    CHECK(s.ends == 1);
    CHECK(s.panel.opacity() == 1);
}

TEST_CASE("animation start: seek on a running instance gives it one frame of a rest") {
    for (const double rest : kRests) {
        Held s(Held::By::Handle, false);
        s.ctx.update(2);
        s.inUpdate(rest, [&] { s.h.seek(5); });
        CHECK(s.h.elapsed() == Approx(5 + kFrame));
        CHECK(s.freeH.elapsed() == Approx(2 + rest));
        s.ctx.update(1);
        CHECK(s.h.elapsed() == Approx(6 + kFrame));
        s.h.seek(1);  // between updates
        s.ctx.update(0.5);
        CHECK(s.h.elapsed() == Approx(1.5));
        // Paused, then sought: it stands there.
        s.inUpdate(1, [&] {
            s.h.pause();
            s.h.seek(3);
        });
        CHECK(s.h.elapsed() == Approx(3));
    }
}

TEST_CASE("animation start: nested freezes, and one that is lifted under another") {
    Held s(Held::By::Subtree, false);
    s.ctx.update(2);
    s.inUpdate(1 + kFrame, [&] {
        s.hold(true);
        s.menu.setTimeScale(0);
        s.ctx.animator().setTimeScale(0);
    });
    CHECK(s.clock.total == Approx(3));
    CHECK(s.freeClock.total == Approx(3));
    CHECK(s.h.elapsed() == Approx(3));
    s.inUpdate(10, [&] { s.menu.setTimeScale(1); });
    CHECK(s.freeClock.total == Approx(3));
    s.inUpdate(10, [&] { s.ctx.animator().setTimeScale(1); });
    CHECK(s.freeClock.total == Approx(3 + kFrame));
    CHECK(s.clock.total == Approx(3));
    CHECK(s.h.elapsed() == Approx(3));
    s.inUpdate(10, [&] { s.hold(false); });
    CHECK(s.freeClock.total == Approx(13 + kFrame));
    CHECK(s.clock.total == Approx(3 + kFrame));
    CHECK(s.h.elapsed() == Approx(3 + kFrame));
}

TEST_CASE("animation start: a sleeping bar that is frozen keeps the rest of its hold") {
    Rig f;
    auto& bar = addBar(f.menu);
    f.ctx.update(0);
    f.inUpdate(0, [&] { bar.setValue(0); });
    f.ctx.update(0.25);  // the fill is there; the lag holds until 0.6
    f.inUpdate(0.2 + kFrame, [&] { f.menu.setTimeScale(0); });
    f.ctx.update(5);
    CHECK(bar.trailingValue() == 100);
    f.inUpdate(5, [&] { f.menu.setTimeScale(1); });
    CHECK(f.ctx.timeUntilNextTimer().value_or(0) == Approx(0.15 - kFrame).epsilon(0.001));
    f.ctx.update(0.15 - kFrame + 0.2);
    CHECK(bar.trailingValue() == Approx(50).epsilon(0.001));
    // A new value while it is frozen asleep: nothing ticks.
    f.inUpdate(0, [&] { bar.setValueImmediate(100).setValue(0); });
    f.ctx.update(0.25);
    f.ctx.update(0.1);
    f.menu.setTimeScale(0);
    f.inUpdate(1, [&] { bar.setValue(50); });
    CHECK(bar.displayedValue() == 0);
    CHECK(bar.trailingValue() == 100);
}

TEST_CASE("animation start: stopped after a rest, an instance stands where it is by now") {
    enum class How { Stop, All, Announced };
    for (const How how : {How::Stop, How::All, How::Announced})
        for (const bool hidden : {false, true}) {
            CAPTURE(static_cast<int>(how));
            CAPTURE(hidden);
            Stage s(hidden);
            std::vector<wb::AnimationEnd> ends;
            wb::AnimationHandle h, over;
            s.inUpdate(0, [&] {
                const auto note = [&](wb::AnimationEnd e) { ends.push_back(e); };
                h = s.ctx.animator().start(s.panel, opacity(0, 1, 10), {.onFinish = note});
                over = s.ctx.animator().start(s.handler, opacity(0, 0.5f, 2), {.onFinish = note});
            });
            const auto stop = [&] {
                if (how == How::All) s.ctx.animator().stopAll(s.panel);
                else h.stop();
                CHECK_FALSE(h.running());
                CHECK(s.panel.opacity() == Approx(0.5));
                over.stop();
                CHECK(s.handler.opacity() == 0.5f);
            };
            if (how == How::Announced) {
                UpdateHook::announce(s.ctx, 5 + kFrame);
                stop();
                s.ctx.update(5 + kFrame);
                UpdateHook::done(s.ctx);
            } else {
                s.inUpdate(5 + kFrame, stop);
            }
            CHECK(s.panel.opacity() == Approx(0.5));
            CHECK(ends == std::vector{wb::AnimationEnd::Stopped, wb::AnimationEnd::Completed});
        }
}

TEST_CASE("animation start: announced again with more time, what runs gets the difference") {
    Held s(Held::By::Handle, true);
    UpdateHook::announce(s.ctx, 1);
    s.counter.setValue(20001);
    CHECK(s.counter.displayedValue() == 983);
    wb::animate(s.panel).duration(20).ease(kLinear).fadeTo(1);
    CHECK(s.panel.opacity() == Approx((1 - kFrame) / 20));
    UpdateHook::announce(s.ctx, 11);  // the handler threw, and the next step came late
    s.counter.setValue(20002);
    CHECK(static_cast<double>(s.counter.displayedValue()) == Approx(983 + 19018 * 0.5).epsilon(0.001));
    s.freeH.stop();
    CHECK(s.free.opacity() == Approx((11 - kFrame) / 20));
    s.ctx.update(11.5);  // later still: the last value set has a frame, a tick all of it
    UpdateHook::done(s.ctx);
    CHECK(static_cast<double>(s.clock.total) == Approx(11.5));
    CHECK(static_cast<double>(s.counter.displayedValue()) == Approx(10492 + 9510 * kFrame / 20).epsilon(0.0005));
}

TEST_CASE("animation start: an instance that lost one property gets the rest of a late update once") {
    Stage s(true);
    wb::AnimationHandle two;
    s.inUpdate(0, [&] { two = wb::animate(s.panel).duration(20).ease(kLinear).fade(0, 1).slideFrom(wb::Edge::Left, 100).start(); });
    UpdateHook::announce(s.ctx, 1);
    wb::animate(s.panel).duration(1).fadeTo(0);
    UpdateHook::announce(s.ctx, 5);
    wb::animate(s.panel).duration(1).fadeTo(1);
    s.ctx.update(5.5);
    UpdateHook::done(s.ctx);
    CHECK(two.elapsed() == Approx(5.5));
}

TEST_CASE("animation start: a frozen subtree's transition stands where it is by now, layout and animated values too") {
    Rig f;
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Panel", "blend"}, {.background = kBlack, .padding = wb::Insets{0, 0, 0, 0}, .transitionSeconds = 20, .transitionEase = wb::Easing{kLinear}});
    t->rule({"Panel", "blend", wb::WidgetState::Disabled}, {.background = wb::Color{200, 200, 200, 255}, .padding = wb::Insets{40, 40, 40, 40}});
    f.ctx.setTheme(t);
    auto& p = f.menu.add<wb::Panel>();
    auto& other = f.menu.add<wb::Panel>();
    auto& child = p.add<wb::Panel>();
    for (wb::Widget* w : {&p, &other}) w->setTag("blend");
    child.layout().preferred.w = 10;
    f.ctx.update(0);
    f.ctx.update(1);
    f.inUpdate(0, [&] {
        for (wb::Widget* w : {&p, &other}) w->setEnabled(false);
        wb::animate(other).duration(0.01f).color(wb::AnimProperty::Background, wb::Color{9, 8, 7, 255}, wb::Color{9, 8, 7, 255});
    });
    f.ctx.update(0.1);
    const float before = child.bounds().x;
    REQUIRE(other.style().background == wb::Color{9, 8, 7, 255});
    f.inUpdate(9.9 + kFrame, [&] {
        f.menu.setTimeScale(0);
        CHECK(other.style().background == wb::Color{9, 8, 7, 255});
        CHECK(std::abs(p.style().background.r - 100) <= 1);
    });
    CHECK(child.bounds().x - before > 19);
}

TEST_CASE("animation start: a paused instance's time is in its own scale, and ends with it") {
    Held s(Held::By::Handle, false);
    s.held.setTimeScale(0.5f);
    s.inUpdate(10 + kFrame, [&] { s.h.pause(); });
    CHECK(s.h.elapsed() == Approx(5));
    s.h.resume();
    wb::AnimationHandle next;
    s.inUpdate(4, [&] {
        s.h.pause();
        s.h.finish();
    });
    s.ctx.update(0);
    s.inUpdate(kFrame, [&] { next = s.ctx.animator().start(s.panel, opacity(0, 1, 20)); });  // its slot
    CHECK(next.elapsed() == Approx(kFrame / 2));
}

TEST_CASE("animation start: a sleeper that is woken while it is frozen ticks when it is thawed") {
    Rig f;
    auto& c = f.menu.add<Clock>();
    c.length = 1000;
    f.ctx.update(0);
    f.inUpdate(0, [&] { c.go(); });
    f.ctx.update(0.1);
    c.nap(1);
    f.ctx.update(0.2);
    f.menu.setTimeScale(0);
    f.ctx.update(0.1);
    const int ticks = c.ticks;
    c.go();
    f.ctx.update(1);
    CHECK(c.ticks == ticks);
    f.page.setTimeScale(0);  // frozen twice
    f.ctx.update(1);
    CHECK(c.ticks == ticks);
    f.page.setTimeScale(1);
    f.menu.setTimeScale(1);
    f.ctx.update(0.1);
    CHECK(c.total == Approx(0.4));
}

TEST_CASE("animation start: a sleeper woken while the Animator's clock stands still does not tick when it is frozen") {
    Rig f;
    auto& c = f.menu.add<Clock>();
    c.length = 1000;
    f.ctx.update(0);
    f.inUpdate(0, [&] { c.go(); });
    f.ctx.update(0.1);
    c.nap(1);
    f.ctx.update(0.2);
    f.ctx.animator().setTimeScale(0);
    f.ctx.update(0.1);
    const int ticks = c.ticks;
    c.go();
    f.menu.setTimeScale(0);
    f.ctx.update(1);
    CHECK(c.ticks == ticks);
    f.menu.setTimeScale(1);
    f.ctx.animator().setTimeScale(1);
    f.ctx.update(0.1);
    CHECK(c.total == Approx(0.4));
}

TEST_CASE("animation start: a widget's own time scale, and resume() on what runs") {
    Held s(Held::By::Handle, false);
    s.ctx.update(2);
    s.inUpdate(1 + kFrame, [&] {
        s.freeH.resume();  // it was never paused
        s.clock.setTimeScale(0);
        s.panel.setTimeScale(0);
    });
    CHECK(s.freeH.elapsed() == Approx(3 + kFrame));
    CHECK(s.clock.total == Approx(3));
    CHECK(s.h.elapsed() == Approx(3));
    s.inUpdate(5, [&] {
        s.clock.setTimeScale(1);
        s.panel.setTimeScale(1);
    });
    CHECK(s.clock.total == Approx(3 + kFrame));
    CHECK(s.h.elapsed() == Approx(3 + kFrame));
}

// ---- Ended and held still where user code must not run, throws, or runs late in the step ----

namespace {
// Owns its animation, whose setter writes to a member that is destroyed before the animation is.
struct Owner {
    wb::ScopedAnimation running;
    std::vector<float> data = std::vector<float>(100, 0.f);
    Owner(wb::Widget& w, int& calls, wb::AnimFill fill) {
        w.setAnimatableProperty("x", [this, &calls](float v) { ++calls; data[0] = v; }, [] { return 0.f; });
        running = wb::animate(w).duration(5).fill(fill).property("x", 0, 1).start();
    }
};
// The same, for an animation on the widget that owns it.
struct OwnerWidget : wb::Panel {
    std::unique_ptr<Owner> owner;
};
}  // namespace

TEST_CASE("animation start: a ScopedAnimation destroyed after a rest calls no setter for the time before") {
    enum class How { Destroyed, Widget, Window, Context, Assigned };
    for (const How how : {How::Destroyed, How::Widget, How::Window, How::Context, How::Assigned}) {
        CAPTURE(static_cast<int>(how));
        int calls = 0, before = 0;
        auto s = std::make_unique<Rig>();
        wb::Window& other = s->ctx.createWindow({.size{100, 100}});
        auto& w = other.root().add<OwnerWidget>();
        w.owner = std::make_unique<Owner>(w, calls, wb::AnimFill::Hold);
        const wb::AnimationHandle h = w.owner->running.handle();
        s->ctx.update(0.1);
        s->ctx.update(0.1);
        before = calls;
        REQUIRE(before > 0);
        if (how == How::Context) {
            UpdateHook::announce(s->ctx, 2);
            s.reset();
        } else {
            s->inUpdate(2, [&] {
                if (how == How::Destroyed) w.owner.reset();
                else if (how == How::Widget) w.remove();
                else if (how == How::Window) s->ctx.destroyWindow(other);
                else w.owner->running = {};
                if (how == How::Destroyed || how == How::Assigned) CHECK_FALSE(h.running());
            });
            s->ctx.update(1);
        }
        CHECK_FALSE(h.running());
        CHECK(calls == before);
    }
}

TEST_CASE("animation start: a ScopedAnimation with a Revert fill calls the setter once, for the revert") {
    Rig s;
    int calls = 0;
    auto& w = s.menu.add<wb::Panel>();
    std::vector<float> shown;
    w.setAnimatableProperty("x", [&](float v) { ++calls; shown.push_back(v); }, [] { return 7.f; });
    auto a = std::make_unique<wb::ScopedAnimation>(
        wb::animate(w).duration(5).fill(wb::AnimFill::Revert).property("x", 0, 1).start());
    s.ctx.update(0.1);
    calls = 0;
    shown.clear();
    s.inUpdate(2, [&] { a.reset(); });
    s.ctx.update(1);
    CHECK(calls == 1);
    CHECK(shown == std::vector<float>{7});
}

TEST_CASE("animation start: a setter that throws while a stop catches up does not keep the instance running") {
    for (const bool all : {false, true}) {
        CAPTURE(all);
        Rig s;
        auto& w = s.menu.add<wb::Panel>();
        int calls = 0;
        bool broken = false;
        std::vector<wb::AnimationHandle> hs;
        for (const char* name : {"a", "b", "c"}) {
            w.setAnimatableProperty(name, [&](float) {
                ++calls;
                if (broken) throw std::runtime_error("setter " + std::to_string(calls));
            }, [] { return 0.f; });
            hs.push_back(wb::animate(w).duration(5).property(name, 0, 1).start());
        }
        s.ctx.update(0.1);
        s.inUpdate(2, [&] {
            broken = true;
            calls = 0;
            if (all) CHECK_THROWS_WITH(s.ctx.animator().stopAll(w), "setter 1");
            else
                for (auto& h : hs) CHECK_THROWS_AS(h.stop(), std::runtime_error);
            CHECK(calls == 3);
            for (const auto& h : hs) CHECK_FALSE(h.running());
        });
        s.ctx.update(1);
        CHECK(calls == 3);
        CHECK(s.ctx.animator().running() == 0);
    }
}

TEST_CASE("animation start: a handler set in the update that freezes its widget waits for the thaw") {
    Rig s;
    std::vector<float> old, now;
    s.menu.onTick([&](float dt) { old.push_back(dt); return true; });
    s.ctx.update(0.25);
    REQUIRE(old == std::vector<float>{0.25f});
    s.inUpdate(2, [&] {
        s.menu.onTick([&](float dt) { now.push_back(dt); return true; });
        s.menu.setTimeScale(0);
    });
    s.ctx.update(1);
    CHECK(now.empty());
    s.menu.setTimeScale(1);
    s.ctx.update(0.5);
    CHECK(now == std::vector<float>{0.5f});
    CHECK(old.size() == 1);
}

TEST_CASE("animation start: held still by an instance's setter or by onFinish, everything has the time before") {
    enum class Op { Freeze, Again, FreezeAll, Pause, Stop, Retarget };
    for (const bool finish : {false, true})
        for (const Op op : {Op::Freeze, Op::Again, Op::FreezeAll, Op::Pause, Op::Stop, Op::Retarget}) {
            CAPTURE(finish);
            CAPTURE(static_cast<int>(op));
            Held s(Held::By::Subtree, false);
            // h runs before the driver, `late` after it.
            auto& driver = s.menu.add<wb::Panel>();
            auto& last = s.held.add<wb::Panel>();
            wb::AnimationHandle late;
            bool armed = false;
            const auto act = [&] {
                if (!std::exchange(armed, false)) return;
                if (op == Op::Freeze || op == Op::Again) s.held.setTimeScale(0);
                if (op == Op::Again) s.held.setTimeScale(1);
                if (op == Op::FreezeAll) s.ctx.animator().setTimeScale(0);
                if (op == Op::Pause) s.h.pause(), late.pause();
                if (op == Op::Stop) s.h.stop(), late.stop();
                if (op == Op::Retarget) s.counter.setValue(0), s.counter.setValue(20000);
            };
            driver.setAnimatableProperty("x", [&](float) { if (!finish) act(); }, [] { return 0.f; });
            s.inUpdate(0, [&] {
                s.ctx.animator().start(driver, std::make_shared<wb::Animation>(wb::animate(driver).duration(4).property("x", 0, 1).build()),
                                       {.onFinish = [&](wb::AnimationEnd) { if (finish) act(); }});
                late = s.ctx.animator().start(last, opacity(0, 1, 20));
            });
            s.ctx.update(2);
            armed = true;
            s.ctx.update(3);
            REQUIRE_FALSE(armed);
            const bool held = !finish && (op == Op::Freeze || op == Op::Pause || op == Op::Stop);
            CHECK(s.panel.opacity() == Approx(5.0 / 20));
            CHECK(last.opacity() == Approx((held ? 5 - kFrame : 5) / 20));
            CHECK(static_cast<double>(s.clock.total) == Approx(5));
            CHECK(std::abs(static_cast<double>(s.blend.style().background.r) - 50) <= 1);
            CHECK(std::abs(static_cast<double>(s.counter.displayedValue()) - 5000) <= 1);
            // Nothing is given twice.
            s.held.setTimeScale(1);
            s.ctx.animator().setTimeScale(1);
            s.ctx.update(1);
            CHECK(static_cast<double>(s.clock.total) == Approx(6));
            CHECK(std::abs(static_cast<double>(s.blend.style().background.r) - 60) <= 1);
            CHECK(last.opacity() == Approx((op == Op::Pause || op == Op::Stop ? (held ? 5 - kFrame : 5) : (held ? 6 - kFrame : 6)) / 20));
        }
}

TEST_CASE("animation start: a subtree thawed in the tick that stops the Animator's clock gets one frame") {
    Held s(Held::By::Subtree, false);
    s.held.setTimeScale(0);
    s.ctx.update(1);
    s.free.onTick([&](float) {
        s.ctx.animator().setTimeScale(0);
        s.held.setTimeScale(1);
        return false;
    });
    s.ctx.update(2);
    CHECK(s.h.elapsed() == Approx(kFrame));
}

TEST_CASE("animation start: frozen by a hover handler, after its own part of the update, a transition gets no more") {
    Held s(Held::By::Subtree, false);
    s.ctx.update(2);
    s.free.layout().preferred.h = 50;
    s.free.setHitTestVisible(true);
    s.free.invalidateLayout();
    s.ctx.update(0);
    int left = 0;
    s.free.hoverChanged.connect([&](bool in) {
        if (in) return;
        ++left;
        s.held.setTimeScale(0);
    });
    const wb::Rect at = s.free.bounds();
    s.ctx.queueEvent(s.win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, {at.x + 5, at.y + 5}});
    s.ctx.update(0);
    s.inUpdate(3, [&] { s.free.setVisible(false); });
    REQUIRE(left == 1);
    s.check(5, 5);
    s.ctx.update(1);
    s.check(5, 6);
}

// ---- Updates inside an announced one (Context::update in wb::App's handlers) ----

namespace {
// Counts what its base's tick gets.
struct OwnCounter : wb::Counter {
    double total = 0;
    WB_TEST_NOINLINE bool tick(float dt) override {
        total += static_cast<double>(dt);
        wb::Counter::tick(dt);
        return true;
    }
};
// What Held runs, not started yet.
struct Idle : Rig {
    wb::Panel& panel = menu.add<wb::Panel>();
    wb::Panel& blend = menu.add<wb::Panel>();
    wb::Counter& counter = menu.add<wb::Counter>();
    Clock& clock = menu.add<Clock>();
    wb::AnimationHandle h;
    Idle() {
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({"Panel", "blend"}, {.background = kBlack, .transitionSeconds = 0.2f, .transitionEase = wb::Easing{kLinear}});
        t->rule({"Panel", "blend", wb::WidgetState::Disabled}, {.background = wb::Color{240, 240, 240, 255}});
        ctx.setTheme(t);
        blend.setTag("blend");
        counter.setSeconds(1).setEasing(kLinear);
        clock.length = 1000;
        ctx.update(0);
        ctx.update(1);
    }
    void start() {
        h = ctx.animator().start(panel, opacity(0, 1, 1));
        blend.setEnabled(false);
        counter.setValue(60000);
        clock.go();
    }
    // `n` frames in (the transition `style`, when it is not 0).
    void check(int n, int style = 0) {
        CHECK(h.elapsed() == Approx(n * kFrame));
        CHECK(static_cast<double>(clock.total) == Approx(n * kFrame));
        CHECK(std::abs(static_cast<double>(counter.displayedValue()) - 1000 * n) <= 1);
        CHECK(std::abs(static_cast<double>(blend.style().background.r) - 20 * (style ? style : n)) <= 1);
    }
};
}  // namespace

TEST_CASE("animation start: updates inside a handler take nothing from what runs") {
    for (const bool hidden : {false, true})
        for (const int nested : {1, 3}) {
            CAPTURE(hidden);
            CAPTURE(nested);
            Held s(Held::By::Subtree, hidden);
            s.ctx.update(2);
            UpdateHook::announce(s.ctx, 5);
            for (int i = 1; i <= nested; ++i) {
                s.ctx.update(1);
                s.check(2 + i, 2 + i);
            }
            s.ctx.update(5);
            UpdateHook::done(s.ctx);
            s.check(7 + nested, 7 + nested);
            s.ctx.update(1);
            s.check(8 + nested, 8 + nested);
        }
}

TEST_CASE("animation start: what begins around or in a handler's own updates gets one frame of each") {
    enum class When { Before, InFirst, Between, InSecond, Late };
    for (const When when : {When::Before, When::InFirst, When::Between, When::InSecond, When::Late}) {
        CAPTURE(static_cast<int>(when));
        Idle s;
        auto& last = s.menu.add<Clock>();  // ticks after the others
        last.length = 1000;
        last.go();
        const auto start = [&] { s.start(); };
        if (when == When::Late) s.ctx.animator().start(last, opacity(0, 1, 0.5f), {.onFinish = [&](wb::AnimationEnd) { start(); }});
        UpdateHook::announce(s.ctx, 5);
        if (when == When::Before) start();
        if (when == When::InFirst) s.ctx.post(start);
        s.ctx.update(1);
        if (when == When::Between) start();
        if (when == When::InSecond) s.ctx.post(start);
        s.ctx.update(1);
        s.ctx.update(5);
        UpdateHook::done(s.ctx);
        // From an onFinish of the first one, the instance has nothing of it, the transition (styles come later) a frame.
        s.check(when == When::Before || when == When::InFirst ? 3 : 2, when == When::Late ? 3 : 0);
    }
}

TEST_CASE("animation start: time given ahead is taken from the updates of its round once") {
    // A new value in the handler gives the counter the announced time at once; the handler's own updates
    // and the announced one then bring what is left.
    for (const int where : {0, 1, 2, 3}) {
        CAPTURE(where);
        Rig s;
        auto& c = s.menu.add<OwnCounter>();
        auto& p = s.menu.add<wb::Panel>();
        auto& before = s.menu.add<wb::Panel>();
        c.setSeconds(1000).setEasing(kLinear);
        s.ctx.update(0);
        s.inUpdate(0, [&] { c.setValue(1000000); });
        const wb::AnimationHandle h = s.ctx.animator().start(p, opacity(0, 1, 100));
        const wb::AnimationHandle other = s.ctx.animator().start(before, opacity(0, 1, 100));
        s.ctx.update(2);
        const auto change = [&] {
            c.setValue(c.value() + 1000);
            wb::animate(p).duration(100).fadeTo(0);
        };
        UpdateHook::announce(s.ctx, 5);
        if (where == 0) {
            change();
            CHECK(static_cast<double>(p.opacity()) == Approx((7 - kFrame) / 100));
        }
        if (where == 1) s.ctx.post(change);
        s.ctx.update(1);
        if (where == 2) change();
        s.ctx.update(0.5);
        UpdateHook::announce(s.ctx, 6);
        if (where == 3) change();
        s.ctx.update(6);
        UpdateHook::done(s.ctx);
        CHECK(c.total == Approx(9.5));
        CHECK(other.elapsed() == Approx(9.5));
        CHECK_FALSE(h.running());
        s.ctx.update(1);
        CHECK(c.total == Approx(10.5));
    }
}

TEST_CASE("animation start: paused in a handler, or in its own update, once and for the time before") {
    for (const Held::By by : kBys)
        for (const bool inside : {false, true}) {
            CAPTURE(inside);
            Held s(by, false);
            s.ctx.update(2);
            UpdateHook::announce(s.ctx, 5);
            if (inside) s.ctx.post([&] { s.hold(true); });
            else s.hold(true);
            s.ctx.update(1);
            s.ctx.update(5);
            const double at = inside ? 3 - kFrame : 7 - kFrame;
            s.check(at, 8);
            UpdateHook::announce(s.ctx, 5);
            s.hold(false);
            s.ctx.update(1);
            s.ctx.update(5);
            UpdateHook::done(s.ctx);
            s.check(at + 2 * kFrame, 14);
        }
}

TEST_CASE("animation start: a new value from its own tick, in a handler's own update, gets one frame of the announced one") {
    struct Self : wb::Counter {
        int turn = 0;
        WB_TEST_NOINLINE bool tick(float dt) override {
            wb::Counter::tick(dt);
            if (++turn == 1) setValue(0);
            return true;
        }
    };
    Rig s;
    auto& c = s.menu.add<Self>();
    c.setSeconds(1).setEasing(kLinear);
    s.ctx.update(0);
    c.turn = 1;
    c.setValueImmediate(60000);
    s.inUpdate(0, [&] { c.setValue(120000); });
    UpdateHook::announce(s.ctx, 5);
    c.turn = 0;
    s.ctx.update(0.5);
    REQUIRE(c.value() == 0);
    const auto at = static_cast<double>(c.displayedValue());
    s.ctx.update(5);
    UpdateHook::done(s.ctx);
    CHECK(static_cast<double>(c.displayedValue()) == Approx(at * (1 - kFrame)).epsilon(0.001));
}

TEST_CASE("animation start: what begins in a handler's own update keeps out of the time before, however it changes after") {
    enum class Then { NewValue, Freeze };
    for (const bool inside : {true, false})  // set to 0 in the handler's own update, or in the handler before it
        for (const Then then : {Then::NewValue, Then::Freeze}) {
            CAPTURE(inside);
            CAPTURE(static_cast<int>(then));
            Rig s;
            auto& count = s.menu.add<wb::Counter>();
            count.setSeconds(1).setEasing(kLinear);
            s.ctx.update(0);
            s.ctx.post([&] { count.setValue(1'000'000); });
            s.ctx.update(0);
            s.ctx.update(0.1);
            UpdateHook::announce(s.ctx, 5);
            if (inside) s.ctx.post([&] { count.setValue(0); });
            else count.setValue(0);
            s.ctx.update(0.5);
            const auto shown = count.displayedValue();
            // It had one frame of the update on its way to 0.
            const double from = inside ? 1e6 * (0.1 + 0.5 - kFrame) : 1e6;
            CHECK(static_cast<double>(shown) == Approx(from * (1 - kFrame)).epsilon(1e-4));
            if (then == Then::NewValue) count.setValue(500'000);
            else s.menu.setTimeScale(0);
            CHECK(count.displayedValue() == shown);
            s.ctx.update(5);
            UpdateHook::done(s.ctx);
            const double course = then == Then::NewValue ? (500'000 - static_cast<double>(shown)) * kFrame : 0;
            CHECK(static_cast<double>(count.displayedValue()) == Approx(static_cast<double>(shown) + course).epsilon(1e-4));
        }
}

TEST_CASE("animation start: a handler's own update that throws leaves the announced time whole") {
    enum class At { Job, Tick, Setter, Finish };
    for (const At at : {At::Job, At::Tick, At::Setter, At::Finish})
        for (const bool taken : {false, true}) {
            CAPTURE(static_cast<int>(at));
            CAPTURE(taken);
            Rig s;
            auto& first = s.menu.add<Clock>();
            auto& bad = s.menu.add<wb::Panel>();
            auto& c = s.menu.add<OwnCounter>();
            auto& p = s.menu.add<wb::Panel>();
            first.length = 1000;
            c.setSeconds(1000).setEasing(kLinear);
            bool broken = false;
            const auto fail = [&](At here) {
                if (at == here && std::exchange(broken, false)) throw std::runtime_error("nested");
            };
            first.go();  // ticks before it
            bad.onTick([&](float) { fail(At::Tick); return true; });
            bad.setAnimatableProperty("x", [&](float) { fail(At::Setter); }, [] { return 0.f; });
            s.ctx.update(0);
            s.inUpdate(0, [&] { c.setValue(1000000); });
            s.ctx.animator().start(bad, std::make_shared<wb::Animation>(wb::animate(bad).duration(0.5f).property("x", 0, 1).build()),
                                   {.onFinish = [&](wb::AnimationEnd) { fail(At::Finish); }});
            const wb::AnimationHandle h = s.ctx.animator().start(p, opacity(0, 1, 1000));
            UpdateHook::announce(s.ctx, 5);
            if (taken) c.setValue(2000000);
            broken = true;
            if (at == At::Job) s.ctx.post([&] { fail(At::Job); });
            CHECK_THROWS_AS(s.ctx.update(1), std::runtime_error);
            s.ctx.update(5);
            UpdateHook::done(s.ctx);
            // Who had the part of the update that failed has it; the announced one is for all.
            const bool ticked = at == At::Setter || at == At::Finish;
            CHECK(static_cast<double>(first.total) == Approx(at == At::Job ? 5 : 6));
            CHECK(c.total == Approx(ticked ? 6 : 5));
            CHECK(static_cast<double>(h.elapsed()) == Approx(at == At::Finish ? 6 : 5));
        }
}

TEST_CASE("animation start: a transition frozen where the step lets its widgets go has the time before") {
    for (const bool thaw : {false, true}) {
        CAPTURE(thaw);
        Held s(Held::By::Subtree, false);
        s.ctx.update(2);
        auto& gone = s.menu.add<wb::Panel>();
        int calls = 0;
        const wb::ScopedConnection c = gone.destroyed.connect([&] {
            ++calls;
            s.held.setTimeScale(0);
            if (thaw) s.held.setTimeScale(1);
        });
        s.ctx.animator().start(s.free, std::make_shared<wb::Animation>(wb::animate(s.free).duration(0.5f).scale(1, 2).build()),
                               {.onFinish = [&](wb::AnimationEnd) { gone.remove(wb::Transition::Immediate); }});
        s.ctx.update(3);
        REQUIRE(calls == 1);
        s.check(5, 5);
        s.ctx.update(1);
        s.check(thaw ? 6 : 5, 6);
    }
}

TEST_CASE("animation start: an announced round that is given up leaves nothing to the next update") {
    for (const Held::By by : kBys) {
        Held s(by, false);
        s.ctx.update(2);
        UpdateHook::announce(s.ctx, 5);
        s.hold(true);
        auto& late = s.menu.add<wb::Panel>();
        const wb::AnimationHandle begun = s.ctx.animator().start(late, opacity(0, 1, 20));
        UpdateHook::done(s.ctx);
        s.hold(false);
        s.ctx.update(1);
        // What was held keeps what it was given ahead; the update after is one like any other.
        s.check(8 - kFrame, 3);
        if (by == Held::By::Handle || by == Held::By::Subtree) CHECK(begun.elapsed() == Approx(1));
    }
}

TEST_CASE("animation start: a tick handler set in a handler, and one set in its own update, get one frame of each") {
    Rig s;
    std::vector<float> a, b;
    auto& p = s.menu.add<wb::Panel>();
    auto& q = s.menu.add<wb::Panel>();
    for (wb::Panel* w : {&p, &q}) w->onTick([](float) { return true; });
    s.ctx.update(0);
    s.ctx.update(1);
    UpdateHook::announce(s.ctx, 5);
    p.onTick([&](float dt) { a.push_back(dt); return true; });
    s.ctx.post([&] { q.onTick([&](float dt) { b.push_back(dt); return true; }); });
    s.ctx.update(1);
    s.ctx.update(5);
    UpdateHook::done(s.ctx);
    s.ctx.update(0.5);
    for (const std::vector<float>* got : {&a, &b}) {
        REQUIRE(got->size() == 3);
        CHECK(static_cast<double>((*got)[0]) == Approx(kFrame));
        CHECK(static_cast<double>((*got)[1]) == Approx(kFrame));
        CHECK((*got)[2] == 0.5f);
    }
}

TEST_CASE("animation start: a bar that sleeps through a handler's own updates has all of their time") {
    for (const bool hit : {false, true}) {
        CAPTURE(hit);
        Rig f;
        auto& bar = f.menu.add<Counting>();
        bar.setRange(0, 100).setTiming(0.2f, 20, 0.4f).setEasing(kLinear).setValueImmediate(100);
        f.ctx.update(0);
        bar.setValue(50);
        f.ctx.update(0.25);
        f.ctx.update(1);  // asleep
        UpdateHook::announce(f.ctx, 5);
        f.ctx.update(1);
        if (hit) bar.setValue(20);
        f.ctx.update(1);
        f.ctx.update(5);
        UpdateHook::done(f.ctx);
        // A hit in the handler: two frames of its fill.
        CHECK(bar.displayedValue() == Approx(hit ? 50 - 30 * 2 * kFrame / 0.2 : 50));
        f.ctx.update(30);
        CHECK(bar.displayedValue() == Approx(hit ? 20 : 50));
        CHECK(bar.total == Approx(0.25 + 1 + 1 + 1 + 5 + 30));
    }
}
