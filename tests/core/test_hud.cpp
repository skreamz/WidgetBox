#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;

namespace {

constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
constexpr const char* kParts[] = {"fill", "lag", "gain"};

// Counts its measure and arrange calls.
struct CountingBar : wb::ValueBar {
    int measures = 0, arranges = 0;
    wb::Size measure(wb::Size a) override {
        ++measures;
        return ValueBar::measure(a);
    }
    void arrange(wb::Rect r) override {
        ++arranges;
        ValueBar::arrange(r);
    }
};

// The overrides are never inlined: gcc -O3 otherwise devirtualizes a plain Counter's calls to them
// speculatively and warns (-Warray-bounds) that their counters lie past the end of that Counter.
// MSVC rejects the gnu:: attribute (C5030), so it is spelled for gcc and clang only.
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif
struct CountingCounter : wb::Counter {
    int measures = 0, arranges = 0;
    WB_TEST_NOINLINE wb::Size measure(wb::Size a) override {
        ++measures;
        return Counter::measure(a);
    }
    WB_TEST_NOINLINE void arrange(wb::Rect r) override {
        ++arranges;
        Counter::arrange(r);
    }
};

// A 0..100 bar at 100 with timing (0.2, 0.4, 0.5) and linear easing, in a Row.
struct BarFixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Row& row;
    CountingBar& bar;
    BarFixture()
        : win(ctx.createWindow({.size{400, 100}})), row(win.root().add<wb::Row>()), bar(row.add<CountingBar>()) {
        bar.layout().crossAlign = wb::Align::Start;
        bar.setRange(0, 100).setTiming(0.2f, 0.4f, 0.5f).setEasing(wb::Ease::Linear).setValueImmediate(100);
        ctx.update(0);
    }
    // Advances `seconds` in steps of at most 0.05.
    void run(float seconds) {
        while (seconds > 1e-6f) {
            const float dt = std::min(seconds, 0.05f);
            ctx.update(dt);
            seconds -= dt;
        }
    }
};

}  // namespace

TEST_CASE("a hit drains the lag bar after its delay") {
    BarFixture f;
    f.bar.setValue(60);
    CHECK(f.bar.value() == 60);
    f.ctx.update(0.1);
    CHECK(f.bar.displayedValue() == Approx(80).epsilon(1e-4));
    CHECK(f.bar.trailingValue() == 100);
    f.ctx.update(0.1);
    CHECK(f.bar.displayedValue() == Approx(60).epsilon(1e-4));
    CHECK(f.bar.trailingValue() == 100);
    f.ctx.update(0.4);  // 0.6 s: fillSeconds + lagDelay
    CHECK(f.bar.trailingValue() == Approx(100).epsilon(1e-4));
    f.ctx.update(0.25);  // 0.85 s
    CHECK(f.bar.trailingValue() == Approx(80).epsilon(1e-3));
    f.ctx.update(0.25);  // 1.1 s
    CHECK(f.bar.trailingValue() == 60);
    CHECK(f.bar.displayedValue() == 60);
}

TEST_CASE("a hit during the delay keeps the lag at its highest and restarts the hold") {
    BarFixture f;
    f.bar.setValue(60);
    f.ctx.update(0.3);
    CHECK(f.bar.displayedValue() == 60);
    CHECK(f.bar.trailingValue() == 100);
    f.bar.setValue(40);
    f.ctx.update(0.2);
    CHECK(f.bar.displayedValue() == Approx(40).epsilon(1e-4));
    f.ctx.update(0.35);  // 0.55 s after the second hit: the hold ends at 0.6 s
    CHECK(f.bar.trailingValue() == 100);
    f.ctx.update(0.3);  // 0.85 s
    CHECK(f.bar.trailingValue() == Approx(70).epsilon(1e-3));
    f.ctx.update(0.25);  // 1.1 s (the sum of the steps may fall an ulp short)
    CHECK(f.bar.trailingValue() == Approx(40).epsilon(1e-5));
    f.ctx.update(0.01);
    CHECK(f.bar.trailingValue() == 40);
}

TEST_CASE("a heal shows the gain at once and the fill catches up after the delay") {
    BarFixture f;
    f.bar.setValueImmediate(40);
    f.bar.setValue(70);
    CHECK(f.bar.trailingValue() == 70);
    CHECK(f.bar.displayedValue() == 40);
    f.ctx.update(0.4);  // lagDelay
    CHECK(f.bar.displayedValue() == Approx(40).epsilon(1e-4));
    f.ctx.update(0.25);  // 0.65 s
    CHECK(f.bar.displayedValue() == Approx(55).epsilon(1e-3));
    f.ctx.update(0.25);  // 0.9 s
    CHECK(f.bar.displayedValue() == 70);
    CHECK(f.bar.trailingValue() == 70);
}

TEST_CASE("a heal during a drain keeps the drain's pace and the lag") {
    BarFixture f;
    f.bar.setValue(60);
    f.ctx.update(0.1);
    CHECK(f.bar.displayedValue() == Approx(80).epsilon(1e-4));
    f.bar.setValue(70);  // above the target, below the fill
    // Still a loss against the trail: the lag stays, holding until 0.6 s after the hit.
    CHECK(f.bar.trailingValue() == 100);
    f.ctx.update(0.05);  // the drain still ends 0.2 s after the hit, at 70 now
    CHECK(f.bar.displayedValue() == Approx(75).epsilon(1e-3));
    f.ctx.update(0.05);
    CHECK(f.bar.displayedValue() == 70);
    CHECK(f.bar.trailingValue() == 100);
    f.ctx.update(0.4);  // 0.6 s after the hit
    CHECK(f.bar.trailingValue() == Approx(100).epsilon(1e-4));
    f.ctx.update(0.25);  // 0.85 s: half-way from 100 to 70
    CHECK(f.bar.trailingValue() == Approx(85).epsilon(1e-3));
    f.ctx.update(0.25);
    CHECK(f.bar.trailingValue() == 70);
    CHECK(f.bar.displayedValue() == 70);
}

TEST_CASE("regeneration keeps the fill moving") {
    BarFixture f;
    f.bar.setValueImmediate(50);
    const float dt = 1.f / 60;
    float last = f.bar.displayedValue();
    int moved = 0;
    for (int i = 0; i < 60; ++i) {
        f.bar.setValue(f.bar.value() + 0.25f);  // a heal every frame
        f.ctx.update(dt);
        CHECK(f.bar.displayedValue() >= last);  // never back down
        CHECK(f.bar.trailingValue() == f.bar.value());  // the gain shows at once
        if (i == 25) CHECK(f.bar.displayedValue() > 50);  // the delay (0.4 s) is not restarted
        moved += f.bar.displayedValue() > last ? 1 : 0;
        last = f.bar.displayedValue();
    }
    CHECK(f.bar.value() == Approx(65));
    CHECK(moved >= 30);
    CHECK(f.bar.displayedValue() > 57);
    // Regeneration stops: the fill catches up.
    f.run(1);
    CHECK(f.bar.displayedValue() == f.bar.value());
}

TEST_CASE("regeneration keeps the fill moving under easings that start flat") {
    for (wb::Ease e : {wb::Ease::InQuad, wb::Ease::InOutCubic, wb::Ease::Smoothstep}) {
        CAPTURE(static_cast<int>(e));
        BarFixture f;
        f.bar.setEasing(e).setValueImmediate(50);
        for (int i = 0; i < 120; ++i) {  // 2 s of +0.1 a frame: the value reaches 62
            f.bar.setValue(f.bar.value() + 0.1f);
            f.ctx.update(1.f / 60);
        }
        // A heal must not restart the fill's curve: on its flat start it would barely move.
        CHECK(f.bar.displayedValue() > 58);
    }
}

TEST_CASE("regeneration while hit drains, holds the lag and then regenerates") {
    BarFixture f;
    f.bar.setValueImmediate(80);
    const float dt = 1.f / 60;
    auto frame = [&] {
        f.bar.setValue(f.bar.value() + 0.1f);  // regeneration: 6 a second
        f.ctx.update(dt);
        CHECK(f.bar.displayedValue() <= f.bar.trailingValue());
    };
    for (int i = 0; i < 6; ++i) frame();
    const float before = f.bar.value();  // 80.6; the fill is still waiting at 80
    f.bar.setValue(40);  // the hit
    for (int i = 0; i < 12; ++i) frame();  // 0.2 s: the drain keeps its pace under regeneration
    CHECK(f.bar.displayedValue() == Approx(f.bar.value()).epsilon(1e-3));
    CHECK(f.bar.trailingValue() == Approx(before));  // the lag holds what was there
    for (int i = 0; i < 21; ++i) frame();  // 0.55 s: still inside the hold (0.6 s)
    CHECK(f.bar.trailingValue() == Approx(before));
    const float at055 = f.bar.displayedValue();
    for (int i = 0; i < 60; ++i) frame();  // 1.55 s
    CHECK(f.bar.displayedValue() > at055 + 2);  // regenerating again
    CHECK(f.bar.trailingValue() < before - 20);  // the lag drained...
    CHECK(f.bar.trailingValue() >= f.bar.value());  // ...down to the value, never below
    for (int i = 0; i < 60; ++i) frame();
    CHECK(f.bar.trailingValue() == f.bar.value());  // only the gain is left
}

TEST_CASE("a bar waiting out a hold does not repaint") {
    BarFixture f;
    f.bar.setValue(60);
    f.ctx.update(0.2);  // the fill is done; the lag holds until 0.6 s
    CHECK(f.bar.displayedValue() == Approx(60).epsilon(1e-4));
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.needsRedraw());
    REQUIRE(f.ctx.timeUntilNextTimer());
    CHECK(*f.ctx.timeUntilNextTimer() == Approx(0.3).epsilon(1e-3));
    f.ctx.update(0.2);
    CHECK_FALSE(f.ctx.needsRedraw());
    f.ctx.update(0.15);  // 0.65 s: draining
    CHECK(f.ctx.needsRedraw());
    CHECK(f.bar.trailingValue() == Approx(96).epsilon(1e-3));
    // A new hit during a hold wakes the bar at once.
    f.ctx.update(1);
    f.bar.setValue(40);
    f.ctx.update(0.25);  // the fill is done, the lag holds
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.05);
    CHECK_FALSE(f.ctx.needsRedraw());
    f.bar.setValue(30);
    f.ctx.update(0.1);
    CHECK(f.ctx.needsRedraw());
    CHECK(f.bar.displayedValue() == Approx(35).epsilon(1e-3));
    CHECK(f.bar.trailingValue() == 60);
}

TEST_CASE("setValueImmediate snaps every bar") {
    BarFixture f;
    f.bar.setValue(30);
    f.ctx.update(0.05);
    f.bar.setValueImmediate(55);
    CHECK(f.bar.value() == 55);
    CHECK(f.bar.displayedValue() == 55);
    CHECK(f.bar.trailingValue() == 55);
    f.ctx.update(1);
    CHECK(f.bar.displayedValue() == 55);
    CHECK(f.bar.trailingValue() == 55);
    f.bar.setValueImmediate(-5);
    CHECK(f.bar.displayedValue() == 0);
    CHECK(f.bar.trailingValue() == 0);
}

TEST_CASE("the range clamps and NaN is ignored") {
    BarFixture f;
    f.bar.setRange(10, 10);
    CHECK(f.bar.minimum() == 0);
    CHECK(f.bar.maximum() == 100);
    f.bar.setRange(0, std::numeric_limits<float>::infinity());
    f.bar.setRange(std::nanf(""), 5);
    CHECK(f.bar.maximum() == 100);
    f.bar.setValue(500);
    CHECK(f.bar.value() == 100);
    f.bar.setValue(20);
    f.bar.setValue(std::nanf(""));
    CHECK(f.bar.value() == 20);
    f.bar.setValueImmediate(std::nanf(""));
    CHECK(f.bar.value() == 20);
    f.bar.setRange(0, 10);
    CHECK(f.bar.value() == 10);
    CHECK(f.bar.displayedValue() == 10);
    CHECK(f.bar.trailingValue() == 10);
    // Degenerate timings are ignored.
    f.bar.setTiming(-1, 0.4f, 0.5f).setTiming(0.2f, std::nanf(""), 0.5f);
    f.bar.setValue(0);
    f.ctx.update(0.1);
    CHECK(f.bar.displayedValue() == Approx(5).epsilon(1e-3));
    wb::ValueBar plain;
    CHECK(plain.minimum() == 0);
    CHECK(plain.maximum() == 1);
    CHECK(plain.typeName() == "ValueBar");
    CHECK(plain.role() == wb::Role::ProgressBar);
}

TEST_CASE("a moving bar never relayouts") {
    BarFixture f;
    auto& leaf = f.row.add<wb::test::CountingLeaf>();
    f.ctx.update(0);
    f.bar.measures = f.bar.arranges = 0;
    leaf.reset();
    for (int i = 0; i < 120; ++i) {
        f.bar.setValue(static_cast<float>((i * 37) % 101));
        f.ctx.update(1.0 / 60);
        f.ctx.paintWindow(f.win);
    }
    CHECK(f.bar.measures == 0);
    CHECK(f.bar.arranges == 0);
    CHECK(leaf.measures == 0);
    CHECK(leaf.arranges == 0);
}

TEST_CASE("the bar paints track, lag and fill from the fill edge") {
    BarFixture f;
    f.bar.layout().preferred = wb::Size{200, 10};
    f.ctx.update(0);
    REQUIRE(f.win.dpiScale() == 1);
    REQUIRE(f.ctx.userScale() == 1);
    CHECK(f.bar.bounds().x == 0);
    CHECK(f.bar.bounds().y == 0);
    CHECK(f.bar.bounds().w == 200);
    CHECK(f.bar.bounds().h == 10);
    const wb::Rect cb = f.bar.bounds().inset(f.bar.style().padding);
    const std::uint32_t kRgb = 0x00FFFFFFu;
    const std::uint32_t track = f.bar.style().background.packABGR() & kRgb;
    const std::uint32_t fill = f.bar.theme().resolve("ValueBar", "", {}, kParts[0]).background.packABGR() & kRgb;
    const std::uint32_t lag = f.bar.theme().resolve("ValueBar", "", {}, kParts[1]).background.packABGR() & kRgb;
    REQUIRE(track != fill);
    REQUIRE(track != lag);
    REQUIRE(fill != lag);
    f.bar.setValue(60);
    f.run(0.85f);
    CHECK(f.bar.displayedValue() == Approx(60));
    CHECK(f.bar.trailingValue() == Approx(80).epsilon(1e-3));

    struct Span {
        std::size_t first = SIZE_MAX, last = 0;
        float lo = 1e9f, hi = -1e9f;
        bool seen() const { return first != SIZE_MAX; }
    };
    auto check = [&](float fillLo, float fillHi, float lagLo, float lagHi) {
        const wb::DrawList dl = f.ctx.paintWindow(f.win);
        Span t, l, fl;
        for (std::size_t i = 0; i < dl.vertices.size(); ++i) {
            const auto& v = dl.vertices[i];
            const std::uint32_t c = v.color & kRgb;
            Span* s = c == track ? &t : c == lag ? &l : c == fill ? &fl : nullptr;
            if (!s) continue;
            s->first = std::min(s->first, i);
            s->last = std::max(s->last, i);
            s->lo = std::min(s->lo, v.pos.x);
            s->hi = std::max(s->hi, v.pos.x);
        }
        REQUIRE(t.seen());
        REQUIRE(l.seen());
        REQUIRE(fl.seen());
        CHECK(t.last < l.first);
        CHECK(l.last < fl.first);
        CHECK(std::abs(fl.lo - fillLo) <= 1);
        CHECK(std::abs(fl.hi - fillHi) <= 1);
        CHECK(std::abs(l.lo - lagLo) <= 1);
        CHECK(std::abs(l.hi - lagHi) <= 1);
    };
    check(cb.x, cb.x + 0.6f * cb.w, cb.x + 0.6f * cb.w, cb.x + 0.8f * cb.w);
    f.bar.setFillFrom(wb::Edge::Right);
    CHECK(f.bar.fillFrom() == wb::Edge::Right);
    check(cb.x + 0.4f * cb.w, cb.x + cb.w, cb.x + 0.2f * cb.w, cb.x + 0.4f * cb.w);
}

TEST_CASE("a heal paints the gain span") {
    BarFixture f;
    f.bar.layout().preferred = wb::Size{200, 10};
    f.bar.setValueImmediate(40);
    f.bar.setValue(70);
    f.ctx.update(0.1);
    const std::uint32_t kRgb = 0x00FFFFFFu;
    const std::uint32_t gain = f.bar.theme().resolve("ValueBar", "", {}, kParts[2]).background.packABGR() & kRgb;
    const std::uint32_t lag = f.bar.theme().resolve("ValueBar", "", {}, kParts[1]).background.packABGR() & kRgb;
    const wb::DrawList dl = f.ctx.paintWindow(f.win);
    int gains = 0, lags = 0;
    for (const auto& v : dl.vertices) {
        gains += (v.color & kRgb) == gain ? 1 : 0;
        lags += (v.color & kRgb) == lag ? 1 : 0;
    }
    CHECK(gains > 0);
    CHECK(lags == 0);
}

TEST_CASE("a hit during a heal paints the lost health as lag") {
    BarFixture f;
    f.bar.layout().preferred = wb::Size{200, 10};
    f.ctx.update(0);
    const wb::Rect cb = f.bar.bounds().inset(f.bar.style().padding);
    f.bar.setValueImmediate(40);
    f.bar.setValue(70);  // heal: the gain shows 40..70
    f.ctx.update(0.1);
    f.bar.setValue(50);  // hit: 50..70 is lost
    f.ctx.update(0.1);
    CHECK(f.bar.displayedValue() > 40);
    CHECK(f.bar.displayedValue() < 50);
    CHECK(f.bar.trailingValue() == 70);
    const std::uint32_t kRgb = 0x00FFFFFFu;
    const std::uint32_t gain = f.bar.theme().resolve("ValueBar", "", {}, kParts[2]).background.packABGR() & kRgb;
    const std::uint32_t lag = f.bar.theme().resolve("ValueBar", "", {}, kParts[1]).background.packABGR() & kRgb;
    const wb::DrawList dl = f.ctx.paintWindow(f.win);
    float gainHi = -1e9f, lagLo = 1e9f, lagHi = -1e9f;
    for (const auto& v : dl.vertices) {
        if ((v.color & kRgb) == gain) gainHi = std::max(gainHi, v.pos.x);
        if ((v.color & kRgb) == lag) {
            lagLo = std::min(lagLo, v.pos.x);
            lagHi = std::max(lagHi, v.pos.x);
        }
    }
    const float at50 = cb.x + 0.5f * cb.w, at70 = cb.x + 0.7f * cb.w;
    CHECK(gainHi > cb.x);  // the gain still shows below the value
    CHECK(gainHi <= at50 + 1);
    CHECK(std::abs(lagLo - at50) <= 1);
    CHECK(std::abs(lagHi - at70) <= 1);
}

TEST_CASE("vertical bars fill from the top or the bottom") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 400}});
    auto& row = win.root().add<wb::Row>();
    auto& bar = row.add<wb::ValueBar>();
    bar.layout().crossAlign = wb::Align::Start;
    bar.layout().preferred = wb::Size{10, 200};
    bar.setRange(0, 100).setValueImmediate(100).setTiming(0.2f, 0.4f, 0.5f).setEasing(wb::Ease::Linear);
    ctx.update(0);
    const wb::Rect cb = bar.bounds().inset(bar.style().padding);
    REQUIRE(cb.h == Approx(200));
    bar.setValue(60);
    for (int i = 0; i < 17; ++i) ctx.update(0.05);  // 0.85 s: fill 60, trail 80
    const std::uint32_t kRgb = 0x00FFFFFFu;
    const std::uint32_t fill = bar.theme().resolve("ValueBar", "", {}, kParts[0]).background.packABGR() & kRgb;
    const std::uint32_t lag = bar.theme().resolve("ValueBar", "", {}, kParts[1]).background.packABGR() & kRgb;
    auto check = [&](float fillLo, float fillHi, float lagLo, float lagHi) {
        const wb::DrawList dl = ctx.paintWindow(win);
        float fl = 1e9f, fh = -1e9f, ll = 1e9f, lh = -1e9f;
        for (const auto& v : dl.vertices) {
            if ((v.color & kRgb) == fill) { fl = std::min(fl, v.pos.y); fh = std::max(fh, v.pos.y); }
            if ((v.color & kRgb) == lag) { ll = std::min(ll, v.pos.y); lh = std::max(lh, v.pos.y); }
        }
        CHECK(std::abs(fl - fillLo) <= 1);
        CHECK(std::abs(fh - fillHi) <= 1);
        CHECK(std::abs(ll - lagLo) <= 1);
        CHECK(std::abs(lh - lagHi) <= 1);
    };
    bar.setFillFrom(wb::Edge::Top);
    check(cb.y, cb.y + 0.6f * cb.h, cb.y + 0.6f * cb.h, cb.y + 0.8f * cb.h);
    bar.setFillFrom(wb::Edge::Bottom);
    check(cb.y + 0.4f * cb.h, cb.y + cb.h, cb.y + 0.2f * cb.h, cb.y + 0.4f * cb.h);
}

TEST_CASE("a settled bar stops ticking") {
    BarFixture f;
    f.bar.setValue(60);
    f.run(1.2f);
    CHECK(f.bar.trailingValue() == 60);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.needsRedraw());
}

namespace {
// Given their values in their constructors, before they are in a window.
struct PresetBar : wb::ValueBar {
    PresetBar() { setRange(0, 100).setValue(70); }
};
struct PresetCounter : wb::Counter {
    PresetCounter() { setValue(1234); }
};
}  // namespace

TEST_CASE("a bar and a counter given a value before they are in a window snap") {
    wb::ValueBar bar;
    bar.setRange(0, 100).setValue(70);
    CHECK(bar.value() == 70);
    CHECK(bar.displayedValue() == 70);
    CHECK(bar.trailingValue() == 70);
    wb::Counter counter;
    counter.setValue(1234);
    CHECK(counter.displayedValue() == 1234);
    CHECK(counter.displayedText() == "1234");

    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& b = win.root().add<PresetBar>();
    auto& c = win.root().add<PresetCounter>();
    CHECK(b.displayedValue() == 70);
    CHECK(b.trailingValue() == 70);
    CHECK(c.displayedValue() == 1234);
    ctx.update(0.1);
    CHECK(b.displayedValue() == 70);
    CHECK(c.displayedValue() == 1234);
    // In the window they animate.
    b.setValue(20);
    c.setValue(0);
    ctx.update(0.01);
    CHECK(b.displayedValue() < 70);
    CHECK(b.displayedValue() > 20);
    CHECK(c.displayedValue() < 1234);
    CHECK(c.displayedValue() > 0);
    ctx.update(2);
    CHECK(b.displayedValue() == 20);
    CHECK(b.trailingValue() == 20);
    CHECK(c.displayedValue() == 0);
}

TEST_CASE("a counter counts from the displayed value") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& c = win.root().add<wb::Counter>();
    CHECK(c.value() == 0);
    CHECK(c.displayedText() == "0");
    CHECK(c.seconds() == wb::Counter::kDefaultSeconds);
    c.setSeconds(1).setEasing(wb::Ease::Linear);
    c.setValue(100);
    CHECK(c.value() == 100);
    CHECK(c.displayedValue() == 0);
    ctx.update(0.5);
    CHECK(c.displayedValue() == 50);
    CHECK(c.displayedText() == "50");
    // A new target counts from where the count is.
    c.setValue(150);
    ctx.update(0.5);
    CHECK(c.displayedValue() == 100);
    ctx.update(0.5);
    CHECK(c.displayedValue() == 150);
    c.setValue(-20);
    ctx.update(1);
    CHECK(c.displayedValue() == -20);
    CHECK(c.displayedText() == "-20");
    wb::test::clearRedraw(ctx);
    ctx.update(0.1);
    CHECK_FALSE(ctx.needsRedraw());
    c.setSeconds(-1).setSeconds(std::nanf(""));
    CHECK(c.seconds() == 1);
    c.setSeconds(0);
    c.setValue(7);
    ctx.update(0.01);
    CHECK(c.displayedValue() == 7);
    CHECK(c.typeName() == "Counter");
    CHECK(c.role() == wb::Role::Label);
}

TEST_CASE("grouping, prefix and suffix") {
    wb::Counter c = {};
    c.setGrouping(true).setPrefix("$").setSuffix(" pts");
    c.setValueImmediate(1234567);
    CHECK(c.displayedText() == "$1,234,567 pts");
    c.setValueImmediate(kMin);
    CHECK(c.displayedText() == "$-9,223,372,036,854,775,808 pts");
    c.setValueImmediate(kMax);
    CHECK(c.displayedText() == "$9,223,372,036,854,775,807 pts");
    c.setValueImmediate(-999);
    CHECK(c.displayedText() == "$-999 pts");
    c.setValueImmediate(1000);
    CHECK(c.displayedText() == "$1,000 pts");
    c.setGrouping(false);
    CHECK(c.displayedText() == "$1000 pts");
    const std::string longPrefix(100, 'x');
    c.setPrefix(longPrefix).setGrouping(true);
    c.setValueImmediate(kMin);
    CHECK(c.displayedText() == longPrefix + "-9,223,372,036,854,775,808 pts");
}

TEST_CASE("counting never relayouts and measure reserves digits") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& row = win.root().add<wb::Row>();
    row.layout().crossAlign = wb::Align::Start;
    auto& c = row.add<CountingCounter>();
    c.layout().crossAlign = wb::Align::Start;
    auto& leaf = row.add<wb::test::CountingLeaf>();
    c.setReserveDigits(6).setSeconds(1).setEasing(wb::Ease::Linear);
    ctx.update(0);
    const wb::Insets pad = c.style().padding;
    CHECK(c.measure({1000, 1000}).w == Approx(6 * 8.4 + pad.left + pad.right));
    c.measures = c.arranges = 0;
    leaf.reset();
    c.setValue(999999);
    for (int i = 0; i < 70; ++i) {
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    }
    CHECK(c.displayedValue() == 999999);
    CHECK(c.measures == 0);
    CHECK(c.arranges == 0);
    CHECK(leaf.measures == 0);
    CHECK(leaf.arranges == 0);
    c.setValue(1234567);
    for (int i = 0; i < 70; ++i) {
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    }
    CHECK(c.displayedValue() == 1234567);
    // One relayout: the Row measures it (at its two available sizes) and arranges it once.
    CHECK(c.measures == 2);
    CHECK(c.arranges == 1);
    CHECK(c.measure({1000, 1000}).w == Approx(7 * 8.4 + pad.left + pad.right));
    // A sign is reserved only while a value is negative; grouping adds the separators.
    c.setGrouping(true);
    CHECK(c.measure({1000, 1000}).w == Approx(9 * 8.4 + pad.left + pad.right));
    c.setValueImmediate(-5);
    CHECK(c.measure({1000, 1000}).w == Approx(8 * 8.4 + pad.left + pad.right));
    c.setValueImmediate(5);
    CHECK(c.measure({1000, 1000}).w == Approx(7 * 8.4 + pad.left + pad.right));
    c.setPrefix("$").setSuffix("ab");
    CHECK(c.measure({1000, 1000}).w == Approx(10 * 8.4 + pad.left + pad.right));
}

TEST_CASE("the counter paints its text right-aligned") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& row = win.root().add<wb::Row>();
    row.layout().crossAlign = wb::Align::Start;
    auto& c = row.add<wb::Counter>();
    c.layout().preferred = wb::Size{200, 20};
    c.setPrefix("$").setValueImmediate(42);
    ctx.update(0);
    const wb::DrawList dl = ctx.paintWindow(win);
    const std::uint32_t fg = c.style().foreground.packABGR();
    float lo = 1e9f, hi = -1e9f;
    for (const auto& v : dl.vertices)
        if (v.color == fg) {
            lo = std::min(lo, v.pos.x);
            hi = std::max(hi, v.pos.x);
        }
    const wb::Rect cb = c.bounds().inset(c.style().padding);
    // MonoTestFont draws a box per glyph inside its 8.4 advance: "$42" ends at the right edge.
    CHECK(hi <= cb.x + cb.w + 0.5f);
    CHECK(hi >= cb.x + cb.w - 8.4f);
    CHECK(lo >= cb.x + cb.w - 3 * 8.4f - 0.5f);
}

TEST_CASE("extremes interpolate without overflow") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& c = win.root().add<wb::Counter>();
    c.setSeconds(1).setEasing(wb::Ease::Linear);
    c.setValueImmediate(kMin);
    c.setValue(kMax);
    ctx.update(0.5);
    CHECK(std::abs(static_cast<double>(c.displayedValue())) <= 2048.0);
    ctx.update(0.5);
    CHECK(c.displayedValue() == kMax);
    c.setValue(kMin);
    ctx.update(1);
    CHECK(c.displayedValue() == kMin);
    // OutBack(0.5) == 1.0876975: the double passes 2^63 and clamps.
    c.setEasing(wb::Ease::OutBack);
    c.setValue(kMax);
    ctx.update(0.5);
    CHECK(c.displayedValue() == kMax);
    ctx.update(0.5);
    CHECK(c.displayedValue() == kMax);
    // And below INT64_MIN.
    c.setValueImmediate(kMax);
    c.setValue(kMin);
    ctx.update(0.5);
    CHECK(c.displayedValue() == kMin);
    // An overshoot within range shows the overshoot and ends exactly.
    c.setValueImmediate(0);
    c.setValue(1000);
    ctx.update(0.5);
    CHECK(c.displayedValue() == 1088);
    ctx.update(0.5);
    CHECK(c.displayedValue() == 1000);
    ctx.paintWindow(win);
}

TEST_CASE("a counter shows decimals with its separators") {
    wb::Counter c;
    c.setDecimals(2).setGrouping(true);
    c.setNumberImmediate(1234.5);
    CHECK(c.displayedText() == "1,234.50");
    CHECK(c.number() == 1234.5);
    CHECK(c.value() == 1235);  // rounded half away from zero
    c.setGroupSeparator(".").setDecimalSeparator(",");
    CHECK(c.displayedText() == "1.234,50");
    // An empty group separator is setGrouping(false).
    c.setGroupSeparator("");
    CHECK(c.displayedText() == "1234,50");
    c.setGroupSeparator(",").setDecimalSeparator(".").setGrouping(false);
    CHECK(c.displayedText() == "1234.50");
    c.setGrouping(true);
    // Half away from zero at the chosen decimals (0.125 is exact in binary).
    c.setNumberImmediate(0.125);
    CHECK(c.displayedText() == "0.13");
    c.setNumberImmediate(-0.125);
    CHECK(c.displayedText() == "-0.13");
    CHECK(c.value() == 0);
    // A value that rounds to zero shows no minus; a carry reaches the integer part.
    c.setNumberImmediate(-0.001);
    CHECK(c.displayedText() == "0.00");
    c.setNumberImmediate(999.999);
    CHECK(c.displayedText() == "1,000.00");
    c.setNumberImmediate(-2.5);
    CHECK(c.value() == -3);
    // Decimals clamp to [0, 6].
    c.setDecimals(9).setNumberImmediate(1.5);
    CHECK(c.displayedText() == "1.500000");
    c.setDecimals(-1);
    CHECK(c.displayedText() == "2");
    // The integer API is the same value.
    c.setDecimals(1).setValueImmediate(7);
    CHECK(c.number() == 7.0);
    CHECK(c.displayedText() == "7.0");
}

TEST_CASE("a counter formats time") {
    wb::Counter c;
    c.setTimeFormat(wb::CounterTime::MinSec).setNumberImmediate(75.4);
    CHECK(c.displayedText() == "1:15");
    c.setNumberImmediate(59.5);
    CHECK(c.displayedText() == "1:00");
    c.setNumberImmediate(0);
    CHECK(c.displayedText() == "0:00");
    c.setNumberImmediate(-75.4);
    CHECK(c.displayedText() == "-1:15");
    c.setTimeFormat(wb::CounterTime::MinSecMillis).setNumberImmediate(75.4);
    CHECK(c.displayedText() == "1:15.400");
    c.setDecimalSeparator(",");
    CHECK(c.displayedText() == "1:15,400");
    c.setDecimalSeparator(".").setNumberImmediate(-0.0004);
    CHECK(c.displayedText() == "0:00.000");
    c.setTimeFormat(wb::CounterTime::HourMinSec).setNumberImmediate(3725);
    CHECK(c.displayedText() == "1:02:05");
    c.setNumberImmediate(-3725);
    CHECK(c.displayedText() == "-1:02:05");
    // Grouping and decimals do not apply to time.
    c.setGrouping(true).setDecimals(2).setNumberImmediate(1e12);
    CHECK(c.displayedText() == "277777777:46:40");
    c.setTimeFormat(wb::CounterTime::Off);
    CHECK(c.displayedText() == "1,000,000,000,000.00");
}

TEST_CASE("a counter rounds the value at its last place as a whole, carrying into the parts above") {
    wb::Counter c;
    // 59.9995 is held a hair under the half: it still rounds up, as 59.99951 does, and the
    // seconds carry into the minutes.
    c.setTimeFormat(wb::CounterTime::MinSecMillis).setNumberImmediate(59.9995);
    CHECK(c.displayedText() == "1:00.000");
    c.setNumberImmediate(59.99951);
    CHECK(c.displayedText() == "1:00.000");
    c.setNumberImmediate(59.9994);
    CHECK(c.displayedText() == "0:59.999");
    c.setNumberImmediate(119.9996);  // a minutes carry
    CHECK(c.displayedText() == "2:00.000");
    c.setNumberImmediate(-59.9995);
    CHECK(c.displayedText() == "-1:00.000");
    c.setTimeFormat(wb::CounterTime::HourMinSec).setNumberImmediate(3599.5);  // an hours carry
    CHECK(c.displayedText() == "1:00:00");
    c.setNumberImmediate(7199.6);
    CHECK(c.displayedText() == "2:00:00");
    // Two decimals: 1.995 rounds half away from zero like 0.125 does at its place.
    c.setTimeFormat(wb::CounterTime::Off).setDecimals(2).setNumberImmediate(1.995);
    CHECK(c.displayedText() == "2.00");
    c.setNumberImmediate(2.675);
    CHECK(c.displayedText() == "2.68");
    c.setNumberImmediate(1.994);
    CHECK(c.displayedText() == "1.99");
}

TEST_CASE("a counter at large and non-finite numbers") {
    wb::Counter c;
    c.setDecimals(2).setGrouping(true);
    c.setNumberImmediate(-1e12);
    CHECK(c.displayedText() == "-1,000,000,000,000.00");
    // Beyond the int64 range a number clamps to it.
    c.setNumberImmediate(1e30);
    CHECK(c.displayedText() == "9,223,372,036,854,775,807.00");
    CHECK(c.value() == kMax);
    c.setNumberImmediate(-std::numeric_limits<double>::infinity());
    CHECK(c.displayedText() == "-9,223,372,036,854,775,808.00");
    CHECK(c.value() == kMin);
    for (const auto t : {wb::CounterTime::MinSec, wb::CounterTime::MinSecMillis, wb::CounterTime::HourMinSec}) {
        c.setTimeFormat(t).setNumberImmediate(1e30);
        CHECK(c.displayedText().find_first_not_of("0123456789:.") == std::string_view::npos);
        c.setNumberImmediate(-1e30);
        CHECK(c.displayedText().substr(0, 1) == "-");
        CHECK(c.displayedText().find_first_not_of("-0123456789:.", 1) == std::string_view::npos);
    }
    // NaN is ignored.
    c.setTimeFormat(wb::CounterTime::Off).setNumberImmediate(12.5);
    c.setNumberImmediate(std::nan("")).setNumber(std::nan(""));
    CHECK(c.number() == 12.5);
    CHECK(c.displayedText() == "12.50");
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& d = win.root().add<wb::Counter>();
    d.setNumberImmediate(3.25).setNumber(std::nan(""));
    ctx.update(1);
    CHECK(d.number() == 3.25);
    CHECK(d.displayedText() == "3");
}

TEST_CASE("a counting number keeps its decimals or time format") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& c = win.root().add<wb::Counter>();
    c.setSeconds(1).setEasing(wb::Ease::Linear).setDecimals(2);
    c.setNumber(10.5);
    ctx.update(0.5);
    CHECK(c.displayedText() == "5.25");
    CHECK(c.displayedValue() == 5);
    ctx.update(0.5);
    CHECK(c.displayedText() == "10.50");
    // Whole-second time shows whole seconds (floored) while it counts, then the rounded value.
    c.setTimeFormat(wb::CounterTime::MinSec).setNumberImmediate(0).setNumber(10.6);
    ctx.update(0.45);  // 4.77 s
    CHECK(c.displayedText() == "0:04");
    ctx.update(0.55);
    CHECK(c.displayedText() == "0:11");
    c.setTimeFormat(wb::CounterTime::MinSecMillis).setNumberImmediate(0).setNumber(10);
    ctx.update(0.25);
    CHECK(c.displayedText() == "0:02.500");
    ctx.update(0.75);
    CHECK(c.displayedText() == "0:10.000");
}

TEST_CASE("reserved digits keep a counter's width steady in every format") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& row = win.root().add<wb::Row>();
    row.layout().crossAlign = wb::Align::Start;
    auto& c = row.add<CountingCounter>();
    c.setReserveDigits(4).setDecimals(2);
    ctx.update(0);
    const wb::Insets pad = c.style().padding;
    const float padW = pad.left + pad.right;
    // MonoTestFont: every glyph advances 8.4. Four digits, the separator, two decimals.
    for (const double v : {0.0, 1.25, 98.76, 1234.56, 9999.99})
        CHECK(c.setNumberImmediate(v).measure({1000, 1000}).w == Approx(7 * 8.4 + padW));
    c.setGrouping(true);
    for (const double v : {0.0, 1234.56})
        CHECK(c.setNumberImmediate(v).measure({1000, 1000}).w == Approx(8 * 8.4 + padW));
    // More digits than reserved take more room.
    CHECK(c.setNumberImmediate(12345.5).measure({1000, 1000}).w == Approx(9 * 8.4 + padW));
    c.setGrouping(false).setDecimals(0).setReserveDigits(2);
    // Time: the reserve is the leading field's; the separators and fixed fields add their own.
    c.setTimeFormat(wb::CounterTime::MinSec);
    for (const double v : {0.0, 5.0, 59.9, 600.0, 5999.0})
        CHECK(c.setNumberImmediate(v).measure({1000, 1000}).w == Approx(5 * 8.4 + padW));
    c.setTimeFormat(wb::CounterTime::MinSecMillis);
    for (const double v : {0.0, 75.4, 5999.999})
        CHECK(c.setNumberImmediate(v).measure({1000, 1000}).w == Approx(9 * 8.4 + padW));
    c.setTimeFormat(wb::CounterTime::HourMinSec);
    for (const double v : {0.0, 3725.0, 359999.0})
        CHECK(c.setNumberImmediate(v).measure({1000, 1000}).w == Approx(8 * 8.4 + padW));
    // A count within the reserve never relayouts.
    c.setTimeFormat(wb::CounterTime::Off).setDecimals(2).setNumberImmediate(0).setSeconds(1);
    ctx.update(0);
    c.measures = c.arranges = 0;
    c.setNumber(99.99);
    for (int i = 0; i < 70; ++i) {
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    }
    CHECK(c.displayedText() == "99.99");
    CHECK(c.measures == 0);
    CHECK(c.arranges == 0);
}

TEST_CASE("a counter draws a separator of several bytes as one piece") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 100}});
    auto& c = win.root().add<wb::Counter>();
    c.setGrouping(true).setGroupSeparator("\xC2\xA0").setNumberImmediate(1234567);  // no-break space
    CHECK(c.displayedText() == "1\xC2\xA0" "234\xC2\xA0" "567");
    ctx.update(0);
    // Seven digits and two separators, each one glyph wide.
    const wb::Insets pad = c.style().padding;
    CHECK(c.measure({1000, 1000}).w == Approx(9 * 8.4 + pad.left + pad.right));
    ctx.paintWindow(win);
}
