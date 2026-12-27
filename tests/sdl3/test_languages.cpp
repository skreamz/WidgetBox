#include <string>
#include <vector>

#include <doctest/doctest.h>

#include <widgetbox/sdl3.hpp>

#include "platform_math.hpp"
#include "sdl_support.hpp"

using namespace wb;
using Tags = std::vector<std::string>;

TEST_CASE("preferred languages are tags") {
  using sdl3::detail::LanguageAndCountry;
  const auto tags = [](std::vector<LanguageAndCountry> locales) { return sdl3::detail::languageTags(locales); };
  CHECK(tags({}) == Tags{});
  CHECK(tags({{"fr", "CA"}, {"en", ""}, {"yue", "HK"}}) == Tags{"fr-CA", "en", "yue-HK"});
  // Duplicates keep their first place; a language with and without a country are two.
  CHECK(tags({{"de", "CH"}, {"de", ""}, {"de", "CH"}, {"de", ""}}) == Tags{"de-CH", "de"});
  // A country without a language says nothing.
  CHECK(tags({{"", "US"}, {"", ""}, {"sv", "SE"}}) == Tags{"sv-SE"});
  // A script comes with either part, and with '_'.
  CHECK(tags({{"zh_Hant", "TW"}, {"zh", "Hans_CN"}}) == Tags{"zh-Hant-TW", "zh-Hans-CN"});
  // The C library's "no language".
  CHECK(tags({{"C", ""}, {"POSIX", ""}, {"it", "IT"}}) == Tags{"it-IT"});
}

TEST_CASE("the system's preferred languages can be asked for") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  const sdl3::test::SdlVideo video;
  const Tags first = sdl3::preferredLanguages();
  for (const std::string& tag : first) CHECK_FALSE(tag.empty());
  CHECK(sdl3::preferredLanguages() == first);
  SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}
