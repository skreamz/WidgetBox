#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;
using wb::AnimationEnd;
using wb::AnimationKey;
using wb::AnimProperty;

namespace {

// One track of property p from `from` to `to` over `duration` seconds, linear.
wb::AnimationTrack track(AnimProperty p, float from, float to, float duration = 1, std::uint16_t target = 0) {
    return {.property = p, .target = target, .duration = duration,
            .keys = {AnimationKey{.at = 0, .value = from}, AnimationKey{.at = 1, .value = to}}};
}

std::shared_ptr<wb::Animation> fade(float from = 0, float to = 1, float duration = 1) {
    auto a = std::make_shared<wb::Animation>();
    a->tracks.push_back(track(AnimProperty::Opacity, from, to, duration));
    return a;
}

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Panel& panel = win.root().add<wb::Panel>();
    wb::Animator& anim = ctx.animator();
    Fixture() { ctx.update(0); }
};

// Counts its ticks; ticks while n < limit.
struct Probe : wb::Widget {
    int n = 0;
    int limit = 3;
    void go() { startTicking(); }
    bool tick(float) override { return ++n < limit; }
};

}  // namespace

namespace {
// Sleeps `nap` seconds after its first tick, then ticks once more and stops; records each dt.
struct Sleeper : wb::Widget {
    std::vector<float> dts;
    float nap = 0.5f;
    void go() { startTicking(); }
    bool tick(float dt) override {
        dts.push_back(dt);
        if (dts.size() == 1) {
            sleepTicking(nap);
            return true;
        }
        return false;
    }
};
}  // namespace

TEST_CASE("a sleeping tick neither ticks nor repaints until it wakes") {
    Fixture f;
    auto& s = f.panel.add<Sleeper>();
    s.go();
    f.ctx.update(0.1);
    REQUIRE(s.dts.size() == 1);
    CHECK(f.ctx.needsRedraw());
    wb::test::clearRedraw(f.ctx);
    REQUIRE(f.ctx.timeUntilNextTimer());
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(0.5));
    f.ctx.update(0.2);
    CHECK(s.dts.size() == 1);
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(0.3));
    f.anim.setTimeScale(2);
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(0.15));
    f.ctx.update(0.2);  // 0.4 more seconds of animation time: it wakes with the whole wait
    REQUIRE(s.dts.size() == 2);
    CHECK(s.dts[1] == Approx(0.6));
    CHECK(f.ctx.needsRedraw());
    // startTicking wakes a sleeper early; its dt covers the time slept.
    f.anim.setTimeScale(1);
    s.dts.clear();
    s.go();
    f.ctx.update(0.1);
    f.ctx.update(0.2);
    REQUIRE(s.dts.size() == 1);
    s.go();
    f.ctx.update(0.05);
    REQUIRE(s.dts.size() == 2);
    CHECK(s.dts[1] == Approx(0.25));
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("an animation advances with update(dt) and holds its end") {
    Fixture f;
    auto h = f.anim.start(f.panel, fade());
    CHECK(h.running());
    CHECK(f.anim.running() == 1);
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(0.25));
    f.ctx.update(1);
    CHECK(f.panel.opacity() == 1);
    CHECK_FALSE(h.running());
    CHECK(f.anim.running() == 0);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK(f.panel.opacity() == 1);
}

TEST_CASE("the first values apply at start, before any update") {
    Fixture f;
    f.anim.start(f.panel, fade());
    CHECK(f.panel.opacity() == 0);
}

TEST_CASE("delay, repeat and yoyo") {
    Fixture f;
    auto a = fade();
    a->delay = 0.5f;
    a->repeat = 1;
    a->yoyo = true;
    int calls = 0;
    std::optional<AnimationEnd> how;
    auto h = f.anim.start(f.panel, a, {.onFinish = [&](AnimationEnd e) { ++calls; how = e; }});
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == 0);
    f.ctx.update(0.75);  // 1.0
    CHECK(f.panel.opacity() == Approx(0.5));
    f.ctx.update(0.75);  // 1.75
    CHECK(f.panel.opacity() == Approx(0.75));
    f.ctx.update(0.85);  // 2.6
    CHECK(f.panel.opacity() == 0);
    CHECK_FALSE(h.running());
    CHECK(calls == 1);
    CHECK(how == AnimationEnd::Completed);
    f.ctx.update(1);
    CHECK(calls == 1);
}

TEST_CASE("repeat forever never completes and keeps requesting redraws") {
    Fixture f;
    auto a = fade();
    a->repeat = -1;
    bool called = false;
    auto h = f.anim.start(f.panel, a, {.onFinish = [&](AnimationEnd) { called = true; }});
    for (int i = 0; i < 60; ++i) {
        wb::test::clearRedraw(f.ctx);
        f.ctx.update(0.1);
        CHECK(h.running());
        CHECK(f.ctx.needsRedraw());
    }
    CHECK_FALSE(called);
}

TEST_CASE("a delayed animation lets the app sleep until it starts") {
    Fixture f;
    auto a = fade();
    a->delay = 2;
    auto h = f.anim.start(f.panel, a);
    f.ctx.update(0);  // the first values' repaint
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.5);
    CHECK_FALSE(f.ctx.needsRedraw());
    REQUIRE(f.ctx.timeUntilNextTimer());
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(1.5));
    f.anim.setTimeScale(0.5f);
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(3));
    f.anim.setTimeScale(0);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.ctx.addTimer(4, [] {});
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(4));
    f.anim.setTimeScale(1);
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(1.5));
    // Once started it redraws every update (and asks for no sleep).
    f.ctx.update(1.6);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK(f.ctx.needsRedraw());
    CHECK(*f.ctx.timeUntilNextTimer() == 0);
    CHECK(h.running());
}

TEST_CASE("timeScale scales time and 0 freezes without redraws") {
    Fixture f;
    CHECK(f.anim.timeScale() == 1);
    f.anim.start(f.panel, fade());
    f.anim.setTimeScale(0.5f);
    f.ctx.update(0.5);
    CHECK(f.panel.opacity() == Approx(0.25));
    f.anim.setTimeScale(0);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.5);
    CHECK(f.panel.opacity() == Approx(0.25));
    CHECK_FALSE(f.ctx.needsRedraw());
    f.anim.setTimeScale(NAN);
    CHECK(f.anim.timeScale() == 0);
    f.anim.setTimeScale(-1);
    f.anim.setTimeScale(INFINITY);
    CHECK(f.anim.timeScale() == 0);
    f.anim.setTimeScale(2);
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(0.75));
}

TEST_CASE("fill revert restores the values from before the start") {
    Fixture f;
    f.panel.setOpacity(0.7f);
    auto a = fade(1, 0);
    a->fill = wb::AnimFill::Revert;
    f.anim.start(f.panel, a);
    CHECK(f.panel.opacity() == 1);
    f.ctx.update(0.5);
    CHECK(f.panel.opacity() == Approx(0.5));
    f.ctx.update(1);
    CHECK(f.panel.opacity() == Approx(0.7));
}

TEST_CASE("the newest animation takes a property") {
    Fixture f;
    auto a = std::make_shared<wb::Animation>();
    a->tracks = {track(AnimProperty::Opacity, 0, 1), track(AnimProperty::TranslateX, 0, 100)};
    auto b = fade(1, 0.5f);
    std::vector<AnimationEnd> aEnds;
    auto ha = f.anim.start(f.panel, a, {.onFinish = [&](AnimationEnd e) { aEnds.push_back(e); }});
    f.ctx.update(0.5);
    auto hb = f.anim.start(f.panel, b);
    CHECK(ha.running());
    f.ctx.update(0.5);
    CHECK(f.panel.renderTransform().translate.x == Approx(100));
    CHECK(f.panel.opacity() == Approx(0.75));  // b's
    REQUIRE(aEnds.size() == 1);
    CHECK(aEnds[0] == AnimationEnd::Completed);

    SUBCASE("when the newest takes every property, the old one ends Stopped") {
        aEnds.clear();
        auto ha2 = f.anim.start(f.panel, a, {.onFinish = [&](AnimationEnd e) { aEnds.push_back(e); }});
        f.ctx.update(0.25);
        auto both = std::make_shared<wb::Animation>();
        both->tracks = {track(AnimProperty::TranslateX, 5, 6), track(AnimProperty::Opacity, 0, 1)};
        f.anim.start(f.panel, both);
        CHECK_FALSE(ha2.running());
        CHECK(aEnds.empty());  // not synchronously
        f.ctx.update(0.1);
        REQUIRE(aEnds.size() == 1);
        CHECK(aEnds[0] == AnimationEnd::Stopped);
    }
}

TEST_CASE("stop freezes, finish jumps to the end, and callbacks wait for the next update") {
    Fixture f;
    std::vector<AnimationEnd> ends;
    auto h = f.anim.start(f.panel, fade(), {.onFinish = [&](AnimationEnd e) { ends.push_back(e); }});
    f.ctx.update(0.25);
    h.stop();
    CHECK_FALSE(h.running());
    CHECK(f.panel.opacity() == Approx(0.25));
    CHECK(ends.empty());
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(0.25));
    REQUIRE(ends.size() == 1);
    CHECK(ends[0] == AnimationEnd::Stopped);
    h.stop();  // ended: a no-op
    f.ctx.update(0.1);
    CHECK(ends.size() == 1);

    ends.clear();
    auto g = f.anim.start(f.panel, fade(), {.onFinish = [&](AnimationEnd e) { ends.push_back(e); }});
    f.ctx.update(0.25);
    g.finish();
    CHECK(f.panel.opacity() == 1);
    CHECK_FALSE(g.running());
    CHECK(ends.empty());
    f.ctx.update(0.1);
    REQUIRE(ends.size() == 1);
    CHECK(ends[0] == AnimationEnd::Completed);
    CHECK(f.anim.stats().callbacksRun == 2);
}

TEST_CASE("pause, resume and seek") {
    Fixture f;
    auto h = f.anim.start(f.panel, fade());
    f.ctx.update(0.25);
    h.pause();
    CHECK(h.paused());
    for (int i = 0; i < 10; ++i) {
        wb::test::clearRedraw(f.ctx);
        f.ctx.update(0.1);
        CHECK_FALSE(f.ctx.needsRedraw());
    }
    CHECK(f.panel.opacity() == Approx(0.25));
    CHECK(h.running());
    CHECK(h.elapsed() == Approx(0.25));
    h.seek(0.75f);
    CHECK(f.panel.opacity() == Approx(0.75));
    CHECK(h.elapsed() == Approx(0.75));
    h.seek(NAN);
    CHECK(h.elapsed() == Approx(0.75));
    h.resume();
    CHECK_FALSE(h.paused());
    f.ctx.update(0.125);
    CHECK(f.panel.opacity() == Approx(0.875));
}

TEST_CASE("a destroyed target drops its tracks and never calls back") {
    Fixture f;
    bool called = false;
    auto h = f.anim.start(f.panel, fade(), {.onFinish = [&](AnimationEnd) { called = true; }});
    f.ctx.update(0.5);
    f.panel.remove();
    CHECK_FALSE(h.running());
    CHECK(f.anim.running() == 0);
    f.ctx.update(1);
    f.ctx.update(1);
    CHECK_FALSE(called);
    h.stop();
    h.finish();
    h.seek(0.5f);

    SUBCASE("also when it is destroyed after ending, before its callback") {
        auto& p2 = f.win.root().add<wb::Panel>();
        auto g = f.anim.start(p2, fade(), {.onFinish = [&](AnimationEnd) { called = true; }});
        g.finish();
        p2.remove();
        f.ctx.update(0.1);
        CHECK_FALSE(called);
    }
    SUBCASE("a second target keeps the instance running, with no callback") {
        auto& p2 = f.win.root().add<wb::Panel>();
        auto& p3 = f.win.root().add<wb::Panel>();
        auto a = std::make_shared<wb::Animation>();
        a->tracks = {track(AnimProperty::Opacity, 0, 1), track(AnimProperty::Opacity, 0, 1, 1, 1)};
        auto g = f.anim.start(p2, a, {.extraTargets = {&p3}, .onFinish = [&](AnimationEnd) { called = true; }});
        f.ctx.update(0.25);
        p2.remove();
        CHECK(g.running());
        f.ctx.update(0.25);
        CHECK(p3.opacity() == Approx(0.5));
        f.ctx.update(1);
        CHECK(p3.opacity() == 1);
        CHECK_FALSE(g.running());
        CHECK_FALSE(called);
    }
}

TEST_CASE("a widget destroyed by its own completion callback is safe") {
    Fixture f;
    auto& sibling = f.win.root().add<wb::Panel>();
    wb::AnimationHandle next;
    f.anim.start(f.panel, fade(), {.onFinish = [&](AnimationEnd) {
                     f.panel.remove();
                     next = f.anim.start(sibling, fade(1, 0));
                 }});
    f.ctx.update(2);
    CHECK(f.win.root().children().size() == 1);
    CHECK(next.running());
    CHECK(sibling.opacity() == 1);
    f.ctx.update(0.5);
    CHECK(sibling.opacity() == Approx(0.5));
    f.ctx.update(0.5);
    CHECK_FALSE(next.running());
}

TEST_CASE("a callback that throws propagates and the others run on the next update") {
    Fixture f;
    auto& other = f.win.root().add<wb::Panel>();
    bool second = false;
    f.anim.start(f.panel, fade(), {.onFinish = [&](AnimationEnd) { throw std::runtime_error("boom"); }});
    f.anim.start(other, fade(), {.onFinish = [&](AnimationEnd) { second = true; }});
    CHECK_THROWS_AS(f.ctx.update(2), std::runtime_error);
    CHECK_FALSE(second);
    CHECK(f.anim.running() == 0);
    f.ctx.update(0);
    CHECK(second);
}

TEST_CASE("a handle outlives its Context") {
    wb::AnimationHandle h;
    std::optional<wb::ScopedAnimation> scoped;
    {
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{100, 100}});
        auto& p = win.root().add<wb::Panel>();
        auto& q = win.root().add<wb::Panel>();
        h = ctx.animator().start(p, fade());
        scoped.emplace(ctx.animator().start(q, fade()));
        ctx.update(0.25);
        CHECK(h.running());
    }
    CHECK_FALSE(h.running());
    CHECK_FALSE(h.paused());
    CHECK(h.elapsed() == 0);
    h.stop();
    h.pause();
    h.resume();
    h.seek(0.5f);
    h.finish();
    scoped.reset();
    CHECK_FALSE(wb::AnimationHandle{}.running());
}

TEST_CASE("a ScopedAnimation alive while its Context and target are destroyed is safe") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{100, 100}});
    struct Holder : wb::Panel {
        wb::ScopedAnimation a;
    };
    auto& p = win.root().add<Holder>();
    p.a = ctx.animator().start(p, fade());
    ctx.update(0.25);
    CHECK(p.a.handle().running());
}

TEST_CASE("ScopedAnimation stops on destruction") {
    Fixture f;
    std::optional<AnimationEnd> how;
    wb::AnimationHandle raw;
    {
        wb::ScopedAnimation s = f.anim.start(f.panel, fade(), {.onFinish = [&](AnimationEnd e) { how = e; }});
        raw = s.handle();
        f.ctx.update(0.25);
        CHECK(raw.running());
        wb::ScopedAnimation moved = std::move(s);
        CHECK(raw.running());
    }
    CHECK_FALSE(raw.running());
    CHECK(f.panel.opacity() == Approx(0.25));
    f.ctx.update(0.1);
    CHECK(how == AnimationEnd::Stopped);

    wb::AnimationHandle kept;
    {
        wb::ScopedAnimation s = f.anim.start(f.panel, fade());
        kept = s.release();
    }
    CHECK(kept.running());
}

TEST_CASE("ticking widgets tick until tick returns false") {
    Fixture f;
    auto& probe = f.panel.add<Probe>();
    probe.go();
    probe.go();
    for (int i = 0; i < 2; ++i) {
        wb::test::clearRedraw(f.ctx);
        f.ctx.update(1.0 / 60);
        CHECK(f.ctx.needsRedraw());
    }
    CHECK(probe.n == 2);
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    CHECK(probe.n == 3);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(1.0 / 60);
    CHECK_FALSE(f.ctx.needsRedraw());

    probe.limit = 100;
    probe.go();
    f.ctx.update(1.0 / 60);
    CHECK(probe.n == 4);
    f.anim.setTimeScale(0);
    f.ctx.update(1.0 / 60);
    CHECK(probe.n == 4);  // frozen
    f.anim.setTimeScale(1);

    auto& other = f.panel.add<Probe>();
    other.limit = 100;
    other.go();
    probe.remove();
    f.ctx.update(1.0 / 60);
    f.ctx.update(1.0 / 60);
    CHECK(other.n == 2);

    Probe loose;  // outside a window: nothing to tick it
    loose.go();
    CHECK(loose.n == 0);
}

TEST_CASE("degenerate timings are cleaned") {
    SUBCASE("duration 0 and NaN jump to the end on the first update") {
        for (float d : {0.f, NAN, -1.f, INFINITY}) {
            Fixture f;
            CAPTURE(d);
            auto h = f.anim.start(f.panel, fade(0, 1, d));
            f.ctx.update(0.01);
            CHECK(f.panel.opacity() == 1);
            CHECK_FALSE(h.running());
        }
    }
    SUBCASE("a delay that is not finite or negative is 0") {
        for (float d : {NAN, -1.f, INFINITY}) {
            Fixture f;
            auto a = fade();
            a->delay = d;
            f.anim.start(f.panel, a);
            f.ctx.update(0.5);
            CHECK(f.panel.opacity() == Approx(0.5));
        }
    }
    SUBCASE("a huge repeat evaluates each track once per update") {
        Fixture f;
        auto a = std::make_shared<wb::Animation>();
        a->tracks = {track(AnimProperty::Opacity, 0, 1, 0.001f), track(AnimProperty::TranslateY, 0, 10, 0.001f)};
        a->repeat = 1'000'000;
        auto h = f.anim.start(f.panel, a);
        const auto before = f.anim.stats().trackEvaluations;
        f.ctx.update(1);
        CHECK(f.anim.stats().trackEvaluations - before == 2);
        CHECK(h.running());
    }
    SUBCASE("update(NAN) and update(-1) move nothing") {
        Fixture f;
        f.anim.start(f.panel, fade());
        f.ctx.update(0.5);
        f.ctx.update(NAN);
        f.ctx.update(-1);
        f.ctx.update(INFINITY);
        CHECK(f.panel.opacity() == Approx(0.5));
    }
    SUBCASE("normalize cleans the data") {
        wb::Animation a;
        a.delay = NAN;
        a.stagger = -1;
        a.repeat = -7;
        a.tracks = {track(AnimProperty::Opacity, 0, 1, NAN)};
        a.tracks[0].start = -2;
        a.tracks[0].keys = {{.at = 2, .value = 1}, {.at = NAN, .value = 5}, {.at = -1, .value = 0}};
        a.normalize();
        CHECK(a.delay == 0);
        CHECK(a.stagger == 0);
        CHECK(a.repeat == 0);
        CHECK(a.tracks[0].start == 0);
        CHECK(a.tracks[0].duration == 0);
        REQUIRE(a.tracks[0].keys.size() == 2);
        CHECK(a.tracks[0].keys[0].at == 0);
        CHECK(a.tracks[0].keys[0].value == 0);
        CHECK(a.tracks[0].keys[1].at == 1);
        wb::Animation b;
        b.tracks = {track(AnimProperty::Opacity, 0, 1, 2), track(AnimProperty::Opacity, 0, 1, 1)};
        b.tracks[1].start = 1.5f;
        b.delay = 1;
        b.repeat = 2;
        CHECK(b.iterationSeconds() == Approx(2.5));
        CHECK(*b.totalSeconds() == Approx(8.5));
        b.repeat = -1;
        CHECK_FALSE(b.totalSeconds());
    }
}

TEST_CASE("keys out of order clamp to the previous key") {
    Fixture f;
    auto a = std::make_shared<wb::Animation>();
    a->tracks.push_back({.property = AnimProperty::Opacity, .duration = 1,
                         .keys = {{.at = 0, .value = 0}, {.at = 0.8f, .value = 1}, {.at = 0.4f, .value = 0.5f}}});
    f.anim.start(f.panel, a);
    f.ctx.update(0.6);
    CHECK(f.panel.opacity() == Approx(0.75));
    f.ctx.update(0.3);  // 0.9: past the last key (which counts as 0.8)
    CHECK(f.panel.opacity() == Approx(0.5));
}

TEST_CASE("non-finite values leave the property unchanged") {
    Fixture f;
    f.panel.setOpacity(0.4f);
    f.panel.setRenderTransform({.translate = {3, 0}});
    auto a = std::make_shared<wb::Animation>();
    a->tracks.push_back({.property = AnimProperty::Opacity, .duration = 1,
                         .keys = {{.at = 0, .value = NAN}, {.at = 1, .value = NAN}}});
    a->tracks.push_back({.property = AnimProperty::TranslateX, .duration = 1,
                         .keys = {{.at = 0, .value = INFINITY}, {.at = 1, .value = 1}}});
    f.anim.start(f.panel, a);
    f.ctx.update(0.5);
    CHECK(f.panel.opacity() == Approx(0.4));
    CHECK(f.panel.renderTransform().translate.x == 3);
}

TEST_CASE("start on a widget outside a window is inert") {
    wb::Context ctx;
    wb::Panel loose;
    auto h = ctx.animator().start(loose, fade());
    CHECK_FALSE(h.running());
    CHECK(loose.opacity() == 1);
    CHECK(ctx.animator().running() == 0);
    Fixture f;
    CHECK_FALSE(f.anim.start(f.panel, nullptr).running());
    // A widget of another Context.
    CHECK_FALSE(ctx.animator().start(f.panel, fade()).running());
    CHECK(f.panel.opacity() == 1);
}

TEST_CASE("every transform property is animated") {
    Fixture f;
    auto a = std::make_shared<wb::Animation>();
    a->tracks = {track(AnimProperty::TranslateX, 0, 10), track(AnimProperty::TranslateY, 0, 20),
                 track(AnimProperty::ScaleX, 1, 2),      track(AnimProperty::ScaleY, 1, 3),
                 track(AnimProperty::Rotate, 0, 90),     track(AnimProperty::OriginX, 0, 1),
                 track(AnimProperty::OriginY, 0, 1)};
    f.anim.start(f.panel, a);
    f.ctx.update(0.5);
    const wb::RenderTransform t = f.panel.renderTransform();
    CHECK(t.translate.x == Approx(5));
    CHECK(t.translate.y == Approx(10));
    CHECK(t.scale.x == Approx(1.5));
    CHECK(t.scale.y == Approx(2));
    CHECK(t.rotate == Approx(45));
    CHECK(t.origin.x == Approx(0.5));
    CHECK(t.origin.y == Approx(0.5));
}

TEST_CASE("fromCurrent and ofSize keys") {
    Fixture f;
    f.ctx.update(0);
    const float width = f.panel.bounds().w;
    REQUIRE(width > 0);
    f.panel.setOpacity(0.2f);
    auto a = std::make_shared<wb::Animation>();
    a->tracks.push_back({.property = AnimProperty::Opacity, .duration = 1,
                         .keys = {{.at = 0, .fromCurrent = true}, {.at = 1, .value = 1}}});
    a->tracks.push_back({.property = AnimProperty::TranslateX, .duration = 1,
                         .keys = {{.at = 0, .value = -1, .ofSize = true}, {.at = 1, .value = 0}}});
    f.anim.start(f.panel, a);
    CHECK(f.panel.opacity() == Approx(0.2));
    CHECK(f.panel.renderTransform().translate.x == Approx(-width));
    f.ctx.update(0.5);
    CHECK(f.panel.opacity() == Approx(0.6));
    CHECK(f.panel.renderTransform().translate.x == Approx(-width / 2));
}

TEST_CASE("stagger plays on each visible child, offset") {
    Fixture f;
    auto& c0 = f.panel.add<wb::Panel>();
    auto& c1 = f.panel.add<wb::Panel>();
    auto& c2 = f.panel.add<wb::Panel>();
    c1.setVisible(false);
    auto a = fade();
    a->stagger = 0.1f;
    bool done = false;
    auto h = f.anim.start(f.panel, a, {.onFinish = [&](AnimationEnd) { done = true; }});
    CHECK(f.panel.opacity() == 1);  // the parent itself is not animated
    CHECK(c0.opacity() == 0);
    CHECK(c1.opacity() == 1);
    CHECK(c2.opacity() == 0);
    f.ctx.update(0.05);
    CHECK(c0.opacity() == Approx(0.05));
    CHECK(c2.opacity() == 0);
    f.ctx.update(0.1);
    CHECK(c0.opacity() == Approx(0.15));
    CHECK(c2.opacity() == Approx(0.05));
    f.ctx.update(0.9);  // 1.05: c2 has 0.05 to go
    CHECK(h.running());
    CHECK(c0.opacity() == 1);
    CHECK(c2.opacity() == Approx(0.95));
    f.ctx.update(0.1);
    CHECK_FALSE(h.running());
    CHECK(done);
    CHECK(c1.opacity() == 1);
}

TEST_CASE("work per update is proportional to running tracks") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    std::vector<wb::Panel*> panels;
    for (int i = 0; i < 1000; ++i) panels.push_back(&win.root().add<wb::Panel>());
    auto a = std::make_shared<wb::Animation>();
    a->tracks = {track(AnimProperty::Opacity, 0, 1), track(AnimProperty::TranslateX, 0, 10)};
    a->repeat = -1;
    for (int i = 0; i < 100; ++i) ctx.animator().start(*panels[static_cast<std::size_t>(i * 10)], a);
    ctx.update(1.0 / 60);
    for (int i = 0; i < 5; ++i) {
        const auto before = ctx.animator().stats();
        ctx.update(1.0 / 60);
        const auto& after = ctx.animator().stats();
        CHECK(after.trackEvaluations - before.trackEvaluations == 200);
        CHECK(after.updates - before.updates == 1);
    }
    CHECK(ctx.animator().stats().instancesStarted == 100);
}

TEST_CASE("stopAll stops every animation of a widget") {
    Fixture f;
    auto& other = f.win.root().add<wb::Panel>();
    auto a = f.anim.start(f.panel, fade());
    auto b = f.anim.start(other, fade());
    f.ctx.update(0.25);
    f.anim.stopAll(f.panel);
    CHECK_FALSE(a.running());
    CHECK(b.running());
    CHECK(f.panel.opacity() == Approx(0.25));
}

TEST_CASE("destroying a window drops its animations and ticks") {
    wb::Context ctx;
    auto& keep = ctx.createWindow({.size{100, 100}});
    auto& kept = keep.root().add<wb::Panel>();
    auto& win = ctx.createWindow({.size{100, 100}});
    auto& p = win.root().add<wb::Panel>();
    auto& probe = p.add<Probe>();
    probe.limit = 1000;
    probe.go();
    bool called = false;
    auto h = ctx.animator().start(p, fade(), {.onFinish = [&](AnimationEnd) { called = true; }});
    auto both = std::make_shared<wb::Animation>();
    both->tracks = {track(AnimProperty::Opacity, 0, 1), track(AnimProperty::TranslateX, 0, 1, 1, 1)};
    auto g = ctx.animator().start(kept, both, {.extraTargets = {&p}});
    ctx.update(0.25);
    CHECK(h.running());
    ctx.destroyWindow(win);
    CHECK_FALSE(h.running());
    CHECK(g.running());
    ctx.update(1);
    CHECK_FALSE(called);
    CHECK_FALSE(g.running());
    CHECK(kept.opacity() == 1);
    CHECK(ctx.animator().running() == 0);
    CHECK_FALSE(ctx.timeUntilNextTimer());
}

// ---- Review round 1 ----

namespace {
// Opacity 0 -> 1 over [0, 0.5), then 1 -> 0 over [0.5, 1): a two-step sequence on one property.
std::shared_ptr<wb::Animation> upDown() {
    auto a = std::make_shared<wb::Animation>();
    a->tracks = {track(AnimProperty::Opacity, 0, 1, 0.5f), track(AnimProperty::Opacity, 1, 0, 0.5f)};
    a->tracks[1].start = 0.5f;
    return a;
}
}  // namespace

TEST_CASE("a sequence on one property plays each step in turn") {
    Fixture f;
    f.anim.start(f.panel, upDown());
    CHECK(f.panel.opacity() == 0);
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(0.5));
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(1));
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(0.5));
    f.ctx.update(0.5);
    CHECK(f.panel.opacity() == 0);
}

TEST_CASE("a sequence on one property plays backwards in a yoyo iteration") {
    Fixture f;
    auto a = upDown();
    a->repeat = 1;
    a->yoyo = true;
    auto h = f.anim.start(f.panel, a);
    f.ctx.update(1.25);  // backwards, tau 0.75: the second step
    CHECK(f.panel.opacity() == Approx(0.5));
    f.ctx.update(0.25);  // tau 0.5
    CHECK(f.panel.opacity() == Approx(1));
    f.ctx.update(0.25);  // tau 0.25: the first step
    CHECK(f.panel.opacity() == Approx(0.5));
    f.ctx.update(0.5);
    CHECK(f.panel.opacity() == 0);
    CHECK_FALSE(h.running());
}

TEST_CASE("before a sequence starts only its first step shows") {
    Fixture f;
    auto a = upDown();
    a->tracks[0].keys[0].value = 0.2f;
    a->delay = 0.5f;
    f.anim.start(f.panel, a);
    CHECK(f.panel.opacity() == Approx(0.2));
    f.ctx.update(0.25);
    CHECK(f.panel.opacity() == Approx(0.2));
    f.ctx.update(0.5);  // 0.25 into the first step: 0.2 + 0.8 * 0.5
    CHECK(f.panel.opacity() == Approx(0.6));
}

TEST_CASE("a huge dt times a huge time scale stays finite") {
    Fixture f;
    auto a = fade();
    a->repeat = -1;
    auto h = f.anim.start(f.panel, a);
    f.anim.setTimeScale(3e38f);
    f.ctx.update(1e300);
    f.ctx.update(1e300);
    CHECK(h.running());
    CHECK(std::isfinite(h.elapsed()));
    CHECK(std::isfinite(f.panel.opacity()));
}

TEST_CASE("stopAll on a parent stops a stagger started on it") {
    Fixture f;
    auto& c0 = f.panel.add<wb::Panel>();
    f.panel.add<wb::Panel>();
    auto a = fade();
    a->stagger = 0.1f;
    auto h = f.anim.start(f.panel, a);
    f.ctx.update(0.25);
    f.anim.stopAll(f.panel);
    CHECK_FALSE(h.running());
    CHECK(c0.opacity() == Approx(0.25));
}

TEST_CASE("an animation with nothing to animate ends at once") {
    Fixture f;
    auto a = fade();
    a->stagger = 0.1f;  // the panel has no children
    a->repeat = -1;
    std::optional<AnimationEnd> how;
    auto h = f.anim.start(f.panel, a, {.onFinish = [&](AnimationEnd e) { how = e; }});
    CHECK_FALSE(h.running());
    CHECK_FALSE(how);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK(how == AnimationEnd::Completed);
    CHECK_FALSE(f.ctx.needsRedraw());
    auto empty = std::make_shared<wb::Animation>();
    CHECK_FALSE(f.anim.start(f.panel, empty).running());
}

namespace {
// Runs `fn` from its destructor (a capture of an onFinish).
struct OnDestroy {
    std::function<void()> fn;
    explicit OnDestroy(std::function<void()> f) : fn(std::move(f)) {}
    OnDestroy(const OnDestroy&) = delete;
    ~OnDestroy() {
        if (fn) fn();
    }
};
}  // namespace

TEST_CASE("an orphan's onFinish is destroyed in the next update, not inside ~Widget") {
    Fixture f;
    bool gone = false;
    auto spy = std::make_shared<OnDestroy>([&] { gone = true; });
    auto h = f.anim.start(f.panel, fade(), {.onFinish = [spy](AnimationEnd) {}});
    spy.reset();
    f.panel.remove();
    CHECK_FALSE(h.running());
    CHECK_FALSE(gone);
    f.ctx.update(0);
    CHECK(gone);
}

TEST_CASE("a displaced instance's onFinish is not destroyed in the middle of start") {
    Fixture f;
    auto& p2 = f.win.root().add<wb::Panel>();
    auto spy = std::make_shared<OnDestroy>([&] { f.anim.stopAll(f.panel); });
    auto a = std::make_shared<wb::Animation>();
    a->tracks = {track(AnimProperty::Opacity, 0, 1), track(AnimProperty::TranslateX, 0, 1, 1, 1)};
    f.anim.start(f.panel, a, {.extraTargets = {&p2}, .onFinish = [spy](AnimationEnd) {}});
    spy.reset();
    p2.remove();  // orphans a; it still runs on the panel
    f.ctx.update(0.25);
    auto b = f.anim.start(f.panel, fade(1, 0));  // takes the opacity: a ends, orphaned, and is freed
    CHECK(f.panel.opacity() == 1);
    // The spy's destructor ran stopAll(panel) only after b was fully started (or later).
    f.ctx.update(0.25);
    CHECK_FALSE(b.running());
}

TEST_CASE("cubic-bezier converges near a flat start") {
    const wb::Easing e = wb::Easing::cubicBezier(0, 0, 0, 1);
    for (float t : {0.001f, 0.01f, 0.2f}) {
        // Reference: bisection on x(s) = t to double precision.
        auto coord = [](double p1, double p2, double s) {
            const double u = 1 - s;
            return 3 * u * u * s * p1 + 3 * u * s * s * p2 + s * s * s;
        };
        double lo = 0, hi = 1;
        for (int i = 0; i < 100; ++i) {
            const double mid = (lo + hi) / 2;
            (coord(0, 0, mid) < t ? lo : hi) = mid;
        }
        CAPTURE(t);
        CHECK(e(t) == Approx(coord(0, 1, (lo + hi) / 2)).epsilon(1e-5));
    }
}

TEST_CASE("teardown, theme restarts and stopAll visit only each widget's own instances") {
    constexpr int kN = 400;
    auto loop = std::make_shared<wb::Animation>();
    loop->name = "spin";
    loop->tracks.push_back(track(AnimProperty::Rotate, 0, 360, 1));
    loop->repeat = -1;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->setAnimation(loop);
    theme->rule({"Panel", "spin"}, {.onAppear = loop});
    wb::Context ctx;
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size{400, 300}});
    std::vector<wb::Panel*> panels;
    for (int i = 0; i < kN; ++i) {
        auto& p = win.root().add<wb::Panel>();
        p.setTag("spin");
        panels.push_back(&p);
    }
    ctx.update(0);
    REQUIRE(ctx.animator().running() == kN);

    // A theme reload restarts each widget's trigger instance by name.
    auto retuned = std::make_shared<wb::Animation>(*loop);
    retuned->tracks[0].duration = 2;
    auto next = std::make_shared<wb::Theme>(*theme);
    next->setAnimation(retuned);
    next->rule({"Panel", "spin"}, {.onAppear = retuned});
    auto visits = wb::test::animatorSlotVisits();
    ctx.setTheme(next);
    ctx.update(0);
    CHECK(ctx.animator().running() == kN);
    CHECK(wb::test::animatorSlotVisits() - visits <= 4u * kN);

    // stopAll on each widget.
    visits = wb::test::animatorSlotVisits();
    for (int i = 0; i < kN / 2; ++i) ctx.animator().stopAll(*panels[static_cast<std::size_t>(i)]);
    CHECK(ctx.animator().running() == kN / 2);
    CHECK(wb::test::animatorSlotVisits() - visits <= 4u * kN);

    // Closing the window tears every animated widget down.
    visits = wb::test::animatorSlotVisits();
    ctx.destroyWindow(win);
    ctx.update(0);
    CHECK(ctx.animator().running() == 0);
    CHECK(wb::test::animatorSlotVisits() - visits <= 4u * kN);
}

TEST_CASE("AnimProperty values are stable") {
    // Theme files serialise names; these values may be stored by a timeline editor.
    CHECK(static_cast<int>(AnimProperty::TranslateX) == 0);
    CHECK(static_cast<int>(AnimProperty::Radius) == 11);
    CHECK(static_cast<int>(AnimProperty::Custom) == 12);
}
