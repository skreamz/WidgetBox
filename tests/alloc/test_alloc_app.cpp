#if defined(WB_HAS_SDL3_GPU)
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include <doctest/doctest.h>

#include <SDL3/SDL.h>

#include "alloc_counter.hpp"
#include "widgetbox/app.hpp"
#include "widgetbox/sdl3.hpp"

TEST_CASE("a steady continuous frame of wb::App allocates nothing") {
#if !defined(_WIN32)
  // Off the real session and accessibility D-Bus, also outside ctest.
  ::unsetenv("DBUS_SESSION_BUS_ADDRESS");
  ::unsetenv("AT_SPI_BUS_ADDRESS");
#endif
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  wb::AppOptions options;
  options.installText = false;
  options.headless = true;
  wb::App app(options);
  // Captures too large for std::function to keep inside itself: a copy of it would allocate.
  std::array<double, 16> state{};
  double game = 0;
  int events = 0;
  app.setContinuous(true);
  app.setUpdateHandler([&game, state](double dt) { game += dt + state[3]; });
  app.setEventFilter([&events, state](const SDL_Event& e) {
    events += e.type == SDL_EVENT_MOUSE_MOTION ? 1 : 0;
    return state[3] > 0;
  });
  SDL_Event move{};
  move.motion.type = SDL_EVENT_MOUSE_MOTION;
  move.motion.windowID = SDL_GetWindowID(app.platform().sdlWindow(app.window().id()));
  bool ok = true;
  const auto step = [&](int i) {
    move.motion.x = static_cast<float>(i % 50);
    ok = SDL_PushEvent(&move) && app.iterate(true) && ok;
  };
  for (int i = 0; i < 100; ++i) step(i);
  const std::uint64_t frames = app.frameCount();
  const int seen = events;
  const std::size_t before = wb::test::allocations();
  for (int i = 0; i < 100; ++i) step(i);
  const std::size_t after = wb::test::allocations();
  CHECK(after - before == 0);
  CHECK(ok);
  CHECK(app.frameCount() == frames + 100);
  CHECK(events == seen + 100);
  CHECK(game > 0);
}
#endif
