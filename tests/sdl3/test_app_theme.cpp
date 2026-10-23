#include <doctest/doctest.h>

#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/widgets.hpp>

using namespace wb;

namespace {

// SDL_Quit (run by ~App) resets every hint, including the offscreen driver test_main.cpp sets.
struct OffscreenDriver {
  OffscreenDriver() { set(); }
  ~OffscreenDriver() { set(); }
  OffscreenDriver(const OffscreenDriver&) = delete;
  OffscreenDriver& operator=(const OffscreenDriver&) = delete;
  static void set() { SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen"); }
};

void writeFile(const std::string& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  REQUIRE(out);
  out << text;
}

// Captures SDL's log output while alive, then restores the previous output function.
struct LogCapture {
  SDL_LogOutputFunction prev = nullptr;
  void* prevData = nullptr;
  std::vector<std::pair<SDL_LogPriority, std::string>> lines;
  LogCapture() {
    SDL_GetLogOutputFunction(&prev, &prevData);
    SDL_SetLogOutputFunction(
        [](void* self, int, SDL_LogPriority p, const char* message) {
          static_cast<LogCapture*>(self)->lines.emplace_back(p, message);
        },
        this);
  }
  ~LogCapture() { SDL_SetLogOutputFunction(prev, prevData); }
  LogCapture(const LogCapture&) = delete;
  LogCapture& operator=(const LogCapture&) = delete;
};

}  // namespace

TEST_CASE("App::loadTheme sets the context theme and follows file edits") {
  OffscreenDriver offscreen;
  const std::string path = WB_TEST_TMP_DIR "/app.wbtheme";
  writeFile(path, "@base dark; Button { radius: 3; }");
  App app(AppOptions{.headless = true});
  auto& b = app.window().root().add<Button>("x");
  ThemeFile& file = app.loadTheme(path);
  CHECK(file.ok());
  CHECK(file.path() == path);
  CHECK(&app.context().theme() == file.theme().get());
  app.context().update(0);
  CHECK(b.style().radius == 3);
  // Watching on the desktop.
  REQUIRE(app.context().timeUntilNextTimer());

  writeFile(path, "@base dark; Button { radius: 9; }");
  CHECK_FALSE(file.poll());
  CHECK(file.poll());
  app.context().update(0);
  CHECK(b.style().radius == 9);
  // ~App destroys the ThemeFile (cancelling its timer) before the Context.
}

TEST_CASE("App::loadTheme logs diagnostics and then calls the callback") {
  OffscreenDriver offscreen;
  const std::string path = WB_TEST_TMP_DIR "/app-bad.wbtheme";
  writeFile(path, "@base dark;\nLabel { bogus: 1; }\nButton { radius: ; }");
  LogCapture log;
  App app(AppOptions{.headless = true});
  int calls = 0;
  bool loggedFirst = false;
  ThemeFile& file = app.loadTheme(path, {.onDiagnostics = [&](std::span<const ThemeDiagnostic> d) {
                                           ++calls;
                                           CHECK(d.size() == 2);
                                           for (const auto& line : log.lines)
                                             loggedFirst = loggedFirst || line.second.starts_with(path + ":3:");
                                         }});
  CHECK_FALSE(file.ok());
  CHECK(calls == 1);
  CHECK(loggedFirst);
  int errors = 0, warnings = 0;
  for (const auto& [priority, text] : log.lines) {
    const bool error = text.starts_with(path + ":3:") && text.find(": error: ") != std::string::npos;
    const bool warning = text.starts_with(path + ":2:") && text.find(": warning: ") != std::string::npos;
    errors += priority == SDL_LOG_PRIORITY_ERROR && error;
    warnings += priority == SDL_LOG_PRIORITY_WARN && warning;
  }
  CHECK(errors == 1);
  CHECK(warnings == 1);
}

TEST_CASE("App::loadTheme registers theme fonts with wb::text when it is installed") {
  OffscreenDriver offscreen;
  const std::string path = WB_TEST_TMP_DIR "/app-font.wbtheme";
  writeFile(WB_TEST_TMP_DIR "/not-a-font.ttf", "not a font");
  writeFile(path, "@base dark;\n@font \"Brand\" \"not-a-font.ttf\";");
  LogCapture log;
  App app(AppOptions{.headless = true});
  ThemeFile& file = app.loadTheme(path);
  CHECK(file.ok());
  // The bytes are no font: FontSystem rejects them (or, without wb::text, there is no loader).
  bool warned = false;
  for (const auto& [priority, text] : log.lines)
    warned = warned || (priority == SDL_LOG_PRIORITY_WARN && text.find("not-a-font.ttf") != std::string::npos);
  CHECK(warned);
}

TEST_CASE("sdl3::readFile reads a file and reports a missing one") {
  const std::string path = WB_TEST_TMP_DIR "/read.bin";
  writeFile(path, std::string("a\0b\r\n", 5));
  const auto bytes = sdl3::readFile(path);
  REQUIRE(bytes);
  CHECK(*bytes == std::string("a\0b\r\n", 5));
  CHECK_FALSE(sdl3::readFile(WB_TEST_TMP_DIR "/no-such-file.bin"));
}
