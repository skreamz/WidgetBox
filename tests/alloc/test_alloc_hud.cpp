#include <cstddef>
#include <cstdint>
#include <string>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/crosshair.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

TEST_CASE("a draining bar and a counting counter allocate nothing per frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& bar = col.add<wb::ValueBar>();
    bar.setRange(0, 100).setValueImmediate(100);
    auto& counter = col.add<wb::Counter>();
    counter.setGrouping(true).setPrefix("Score ").setSuffix(" pts").setReserveDigits(10).setSeconds(0.1f);
    counter.setValueImmediate(-1);  // a sign is reserved from the start
    // Every digit, the separator and the sign appear during the warm-up.
    const std::int64_t targets[] = {1234567890, -555, 987654321, 2'000'000'000, 13579, 24680};
    int frame = 0;
    auto step = [&] {
        bar.setValue(100.f - static_cast<float>(frame % 50) * 2);  // hits, and a heal every 50
        if (frame % 10 == 0) counter.setValue(targets[(frame / 10) % 6] + frame);
        ++frame;
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    // One whole cycle (six targets, a heal at frame 50) before measuring, so every buffer has
    // reached the size the measured frames need whatever a library's growth factor.
    for (int i = 0; i < 60; ++i) step();
    const std::size_t before = wb::test::allocations();
    int counted = 0, drained = 0;
    std::int64_t last = counter.displayedValue();
    float lastBar = bar.displayedValue();
    for (int i = 0; i < 120; ++i) {
        step();
        counted += counter.displayedValue() != last ? 1 : 0;
        drained += bar.displayedValue() != lastBar ? 1 : 0;
        last = counter.displayedValue();
        lastBar = bar.displayedValue();
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    // Both moved on most frames (a 0.1 s count every 10 frames; a new bar value every frame).
    CHECK(counted >= 60);
    CHECK(drained >= 100);
}

TEST_CASE("a counter counting decimals or time allocates nothing per frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& counter = win.root().add<wb::Counter>();
    counter.setGrouping(true).setGroupSeparator("\xC2\xA0").setDecimalSeparator(",").setDecimals(3);
    counter.setReserveDigits(8).setSeconds(0.1f).setNumberImmediate(-1.5);
    const double targets[] = {12345678.125, -555.5, 9876.75, 0.5};
    const wb::CounterTime formats[] = {wb::CounterTime::Off, wb::CounterTime::MinSecMillis,
                                       wb::CounterTime::HourMinSec, wb::CounterTime::MinSec};
    int frame = 0;
    auto step = [&] {
        if (frame % 10 == 0) counter.setNumber(targets[(frame / 10) % 4] + frame);
        if (frame % 40 == 0) counter.setTimeFormat(formats[(frame / 40) % 4]);
        ++frame;
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    // Every format with every target, so every piece has been shaped and every buffer has grown.
    for (int i = 0; i < 160; ++i) step();
    std::string last;
    last.reserve(64);
    last.assign(counter.displayedText());
    const std::size_t before = wb::test::allocations();
    int changed = 0;
    for (int i = 0; i < 160; ++i) {
        step();
        changed += counter.displayedText() != last ? 1 : 0;
        last.assign(counter.displayedText());
    }
    CHECK(wb::test::allocations() - before == 0);
    CHECK(changed >= 80);
}

TEST_CASE("crosshair spread and hit marker allocate nothing per frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& ch = win.root().add<wb::Canvas>().add<wb::Crosshair>();
    ch.setShape(wb::Crosshair::Shape::CrossDot);
    int frame = 0;
    auto step = [&] {
        if (frame % 10 == 0) ch.setSpread((frame / 10) % 2 ? 0.f : 1.f);
        if (frame % 25 == 0) ch.hitMarker();
        ++frame;
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 30; ++i) step();
    const std::size_t before = wb::test::allocations();
    std::size_t marked = 0;
    for (int i = 0; i < 120; ++i) {
        step();
        marked += ch.hitMarkerVisible() ? 1 : 0;
    }
    CHECK(wb::test::allocations() - before == 0);
    CHECK(marked > 0);  // the marker and the spread really ran
}

TEST_CASE("hidden bars, counters and crosshairs allocate nothing, also when a rest is made up for") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& bar = col.add<wb::ValueBar>();
    bar.setRange(0, 100).setValueImmediate(100);
    auto& counter = col.add<wb::Counter>();
    counter.setGrouping(true).setReserveDigits(10);
    auto& cross = col.add<wb::Crosshair>();
    // Beside them something that is drawn, as in a game.
    auto& shown = win.root().add<wb::ValueBar>();
    shown.setRange(0, 100);
    ctx.update(0);
    col.setVisible(false);
    int frame = 0, changes = 0;
    // Set in an update, so that one which takes a rest has it to make up for.
    ctx.addRepeatingTimer(0.1, [&] {
        ++changes;
        bar.setValue(static_cast<float>((changes * 37) % 100));
        counter.setValue(changes * 1234567LL);
        cross.setSpread(static_cast<float>(changes % 10) / 10);
        cross.hitMarker();
    });
    auto step = [&] {
        ++frame;
        shown.setValue(static_cast<float>(frame % 100));
        ctx.update(frame % 20 == 0 ? 0.3 : 1.0 / 60);
        ctx.paintWindow(win);
    };
    for (int i = 0; i < 200; ++i) step();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 200; ++i) step();
    CHECK(wb::test::allocations() - before == 0);
    CHECK(changes > 60);
}
