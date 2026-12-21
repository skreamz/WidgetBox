// The SDL file dialog picker (Android's system picker: SDL_ShowFileDialogWithProperties) over a
// fake show function that records the request and answers as SDL would.
#include <doctest/doctest.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>

#include <widgetbox/context.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/path.hpp>
#include <widgetbox/sdl3.hpp>

#include "file_picker.hpp"

using namespace wb;

namespace {

// What the fake saw, and how it answers. One test at a time: the fake is a plain function.
struct FakeSdl {
  int shows = 0;
  SDL_FileDialogType type = SDL_FILEDIALOG_OPENFOLDER;
  bool many = false;
  std::optional<std::string> location;
  std::optional<std::string> title;
  void* window = nullptr;
  std::vector<std::pair<std::string, std::string>> filters;  // name, pattern
  const SDL_DialogFileFilter* rawFilters = nullptr;  // SDL's pointer, read again later
  SDL_DialogFileCallback callback = nullptr;
  void* userdata = nullptr;
  // Answers inside show (as SDL does for an error found before the Java side is asked).
  bool answerNow = false;
  bool nowWithError = false;
  std::vector<std::string> nowFiles;

  void answer(const std::vector<std::string>& files, int filter = -1) {
    std::vector<const char*> list;
    for (const std::string& f : files) list.push_back(f.c_str());
    list.push_back(nullptr);
    callback(userdata, list.data(), filter);
  }
  void fail(const char* why) {
    SDL_SetError("%s", why);
    callback(userdata, nullptr, -1);
  }
};
FakeSdl* g_fake = nullptr;

void SDLCALL fakeShow(SDL_FileDialogType type, SDL_DialogFileCallback callback, void* userdata,
                      SDL_PropertiesID props) {
  FakeSdl& f = *g_fake;
  ++f.shows;
  f.type = type;
  f.many = SDL_GetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, false);
  const char* location = SDL_GetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, nullptr);
  f.location = location ? std::optional<std::string>(location) : std::nullopt;
  const char* title = SDL_GetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, nullptr);
  f.title = title ? std::optional<std::string>(title) : std::nullopt;
  f.window = SDL_GetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, nullptr);
  const auto* filters =
    static_cast<const SDL_DialogFileFilter*>(SDL_GetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, nullptr));
  const auto n = SDL_GetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 0);
  f.filters.clear();
  f.rawFilters = filters;
  for (Sint64 i = 0; filters && i < n; ++i) f.filters.emplace_back(filters[i].name, filters[i].pattern);
  f.callback = callback;
  f.userdata = userdata;
  if (f.answerNow) {
    if (f.nowWithError) f.fail("no activity for the picker");
    else f.answer(f.nowFiles);
  }
}

struct Installed {
  FakeSdl fake;
  Installed() { g_fake = &fake; }
  ~Installed() { g_fake = nullptr; }
  Installed(const Installed&) = delete;
  Installed& operator=(const Installed&) = delete;
};

// Captures SDL's log lines for the scope.
struct LogCapture {
  std::vector<std::string> lines;
  SDL_LogOutputFunction previous = nullptr;
  void* previousData = nullptr;
  LogCapture() {
    SDL_GetLogOutputFunction(&previous, &previousData);
    SDL_SetLogOutputFunction(
      [](void* self, int, SDL_LogPriority, const char* message) {
        static_cast<LogCapture*>(self)->lines.emplace_back(message);
      },
      this);
  }
  ~LogCapture() { SDL_SetLogOutputFunction(previous, previousData); }
  LogCapture(const LogCapture&) = delete;
  LogCapture& operator=(const LogCapture&) = delete;
  int count(const std::string& part) const {
    int n = 0;
    for (const std::string& l : lines) n += l.find(part) != std::string::npos ? 1 : 0;
    return n;
  }
};

// A picker over the fake; `answers` collects what finish was called with.
struct Harness {
  Installed installed;
  std::vector<FileDialogResult> answers;
  std::vector<std::string> titles;  // the saveTitle hook's calls ("<null>" for nullptr)
  std::vector<std::function<void()>> deferred;  // afterCallback's jobs, when deferring
  bool defer = false;
  std::unique_ptr<sdl3::detail::PickerImpl> picker;

  explicit Harness(bool desktop = false, bool openNames = true) {
    sdl3::detail::SdlPickerHooks hooks;
    hooks.show = &fakeShow;
    hooks.desktop = desktop;
    hooks.openNames = openNames;
    hooks.afterCallback = [this](std::function<void()> job) {
      if (defer) deferred.push_back(std::move(job));
      else job();
    };
    hooks.saveTitle = [this](const char* t) { titles.emplace_back(t ? t : "<null>"); };
    picker = sdl3::detail::makeSdlPicker(std::move(hooks));
  }
  FakeSdl& fake() { return installed.fake; }
  bool start(const FileDialogOptions& o) {
    return picker->start(o, [this](FileDialogResult r) { answers.push_back(std::move(r)); });
  }
};

FileDialogOptions withMode(FileDialogMode mode) {
  FileDialogOptions o;
  o.mode = mode;
  return o;
}

}  // namespace

TEST_CASE("the SDL picker maps Open, OpenMultiple and Save to SDL's dialog types") {
  Harness h;
  REQUIRE(h.start(withMode(FileDialogMode::Open)));
  CHECK(h.fake().type == SDL_FILEDIALOG_OPENFILE);
  CHECK_FALSE(h.fake().many);
  CHECK_FALSE(h.fake().location.has_value());
  h.fake().answer({});

  REQUIRE(h.start(withMode(FileDialogMode::OpenMultiple)));
  CHECK(h.fake().type == SDL_FILEDIALOG_OPENFILE);
  CHECK(h.fake().many);
  h.fake().answer({});

  FileDialogOptions save = withMode(FileDialogMode::Save);
  save.defaultName = "wb_smoke.txt";
  REQUIRE(h.start(save));
  CHECK(h.fake().type == SDL_FILEDIALOG_SAVEFILE);
  CHECK_FALSE(h.fake().many);
  CHECK(h.fake().location == std::optional<std::string>("wb_smoke.txt"));
  h.fake().answer({});
  CHECK(h.fake().shows == 3);
  CHECK(h.answers.size() == 3);
}

TEST_CASE("the SDL picker declines SelectFolder without asking SDL") {
  Harness h;
  CHECK_FALSE(h.start(withMode(FileDialogMode::SelectFolder)));
  CHECK(h.fake().shows == 0);
  CHECK(h.answers.empty());
}

TEST_CASE("the SDL picker passes the filters as SDL patterns and keeps them until the answer") {
  Harness h;
  FileDialogOptions o = withMode(FileDialogMode::Open);
  o.filters = {{"Images", {"*.PNG", "*.jpg"}}, {"All", {"*"}}, {"Text", {"*.txt"}}};
  REQUIRE(h.start(o));
  using Pair = std::pair<std::string, std::string>;
  CHECK(h.fake().filters == std::vector<Pair>{{"Images", "png;jpg"}, {"All", "*"}, {"Text", "txt"}});
  // SDL may read its filter array until it answers: after start returned, still valid.
  REQUIRE(h.fake().rawFilters != nullptr);
  CHECK(std::string(h.fake().rawFilters[0].pattern) == "png;jpg");
  CHECK(std::string(h.fake().rawFilters[2].name) == "Text");
  h.fake().answer({});

  REQUIRE(h.start(withMode(FileDialogMode::Open)));
  CHECK(h.fake().filters.empty());
  h.fake().answer({});
}

TEST_CASE("the SDL picker answers SDL's list as paths, and an empty list as a cancel") {
  Harness h;
  FileDialogOptions o = withMode(FileDialogMode::OpenMultiple);
  o.filters = {{"Text", {"*.txt"}}, {"All", {"*"}}};
  o.filterIndex = 1;
  REQUIRE(h.start(o));
  h.fake().answer({"content://a/1", "content://a/2"});
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].accepted);
  CHECK(h.answers[0].paths == std::vector<std::string>{"content://a/1", "content://a/2"});
  CHECK(h.answers[0].filterIndex == 1);  // SDL on Android names no filter (-1): the request's

  REQUIRE(h.start(o));
  h.fake().answer({"/x.txt"}, 0);
  REQUIRE(h.answers.size() == 2);
  CHECK(h.answers[1].filterIndex == 0);

  REQUIRE(h.start(o));
  h.fake().answer({});
  REQUIRE(h.answers.size() == 3);
  CHECK_FALSE(h.answers[2].accepted);
  CHECK(h.answers[2].paths.empty());
}

TEST_CASE("an SDL error after the picker showed answers not accepted and logs once") {
  LogCapture log;
  Harness h;
  REQUIRE(h.start(withMode(FileDialogMode::Save)));
  h.fake().fail("Unspecified error in JNI");
  REQUIRE(h.answers.size() == 1);
  CHECK_FALSE(h.answers[0].accepted);
  CHECK(h.answers[0].paths.empty());
  CHECK(log.count("Unspecified error in JNI") == 1);
}

TEST_CASE("an SDL error inside show declines the request and never finishes") {
  LogCapture log;
  Harness h;
  h.fake().answerNow = true;
  h.fake().nowWithError = true;
  CHECK_FALSE(h.start(withMode(FileDialogMode::Open)));
  CHECK(h.answers.empty());
  CHECK(log.count("no activity for the picker") == 1);
  // A picker that answers inside show without an error has taken the request.
  h.fake().nowWithError = false;
  h.fake().nowFiles = {"/now.txt"};
  CHECK(h.start(withMode(FileDialogMode::Open)));
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].accepted);
}

TEST_CASE("the SDL picker finishes through afterCallback, once SDL is done") {
  Harness h;
  h.defer = true;
  REQUIRE(h.start(withMode(FileDialogMode::Open)));
  h.fake().answer({"/late.txt"});
  CHECK(h.answers.empty());
  REQUIRE(h.deferred.size() == 1);
  h.deferred[0]();
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].paths == std::vector<std::string>{"/late.txt"});
}

TEST_CASE("Save sets the document title around show, Open does not") {
  Harness h;
  FileDialogOptions save = withMode(FileDialogMode::Save);
  save.defaultName = "wb_smoke.txt";
  REQUIRE(h.start(save));
  CHECK(h.titles == std::vector<std::string>{"wb_smoke.txt", "<null>"});
  h.fake().answer({});
  REQUIRE(h.start(withMode(FileDialogMode::Open)));
  CHECK(h.titles.size() == 2);
  h.fake().answer({});
  // No default name: no title.
  REQUIRE(h.start(withMode(FileDialogMode::Save)));
  CHECK(h.titles.size() == 2);
  h.fake().answer({});
}

TEST_CASE("an SDL answer from another thread reaches done through the FileSystem") {
  Installed installed;
  Context ctx;
  auto link = std::make_shared<sdl3::detail::ContextLink>(ctx);
  sdl3::FileSystem fs;
  fs.setContextLink(link);
  sdl3::detail::SdlPickerHooks hooks;
  hooks.show = &fakeShow;
  fs.setSystemPicker(sdl3::detail::makeSdlPicker(std::move(hooks)));
  int calls = 0;
  FileDialogResult got;
  REQUIRE(fs.showSystemPicker(withMode(FileDialogMode::Save), [&](const FileDialogResult& r) {
    ++calls;
    got = r;
  }));
  std::thread java([&] { installed.fake.answer({"content://doc/9"}); });
  java.join();
  CHECK(calls == 0);
  ctx.update(0);
  CHECK(calls == 1);
  CHECK(got.accepted);
  CHECK(got.paths == std::vector<std::string>{"content://doc/9"});
  // Answered: the next request is taken again, and a cancel arrives as not accepted.
  REQUIRE(fs.showSystemPicker(withMode(FileDialogMode::Open), [&](const FileDialogResult& r) {
    ++calls;
    got = r;
  }));
  installed.fake.answer({});
  ctx.update(0);
  CHECK(calls == 2);
  CHECK_FALSE(got.accepted);
}

// The desktop's native dialogs (sdl3::FileSystem::setNativeDialogs): the same picker with the
// folder dialog, the title, the start location and the parent window.

namespace {

FileDialogOptions folderOptions(FileDialogMode mode, std::string start, std::string name) {
  FileDialogOptions o = withMode(mode);
  o.startDirectory = std::move(start);
  o.defaultName = std::move(name);
  return o;
}

const std::string kSep(1, wb::nativePathStyle() == wb::PathStyle::Windows ? '\\' : '/');
const std::string kDir = wb::nativePathStyle() == wb::PathStyle::Windows ? "C:\\docs" : "/docs";

}  // namespace

TEST_CASE("the desktop picker maps SelectFolder to SDL's folder dialog, without filters") {
  Harness h(true);
  FileDialogOptions o = folderOptions(FileDialogMode::SelectFolder, kDir, "ignored.txt");
  o.filters = {{"Text", {"*.txt"}}};
  REQUIRE(h.start(o));
  CHECK(h.fake().type == SDL_FILEDIALOG_OPENFOLDER);
  CHECK_FALSE(h.fake().many);
  CHECK(h.fake().filters.empty());
  CHECK(h.fake().location == std::optional<std::string>(kDir + kSep));  // a folder ends in a separator
  h.fake().answer({});
  REQUIRE(h.answers.size() == 1);
  CHECK(h.titles.empty());  // the Android title hook is not used on the desktop
}

TEST_CASE("the desktop picker passes the title only when the request has one") {
  Harness h(true);
  FileDialogOptions o = withMode(FileDialogMode::Open);
  REQUIRE(h.start(o));
  CHECK_FALSE(h.fake().title.has_value());
  h.fake().answer({});
  o.title = "Import Mesh";
  REQUIRE(h.start(o));
  CHECK(h.fake().title == std::optional<std::string>("Import Mesh"));
  h.fake().answer({});
}

TEST_CASE("the desktop picker's location joins the start folder and the default name") {
  Harness h(true);
  using Opt = std::optional<std::string>;
  REQUIRE(h.start(folderOptions(FileDialogMode::Save, kDir, "a.txt")));
  CHECK(h.fake().location == Opt(kDir + kSep + "a.txt"));
  h.fake().answer({});
  REQUIRE(h.start(folderOptions(FileDialogMode::Save, kDir + kSep + "sub" + kSep + "..", "")));
  CHECK(h.fake().location == Opt(kDir + kSep));  // normalised
  h.fake().answer({});
  REQUIRE(h.start(folderOptions(FileDialogMode::Save, "", "a.txt")));
  CHECK(h.fake().location == Opt("a.txt"));
  h.fake().answer({});
  REQUIRE(h.start(folderOptions(FileDialogMode::Save, "", "")));
  CHECK_FALSE(h.fake().location.has_value());
  h.fake().answer({});
  REQUIRE(h.start(folderOptions(FileDialogMode::OpenMultiple, kDir, "a.txt")));
  CHECK(h.fake().location == Opt(kDir + kSep + "a.txt"));
  CHECK(h.fake().many);
  h.fake().answer({});
  REQUIRE(h.start(folderOptions(FileDialogMode::SelectFolder, "", "")));
  CHECK_FALSE(h.fake().location.has_value());
  h.fake().answer({});
}

TEST_CASE("without names for Open (Linux portals take the location as a folder) Open starts in the folder") {
  Harness h(true, false);
  using Opt = std::optional<std::string>;
  REQUIRE(h.start(folderOptions(FileDialogMode::Open, kDir, "a.txt")));
  CHECK(h.fake().location == Opt(kDir + kSep));
  h.fake().answer({});
  REQUIRE(h.start(folderOptions(FileDialogMode::Open, "", "a.txt")));
  CHECK_FALSE(h.fake().location.has_value());
  h.fake().answer({});
  REQUIRE(h.start(folderOptions(FileDialogMode::Save, kDir, "a.txt")));  // Save keeps its name
  CHECK(h.fake().location == Opt(kDir + kSep + "a.txt"));
  h.fake().answer({});
}

TEST_CASE("the desktop picker passes the parent window") {
  Harness h(true);
  int marker = 0;
  h.picker->setParent(reinterpret_cast<SDL_Window*>(&marker));
  REQUIRE(h.start(withMode(FileDialogMode::Open)));
  CHECK(h.fake().window == &marker);
  h.fake().answer({});
  h.picker->setParent(nullptr);
  REQUIRE(h.start(withMode(FileDialogMode::Open)));
  CHECK(h.fake().window == nullptr);
  h.fake().answer({});
}

TEST_CASE("an empty name in SDL's list is no path (zenity's cancel), and an error is marked as one") {
  LogCapture log;
  std::vector<sdl3::detail::PickerAnswer> got;
  Installed installed;
  sdl3::detail::SdlPickerHooks hooks;
  hooks.show = &fakeShow;
  hooks.desktop = true;
  auto picker = sdl3::detail::makeSdlPicker(std::move(hooks));
  const auto keep = [&](sdl3::detail::PickerAnswer a) { got.push_back(std::move(a)); };
  REQUIRE(picker->start(withMode(FileDialogMode::Open), keep));
  installed.fake.answer({""});
  REQUIRE(picker->start(withMode(FileDialogMode::Open), keep));
  installed.fake.answer({"", "/x.txt"});
  REQUIRE(picker->start(withMode(FileDialogMode::Open), keep));
  installed.fake.fail("zenity exited with 5");
  REQUIRE(got.size() == 3);
  CHECK_FALSE(got[0].accepted);
  CHECK_FALSE(got[0].failed);
  CHECK(got[0].paths.empty());
  CHECK(got[1].accepted);
  CHECK(got[1].paths == std::vector<std::string>{"/x.txt"});
  CHECK_FALSE(got[2].accepted);
  CHECK(got[2].failed);
  CHECK(log.count("zenity exited with 5") == 1);
}

TEST_CASE("native dialogs are possible only with a video driver that shows windows") {
  CHECK_FALSE(sdl3::detail::nativeDialogsPossible(nullptr));
  CHECK_FALSE(sdl3::detail::nativeDialogsPossible("offscreen"));
  CHECK_FALSE(sdl3::detail::nativeDialogsPossible("dummy"));
  CHECK_FALSE(sdl3::detail::nativeDialogsPossible("evdev"));
  CHECK(sdl3::detail::nativeDialogsPossible("x11"));
  CHECK(sdl3::detail::nativeDialogsPossible("wayland"));
  CHECK(sdl3::detail::nativeDialogsPossible("windows"));
  CHECK(sdl3::detail::nativeDialogsPossible("cocoa"));
}
