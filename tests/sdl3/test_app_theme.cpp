#include <doctest/doctest.h>

#include <fstream>

#ifndef _WIN32
#include <sys/stat.h>
#include <sys/types.h>
#endif
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "scratch.hpp"

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/widgets.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif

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
  const std::string path = test::scratchPath("app.wbtheme");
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
  const std::string path = test::scratchPath("app-bad.wbtheme");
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

namespace {

// Every warning logged about `file`.
std::vector<std::string> warningsAbout(const LogCapture& log, const std::string& file) {
  std::vector<std::string> out;
  for (const auto& [priority, text] : log.lines)
    if (priority == SDL_LOG_PRIORITY_WARN && text.find(file) != std::string::npos) out.push_back(text);
  return out;
}

}  // namespace

TEST_CASE("App::loadTheme reports a font file that is not a font") {
  OffscreenDriver offscreen;
  const std::string path = test::scratchPath("app-font.wbtheme");
  const std::string font = test::scratchPath("not-a-font.ttf");
  writeFile(font, "not a font");
  writeFile(path, "@base dark;\n@font \"Brand\" \"not-a-font.ttf\";");
  LogCapture log;
  App app(AppOptions{.headless = true});
  ThemeFile& file = app.loadTheme(path);
  CHECK(file.ok());
  const auto warnings = warningsAbout(log, "not-a-font.ttf");
  REQUIRE(warnings.size() == 1);
#if WB_SDL3_HAS_TEXT
  // wb::text is installed: FontSystem::addFont was reached and rejected the bytes.
  CHECK(warnings[0] == path + ":2:15: warning: the font file '" + font + "' was rejected");
#else
  CHECK(warnings[0] == path + ":2:15: warning: fonts need a loader: '" + font + "' is not loaded");
#endif
  // The loader's Warning is in the file's diagnostics too, not only in the log.
  REQUIRE(file.diagnostics().size() == 1);
  CHECK(file.diagnostics()[0].format() == warnings[0]);
}

TEST_CASE("App::loadTheme without wb::text installed says fonts need a loader") {
  OffscreenDriver offscreen;
  const std::string path = test::scratchPath("app-font-notext.wbtheme");
  writeFile(path, "@base dark;\n@font \"Brand\" \"" WB_TEST_INTER_FONT "\";");
  LogCapture log;
  App app(AppOptions{.installText = false, .headless = true});
  ThemeFile& file = app.loadTheme(path);
  CHECK(file.ok());
  const auto warnings = warningsAbout(log, "Inter-Regular.ttf");
  REQUIRE(warnings.size() == 1);
  CHECK(warnings[0] == path + ":2:15: warning: fonts need a loader: '" WB_TEST_INTER_FONT "' is not loaded");
  REQUIRE(file.diagnostics().size() == 1);
  CHECK(file.diagnostics()[0].format() == warnings[0]);
}

#if WB_SDL3_HAS_TEXT
TEST_CASE("App::loadTheme registers a theme font with wb::text") {
  OffscreenDriver offscreen;
  const std::string path = test::scratchPath("app-font-ok.wbtheme");
  writeFile(path, "@base dark;\n@font \"Brand\" \"" WB_TEST_INTER_FONT "\";");
  LogCapture log;
  App app(AppOptions{.headless = true});
  auto* fonts = dynamic_cast<text::FontSystem*>(&app.context().fonts());
  REQUIRE(fonts != nullptr);
  // An unknown family falls back to the embedded Inter faces (0 and 1).
  const auto before = fonts->shapeLine("Hi", "Brand", 14, 1);
  REQUIRE(before.size() == 2);
  CHECK(before[0].face <= 1);
  ThemeFile& file = app.loadTheme(path);
  CHECK(file.ok());
  CHECK(warningsAbout(log, "Inter-Regular.ttf").empty());
  // Now "Brand" shapes with the face addFont registered.
  const auto glyphs = fonts->shapeLine("Hi", "Brand", 14, 1);
  REQUIRE(glyphs.size() == 2);
  CHECK(glyphs[0].face >= 2);
  CHECK(glyphs[1].face == glyphs[0].face);
  CHECK(glyphs[0].advance > 0);
}
#endif

TEST_CASE("sdl3::readFile reads a file and reports a missing one") {
  const std::string path = test::scratchPath("read.bin");
  writeFile(path, std::string("a\0b\r\n", 5));
  const auto bytes = sdl3::readFile(path);
  REQUIRE(bytes);
  CHECK(*bytes == std::string("a\0b\r\n", 5));
  CHECK_FALSE(sdl3::readFile(test::scratchDir() + "/no-such-file.bin"));
}

TEST_CASE("sdl3::readFile refuses a file over its cap, a FIFO and a device") {
  const std::string path = test::scratchPath("cap.bin");
  writeFile(path, std::string(1000, 'x'));
  CHECK(sdl3::readFile(path, 1000));
  CHECK_FALSE(sdl3::readFile(path, 999));
  CHECK(sdl3::readFile(path));
  CHECK_FALSE(sdl3::readFile(test::scratchDir()));  // a directory
#ifndef _WIN32
  const std::string fifo = test::scratchPath("read.fifo");
  REQUIRE(mkfifo(fifo.c_str(), 0600) == 0);
  CHECK_FALSE(sdl3::readFile(fifo));  // would block forever when opened
#endif
#ifdef __linux__
  CHECK_FALSE(sdl3::readFile("/dev/zero"));
#endif
}

TEST_CASE("App::loadTheme passes maxFileBytes to its reader") {
  OffscreenDriver offscreen;
  const std::string path = test::scratchPath("app-cap.wbtheme");
  writeFile(path, "@base dark; Button { radius: 3; }" + std::string(100, ' '));
  App app(AppOptions{.headless = true});
  ThemeFile& small = app.loadTheme(path, {.maxFileBytes = 50});
  CHECK_FALSE(small.ok());
  ThemeFile& big = app.loadTheme(path);
  CHECK(big.ok());
}

TEST_CASE("App::unloadTheme destroys a loaded theme file and resets the context theme it held") {
  OffscreenDriver offscreen;
  const std::string pathA = test::scratchPath("unload-a.wbtheme");
  const std::string pathB = test::scratchPath("unload-b.wbtheme");
  writeFile(pathA, "@base dark; Button { radius: 3; }");
  writeFile(pathB, "@base light; Button { radius: 5; }");
  App app(AppOptions{.headless = true});
  auto& b = app.window().root().add<Button>("x");
  ThemeFile& a = app.loadTheme(pathA);
  ThemeFile& second = app.loadTheme(pathB);
  app.context().update(0);
  CHECK(b.style().radius == 5);

  // Not the Context's theme: the Context keeps its theme.
  CHECK(app.unloadTheme(a));
  CHECK(&app.context().theme() == second.theme().get());
  REQUIRE(app.context().timeUntilNextTimer());  // the other file still polls

  // The Context's theme: it falls back to the default (themes::dark()).
  const std::shared_ptr<Theme> kept = second.theme();
  CHECK(app.unloadTheme(second));
  CHECK(&app.context().theme() == themes::dark().get());
  CHECK_FALSE(app.context().timeUntilNextTimer());  // both poll timers cancelled
  app.context().update(0);
  CHECK(b.style().radius == themes::dark()->resolve("Button", "", {}).radius);

  // A file the App does not own (or no longer owns) is left alone.
  Context other;
  ThemeFile foreign(other, pathA, {.watch = false});
  CHECK_FALSE(app.unloadTheme(foreign));
  CHECK(kept.use_count() == 1);  // the ThemeFile's reference is gone
}

TEST_CASE("App::unloadTheme may run from the file's own reloaded slot") {
  OffscreenDriver offscreen;
  const std::string path = test::scratchPath("unload-self.wbtheme");
  writeFile(path, "@base dark; Button { radius: 3; }");
  App app(AppOptions{.headless = true});
  ThemeFile& file = app.loadTheme(path);
  bool unloaded = false;
  file.reloaded.connect([&] { unloaded = app.unloadTheme(file); });
  writeFile(path, "@base dark; Button { radius: 4; }");
  for (int i = 0; i < 4 && !unloaded; ++i) app.context().update(0.25);
  CHECK(unloaded);
  CHECK_FALSE(app.context().timeUntilNextTimer());
}

TEST_CASE("App::followSystemAppearance follows a ThemeFile pair across a reload until one is unloaded") {
  OffscreenDriver offscreen;
  const std::string pathDark = test::scratchPath("follow-dark.wbtheme");
  const std::string pathLight = test::scratchPath("follow-light.wbtheme");
  writeFile(pathDark, "@base dark; Button { radius: 3; }");
  writeFile(pathLight, "@base light; Button { radius: 5; }");
  App app(AppOptions{.headless = true});
  auto& b = app.window().root().add<Button>("x");
  ThemeFile& dark = app.loadTheme(pathDark);
  ThemeFile& light = app.loadTheme(pathLight);
  Context& ctx = app.context();
  ctx.setSystemAppearance(Appearance::Dark);
  app.followSystemAppearance(dark, light, 0);
  CHECK(ctx.followsSystemAppearance());
  CHECK(&ctx.theme() == dark.theme().get());
  ctx.update(0);
  CHECK(b.style().radius == 3);

  // A reload of the file not shown keeps its theme object, which the next flip shows.
  writeFile(pathLight, "@base light; Button { radius: 7; }");
  CHECK_FALSE(light.poll());
  CHECK(light.poll());
  ctx.setSystemAppearance(Appearance::Light);
  CHECK(&ctx.theme() == light.theme().get());
  ctx.update(0);
  CHECK(b.style().radius == 7);

  // Unloading the file not shown stops following and keeps the current theme.
  ctx.setSystemAppearance(Appearance::Dark);
  REQUIRE(app.unloadTheme(light));
  CHECK_FALSE(ctx.followsSystemAppearance());
  CHECK(&ctx.theme() == dark.theme().get());
  ctx.setSystemAppearance(Appearance::Light);
  CHECK(&ctx.theme() == dark.theme().get());
}

TEST_CASE("App::unloadTheme of a file no longer followed leaves the current following alone") {
  OffscreenDriver offscreen;
  const std::string pathA = test::scratchPath("stale-a.wbtheme");
  const std::string pathB = test::scratchPath("stale-b.wbtheme");
  const std::string pathC = test::scratchPath("stale-c.wbtheme");
  writeFile(pathA, "@base dark; Button { radius: 3; }");
  writeFile(pathB, "@base light; Button { radius: 5; }");
  writeFile(pathC, "@base dark; Button { radius: 7; }");
  App app(AppOptions{.headless = true});
  Context& ctx = app.context();
  ThemeFile& a = app.loadTheme(pathA);
  ThemeFile& b = app.loadTheme(pathB);
  app.followSystemAppearance(a, b, 0);
  ThemeFile& c = app.loadTheme(pathC);  // an explicit theme: following stops
  CHECK_FALSE(ctx.followsSystemAppearance());
  CHECK(&ctx.theme() == c.theme().get());
  ctx.setSystemAppearance(Appearance::Light);
  ctx.followSystemAppearance({});  // the built-ins
  CHECK(&ctx.theme() == themes::light().get());

  REQUIRE(app.unloadTheme(a));
  CHECK(ctx.followsSystemAppearance());
  ctx.setSystemAppearance(Appearance::Dark);
  CHECK(&ctx.theme() == themes::dark().get());
}

TEST_CASE("App::unloadTheme stops a following the Context was given directly") {
  OffscreenDriver offscreen;
  const std::string pathF = test::scratchPath("direct-f.wbtheme");
  const std::string pathG = test::scratchPath("direct-g.wbtheme");
  writeFile(pathF, "@base dark; Button { radius: 3; }");
  writeFile(pathG, "@base light; Button { radius: 5; }");
  App app(AppOptions{.headless = true});
  Context& ctx = app.context();
  ThemeFile& f = app.loadTheme(pathF);
  ThemeFile& g = app.loadTheme(pathG);
  ctx.setSystemAppearance(Appearance::Light);
  ctx.followSystemAppearance({.dark = f.theme(), .light = g.theme(), .transitionSeconds = 0});
  CHECK(&ctx.theme() == g.theme().get());

  REQUIRE(app.unloadTheme(f));  // not the current theme, but followed
  CHECK_FALSE(ctx.followsSystemAppearance());
  CHECK(&ctx.theme() == g.theme().get());
  ctx.setSystemAppearance(Appearance::Dark);
  CHECK(&ctx.theme() == g.theme().get());  // never the destroyed file's theme
}

TEST_CASE("App::unloadTheme of the current file that is not followed keeps the following") {
  OffscreenDriver offscreen;
  const std::string pathA = test::scratchPath("keep-a.wbtheme");
  const std::string pathB = test::scratchPath("keep-b.wbtheme");
  const std::string pathC = test::scratchPath("keep-c.wbtheme");
  writeFile(pathA, "@base dark; Button { radius: 3; }");
  writeFile(pathB, "@base light; Button { radius: 5; }");
  writeFile(pathC, "@base dark; Button { radius: 7; }");
  App app(AppOptions{.headless = true});
  Context& ctx = app.context();
  ThemeFile& a = app.loadTheme(pathA);
  ThemeFile& b = app.loadTheme(pathB);
  ThemeFile& c = app.loadTheme(pathC);
  REQUIRE(ctx.systemAppearance() == Appearance::Unknown);
  app.followSystemAppearance(a, b, 0);  // Unknown: the current theme (c's) stays
  REQUIRE(ctx.followsSystemAppearance());
  REQUIRE(&ctx.theme() == c.theme().get());

  // The current theme goes; the following is not c's business: the followed dark theme (the
  // appearance is Unknown) replaces it, and the following goes on.
  REQUIRE(app.unloadTheme(c));
  CHECK(ctx.followsSystemAppearance());
  CHECK(&ctx.theme() == a.theme().get());
  ctx.setSystemAppearance(Appearance::Light);
  CHECK(&ctx.theme() == b.theme().get());
}
