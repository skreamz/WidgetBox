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

struct CountingCounter : wb::Counter {
    int measures = 0, arranges = 0;
    wb::Size measure(wb::Size a) override {
        ++measures;
        return Counter::measure(a);
    }
    void arrange(wb::Rect r) override {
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
    f.ctx.update(0.25);  // 1.1 s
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

TEST_CASE("a heal during a drain moves the fill straight to the value") {
    BarFixture f;
    f.bar.setValue(60);
    f.ctx.update(0.1);
    CHECK(f.bar.displayedValue() == Approx(80).epsilon(1e-4));
    f.bar.setValue(70);  // above the target, below the fill
    CHECK(f.bar.trailingValue() == 70);
    f.ctx.update(0.1);
    CHECK(f.bar.displayedValue() == Approx(75).epsilon(1e-3));
    f.ctx.update(0.1);
    CHECK(f.bar.displayedValue() == 70);
    CHECK(f.bar.trailingValue() == 70);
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
    const std::uint32_t fill = f.bar.theme().resolve("ValueBar", "", 0, kParts[0]).background.packABGR() & kRgb;
    const std::uint32_t lag = f.bar.theme().resolve("ValueBar", "", 0, kParts[1]).background.packABGR() & kRgb;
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
    const std::uint32_t gain = f.bar.theme().resolve("ValueBar", "", 0, kParts[2]).background.packABGR() & kRgb;
    const std::uint32_t lag = f.bar.theme().resolve("ValueBar", "", 0, kParts[1]).background.packABGR() & kRgb;
    const wb::DrawList dl = f.ctx.paintWindow(f.win);
    int gains = 0, lags = 0;
    for (const auto& v : dl.vertices) {
        gains += (v.color & kRgb) == gain ? 1 : 0;
        lags += (v.color & kRgb) == lag ? 1 : 0;
    }
    CHECK(gains > 0);
    CHECK(lags == 0);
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
    wb::Counter c;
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
    CHECK(c.measures >= 1);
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
