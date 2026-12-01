// Following the system dark or light appearance (Layer 4c, Task 3): Context::setSystemAppearance,
// followSystemAppearance and the theme transition of setTheme(theme, seconds).
#include <doctest/doctest.h>

#include <cstdlib>
#include <limits>
#include <memory>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

using wb::Appearance;

namespace {

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Panel& panel = win.root().add<wb::Panel>();
    Fixture() { ctx.update(0); }
};

wb::Color darkSurface() { return wb::themes::darkTokens().palette.surface; }
wb::Color lightSurface() { return wb::themes::lightTokens().palette.surface; }

// The summed per-channel distance between two colours.
int distance(wb::Color a, wb::Color b) {
    return std::abs(int{a.r} - int{b.r}) + std::abs(int{a.g} - int{b.g}) + std::abs(int{a.b} - int{b.b}) +
           std::abs(int{a.a} - int{b.a});
}

}  // namespace

TEST_CASE("not following, an appearance change does nothing") {
    Fixture f;
    CHECK(f.ctx.systemAppearance() == Appearance::Unknown);
    CHECK_FALSE(f.ctx.followsSystemAppearance());
    int changes = 0;
    f.ctx.systemSettingsChanged.connect([&] { ++changes; });
    f.ctx.setSystemAppearance(Appearance::Light);
    CHECK(f.ctx.systemAppearance() == Appearance::Light);
    CHECK(changes == 1);
    f.ctx.setSystemAppearance(Appearance::Light);  // no change
    CHECK(changes == 1);
    CHECK(&f.ctx.theme() == wb::themes::dark().get());
    f.ctx.update(0.1f);
    CHECK(f.panel.style().background == darkSurface());
}

TEST_CASE("following applies the matching theme at once") {
    Fixture f;
    f.ctx.setSystemAppearance(Appearance::Light);
    f.ctx.followSystemAppearance();
    CHECK(f.ctx.followsSystemAppearance());
    CHECK(&f.ctx.theme() == wb::themes::light().get());
    CHECK(f.panel.style().background == lightSurface());  // no transition

    // Following again with Dark themes (and the app's own objects) switches at once too.
    auto dark = std::make_shared<wb::Theme>(*wb::themes::dark());
    auto light = std::make_shared<wb::Theme>(*wb::themes::light());
    f.ctx.setSystemAppearance(Appearance::Dark);  // a transition to the built-in dark starts
    f.ctx.followSystemAppearance({.dark = dark, .light = light});
    CHECK(&f.ctx.theme() == dark.get());
    CHECK(f.panel.style().background == darkSurface());
    f.ctx.update(0.01f);
    CHECK(f.panel.style().background == darkSurface());
}

TEST_CASE("an appearance change switches the theme with a transition") {
    Fixture f;
    f.ctx.setSystemAppearance(Appearance::Dark);
    f.ctx.followSystemAppearance();
    f.ctx.update(0);
    REQUIRE(f.panel.style().background == darkSurface());

    f.ctx.setSystemAppearance(Appearance::Light);
    CHECK(&f.ctx.theme() == wb::themes::light().get());
    CHECK(f.panel.style().background == darkSurface());  // the blend starts where it was
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0.125f);
    const wb::Color half = wb::lerp(darkSurface(), lightSurface(), wb::Easing(wb::Ease::OutCubic)(0.5f));
    CHECK(f.panel.style().background == half);
    CHECK(f.panel.style().background != darkSurface());
    CHECK(f.panel.style().background != lightSurface());
    f.ctx.update(0.125f);
    CHECK(f.panel.style().background == lightSurface());

    // At rest afterwards: no redraw and no timer.
    f.ctx.update(0);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.1f);
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("the theme transition ignores the styles' own transitionSeconds") {
    Fixture f;
    auto dark = std::make_shared<wb::Theme>(*wb::themes::dark());
    dark->rule({"Panel"}, {.transitionSeconds = 5.f});
    auto light = std::make_shared<wb::Theme>(*wb::themes::light());
    light->rule({"Panel"}, {.transitionSeconds = 5.f});
    f.ctx.setSystemAppearance(Appearance::Dark);
    f.ctx.followSystemAppearance({.dark = dark, .light = light, .transitionSeconds = 0.5f});
    f.ctx.setSystemAppearance(Appearance::Light);
    f.ctx.update(0.25f);
    CHECK(f.panel.style().background ==
          wb::lerp(darkSurface(), lightSurface(), wb::Easing(wb::Ease::OutCubic)(0.5f)));
    f.ctx.update(0.25f);
    CHECK(f.panel.style().background == lightSurface());
}

TEST_CASE("Unknown keeps the current theme") {
    Fixture f;
    f.ctx.followSystemAppearance();  // Unknown at the call: the current theme stays
    CHECK(f.ctx.followsSystemAppearance());
    CHECK(&f.ctx.theme() == wb::themes::dark().get());
    f.ctx.setSystemAppearance(Appearance::Light);
    f.ctx.update(1);
    CHECK(f.panel.style().background == lightSurface());
    f.ctx.setSystemAppearance(Appearance::Unknown);
    CHECK(&f.ctx.theme() == wb::themes::light().get());
    f.ctx.update(0.1f);
    CHECK(f.panel.style().background == lightSurface());
    CHECK(f.ctx.followsSystemAppearance());
    f.ctx.setSystemAppearance(Appearance::Dark);
    CHECK(&f.ctx.theme() == wb::themes::dark().get());
}

TEST_CASE("an explicit setTheme stops following") {
    Fixture f;
    f.ctx.setSystemAppearance(Appearance::Light);
    f.ctx.followSystemAppearance();
    auto mine = std::make_shared<wb::Theme>(*wb::themes::dark());
    f.ctx.setTheme(mine);
    CHECK_FALSE(f.ctx.followsSystemAppearance());
    f.ctx.setSystemAppearance(Appearance::Dark);
    f.ctx.setSystemAppearance(Appearance::Light);
    CHECK(&f.ctx.theme() == mine.get());

    // So does the transition overload, and stopFollowingSystemAppearance keeps the current theme.
    CHECK_FALSE(f.ctx.followsTheme(wb::themes::light().get()));
    f.ctx.followSystemAppearance();
    CHECK(f.ctx.followsTheme(wb::themes::light().get()));  // null themes are the built-ins
    CHECK(f.ctx.followsTheme(wb::themes::dark().get()));
    CHECK_FALSE(f.ctx.followsTheme(mine.get()));
    CHECK_FALSE(f.ctx.followsTheme(nullptr));
    CHECK(&f.ctx.theme() == wb::themes::light().get());
    f.ctx.setTheme(mine, 0.25f);
    CHECK_FALSE(f.ctx.followsSystemAppearance());
    f.ctx.followSystemAppearance();
    f.ctx.stopFollowingSystemAppearance();
    CHECK_FALSE(f.ctx.followsSystemAppearance());
    CHECK(&f.ctx.theme() == wb::themes::light().get());
    f.ctx.setSystemAppearance(Appearance::Dark);
    CHECK(&f.ctx.theme() == wb::themes::light().get());
}

TEST_CASE("a second flip during a theme transition retargets it") {
    Fixture f;
    f.ctx.setSystemAppearance(Appearance::Dark);
    f.ctx.followSystemAppearance();
    f.ctx.setSystemAppearance(Appearance::Light);
    f.ctx.update(0.125f);
    const wb::Color mid = f.panel.style().background;
    REQUIRE(mid != darkSurface());
    REQUIRE(mid != lightSurface());

    f.ctx.setSystemAppearance(Appearance::Dark);
    CHECK(f.panel.style().background == mid);  // no snap at the flip
    // Every frame heads from the blended colour back to dark, never showing the light end
    // again; the first frames are still on the way (no jump to dark).
    int previous = distance(mid, darkSurface());
    for (int i = 0; i < 9; ++i) {
        f.ctx.update(0.025f);
        const wb::Color c = f.panel.style().background;
        const int d = distance(c, darkSurface());
        CHECK(d <= previous);
        if (i < 4) CHECK(d > 0);  // OutCubic rounds onto dark in the last frames
        CHECK(distance(c, lightSurface()) >= distance(mid, lightSurface()));
        previous = d;
    }
    f.ctx.update(0.025f);
    CHECK(f.panel.style().background == darkSurface());
}

TEST_CASE("reduced motion makes the theme switch instant") {
    Fixture f;
    f.ctx.setSystemReducedMotion(true);
    f.ctx.setSystemAppearance(Appearance::Dark);
    f.ctx.followSystemAppearance();
    f.ctx.setSystemAppearance(Appearance::Light);
    CHECK(f.panel.style().background == lightSurface());
    f.ctx.update(0);
    CHECK(f.panel.style().background == lightSurface());

    // Turning it on in the middle of a transition snaps it in the next update.
    f.ctx.setSystemReducedMotion(false);
    f.ctx.setSystemAppearance(Appearance::Dark);
    f.ctx.update(0.1f);
    REQUIRE(f.panel.style().background != darkSurface());
    f.ctx.setReducedMotionOverride(true);
    f.ctx.update(0);
    CHECK(f.panel.style().background == darkSurface());

    // A zero transition snaps too.
    f.ctx.setReducedMotionOverride(std::nullopt);
    f.ctx.setTheme(wb::themes::light(), 0);
    CHECK(f.panel.style().background == lightSurface());
    // And so does a time that is not finite.
    f.ctx.setTheme(wb::themes::dark(), std::numeric_limits<float>::infinity());
    CHECK(f.panel.style().background == darkSurface());
    f.ctx.setTheme(wb::themes::light(), std::numeric_limits<float>::quiet_NaN());
    CHECK(f.panel.style().background == lightSurface());
}

TEST_CASE("layout values snap at the start of a theme transition") {
    Fixture f;
    auto dark = std::make_shared<wb::Theme>(*wb::themes::dark());
    dark->rule({"Panel"}, {.padding = wb::Insets{2, 2, 2, 2}, .fontSize = 10.f});
    auto light = std::make_shared<wb::Theme>(*wb::themes::light());
    light->rule({"Panel"}, {.padding = wb::Insets{12, 12, 12, 12}, .fontSize = 20.f});
    f.ctx.setSystemAppearance(Appearance::Dark);
    f.ctx.followSystemAppearance({.dark = dark, .light = light});
    f.ctx.update(0);
    REQUIRE(f.panel.style().padding.left == 2.f);
    const std::uint64_t epoch = f.win.layoutEpoch();

    f.ctx.setSystemAppearance(Appearance::Light);
    CHECK(f.win.layoutEpoch() != epoch);
    CHECK(f.panel.style().padding.left == 12.f);
    CHECK(f.panel.style().fontSize == 20.f);
    CHECK(f.panel.style().background == darkSurface());  // paint values still blend
    f.ctx.update(0.125f);
    CHECK(f.panel.style().padding.left == 12.f);
    CHECK(f.panel.style().fontSize == 20.f);
    CHECK(f.panel.style().background != lightSurface());
}

TEST_CASE("a reloaded ThemeFile pair stays followed") {
    Fixture f;
    // Two theme objects as a ThemeFile pair holds them: a reload assigns in place.
    auto dark = std::make_shared<wb::Theme>(*wb::themes::dark());
    auto light = std::make_shared<wb::Theme>(*wb::themes::light());
    f.ctx.setSystemAppearance(Appearance::Dark);
    f.ctx.followSystemAppearance({.dark = dark, .light = light, .transitionSeconds = 0});

    wb::ThemeTokens reloaded = wb::themes::lightTokens();
    reloaded.palette.surface = wb::Color{10, 200, 30, 255};
    light->assign(*wb::themes::fromTokens(reloaded));
    f.ctx.setSystemAppearance(Appearance::Light);
    CHECK(f.ctx.followsSystemAppearance());
    CHECK(&f.ctx.theme() == light.get());
    CHECK(f.panel.style().background == (wb::Color{10, 200, 30, 255}));

    // A reload of the current one re-resolves in the next update and keeps following.
    reloaded.palette.surface = wb::Color{40, 50, 60, 255};
    light->assign(*wb::themes::fromTokens(reloaded));
    f.ctx.update(0);
    CHECK(f.panel.style().background == (wb::Color{40, 50, 60, 255}));
    CHECK(f.ctx.followsSystemAppearance());
    f.ctx.setSystemAppearance(Appearance::Dark);
    CHECK(&f.ctx.theme() == dark.get());
}
