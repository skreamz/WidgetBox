// Context::fontFactorChanged, themeChanged() on font changes, and a fixed text size per subtree
// (gap batch 9, goal 2).
#include <doctest/doctest.h>

#include <cmath>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using doctest::Approx;

// See tests/core/test_hud.cpp: never inlined, so gcc -O3 does not devirtualize speculatively.
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

struct ThemeCounting : wb::Widget {
    int calls = 0;
    WB_TEST_NOINLINE void themeChanged() override { ++calls; }
};

wb::ScalePreset presetWithFontScale(float f) {
    wb::ScalePreset p = wb::presets::desktop();
    p.name = "font";
    p.fontScale = f;
    return p;
}

// The label's natural size, as its parent measures it.
wb::Size natural(wb::Label& l) { return l.measure({10000.f, 10000.f}); }

}  // namespace

TEST_CASE("fontFactorChanged fires once per update for each of the three paths") {
    wb::Context ctx;
    ctx.createWindow({.size{300, 200}});
    ctx.update(0);
    int fired = 0;
    auto conn = ctx.fontFactorChanged.connect([&] { ++fired; });
    SUBCASE("setScalePreset") {
        ctx.setScalePreset(presetWithFontScale(1.5f));
        ctx.setScalePreset(presetWithFontScale(2.0f));
    }
    SUBCASE("setSystemTextScale") {
        ctx.setTextScaleSettings({.followSystem = true});
        ctx.update(0);
        CHECK(fired == 0);  // the factor is still 1
        ctx.setSystemTextScale(1.5f);
        ctx.setSystemTextScale(2.0f);
    }
    SUBCASE("setTextScaleSettings") {
        ctx.setSystemTextScale(2.0f);
        ctx.update(0);
        CHECK(fired == 0);  // not followed yet
        ctx.setTextScaleSettings({.followSystem = true, .maxScale = 1.5f});
        ctx.setTextScaleSettings({.followSystem = true});
    }
    CHECK(fired == 0);  // emitted by update(), not by the setter
    ctx.update(0);
    CHECK(ctx.fontFactor() == Approx(2.0f));
    CHECK(fired == 1);
    ctx.update(0);
    CHECK(fired == 1);
}

TEST_CASE("no fontFactorChanged when the factor ends where it started") {
    wb::Context ctx;
    ctx.createWindow({.size{300, 200}});
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.update(0);
    int fired = 0;
    auto conn = ctx.fontFactorChanged.connect([&] { ++fired; });
    ctx.setSystemTextScale(2.0f);
    ctx.setSystemTextScale(1.0f);
    ctx.update(0);
    CHECK(fired == 0);
    ctx.setScalePreset(presetWithFontScale(2.0f));
    ctx.setScalePreset(wb::presets::desktop());
    ctx.update(0);
    CHECK(fired == 0);
}

TEST_CASE("themeChanged runs on a custom widget when the font factor changes") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& w = win.root().add<ThemeCounting>();
    auto& inner = w.add<ThemeCounting>();
    ctx.update(0);
    const int base = w.calls;
    int signals = 0;
    auto conn = ctx.fontFactorChanged.connect([&] {
        ++signals;
        CHECK(w.calls == base + signals);  // the hooks run before the signal
    });
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.setSystemTextScale(1.5f);
    ctx.update(0);
    CHECK(w.calls == base + 1);
    CHECK(inner.calls == base + 1);
    ctx.update(0);
    CHECK(w.calls == base + 1);
    ctx.setScalePreset(presetWithFontScale(1.25f));
    ctx.update(0);
    CHECK(w.calls == base + 2);
    CHECK(inner.calls == base + 2);
    ctx.setTextScaleSettings({.followSystem = false});
    ctx.update(0);
    CHECK(w.calls == base + 3);
    CHECK(signals == 3);
}

TEST_CASE("a fixed text size subtree ignores the system text scale") {
    wb::Context ctx;
    ctx.setTextScaleSettings({.followSystem = true});
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& hud = col.add<wb::Column>();
    hud.setFixedTextSize(true);
    auto& fixed = hud.add<wb::Label>("fixed size");
    auto& scaled = col.add<wb::Label>("fixed size");
    ctx.update(0);
    const float fixedFont = fixed.style().fontSize;
    const wb::Size fixedSize = natural(fixed);
    const wb::Size scaledSize = natural(scaled);
    CHECK(scaled.style().fontSize == Approx(fixedFont));
    ctx.setSystemTextScale(2.0f);
    ctx.update(0);
    CHECK(fixed.style().fontSize == Approx(fixedFont));
    CHECK(natural(fixed).w == Approx(fixedSize.w));
    CHECK(natural(fixed).h == Approx(fixedSize.h));
    CHECK(scaled.style().fontSize == Approx(fixedFont * 2.0f));
    CHECK(natural(scaled).w > scaledSize.w);
    CHECK(natural(scaled).h > scaledSize.h);
    CHECK(fixed.fontFactor() == Approx(1.0f));
    CHECK(scaled.fontFactor() == Approx(2.0f));
}

TEST_CASE("fixed text size still follows the scale preset font scale") {
    wb::Context ctx;
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.setSystemTextScale(2.0f);
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& hud = win.root().add<wb::Column>();
    hud.setFixedTextSize(true);
    auto& fixed = hud.add<wb::Label>("fixed size");
    auto& scaled = win.root().add<wb::Label>("fixed size");
    ctx.update(0);
    const float base = fixed.style().fontSize;
    CHECK(scaled.style().fontSize == Approx(base * 2.0f));
    ctx.setScalePreset(presetWithFontScale(1.5f));
    ctx.update(0);
    CHECK(fixed.style().fontSize == Approx(base * 1.5f));
    CHECK(fixed.fontFactor() == Approx(1.5f));
    CHECK(scaled.style().fontSize == Approx(base * 3.0f));
    ctx.setScalePreset(presetWithFontScale(8.0f));  // clamped as fontFactor is
    ctx.update(0);
    CHECK(fixed.fontFactor() == Approx(ctx.fontFactor()));
    CHECK(fixed.fontFactor() <= 4.0f);
}

TEST_CASE("fixedTextSize is inherited and turning it off restores the scaled size") {
    wb::Context ctx;
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.setSystemTextScale(2.0f);
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& hud = col.add<wb::Column>();
    auto& mid = hud.add<wb::Column>();
    auto& l = mid.add<wb::Label>("text");
    auto& outside = col.add<wb::Column>();
    ctx.update(0);
    const float scaledFont = l.style().fontSize;
    const float scaledW = natural(l).w;
    CHECK_FALSE(hud.fixedTextSize());
    CHECK_FALSE(l.fixedTextSize());

    hud.setFixedTextSize(true);
    CHECK(hud.fixedTextSize());
    CHECK(mid.fixedTextSize());
    CHECK(l.fixedTextSize());
    CHECK_FALSE(col.fixedTextSize());
    ctx.update(0);
    CHECK(l.style().fontSize == Approx(scaledFont / 2.0f));
    CHECK(natural(l).w < scaledW);

    // Set again lower down: still fixed after the ancestor turns it off.
    mid.setFixedTextSize(true);
    hud.setFixedTextSize(false);
    ctx.update(0);
    CHECK(l.fixedTextSize());
    CHECK(l.style().fontSize == Approx(scaledFont / 2.0f));
    mid.setFixedTextSize(false);
    CHECK_FALSE(l.fixedTextSize());
    ctx.update(0);
    CHECK(l.style().fontSize == Approx(scaledFont));
    CHECK(natural(l).w == Approx(scaledW));

    // Moved out of a fixed subtree: laid out again at the scaled size.
    hud.setFixedTextSize(true);
    ctx.update(0);
    CHECK(l.style().fontSize == Approx(scaledFont / 2.0f));
    const float fixedH = l.bounds().h;
    CHECK(l.moveTo(outside));
    CHECK_FALSE(l.fixedTextSize());
    ctx.update(0);
    CHECK(l.style().fontSize == Approx(scaledFont));
    CHECK(natural(l).w == Approx(scaledW));
    CHECK(l.bounds().h > fixedH);  // laid out again
    CHECK(l.bounds().h == Approx(natural(l).h));
    // And back in.
    CHECK(l.moveTo(mid));
    ctx.update(0);
    CHECK(l.style().fontSize == Approx(scaledFont / 2.0f));
    CHECK(natural(l).w < scaledW);
    CHECK(l.bounds().h == Approx(fixedH));
}

TEST_CASE("setFixedTextSize tells the subtree through themeChanged, without the theme signal") {
    wb::Context ctx;
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.setSystemTextScale(2.0f);
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& hud = win.root().add<ThemeCounting>();
    auto& inner = hud.add<ThemeCounting>();
    auto& sibling = win.root().add<ThemeCounting>();
    ctx.update(0);
    const int base = hud.calls;
    int themeSignals = 0, fontSignals = 0;
    auto c1 = ctx.themeChanged.connect([&] { ++themeSignals; });
    auto c2 = ctx.fontFactorChanged.connect([&] { ++fontSignals; });
    hud.setFixedTextSize(true);
    hud.setFixedTextSize(true);  // equal: nothing more
    ctx.update(0);
    CHECK(hud.calls == base + 1);
    CHECK(inner.calls == base + 1);
    CHECK(sibling.calls == base);
    CHECK(themeSignals == 0);
    CHECK(fontSignals == 0);  // the Context's factor did not change
}

TEST_CASE("a preset font scale change that only a fixed text size subtree sees still runs themeChanged") {
    wb::Context ctx;
    ctx.setTextScaleSettings({.followSystem = true, .maxScale = 8.0f});
    ctx.setSystemTextScale(8.0f);  // the Context's factor sits at its cap, 4
    auto& win = ctx.createWindow({.size{600, 400}});
    auto& hud = win.root().add<ThemeCounting>();
    hud.setFixedTextSize(true);
    ctx.update(0);
    const int base = hud.calls;
    int fontSignals = 0;
    auto conn = ctx.fontFactorChanged.connect([&] { ++fontSignals; });
    ctx.setScalePreset(presetWithFontScale(1.5f));
    ctx.update(0);
    CHECK(ctx.fontFactor() == Approx(4.0f));
    CHECK(hud.fontFactor() == Approx(1.5f));
    CHECK(hud.calls == base + 1);
    CHECK(fontSignals == 0);  // the Context's factor did not change
}
