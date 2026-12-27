// wb::sdl3::FileSystem over a temporary folder beside the test binary (under SDL_GetBasePath()),
// removed at the end through SDL. Nothing is written to the user's own folders.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>  // chmod
#endif

#include <widgetbox/app.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/sdl3.hpp>

#include "file_picker.hpp"

using namespace wb;

namespace {

struct OffscreenVideo {
  OffscreenVideo() { set(); }
  ~OffscreenVideo() { set(); }
  OffscreenVideo(const OffscreenVideo&) = delete;
  OffscreenVideo& operator=(const OffscreenVideo&) = delete;
  static void set() { SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen"); }
};

// Removes `path` and everything under it through SDL (SDL_RemovePath is not recursive): the
// children first, then the folder. SDL_GetPathInfo follows symbolic links, so this would recurse
// through one; the tests create none.
void removeTree(const std::string& path) {
  SDL_PathInfo info{};
  if (!SDL_GetPathInfo(path.c_str(), &info)) return;
  if (info.type == SDL_PATHTYPE_DIRECTORY) {
    std::vector<std::string> children;
    SDL_EnumerateDirectory(
        path.c_str(),
        [](void* user, const char*, const char* name) {
          static_cast<std::vector<std::string>*>(user)->emplace_back(name);
          return SDL_ENUM_CONTINUE;
        },
        &children);
    for (const auto& child : children) removeTree(path + "/" + child);
  }
  SDL_RemovePath(path.c_str());
}

// A fresh temporary folder under SDL_GetBasePath(), removed (with its contents) by the destructor.
class TempFolder {
public:
  TempFolder() {
    const char* base = SDL_GetBasePath();
    REQUIRE(base != nullptr);
    std::string b = base;
    if (!b.empty() && b.back() == '/') b.pop_back();
    // Wall-clock and monotonic nanoseconds: unique across parallel test processes.
    SDL_Time now = 0;
    SDL_GetCurrentTime(&now);
    path_ = b + "/wb_fs_test_" + std::to_string(now) + "_" + std::to_string(SDL_GetTicksNS());
    SDL_PathInfo existing{};
    REQUIRE_FALSE(SDL_GetPathInfo(path_.c_str(), &existing));
    REQUIRE(SDL_CreateDirectory(path_.c_str()));
  }
  ~TempFolder() { removeTree(path_); }
  TempFolder(const TempFolder&) = delete;
  TempFolder& operator=(const TempFolder&) = delete;
  const std::string& path() const { return path_; }
  std::string operator/(const std::string& name) const { return path_ + "/" + name; }

private:
  std::string path_;
};

DirectoryListing listNow(wb::FileSystem& fs, const std::string& path) {
  std::optional<DirectoryListing> out;
  int calls = 0;
  fs.listDirectory(path, [&](DirectoryListing l) {
    ++calls;
    out = std::move(l);
  });
  CHECK(calls == 1);
  REQUIRE(out.has_value());
  return *out;
}

const FileInfo* findEntry(const DirectoryListing& listing, const std::string& name) {
  for (const auto& e : listing.entries)
    if (e.name == name) return &e;
  return nullptr;
}

std::int64_t floorSeconds(SDL_Time ns) {
  std::int64_t s = ns / SDL_NS_PER_SECOND;
  if (ns % SDL_NS_PER_SECOND < 0) --s;
  return s;
}

// "YYYY-MM-DD HH:MM": digits with '-', ' ' and ':' in their places.
bool hasTimeShape(const std::string& text) {
  if (text.size() != 16) return false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    const bool ok = i == 4 || i == 7 ? c == '-' : i == 10 ? c == ' ' : i == 13 ? c == ':' : c >= '0' && c <= '9';
    if (!ok) return false;
  }
  return true;
}

}  // namespace

TEST_CASE("the SDL file system lists files and folders with sizes and times") {
  TempFolder tmp;
  REQUIRE(SDL_SaveFile((tmp / "abc.txt").c_str(), "xyz", 3));
  REQUIRE(SDL_CreateDirectory((tmp / "sub").c_str()));
  REQUIRE(SDL_SaveFile((tmp / ".dot").c_str(), "", 0));
  sdl3::FileSystem fs;
  CHECK(fs.pathStyle() == nativePathStyle());
  const auto listing = listNow(fs, tmp.path());
  CHECK(listing.ok);
  CHECK(listing.error.empty());
  CHECK(listing.entries.size() == 3);
  const auto* file = findEntry(listing, "abc.txt");
  REQUIRE(file != nullptr);
  CHECK(file->kind == FileKind::File);
  CHECK(file->size == 3);
  CHECK_FALSE(file->hidden);
  REQUIRE(file->modified.has_value());
  SDL_PathInfo info{};
  REQUIRE(SDL_GetPathInfo((tmp / "abc.txt").c_str(), &info));
  CHECK(*file->modified == floorSeconds(info.modify_time));
  const auto* sub = findEntry(listing, "sub");
  REQUIRE(sub != nullptr);
  CHECK(sub->kind == FileKind::Directory);
  const auto* dot = findEntry(listing, ".dot");
  REQUIRE(dot != nullptr);
  CHECK(dot->hidden);
  CHECK(hasTimeShape(fs.formatTime(*file->modified)));
}

TEST_CASE("the SDL formatTime writes local time and falls back to UTC out of range") {
  sdl3::FileSystem fs;
  CHECK(hasTimeShape(fs.formatTime(0)));
  CHECK(hasTimeShape(fs.formatTime(1700000000)));
  const std::int64_t extremes[] = {INT64_MAX, INT64_MIN};
  for (const std::int64_t t : extremes) {
    const std::string text = fs.formatTime(t);
    CHECK_FALSE(text.empty());
    CHECK(text == fs.wb::FileSystem::formatTime(t));
  }
}

TEST_CASE("stat answers a file, a folder and a missing path") {
  TempFolder tmp;
  REQUIRE(SDL_SaveFile((tmp / "f.bin").c_str(), "12345", 5));
  sdl3::FileSystem fs;
  const auto file = fs.stat(tmp / "f.bin");
  REQUIRE(file.has_value());
  CHECK(file->name == "f.bin");
  CHECK(file->kind == FileKind::File);
  CHECK(file->size == 5);
  CHECK(file->modified.has_value());
  const auto folder = fs.stat(tmp.path());
  REQUIRE(folder.has_value());
  CHECK(folder->kind == FileKind::Directory);
  CHECK_FALSE(fs.stat(tmp / "missing").has_value());
}

TEST_CASE("places include the home folder and a root") {
  sdl3::FileSystem fs;
  const auto places = fs.places();
  REQUIRE_FALSE(places.empty());
  bool anyDirectory = false;
  bool anyRoot = false;
  for (const auto& p : places) {
    CHECK_FALSE(p.label.empty());
    CHECK_FALSE(p.path.empty());
    const auto info = fs.stat(p.path);
    if (info && info->kind == FileKind::Directory) anyDirectory = true;
#ifndef _WIN32
    if (p.path == "/") anyRoot = true;
#else
    if (p.path.size() == 3 && p.path[1] == ':') anyRoot = true;
#endif
  }
  CHECK(anyDirectory);
  CHECK(anyRoot);
}

TEST_CASE("listing a file or a missing folder fails with SDL's message") {
  TempFolder tmp;
  REQUIRE(SDL_SaveFile((tmp / "plain.txt").c_str(), "a", 1));
  sdl3::FileSystem fs;
  const auto onFile = listNow(fs, tmp / "plain.txt");
  CHECK_FALSE(onFile.ok);
  CHECK_FALSE(onFile.error.empty());
  CHECK(onFile.entries.empty());
  const auto missing = listNow(fs, tmp / "nope");
  CHECK_FALSE(missing.ok);
  CHECK_FALSE(missing.error.empty());
}

TEST_CASE("a listing that fails says why by code") {
  TempFolder tmp;
  REQUIRE(SDL_SaveFile((tmp / "plain.txt").c_str(), "a", 1));
  sdl3::FileSystem fs;
  CHECK(listNow(fs, tmp / "plain.txt").code == wb::FileError::NotFound);
  CHECK(listNow(fs, tmp / "nope").code == wb::FileError::NotFound);
  CHECK(listNow(fs, "").code == wb::FileError::Other);
  CHECK(listNow(fs, tmp.path()).code == wb::FileError::NoError);
#ifndef _WIN32
  const std::string locked = tmp / "locked";
  REQUIRE(SDL_CreateDirectory(locked.c_str()));
  REQUIRE(chmod(locked.c_str(), 0) == 0);
  const auto answer = listNow(fs, locked);
  CHECK(chmod(locked.c_str(), 0700) == 0);
  if (!answer.ok) {  // root may list it all the same
    CHECK(answer.code == wb::FileError::NoAccess);
    CHECK_FALSE(answer.error.empty());
  }
#endif
}

TEST_CASE("places say which folder they are") {
  const auto phone = sdl3::phonePlaces("/d", "/c");
  REQUIRE(phone.size() == 2);
  CHECK(phone[0].kind == wb::PlaceKind::Documents);
  CHECK(phone[1].kind == wb::PlaceKind::Cache);
  for (const auto& p : sdl3::FileSystem().places()) {
    CAPTURE(p.label);
    const wb::PlaceKind expected = p.label == "Home"        ? wb::PlaceKind::Home
                                   : p.label == "Desktop"   ? wb::PlaceKind::Desktop
                                   : p.label == "Documents" ? wb::PlaceKind::Documents
                                   : p.label == "Downloads" ? wb::PlaceKind::Downloads
                                   : p.label == "Cache"     ? wb::PlaceKind::Cache
                                                            : wb::PlaceKind::Custom;
    CHECK(p.kind == expected);
  }
}

TEST_CASE("makeDirectory creates a folder") {
  TempFolder tmp;
  sdl3::FileSystem fs;
  CHECK(fs.makeDirectory(tmp / "made"));
  const auto info = fs.stat(tmp / "made");
  REQUIRE(info.has_value());
  CHECK(info->kind == FileKind::Directory);
  REQUIRE(SDL_SaveFile((tmp / "file").c_str(), "a", 1));
  CHECK_FALSE(fs.makeDirectory(tmp / "file"));
}

TEST_CASE("App::fileSystem returns one shared instance") {
  OffscreenVideo offscreen;
  App app(AppOptions{.headless = true});
  const std::shared_ptr<wb::FileSystem> a = app.fileSystem();
  const std::shared_ptr<wb::FileSystem> b = app.fileSystem();
  REQUIRE(a != nullptr);
  CHECK(a == b);
  CHECK(dynamic_cast<sdl3::FileSystem*>(a.get()) != nullptr);
}

TEST_CASE("phonePlaces lists Documents and Cache and skips missing ones") {
  const auto both = sdl3::phonePlaces("/data/app/files/", "/data/app/cache");
  REQUIRE(both.size() == 2);
  CHECK(both[0].label == "Documents");
  CHECK(both[0].path == "/data/app/files");
  CHECK(both[1].label == "Cache");
  CHECK(both[1].path == "/data/app/cache");

  const auto noDocs = sdl3::phonePlaces(nullptr, "/c//");
  REQUIRE(noDocs.size() == 1);
  CHECK(noDocs[0].label == "Cache");
  CHECK(noDocs[0].path == "/c");

  const auto noCache = sdl3::phonePlaces("/d", "");
  REQUIRE(noCache.size() == 1);
  CHECK(noCache[0].label == "Documents");
  CHECK(noCache[0].path == "/d");

  CHECK(sdl3::phonePlaces("", nullptr).empty());
  // The root keeps its slash.
  const auto root = sdl3::phonePlaces("/", nullptr);
  REQUIRE(root.size() == 1);
  CHECK(root[0].path == "/");
}

TEST_CASE("pickerExtensions takes the selected filter's extensions") {
  const std::vector<FileFilter> filters{
    {"Images", {"*.PNG", "*.jpg", "*.tar.gz"}},
    {"All files", {"*"}},
    {"Everything", {"*.*"}},
    {"No patterns", {}},
    {"Odd", {"readme", "*.", "*.txt"}},
  };
  CHECK(sdl3::pickerExtensions(filters, 0) == std::vector<std::string>{"png", "jpg", "tar.gz"});
  CHECK(sdl3::pickerExtensions(filters, 1).empty());
  CHECK(sdl3::pickerExtensions(filters, 2).empty());
  CHECK(sdl3::pickerExtensions(filters, 3).empty());
  // A pattern that names no extension is skipped.
  CHECK(sdl3::pickerExtensions(filters, 4) == std::vector<std::string>{"txt"});
  // Out of range, or no filters: any type.
  CHECK(sdl3::pickerExtensions(filters, 5).empty());
  CHECK(sdl3::pickerExtensions({}, 0).empty());
}

TEST_CASE("sdlFilterPattern joins the patterns") {
  CHECK(sdl3::sdlFilterPattern({"Images", {"*.png", "*.JPG"}}) == "png;jpg");
  CHECK(sdl3::sdlFilterPattern({"One", {"*.txt"}}) == "txt");
  CHECK(sdl3::sdlFilterPattern({"All", {"*"}}) == "*");
  CHECK(sdl3::sdlFilterPattern({"All", {"*.*"}}) == "*");
  CHECK(sdl3::sdlFilterPattern({"None", {}}) == "*");
}

namespace {

// A picker that takes every request and holds it until the test finishes it.
struct HeldPicker final : sdl3::detail::PickerImpl {
  struct State {
    int starts = 0;
    FileDialogOptions options;
    Finish finish;
  };
  std::shared_ptr<State> state = std::make_shared<State>();
  bool start(const FileDialogOptions& options, Finish finish) override {
    ++state->starts;
    state->options = options;
    state->finish = std::move(finish);
    return true;
  }
};

}  // namespace

TEST_CASE("the desktop FileSystem declines the system picker") {
  OffscreenVideo offscreen;
  App app(AppOptions{.headless = true});
  int calls = 0;
  CHECK_FALSE(app.fileSystem()->showSystemPicker({}, [&](const FileDialogResult&) { ++calls; }));
  app.context().update(0);
  CHECK(calls == 0);
  // Without a Context to answer through, even a taking picker is not asked.
  sdl3::FileSystem bare;
  auto held = std::make_unique<HeldPicker>();
  const auto state = held->state;
  bare.setSystemPicker(std::move(held));
  CHECK_FALSE(bare.showSystemPicker({}, [&](const FileDialogResult&) { ++calls; }));
  CHECK(state->starts == 0);
}

TEST_CASE("a second picker request while one is open returns false") {
  Context ctx;
  auto link = std::make_shared<sdl3::detail::ContextLink>(ctx);
  sdl3::FileSystem fs;
  fs.setContextLink(link);
  auto held = std::make_unique<HeldPicker>();
  const auto state = held->state;
  fs.setSystemPicker(std::move(held));

  int calls = 0;
  FileDialogResult got;
  const auto done = [&](const FileDialogResult& r) {
    ++calls;
    got = r;
  };
  FileDialogOptions options;
  options.title = "Pick";
  REQUIRE(fs.showSystemPicker(options, done));
  CHECK(state->starts == 1);
  CHECK(state->options.title == "Pick");
  CHECK_FALSE(fs.showSystemPicker(options, done));
  CHECK(state->starts == 1);

  // The answer comes through Context::post: not before the next update.
  state->finish(FileDialogResult{.accepted = true, .paths = {"/a.txt"}, .filterIndex = 0, .directory = "/"});
  CHECK(calls == 0);
  CHECK_FALSE(fs.showSystemPicker(options, done));
  ctx.update(0);
  CHECK(calls == 1);
  CHECK(got.accepted);
  CHECK(got.paths == std::vector<std::string>{"/a.txt"});
  ctx.update(0);
  CHECK(calls == 1);

  // Answered: the next request is taken again.
  CHECK(fs.showSystemPicker(options, done));
  CHECK(state->starts == 2);
}

TEST_CASE("done never runs after the FileSystem's Context is destroyed") {
  auto ctx = std::make_unique<Context>();
  auto link = std::make_shared<sdl3::detail::ContextLink>(*ctx);
  auto fs = std::make_shared<sdl3::FileSystem>();
  fs->setContextLink(link);
  auto held = std::make_unique<HeldPicker>();
  const auto state = held->state;
  fs->setSystemPicker(std::move(held));
  int calls = 0;
  REQUIRE(fs->showSystemPicker({}, [&](const FileDialogResult&) { ++calls; }));

  // As wb::App does: the link is detached before the Context goes.
  link->detach();
  ctx.reset();
  state->finish(FileDialogResult{.accepted = true, .paths = {"/late.txt"}});
  CHECK(calls == 0);

  // The token itself gone (and the FileSystem too): still dropped.
  auto ctx2 = std::make_unique<Context>();
  auto link2 = std::make_shared<sdl3::detail::ContextLink>(*ctx2);
  auto fs2 = std::make_shared<sdl3::FileSystem>();
  fs2->setContextLink(link2);
  auto held2 = std::make_unique<HeldPicker>();
  const auto state2 = held2->state;
  fs2->setSystemPicker(std::move(held2));
  REQUIRE(fs2->showSystemPicker({}, [&](const FileDialogResult&) { ++calls; }));
  fs2.reset();
  link2.reset();
  state2->finish(FileDialogResult{});
  ctx2->update(0);
  CHECK(calls == 0);
}

TEST_CASE("an answer delivered after the FileSystem is gone still reaches done") {
  Context ctx;
  auto link = std::make_shared<sdl3::detail::ContextLink>(ctx);
  auto fs = std::make_shared<sdl3::FileSystem>();
  fs->setContextLink(link);
  auto held = std::make_unique<HeldPicker>();
  const auto state = held->state;
  fs->setSystemPicker(std::move(held));
  int calls = 0;
  REQUIRE(fs->showSystemPicker({}, [&](const FileDialogResult& r) {
    ++calls;
    CHECK_FALSE(r.accepted);
  }));
  fs.reset();
  state->finish(FileDialogResult{});
  ctx.update(0);
  CHECK(calls == 1);
}

TEST_CASE("a picker that finishes twice runs done once") {
  Context ctx;
  auto link = std::make_shared<sdl3::detail::ContextLink>(ctx);
  sdl3::FileSystem fs;
  fs.setContextLink(link);
  auto held = std::make_unique<HeldPicker>();
  const auto state = held->state;
  fs.setSystemPicker(std::move(held));
  int calls = 0;
  const auto done = [&](const FileDialogResult&) { ++calls; };

  // The same Finish called twice.
  REQUIRE(fs.showSystemPicker({}, done));
  state->finish(FileDialogResult{.accepted = true});
  state->finish(FileDialogResult{});
  ctx.update(0);
  ctx.update(0);
  CHECK(calls == 1);

  // A copy of Finish called from another thread while the original is called here.
  REQUIRE(fs.showSystemPicker({}, done));
  const sdl3::detail::PickerImpl::Finish copy = state->finish;
  std::thread other([copy] { copy(FileDialogResult{}); });
  state->finish(FileDialogResult{});
  other.join();
  ctx.update(0);
  ctx.update(0);
  CHECK(calls == 2);
  // Answered once: the next request is taken.
  CHECK(fs.showSystemPicker({}, done));
}
