#include <widgetbox/sdl3.hpp>

#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace wb::sdl3 {

namespace {

// SDL_Time (nanoseconds) to Unix seconds, floored (integer arithmetic; negative times floor).
std::int64_t toUnixSeconds(SDL_Time ns) {
  std::int64_t s = ns / SDL_NS_PER_SECOND;
  if (ns % SDL_NS_PER_SECOND < 0) --s;
  return s;
}

FileKind kindOf(SDL_PathType type) {
  switch (type) {
    case SDL_PATHTYPE_FILE: return FileKind::File;
    case SDL_PATHTYPE_DIRECTORY: return FileKind::Directory;
    default: return FileKind::Other;
  }
}

void fill(FileInfo& info, const SDL_PathInfo& pathInfo) {
  info.kind = kindOf(pathInfo.type);
  info.size = pathInfo.size;
  info.modified = toUnixSeconds(pathInfo.modify_time);
}

bool isHiddenName(std::string_view name) { return !name.empty() && name.front() == '.'; }

void appendTwoDigits(std::string& out, int value) {
  out += static_cast<char>('0' + value / 10 % 10);
  out += static_cast<char>('0' + value % 10);
}

}  // namespace

PathStyle FileSystem::pathStyle() const { return nativePathStyle(); }

std::vector<FilePlace> FileSystem::places() {
  const PathStyle style = pathStyle();
  std::vector<FilePlace> out;
  const std::pair<SDL_Folder, const char*> folders[] = {
    {SDL_FOLDER_HOME, "Home"},
    {SDL_FOLDER_DESKTOP, "Desktop"},
    {SDL_FOLDER_DOCUMENTS, "Documents"},
    {SDL_FOLDER_DOWNLOADS, "Downloads"},
  };
  for (const auto& [folder, label] : folders) {
    const char* path = SDL_GetUserFolder(folder);
    if (!path || !*path) continue;
    out.push_back({label, normalizePath(path, style)});
  }
#ifdef _WIN32
  // C to Z: A and B are skipped so that no floppy drive is probed.
  for (char letter = 'C'; letter <= 'Z'; ++letter) {
    const std::string root = std::string(1, letter) + ":\\";
    SDL_PathInfo info;
    if (SDL_GetPathInfo(root.c_str(), &info)) out.push_back({std::string(1, letter) + ":", root});
  }
#else
  out.push_back({"/", "/"});
#endif
  return out;
}

std::optional<FileInfo> FileSystem::stat(std::string_view path) {
  const std::string p(path);
  SDL_PathInfo pathInfo;
  if (p.empty() || !SDL_GetPathInfo(p.c_str(), &pathInfo)) return std::nullopt;
  FileInfo info;
  info.name = std::string(fileName(normalizePath(p, pathStyle()), pathStyle()));
  fill(info, pathInfo);
  info.hidden = isHiddenName(info.name);
  return info;
}

void FileSystem::listDirectory(std::string_view path, std::function<void(DirectoryListing)> done) {
  const std::string dir(path);
  DirectoryListing listing;
  std::vector<std::string> names;
  const bool enumerated = !dir.empty() && SDL_EnumerateDirectory(
    dir.c_str(),
    [](void* user, const char*, const char* name) {
      static_cast<std::vector<std::string>*>(user)->emplace_back(name);
      return SDL_ENUM_CONTINUE;
    },
    &names);
  if (!enumerated) {
    listing.error = dir.empty() ? std::string() : std::string(SDL_GetError());
    if (listing.error.empty()) listing.error = "Cannot list the folder: " + dir;
  } else {
    listing.ok = true;
    listing.entries.reserve(names.size());
    const PathStyle style = pathStyle();
    for (auto& name : names) {
      FileInfo info;
      SDL_PathInfo pathInfo;
      if (SDL_GetPathInfo(joinPath(dir, name, style).c_str(), &pathInfo))
        fill(info, pathInfo);
      else
        info.kind = FileKind::Other;
      info.hidden = isHiddenName(name);
      info.name = std::move(name);
      listing.entries.push_back(std::move(info));
    }
  }
  if (done) done(std::move(listing));
}

bool FileSystem::makeDirectory(std::string_view path) {
  const std::string p(path);
  if (p.empty()) return false;
  SDL_PathInfo info;
  if (SDL_GetPathInfo(p.c_str(), &info)) return info.type == SDL_PATHTYPE_DIRECTORY;
  if (!SDL_CreateDirectory(p.c_str())) return false;
  return SDL_GetPathInfo(p.c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}

std::string FileSystem::formatTime(std::int64_t unixSeconds) const {
  constexpr std::int64_t kLimit = std::numeric_limits<std::int64_t>::max() / SDL_NS_PER_SECOND;
  SDL_DateTime dt;
  if (unixSeconds > kLimit || unixSeconds < -kLimit ||
    !SDL_TimeToDateTime(static_cast<SDL_Time>(unixSeconds) * SDL_NS_PER_SECOND, &dt, true) || dt.year < 0 ||
    dt.year > 9999)
    return wb::FileSystem::formatTime(unixSeconds);
  std::string out;
  appendTwoDigits(out, dt.year / 100);
  appendTwoDigits(out, dt.year % 100);
  out += '-';
  appendTwoDigits(out, dt.month);
  out += '-';
  appendTwoDigits(out, dt.day);
  out += ' ';
  appendTwoDigits(out, dt.hour);
  out += ':';
  appendTwoDigits(out, dt.minute);
  return out;
}

}  // namespace wb::sdl3
