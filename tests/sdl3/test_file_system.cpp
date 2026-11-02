// wb::sdl3::FileSystem over a temporary folder beside the test binary (under SDL_GetBasePath()),
// removed at the end through SDL. Nothing is written to the user's own folders.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/sdl3.hpp>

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
