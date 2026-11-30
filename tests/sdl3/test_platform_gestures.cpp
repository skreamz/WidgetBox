#include <doctest/doctest.h>

#include <optional>

#include <widgetbox/sdl3.hpp>

#include "sdl_support.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

using namespace wb;

TEST_CASE("the SDL platform's gesture defaults follow the build platform") {
  sdl3::Platform platform;
  const std::optional<GestureSettings> g = platform.gestureDefaults();
  REQUIRE(g.has_value());
#if defined(__ANDROID__)
  CHECK(*g == GestureSettings{.longPressSeconds = 0.4, .doubleTapSeconds = 0.3, .touchSlop = 8,
                              .doubleTapSlop = 100, .overscroll = Overscroll::Stretch, .haptics = true});
#elif defined(__APPLE__) && TARGET_OS_IOS
  CHECK(*g == GestureSettings{.longPressSeconds = 0.5, .doubleTapSeconds = 0.35, .touchSlop = 10,
                              .doubleTapSlop = 32, .overscroll = Overscroll::Bounce, .haptics = true,
                              .selectionHandles = SelectionHandles::Lollipop});
#else
  CHECK(*g == GestureSettings{.longPressSeconds = 0.5, .doubleTapSeconds = 0.5, .touchSlop = 8,
                              .doubleTapSlop = 16, .overscroll = Overscroll::Bounce, .haptics = true});
#endif
}

TEST_CASE("the SDL platform's selection handles follow the build platform") {
  sdl3::Platform platform;
  const std::optional<GestureSettings> g = platform.gestureDefaults();
  REQUIRE(g.has_value());
#if defined(__APPLE__) && TARGET_OS_IOS
  CHECK(g->selectionHandles == SelectionHandles::Lollipop);
#else
  CHECK(g->selectionHandles == SelectionHandles::Teardrop);
#endif
}
