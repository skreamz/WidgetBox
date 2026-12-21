// The desktop's native file dialogs through sdl3::FileSystem (setNativeDialogs), over a fake
// picker: nothing here opens a real system dialog.
#include <doctest/doctest.h>

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include <widgetbox/app.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/detail/native_dialog.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/file_dialog.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/path.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/widgets.hpp>

#include "app_detail.hpp"
#include "file_picker.hpp"

using namespace wb;
using sdl3::detail::PickerAnswer;
using wb::detail::InputBlockHook;

namespace {

constexpr PathStyle kStyle = nativePathStyle();

// What the fake was asked, and its Finish, shared so a test can answer after the picker is gone.
struct Asked {
  int starts = 0;
  FileDialogOptions options;
  SDL_Window* parent = nullptr;
  sdl3::detail::PickerImpl::Finish finish;
  bool decline = false;
  std::optional<PickerAnswer> answerInside;  // answered before start returns
};

struct FakePicker final : sdl3::detail::PickerImpl {
  std::shared_ptr<Asked> asked;
  SDL_Window* parent = nullptr;
  explicit FakePicker(std::shared_ptr<Asked> a) : asked(std::move(a)) {}
  void setParent(SDL_Window* w) override { parent = w; }
  bool start(const FileDialogOptions& options, Finish finish) override {
    if (asked->decline) return false;
    ++asked->starts;
    asked->options = options;
    asked->parent = parent;
    asked->finish = std::move(finish);
    if (asked->answerInside) asked->finish(*asked->answerInside);
    return true;
  }
};

PickerAnswer picked(std::vector<std::string> paths, std::size_t filter = 0) {
  PickerAnswer a;
  a.accepted = true;
  a.paths = std::move(paths);
  a.filterIndex = filter;
  return a;
}

PickerAnswer failure() {
  PickerAnswer a;
  a.failed = true;
  return a;
}

// A folder of this process's own under the tests' temporary folder (ctest runs each suite twice
// at once), removed at the end.
struct TempDir {
  std::string path;
  TempDir() {
    std::random_device rd;
    path = joinPath(WB_TEST_TMP_DIR, "native_dialogs_" + std::to_string(rd()), kStyle);
    REQUIRE(SDL_CreateDirectory(path.c_str()));
  }
  ~TempDir() {
    SDL_EnumerateDirectory(
      path.c_str(),
      [](void* dir, const char*, const char* name) {
        SDL_RemovePath(joinPath(*static_cast<std::string*>(dir), name, kStyle).c_str());
        return SDL_ENUM_CONTINUE;
      },
      &path);
    SDL_RemovePath(path.c_str());
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  std::string file(const std::string& name) const {
    const std::string p = joinPath(path, name, kStyle);
    SDL_IOStream* io = SDL_IOFromFile(p.c_str(), "wb");
    REQUIRE(io);
    SDL_CloseIO(io);
    return p;
  }
};

struct Native {
  Context ctx;
  Window& win;
  std::shared_ptr<sdl3::detail::ContextLink> link = std::make_shared<sdl3::detail::ContextLink>(ctx);
  std::shared_ptr<Asked> asked = std::make_shared<Asked>();
  std::shared_ptr<sdl3::FileSystem> fs = std::make_shared<sdl3::FileSystem>();
  std::vector<FileDialogResult> results;

  Native() : win(ctx.createWindow({.size{900, 700}})) {
    fs->setContextLink(link);
    fs->setNativePicker(std::make_unique<FakePicker>(asked));
    fs->setNativeDialogs(true);
    ctx.update(0);
  }
  ~Native() { link->detach(); }
  Native(const Native&) = delete;
  Native& operator=(const Native&) = delete;

  FileDialog* open(FileDialogOptions o) {
    return openFileDialog(win, fs, std::move(o), [this](const FileDialogResult& r) { results.push_back(r); });
  }
};

std::vector<Dialog*> dialogsOf(Window& w) {
  std::vector<Dialog*> out;
  for (auto& c : w.overlay().children())
    if (auto* d = dynamic_cast<Dialog*>(c.get()); d && d->isOpen()) out.push_back(d);
  return out;
}

}  // namespace

TEST_CASE("native dialogs are off by default, and the WidgetBox dialog opens") {
  Native n;
  n.fs->setNativeDialogs(false);
  CHECK_FALSE(n.fs->nativeDialogs());
  FileDialog* d = n.open({.startDirectory = WB_TEST_TMP_DIR});
  CHECK(d != nullptr);
  CHECK(n.asked->starts == 0);
}

TEST_CASE("a native dialog's cancel answers not accepted once, and frees the window") {
  Native n;
  CHECK(n.fs->nativeDialogs());
  CHECK(n.open({.title = "Pick", .startDirectory = "/some/./where"}) == nullptr);
  CHECK(n.asked->starts == 1);
  CHECK(n.asked->options.title == "Pick");
  CHECK(InputBlockHook::blocked(n.win));
  n.asked->finish(PickerAnswer{});
  CHECK(n.results.empty());  // through the Context
  n.ctx.update(0);
  REQUIRE(n.results.size() == 1);
  CHECK_FALSE(n.results[0].accepted);
  CHECK(n.results[0].paths.empty());
  CHECK(n.results[0].directory == normalizePath("/some/./where", kStyle));
  CHECK_FALSE(InputBlockHook::blocked(n.win));
  n.asked->finish(picked({"/late.txt"}));  // a second call of finish: ignored
  n.ctx.update(0);
  CHECK(n.results.size() == 1);
}

TEST_CASE("a native dialog's answer has normalised paths, their folder and the filter used") {
  Native n;
  FileDialogOptions o;
  o.mode = FileDialogMode::OpenMultiple;
  o.filters = {{"Text", {"*.txt"}}, {"All", {"*"}}};
  o.filterIndex = 1;
  REQUIRE(n.open(o) == nullptr);
  const std::string a = joinPath(WB_TEST_TMP_DIR, "x/../a.txt", kStyle), b = joinPath(WB_TEST_TMP_DIR, "b.txt", kStyle);
  n.asked->finish(picked({std::string(WB_TEST_TMP_DIR) + "/x/../a.txt", b}, 0));
  n.ctx.update(0);
  REQUIRE(n.results.size() == 1);
  CHECK(n.results[0].accepted);
  CHECK(n.results[0].paths == std::vector<std::string>{a, b});
  CHECK(n.results[0].directory == normalizePath(WB_TEST_TMP_DIR, kStyle));
  CHECK(n.results[0].filterIndex == 0);

  // A filter index out of range (none reported, or a bad one) is the one asked for, kept in range.
  o.filterIndex = 7;
  REQUIRE(n.open(o) == nullptr);
  n.asked->finish(picked({b}, 9));
  n.ctx.update(0);
  REQUIRE(n.results.size() == 2);
  CHECK(n.results[1].filterIndex == 1);
}

TEST_CASE("a native dialog declined inside its call opens the WidgetBox dialog") {
  Native n;
  n.asked->decline = true;
  FileDialog* d = n.open({.title = "Pick", .startDirectory = WB_TEST_TMP_DIR});
  REQUIRE(d != nullptr);
  CHECK(d->title() == "Pick");
  CHECK_FALSE(InputBlockHook::blocked(n.win));
}

TEST_CASE("a native dialog that fails after it opened opens the WidgetBox dialog with the same request") {
  Native n;
  REQUIRE(n.open({.title = "Pick", .mode = FileDialogMode::Save, .startDirectory = WB_TEST_TMP_DIR}) == nullptr);
  n.asked->finish(failure());
  n.ctx.update(0);
  CHECK(n.results.empty());  // an error is never a cancel
  CHECK_FALSE(InputBlockHook::blocked(n.win));
  const std::vector<Dialog*> open = dialogsOf(n.win);
  REQUIRE(open.size() == 1);
  auto* fd = dynamic_cast<FileDialog*>(open[0]);
  REQUIRE(fd != nullptr);
  CHECK(fd->title() == "Pick");
  n.ctx.update(0);
  CHECK(fd->directory() == normalizePath(WB_TEST_TMP_DIR, kStyle));
  fd->reject();
  n.ctx.update(0);
  REQUIRE(n.results.size() == 1);  // done runs once, from the WidgetBox dialog
  CHECK_FALSE(n.results[0].accepted);
  // A failure the picker reports from inside start, after taking the request, still opens the
  // WidgetBox dialog (through the Context).
  n.asked->answerInside = failure();
  CHECK(n.open({}) == nullptr);  // taken: the failure arrives through the Context
  n.ctx.update(0);
  CHECK(dialogsOf(n.win).size() == 1);
}

TEST_CASE("a second request while a native dialog is open answers not accepted and opens nothing") {
  Native n;
  REQUIRE(n.open({}) == nullptr);
  Window& other = n.ctx.createWindow({.size{300, 200}});
  CHECK(openFileDialog(other, n.fs, {.filterIndex = 0}, [&](const FileDialogResult& r) { n.results.push_back(r); }) ==
        nullptr);
  CHECK(n.asked->starts == 1);
  CHECK(dialogsOf(other).empty());
  CHECK_FALSE(InputBlockHook::blocked(other));
  n.ctx.update(0);
  REQUIRE(n.results.size() == 1);
  CHECK_FALSE(n.results[0].accepted);
  n.asked->finish(PickerAnswer{});
  n.ctx.update(0);
  CHECK(n.results.size() == 2);
  // Answered: the next request is taken.
  CHECK(n.open({}) == nullptr);
  CHECK(n.asked->starts == 2);
}

TEST_CASE("the window destroyed while its native dialog is open: the answer is dropped") {
  Native n;
  Window& w2 = n.ctx.createWindow({.size{300, 200}});
  REQUIRE(openFileDialog(w2, n.fs, {}, [&](const FileDialogResult& r) { n.results.push_back(r); }) == nullptr);
  const auto orphan = n.asked->finish;
  n.ctx.destroyWindow(w2);
#if defined(SDL_PLATFORM_MACOS)
  constexpr bool kDialogGoesWithWindow = true;
#else
  constexpr bool kDialogGoesWithWindow = false;
#endif
  if constexpr (kDialogGoesWithWindow) {
    // macOS: the dialog was a sheet of the destroyed window and went with it (SDL never calls
    // back for an aborted sheet), so the next request is native at once.
    CHECK(n.open({}) == nullptr);
    CHECK(n.asked->starts == 2);
    CHECK(InputBlockHook::blocked(n.win));
    // A late answer from the orphan, were one to come, is dropped and leaves the new request open.
    orphan(picked({"/late.txt"}));
    n.ctx.update(0);
    CHECK(n.results.empty());
    CHECK(InputBlockHook::blocked(n.win));
    n.asked->finish(PickerAnswer{});
    n.ctx.update(0);
    REQUIRE(n.results.size() == 1);
    CHECK_FALSE(n.results[0].accepted);
    CHECK_FALSE(InputBlockHook::blocked(n.win));
    return;
  }
  // Elsewhere the system dialog may still be on screen (a Linux portal does not close with its
  // parent), so no second one opens: the WidgetBox dialog does, with the request's options and done.
  FileDialog* d = n.open({.title = "Again", .startDirectory = WB_TEST_TMP_DIR});
  REQUIRE(d != nullptr);
  CHECK(d->title() == "Again");
  CHECK(n.asked->starts == 1);
  CHECK_FALSE(InputBlockHook::blocked(n.win));
  // The orphan answers late: dropped, and it does not touch the WidgetBox dialog.
  orphan(picked({"/late.txt"}));
  n.ctx.update(0);
  CHECK(n.results.empty());
  REQUIRE(dialogsOf(n.win).size() == 1);
  d->reject();
  n.ctx.update(0);
  n.ctx.update(0);
  REQUIRE(n.results.size() == 1);  // the WidgetBox dialog's answer, once
  CHECK_FALSE(n.results[0].accepted);
  // SDL has called back: the next request is native again.
  CHECK(n.open({}) == nullptr);
  CHECK(n.asked->starts == 2);
  n.asked->finish(PickerAnswer{});
  n.ctx.update(0);
  CHECK(n.results.size() == 2);
}

TEST_CASE("Escape in the blocked window abandons a native dialog that never answers") {
  Native n;
  REQUIRE(n.open({.startDirectory = "/d"}) == nullptr);
  const auto first = n.asked->finish;
  REQUIRE(InputBlockHook::blocked(n.win));
  n.ctx.queueEvent(n.win.id(), KeyEvent{.key = Key::Escape, .down = true});
  n.ctx.update(0);
  CHECK_FALSE(InputBlockHook::blocked(n.win));
  REQUIRE(n.results.size() == 1);
  CHECK_FALSE(n.results[0].accepted);
  CHECK(n.results[0].directory == normalizePath("/d", kStyle));
  // The system dialog may still be on screen (one that is not modal for the window): until it
  // answers, a new request opens the WidgetBox dialog, not a second system dialog.
  FileDialog* d = n.open({.startDirectory = WB_TEST_TMP_DIR});
  REQUIRE(d != nullptr);
  CHECK(n.asked->starts == 1);
  // The abandoned dialog answers late: dropped, and it does not touch the WidgetBox dialog.
  first(picked({"/late.txt"}));
  n.ctx.update(0);
  CHECK(n.results.size() == 1);
  REQUIRE(dialogsOf(n.win).size() == 1);
  d->reject();
  n.ctx.update(0);
  n.ctx.update(0);
  CHECK(n.results.size() == 2);
  // SDL has called back: the next request is native again.
  CHECK(n.open({}) == nullptr);
  CHECK(n.asked->starts == 2);
  n.asked->finish(PickerAnswer{});
  n.ctx.update(0);
  CHECK(n.results.size() == 3);
  CHECK_FALSE(InputBlockHook::blocked(n.win));
}

TEST_CASE("without wb::App: Escape, then the Context gone, then a late answer from another thread") {
  auto asked = std::make_shared<Asked>();
  auto fs = std::make_shared<sdl3::FileSystem>();  // no Context link: an embedded host
  fs->setNativePicker(std::make_unique<FakePicker>(asked));
  fs->setNativeDialogs(true);
  int calls = 0;
  {
    Context ctx;
    Window& w = ctx.createWindow({});
    REQUIRE(openFileDialog(w, fs, {}, [&](const FileDialogResult&) { ++calls; }) == nullptr);
    ctx.queueEvent(w.id(), KeyEvent{.key = Key::Escape, .down = true});
    ctx.update(0);
    CHECK(calls == 1);
    CHECK_FALSE(InputBlockHook::blocked(w));
  }
  // The abandoned request detached its own link: the late answer finds no Context.
  const auto finish = asked->finish;
  std::thread other([finish] { finish(picked({"/x.txt"})); });
  other.join();
  CHECK(calls == 1);
}

TEST_CASE("an answer through wb::App's own Context link, and one after the App is gone") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  auto asked = std::make_shared<Asked>();
  int calls = 0;
  std::shared_ptr<sdl3::FileSystem> own;
  {
    App app(AppOptions{.headless = true});
    own = std::make_shared<sdl3::FileSystem>();
    own->setContextLink(wb::detail::AppAccess::contextLink(app));
    own->setNativePicker(std::make_unique<FakePicker>(asked));
    own->setNativeDialogs(true);
    REQUIRE(openFileDialog(app.window(), own, {}, [&](const FileDialogResult&) { ++calls; }) == nullptr);
    const auto finish = asked->finish;
    std::thread answering([finish] { finish(PickerAnswer{}); });
    answering.join();
    app.iterate(false);
    CHECK(calls == 1);
    REQUIRE(openFileDialog(app.window(), own, {}, [&](const FileDialogResult&) { ++calls; }) == nullptr);
  }
  const auto finish = asked->finish;
  std::thread late([finish] { finish(picked({"/x.txt"})); });
  late.join();
  CHECK(calls == 1);
}

TEST_CASE("an answer for a destroyed window, from another thread, is dropped") {
  Native n;
  Window& w2 = n.ctx.createWindow({.size{300, 200}});
  REQUIRE(openFileDialog(w2, n.fs, {}, [&](const FileDialogResult& r) { n.results.push_back(r); }) == nullptr);
  const auto finish = n.asked->finish;
  n.ctx.destroyWindow(w2);
  std::thread other([finish] { finish(picked({"/x.txt"})); });
  other.join();
  n.ctx.update(0);
  CHECK(n.results.empty());
}

TEST_CASE("a native answer from another thread reaches done on the UI thread") {
  Native n;
  REQUIRE(n.open({}) == nullptr);
  const std::string path = joinPath(WB_TEST_TMP_DIR, "t.txt", kStyle);
  std::atomic<bool> uiThread{false};
  const std::thread::id ui = std::this_thread::get_id();
  n.results.clear();
  const auto finish = n.asked->finish;
  std::thread other([finish, path] { finish(picked({path})); });
  other.join();
  CHECK(n.results.empty());
  n.ctx.update(0);
  REQUIRE(n.results.size() == 1);
  CHECK(n.results[0].paths == std::vector<std::string>{path});
  uiThread = std::this_thread::get_id() == ui;
  CHECK(uiThread);
}

TEST_CASE("the FileSystem kept by its request: a temporary one still answers") {
  Native n;
  n.fs.reset();
  auto temp = std::make_shared<sdl3::FileSystem>();
  temp->setContextLink(n.link);
  temp->setNativePicker(std::make_unique<FakePicker>(n.asked));
  temp->setNativeDialogs(true);
  const std::weak_ptr<sdl3::FileSystem> gone = temp;
  REQUIRE(openFileDialog(n.win, std::move(temp), {}, [&](const FileDialogResult& r) { n.results.push_back(r); }) ==
          nullptr);
  CHECK_FALSE(gone.expired());
  n.asked->finish(PickerAnswer{});
  n.ctx.update(0);
  CHECK(n.results.size() == 1);
  CHECK(gone.expired());
}

TEST_CASE("a FileSystem destroyed while its native dialog is open drops the answer and frees the window") {
  Native n;
  {
    sdl3::FileSystem local;
    local.setContextLink(n.link);
    local.setNativePicker(std::make_unique<FakePicker>(n.asked));
    local.setNativeDialogs(true);
    REQUIRE(local.showSystemPickerFor(n.win, {}, [&](const FileDialogResult& r) { n.results.push_back(r); }));
    CHECK(InputBlockHook::blocked(n.win));
  }
  n.asked->finish(picked({"/x.txt"}));
  n.ctx.update(0);
  CHECK(n.results.empty());
  CHECK_FALSE(InputBlockHook::blocked(n.win));
}

TEST_CASE("a native dialog without wb::App: the window's own Context, also once it is gone") {
  auto asked = std::make_shared<Asked>();
  auto fs = std::make_shared<sdl3::FileSystem>();  // no Context link: an embedded host
  fs->setNativePicker(std::make_unique<FakePicker>(asked));
  fs->setNativeDialogs(true);
  int calls = 0;
  {
    Context ctx;
    Window& w = ctx.createWindow({});
    REQUIRE(openFileDialog(w, fs, {}, [&](const FileDialogResult&) { ++calls; }) == nullptr);
    asked->finish(PickerAnswer{});
    ctx.update(0);
    CHECK(calls == 1);
    REQUIRE(openFileDialog(w, fs, {}, [&](const FileDialogResult&) { ++calls; }) == nullptr);
  }
  // The Context is gone with the request open: a late answer from any thread goes nowhere.
  const auto finish = asked->finish;
  std::thread other([finish] { finish(picked({"/x.txt"})); });
  other.join();
  CHECK(calls == 1);
}

TEST_CASE("the App gone while a native dialog is open: a late answer is dropped") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  auto asked = std::make_shared<Asked>();
  int calls = 0;
  {
    App app(AppOptions{.headless = true});
    auto fs = std::static_pointer_cast<sdl3::FileSystem>(app.fileSystem());
    fs->setNativePicker(std::make_unique<FakePicker>(asked));
    fs->setNativeDialogs(true);  // a headless App never shows them
    CHECK_FALSE(fs->nativeDialogs());
    CHECK(openFileDialog(app.window(), fs, {.startDirectory = WB_TEST_TMP_DIR},
                         [&](const FileDialogResult&) { ++calls; }) != nullptr);
    CHECK(asked->starts == 0);

    // A FileSystem of its own on the App's window: the parent is the window's SDL window.
    auto own = std::make_shared<sdl3::FileSystem>();
    own->setNativePicker(std::make_unique<FakePicker>(asked));
    own->setNativeDialogs(true);
    REQUIRE(openFileDialog(app.window(), own, {}, [&](const FileDialogResult&) { ++calls; }) == nullptr);
    CHECK(asked->parent == app.platform().sdlWindow(app.window().id()));
    CHECK(asked->parent != nullptr);
  }
  const auto finish = asked->finish;
  std::thread other([finish] { finish(picked({"/x.txt"})); });
  other.join();
  CHECK(calls == 0);
}

TEST_CASE("AppOptions::nativeFileDialogs: headless Apps leave them off") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  App app(AppOptions{.headless = true, .nativeFileDialogs = true});
  CHECK_FALSE(std::static_pointer_cast<sdl3::FileSystem>(app.fileSystem())->nativeDialogs());
}

TEST_CASE("without a fake, the offscreen driver shows no native dialog: the WidgetBox one opens") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  REQUIRE(SDL_InitSubSystem(SDL_INIT_VIDEO));
  {
    Context ctx;
    Window& w = ctx.createWindow({});
    auto fs = std::make_shared<sdl3::FileSystem>();
    fs->setNativeDialogs(true);
    CHECK(openFileDialog(w, fs, {.startDirectory = WB_TEST_TMP_DIR}, [](const FileDialogResult&) {}) != nullptr);
  }
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

TEST_CASE("saving: an added extension that names an existing file asks before replacing it") {
  TempDir dir;
  const std::string existing = dir.file("song.txt");
  Native n;
  FileDialogOptions o;
  o.mode = FileDialogMode::Save;
  o.defaultExtension = "txt";
  const std::string bare = joinPath(dir.path, "song", kStyle);

  // Replace: the path with its extension.
  REQUIRE(n.open(o) == nullptr);
  n.asked->finish(picked({bare}));
  n.ctx.update(0);
  CHECK(n.results.empty());
  std::vector<Dialog*> asking = dialogsOf(n.win);
  REQUIRE(asking.size() == 1);
  CHECK_FALSE(InputBlockHook::blocked(n.win));
  asking[0]->close(Dialog::Accepted);
  n.ctx.update(0);
  REQUIRE(n.results.size() == 1);
  CHECK(n.results[0].accepted);
  CHECK(n.results[0].paths == std::vector<std::string>{existing});

  // Cancel: not accepted.
  REQUIRE(n.open(o) == nullptr);
  n.asked->finish(picked({bare}));
  n.ctx.update(0);
  asking = dialogsOf(n.win);
  REQUIRE(asking.size() == 1);
  asking[0]->close(Dialog::Rejected);
  n.ctx.update(0);
  REQUIRE(n.results.size() == 2);
  CHECK_FALSE(n.results[1].accepted);
  CHECK(n.results[1].paths.empty());

  // The name the user typed already had it: the system asked, WidgetBox does not.
  REQUIRE(n.open(o) == nullptr);
  n.asked->finish(picked({existing}));
  n.ctx.update(0);
  CHECK(dialogsOf(n.win).empty());
  REQUIRE(n.results.size() == 3);
  CHECK(n.results[2].paths == std::vector<std::string>{existing});

  // Without confirmOverwrite, or for a new file: no question either.
  o.confirmOverwrite = false;
  REQUIRE(n.open(o) == nullptr);
  n.asked->finish(picked({bare}));
  n.ctx.update(0);
  CHECK(dialogsOf(n.win).empty());
  REQUIRE(n.results.size() == 4);
  CHECK(n.results[3].paths == std::vector<std::string>{existing});
  o.confirmOverwrite = true;
  REQUIRE(n.open(o) == nullptr);
  n.asked->finish(picked({joinPath(dir.path, "new", kStyle)}));
  n.ctx.update(0);
  CHECK(dialogsOf(n.win).empty());
  REQUIRE(n.results.size() == 5);
  CHECK(n.results[4].paths == std::vector<std::string>{joinPath(dir.path, "new.txt", kStyle)});

  // The window destroyed while the question is open: nothing more.
  Window& w2 = n.ctx.createWindow({.size{600, 400}});
  REQUIRE(openFileDialog(w2, n.fs, o, [&](const FileDialogResult& r) { n.results.push_back(r); }) == nullptr);
  n.asked->finish(picked({bare}));
  n.ctx.update(0);
  REQUIRE(dialogsOf(w2).size() == 1);
  n.ctx.destroyWindow(w2);
  n.ctx.update(0);
  CHECK(n.results.size() == 5);
}

TEST_CASE("the native dialog's window takes no input until the answer") {
  Native n;
  int clicks = 0;
  auto& b = n.win.root().add<Button>("Go");
  b.onClick([&] { ++clicks; });
  n.ctx.update(0);
  const Vec2 at = b.mapToWindow({b.bounds().x + 4, b.bounds().y + 4});
  REQUIRE(n.open({}) == nullptr);
  n.ctx.queueEvent(n.win.id(), PointerEvent{.action = PointerAction::Down, .pos = at});
  n.ctx.queueEvent(n.win.id(), PointerEvent{.action = PointerAction::Up, .pos = at});
  n.ctx.update(0);
  CHECK(clicks == 0);
  n.asked->finish(PickerAnswer{});
  n.ctx.update(0);
  n.ctx.queueEvent(n.win.id(), PointerEvent{.action = PointerAction::Down, .pos = at});
  n.ctx.queueEvent(n.win.id(), PointerEvent{.action = PointerAction::Up, .pos = at});
  n.ctx.update(0);
  CHECK(clicks == 1);
}
