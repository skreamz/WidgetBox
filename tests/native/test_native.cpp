#include <doctest/doctest.h>

#include <atomic>
#include <limits>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <widgetbox/context.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/native.hpp>

#include "native_detail.hpp"

using namespace wb;
using namespace wb::native;
namespace nd = wb::native::detail;

TEST_CASE("textScaleFromWindowsPercent maps 100..225 and rejects the rest") {
  CHECK(textScaleFromWindowsPercent(100) == 1.0f);
  CHECK(textScaleFromWindowsPercent(150) == 1.5f);
  CHECK(textScaleFromWindowsPercent(225) == 2.25f);
  CHECK(textScaleFromWindowsPercent(99) == 1.0f);
  CHECK(textScaleFromWindowsPercent(226) == 1.0f);
  CHECK(textScaleFromWindowsPercent(0) == 1.0f);
  CHECK(textScaleFromWindowsPercent(0xFFFFFFFFul) == 1.0f);
}

TEST_CASE("textScaleFromContentSizeCategory maps every UIKit category") {
  const struct {
    const char* name;
    float points;
  } table[] = {
      {"UICTContentSizeCategoryXS", 14},
      {"UICTContentSizeCategoryS", 15},
      {"UICTContentSizeCategoryM", 16},
      {"UICTContentSizeCategoryL", 17},
      {"UICTContentSizeCategoryXL", 19},
      {"UICTContentSizeCategoryXXL", 21},
      {"UICTContentSizeCategoryXXXL", 23},
      {"UICTContentSizeCategoryAccessibilityM", 28},
      {"UICTContentSizeCategoryAccessibilityL", 33},
      {"UICTContentSizeCategoryAccessibilityXL", 40},
      {"UICTContentSizeCategoryAccessibilityXXL", 47},
      {"UICTContentSizeCategoryAccessibilityXXXL", 53},
  };
  for (const auto& row : table) {
    CAPTURE(std::string(row.name));
    CHECK(textScaleFromContentSizeCategory(row.name) == doctest::Approx(row.points / 17.0f));
  }
  CHECK(textScaleFromContentSizeCategory("_UICTContentSizeCategoryUnspecified") == 1.0f);
  CHECK(textScaleFromContentSizeCategory("") == 1.0f);
  CHECK(textScaleFromContentSizeCategory("L") == 1.0f);
  CHECK(textScaleFromContentSizeCategory("UICTContentSizeCategoryXXXXL") == 1.0f);
}

TEST_CASE("keyboardRectFromBottomInset gives the bottom strip or nothing") {
  CHECK(keyboardRectFromBottomInset(400, 800, 300) == Rect{0, 500, 400, 300});
  CHECK(keyboardRectFromBottomInset(400, 800, 0.5f) == Rect{0, 799.5f, 400, 0.5f});
  // Capped at the window height.
  CHECK(keyboardRectFromBottomInset(400, 800, 900) == Rect{0, 0, 400, 800});
  CHECK_FALSE(keyboardRectFromBottomInset(400, 800, 0));
  CHECK_FALSE(keyboardRectFromBottomInset(400, 800, -10));
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK_FALSE(keyboardRectFromBottomInset(400, 800, nan));
  CHECK_FALSE(keyboardRectFromBottomInset(400, 800, inf));
  CHECK_FALSE(keyboardRectFromBottomInset(nan, 800, 300));
  CHECK_FALSE(keyboardRectFromBottomInset(400, inf, 300));
}

TEST_CASE("keyboardRectFromScreen places the keyboard in window coordinates, unclipped") {
  // An edge-to-edge window at the screen's top, a 300-high keyboard on a 800-high screen.
  CHECK(keyboardRectFromScreen(400, 0, 800, 300) == Rect{0, 500, 400, 300});
  // A window below a 40-high status bar: the same keyboard's top is 40 higher in the window. When
  // the system shrank that window above the keyboard (adjustResize, 460 high), the keyboard starts
  // at its bottom edge and covers none of it.
  CHECK(keyboardRectFromScreen(400, 40, 800, 300) == Rect{0, 460, 400, 300});
  // Not clipped: a keyboard taller than the screen above the window gives a negative top.
  CHECK(keyboardRectFromScreen(400, 100, 800, 750) == Rect{0, -50, 400, 750});
  CHECK_FALSE(keyboardRectFromScreen(400, 0, 800, 0));
  CHECK_FALSE(keyboardRectFromScreen(400, 0, 800, -5));
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK_FALSE(keyboardRectFromScreen(400, 0, 800, nan));
  CHECK_FALSE(keyboardRectFromScreen(400, nan, 800, 300));
  CHECK_FALSE(keyboardRectFromScreen(400, 0, inf, 300));
  CHECK_FALSE(keyboardRectFromScreen(inf, 0, 800, 300));
}

TEST_CASE("keyboardRectInBounds clips the keyboard to the view and is relative to its bounds") {
  // iOS: the keyboard's end frame already converted to the view. A 390 x 844 view, a 336-high
  // keyboard at its bottom.
  CHECK(keyboardRectInBounds(Rect{0, 508, 390, 336}, Rect{0, 0, 390, 844}) == Rect{0, 508, 390, 336});
  // Partly below the view (an iPad form sheet above the keyboard's bottom): only what covers it.
  CHECK(keyboardRectInBounds(Rect{-50, 400, 500, 300}, Rect{0, 0, 390, 600}) == Rect{0, 400, 390, 200});
  // Bounds with an origin: the result is relative to it.
  CHECK(keyboardRectInBounds(Rect{0, 608, 390, 336}, Rect{0, 100, 390, 844}) == Rect{0, 508, 390, 336});
  // Docked but ending within 1 pt above the view's bottom edge (rounding): still a rectangle.
  CHECK(keyboardRectInBounds(Rect{0, 508, 390, 335.5f}, Rect{0, 0, 390, 844}) == Rect{0, 508, 390, 335.5f});
  // A floating (or undocked, or split) iPad keyboard in the middle of the view: none.
  CHECK_FALSE(keyboardRectInBounds(Rect{200, 300, 320, 250}, Rect{0, 0, 1024, 768}));
  // Ending just over 1 pt above the bottom edge: none.
  CHECK_FALSE(keyboardRectInBounds(Rect{0, 508, 390, 334.5f}, Rect{0, 0, 390, 844}));
  // Off the view (hidden, moved off screen, or a floating keyboard reported as zero): none.
  CHECK_FALSE(keyboardRectInBounds(Rect{0, 844, 390, 336}, Rect{0, 0, 390, 844}));
  CHECK_FALSE(keyboardRectInBounds(Rect{0, 0, 0, 0}, Rect{0, 0, 390, 844}));
  CHECK_FALSE(keyboardRectInBounds(Rect{0, 508, 390, 336}, Rect{0, 0, 0, 0}));
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK_FALSE(keyboardRectInBounds(Rect{0, nan, 390, 336}, Rect{0, 0, 390, 844}));
  CHECK_FALSE(keyboardRectInBounds(Rect{0, 508, inf, 336}, Rect{0, 0, 390, 844}));
  CHECK_FALSE(keyboardRectInBounds(Rect{0, 508, 390, 336}, Rect{0, 0, 390, inf}));
}

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__ANDROID__)
TEST_CASE("a Platform on a host without native settings polls nothing and keeps the Context's defaults") {
  Context ctx;
  Window& w = ctx.createWindow({});
  Platform p(ctx);
  int wakes = 0;
  p.setWake([&] { ++wakes; });
  p.attach(w, {HandleKind::X11});
  p.refresh();
  CHECK_FALSE(p.poll());
  CHECK(wakes == 0);
  CHECK(ctx.systemTextScale() == 1.0f);
  CHECK_FALSE(ctx.systemReducedMotion());
  CHECK_FALSE(w.keyboardRect());
  p.detach(w);
}
#endif

TEST_CASE("a posted display density is kept by poll, and a repeat or an invalid value is no change") {
  Context ctx;
  Platform p(ctx);
  int wakes = 0;
  p.setWake([&] { ++wakes; });
  CHECK_FALSE(p.displayDensity());  // nothing reported (every platform but Android)
  nd::Shared& shared = nd::PlatformAccess::shared(p);
  shared.postDisplayDensity(2.625f);
  CHECK(wakes == 1);
  CHECK(p.poll());
  REQUIRE(p.displayDensity());
  CHECK(*p.displayDensity() == 2.625f);
  // The same density again (a configuration change that kept it): nothing pending.
  shared.postDisplayDensity(2.625f);
  CHECK_FALSE(p.poll());
  CHECK(wakes == 1);
  // Not a density: dropped.
  shared.postDisplayDensity(0.0f);
  shared.postDisplayDensity(-1.0f);
  shared.postDisplayDensity(std::numeric_limits<float>::quiet_NaN());
  shared.postDisplayDensity(std::numeric_limits<float>::infinity());
  CHECK_FALSE(p.poll());
  CHECK(*p.displayDensity() == 2.625f);
  // A new density (wm density 320: 2.0).
  shared.postDisplayDensity(2.0f);
  CHECK(p.poll());
  CHECK(*p.displayDensity() == 2.0f);
}

TEST_CASE("values posted from another thread are applied by poll on the host thread") {
  Context ctx;
  Window& w = ctx.createWindow({});
  Platform p(ctx);
  std::atomic<int> wakes{0};
  p.setWake([&] { wakes.fetch_add(1); });
  p.attach(w, {HandleKind::X11});
  std::atomic<bool> done{false};
  // The poster runs while the host polls, as an IME callback races the SDL thread.
  std::thread poster([&] {
    for (int i = 0; i <= 100; ++i) {
      nd::post(p, nd::TextScale{1.0f + static_cast<float>(i) / 100.0f});
      nd::post(p, nd::ReducedMotion{i % 2 == 0});
      nd::post(p, nd::KeyboardRect{w.id(), Rect{0, 500, 400, static_cast<float>(100 + i)}});
    }
    done = true;
  });
  int applied = 0;
  while (!done.load())
    if (p.poll()) ++applied;
  poster.join();
  if (p.poll()) ++applied;
  CHECK(applied >= 1);
  CHECK(wakes.load() >= 1);
  CHECK(ctx.systemTextScale() == 2.0f);
  CHECK(ctx.systemReducedMotion());
  CHECK(w.keyboardRect() == Rect{0, 500, 400, 200});
  CHECK_FALSE(p.poll());
  p.detach(w);
}

TEST_CASE("the latest posted value wins") {
  Context ctx;
  Window& w = ctx.createWindow({});
  Platform p(ctx);
  p.attach(w, {HandleKind::X11});
  nd::post(p, nd::TextScale{1.5f});
  nd::post(p, nd::TextScale{2.0f});
  nd::post(p, nd::ReducedMotion{true});
  nd::post(p, nd::ReducedMotion{false});
  nd::post(p, nd::KeyboardRect{w.id(), Rect{0, 400, 400, 400}});
  nd::post(p, nd::KeyboardRect{w.id(), std::nullopt});
  nd::post(p, nd::KeyboardRect{w.id(), Rect{0, 500, 400, 300}});
  CHECK(p.poll());
  CHECK(ctx.systemTextScale() == 2.0f);
  CHECK_FALSE(ctx.systemReducedMotion());
  CHECK(w.keyboardRect() == Rect{0, 500, 400, 300});
  CHECK_FALSE(p.poll());

  // A hidden keyboard posts nullopt, which poll applies.
  nd::post(p, nd::KeyboardRect{w.id(), std::nullopt});
  CHECK(p.poll());
  CHECK_FALSE(w.keyboardRect());
  // Posting the value already applied is no change.
  nd::post(p, nd::TextScale{2.0f});
  CHECK_FALSE(p.poll());
}

TEST_CASE("a value posted for a detached window is dropped") {
  Context ctx;
  Window& a = ctx.createWindow({});
  Window& b = ctx.createWindow({});
  Platform p(ctx);
  p.attach(a, {HandleKind::X11});
  p.attach(b, {HandleKind::X11});
  // Pending when detached: dropped with it.
  nd::post(p, nd::KeyboardRect{a.id(), Rect{0, 500, 400, 300}});
  p.detach(a);
  // Arriving after the detach (a callback in flight): dropped.
  nd::post(p, nd::KeyboardRect{a.id(), Rect{0, 400, 400, 400}});
  // Never attached.
  nd::post(p, nd::KeyboardRect{WindowId{999}, Rect{0, 400, 400, 400}});
  CHECK_FALSE(p.poll());
  CHECK_FALSE(a.keyboardRect());
  // The other window still reports.
  nd::post(p, nd::KeyboardRect{b.id(), Rect{0, 500, 400, 300}});
  CHECK(p.poll());
  CHECK(b.keyboardRect() == Rect{0, 500, 400, 300});
  // A window destroyed without detach: its value is not applied, and nothing crashes.
  nd::post(p, nd::KeyboardRect{b.id(), Rect{0, 400, 400, 400}});
  ctx.destroyWindow(b);
  p.poll();
  p.detach(a);  // detaching twice is ignored
}

TEST_CASE("the wake runs once per batch of posts until poll") {
  Context ctx;
  Window& w = ctx.createWindow({});
  Platform p(ctx);
  p.attach(w, {HandleKind::X11});
  int wakes = 0;
  p.setWake([&] { ++wakes; });
  nd::post(p, nd::TextScale{1.5f});
  nd::post(p, nd::ReducedMotion{true});
  nd::post(p, nd::KeyboardRect{w.id(), Rect{0, 500, 400, 300}});
  nd::post(p, nd::TextScale{1.75f});
  CHECK(wakes == 1);
  CHECK(p.poll());
  CHECK(wakes == 1);
  // An unchanged value is not work: no wake.
  nd::post(p, nd::TextScale{1.75f});
  CHECK(wakes == 1);
  nd::post(p, nd::TextScale{2.0f});
  CHECK(wakes == 2);
  nd::post(p, nd::TextScale{2.5f});
  CHECK(wakes == 2);
  CHECK(p.poll());
  // Removing the wake: posts are still applied, without calls.
  p.setWake(nullptr);
  nd::post(p, nd::TextScale{1.25f});
  CHECK(wakes == 2);
  CHECK(p.poll());
  CHECK(ctx.systemTextScale() == 1.25f);
  // A wake set while work is pending is called for it.
  nd::post(p, nd::TextScale{1.5f});
  p.setWake([&] { ++wakes; });
  CHECK(wakes == 3);
  CHECK(p.poll());
  // At rest nothing polls: no timer.
  CHECK_FALSE(ctx.timeUntilNextTimer());
}

TEST_CASE("a re-created activity is pending work: one wake, and poll returns true once") {
  Context ctx;
  Window& w = ctx.createWindow({});
  Platform p(ctx);
  p.attach(w, {HandleKind::X11});
  int wakes = 0;
  p.setWake([&] { ++wakes; });
  // Every re-creation counts (no value to compare), and two before a poll are one batch.
  nd::PlatformAccess::shared(p).postActivityChanged();
  nd::PlatformAccess::shared(p).postActivityChanged();
  CHECK(wakes == 1);
  CHECK(p.poll());
  CHECK_FALSE(p.poll());
  // Nothing else changed.
  CHECK(ctx.systemTextScale() == 1.0f);
  CHECK_FALSE(w.keyboardRect());
  nd::PlatformAccess::shared(p).postActivityChanged();
  CHECK(wakes == 2);
  CHECK(p.poll());
  p.detach(w);
}

TEST_CASE("showDocumentPicker returns false off iOS") {
  int calls = 0;
  const auto done = [&](bool, std::vector<std::string>) { ++calls; };
  int view = 0;  // any non-null pointer: not a UIView, and never read off iOS
  for (const FileDialogMode mode :
       {FileDialogMode::Open, FileDialogMode::OpenMultiple, FileDialogMode::Save, FileDialogMode::SelectFolder}) {
    PickerRequest r{mode, {"txt"}, mode == FileDialogMode::OpenMultiple};
    CHECK_FALSE(showDocumentPicker(&view, r, done));
    CHECK_FALSE(showDocumentPicker(nullptr, r, done));
  }
  // No picker is showing: the test hook does nothing.
  nd::cancelDocumentPickerForTesting();
  CHECK(calls == 0);
}
