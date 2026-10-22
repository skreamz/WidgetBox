#include <doctest/doctest.h>

#include <cmath>
#include <string_view>

#include <widgetbox/sdl3.hpp>

#include "sdl_support.hpp"

TEST_CASE("SDL3 is linked at version 3.2 or newer") { CHECK(SDL_GetVersion() >= SDL_VERSIONNUM(3, 2, 0)); }

TEST_CASE("the offscreen video driver initializes") {
  wb::sdl3::test::SdlVideo v;
  CHECK(std::string_view(SDL_GetCurrentVideoDriver()) == "offscreen");
}

TEST_CASE("toLogicalFactor") {
  CHECK(wb::sdl3::toLogicalFactor(1, 1.5f) == doctest::Approx(1 / 1.5f));
  CHECK(wb::sdl3::toLogicalFactor(2, 2) == 1);
  CHECK(wb::sdl3::toLogicalFactor(0, 1) == 1);
  CHECK(wb::sdl3::toLogicalFactor(1, std::nanf("")) == 1);
}
