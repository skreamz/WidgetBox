#include <widgetbox/sdl3.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <dirent.h>

#include <cerrno>
#endif

#include <widgetbox/detail/native_dialog.hpp>
#include <widgetbox/file_dialog.hpp>

#include "file_picker.hpp"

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

// Why SDL could not list `dir`, which its message only says in words.
FileError listErrorCode(const std::string& dir) {
#ifdef _WIN32
  SDL_PathInfo info;
  // The reason is in GetLastError() only until SDL words its message, so it is not known here: a
  // folder that is there, or a drive's root (the drive may be empty), gives Other.
  const bool folder = SDL_GetPathInfo(dir.c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY;
  const bool root = pathsEqual(parentPath(dir, PathStyle::Windows), dir, PathStyle::Windows);
  return folder || root ? FileError::Other : FileError::NotFound;
#else
  if (DIR* d = opendir(dir.c_str())) {
    closedir(d);
    return FileError::Other;
  }
  switch (errno) {
    case ENOENT:
    case ENOTDIR: return FileError::NotFound;
    case EACCES:
    case EPERM: return FileError::NoAccess;
    default: return FileError::Other;
  }
#endif
}

void appendTwoDigits(std::string& out, int value) {
  out += static_cast<char>('0' + value / 10 % 10);
  out += static_cast<char>('0' + value % 10);
}

}  // namespace

std::vector<FilePlace> phonePlaces(const char* documentsDir, const char* cacheDir) {
  std::vector<FilePlace> out;
  struct Place {
    const char* label;
    const char* dir;
    PlaceKind kind;
  };
  const Place places[] = {{"Documents", documentsDir, PlaceKind::Documents}, {"Cache", cacheDir, PlaceKind::Cache}};
  for (const auto& [label, dir, kind] : places) {
    if (!dir || !*dir) continue;
    std::string path(dir);
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    out.push_back({label, std::move(path), kind});
  }
  return out;
}

FileSystem::FileSystem() : picker_(detail::makeSystemPicker()) {}

FileSystem::~FileSystem() = default;

PathStyle FileSystem::pathStyle() const { return nativePathStyle(); }

std::vector<FilePlace> FileSystem::places() {
  const PathStyle style = pathStyle();
#if defined(SDL_PLATFORM_ANDROID)
  std::vector<FilePlace> out = phonePlaces(SDL_GetAndroidInternalStoragePath(), SDL_GetAndroidCachePath());
#elif defined(SDL_PLATFORM_IOS)
  // The sandbox's Library/Caches, under its home: SDL_GetPrefPath would create its own
  // org/app folders under Library/Application Support just to be asked.
  std::string caches;
  if (const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME); home && *home) {
    caches = home;
    if (caches.back() != '/') caches += '/';
    caches += "Library/Caches";
  }
  std::vector<FilePlace> out = phonePlaces(SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS), caches.c_str());
#else
  std::vector<FilePlace> out;
#endif
  const std::size_t phoneCount = out.size();
  // A user folder that repeats a phone place (iOS's Documents) is listed once.
  const auto isPhonePlace = [&out, phoneCount](const std::string& path) {
    for (std::size_t i = 0; i < phoneCount; ++i)
      if (out[i].path == path) return true;
    return false;
  };
  struct UserFolder {
    SDL_Folder folder;
    const char* label;
    PlaceKind kind;
  };
  const UserFolder folders[] = {
    {SDL_FOLDER_HOME, "Home", PlaceKind::Home},
    {SDL_FOLDER_DESKTOP, "Desktop", PlaceKind::Desktop},
    {SDL_FOLDER_DOCUMENTS, "Documents", PlaceKind::Documents},
    {SDL_FOLDER_DOWNLOADS, "Downloads", PlaceKind::Downloads},
  };
  for (const auto& [folder, label, kind] : folders) {
    const char* path = SDL_GetUserFolder(folder);
    if (!path || !*path) continue;
    std::string normalized = normalizePath(path, style);
    if (isPhonePlace(normalized)) continue;
    out.push_back({label, std::move(normalized), kind});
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
    listing.code = dir.empty() ? FileError::Other : listErrorCode(dir);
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

bool FileSystem::showSystemPicker(const FileDialogOptions& options,
                                  std::function<void(const FileDialogResult&)> done) {
  if (!picker_ || *open_ || link_.expired()) return false;
  // The answer may come on any thread, after this FileSystem is gone: it holds only the weak
  // token, the open flag and `done`. Only the first call of `finish`, or of any copy of it,
  // answers: `fired` is shared by every copy, so `done` runs at most once.
  auto finish = [link = link_, open = open_, onDone = std::move(done),
                 fired = std::make_shared<std::atomic<bool>>(false)](FileDialogResult result) mutable {
    if (fired->exchange(true)) return;
    const std::shared_ptr<detail::ContextLink> target = link.lock();
    if (!target) return;
    target->post([flag = std::move(open), callback = std::move(onDone), answer = std::move(result)] {
      if (flag) *flag = false;
      if (callback) callback(answer);
    });
  };
  if (!picker_->start(options, std::move(finish))) return false;
  *open_ = true;  // a `finish` called inside start() only posts: the answer clears it later
  return true;
}

// One native dialog, owned by its window's input block (so it goes with the window, on the UI
// thread). The picker's answer holds it weakly.
struct FileSystem::NativeRequest {
  Window* window = nullptr;
  FileDialogOptions options;
  std::function<void(const FileDialogResult&)> done;
  std::shared_ptr<FileSystem> keep;  // a shared FileSystem lives until the answer
  FileSystem* fs = nullptr;  // valid while fsAlive is
  std::weak_ptr<char> fsAlive;
  // A Context of its own to answer through (no wb::App link for the window's Context). Detached
  // when the request goes, so a late answer finds no Context (also after an Escape, when SDL has
  // not called back).
  std::shared_ptr<detail::ContextLink> ownLink;
  bool answered = false;
  // The FileSystem's "SDL has not called back yet" serial, and this request's serial in it.
  std::shared_ptr<std::atomic<std::uint64_t>> awaiting;
  std::uint64_t serial = 0;
  // Clears the FileSystem's awaiting serial if it is still this request's.
  void notAwaited() const {
    std::uint64_t mine = serial;
    awaiting->compare_exchange_strong(mine, 0);
  }

  NativeRequest() = default;
  NativeRequest(const NativeRequest&) = delete;
  NativeRequest& operator=(const NativeRequest&) = delete;
  ~NativeRequest() {
    if (ownLink) ownLink->detach();
#if defined(SDL_PLATFORM_MACOS)
    // The dialog was a sheet of the window that is going: it goes too, and SDL never calls back
    // for an aborted sheet. (A Linux portal dialog stays on screen: there the flag waits.)
    if (!answered && awaiting) notAwaited();
#endif
  }
};

namespace {

FileDialogResult notAccepted(const FileDialogOptions& o, PathStyle style) {
  FileDialogResult r;
  r.filterIndex = o.filters.empty() ? 0 : std::min(o.filterIndex, o.filters.size() - 1);
  if (!o.startDirectory.empty()) r.directory = normalizePath(o.startDirectory, style);
  return r;
}

}  // namespace

void FileSystem::setNativeDialogs(bool on) {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
  (void)on;
#else
  native_ = on && !nativeForbidden_;
#endif
}

void FileSystem::forbidNativeDialogs() {
  nativeForbidden_ = true;
  native_ = false;
}

void FileSystem::setNativePicker(std::unique_ptr<detail::PickerImpl> picker) { nativePicker_ = std::move(picker); }

bool FileSystem::showSystemPickerFor(Window& window, const FileDialogOptions& options,
                                     std::function<void(const FileDialogResult&)> done) {
  if (!native_) return showSystemPicker(options, std::move(done));
  Context& ctx = window.context();
  const PathStyle style = pathStyle();
  // One at a time: the second answers not accepted, through the Context, while its window lives.
  const auto open = nativeOpen_.lock();
  // SDL has not called back for a request whose window is gone (an orphan): its dialog may still
  // be on screen (a Linux portal does not close with its parent), so no second one opens. The
  // WidgetBox dialog does; the orphan's late answer is dropped and clears the flag.
  if (!(open && !open->answered) && awaiting_->load() != 0) return false;
  if (open && !open->answered) {
    ctx.post([&ctx, id = window.id(), onDone = std::move(done), r = notAccepted(options, style)] {
      for (Window* w : ctx.windows())
        if (w->id() == id) {
          if (onDone) onDone(r);
          return;
        }
    });
    return true;
  }
  std::unique_ptr<detail::PickerImpl> made;
  detail::PickerImpl* picker = nativePicker_.get();
  if (!picker) {
    made = detail::makeNativePicker();
    picker = made.get();
  }
  if (!picker) return false;  // no system dialog here: the WidgetBox dialog opens

  auto request = std::make_shared<NativeRequest>();
  request->window = &window;
  request->options = options;
  request->done = std::move(done);
  request->keep = weak_from_this().lock();
  request->fs = this;
  request->fsAlive = alive_;
  request->awaiting = awaiting_;
  request->serial = ++nextSerial_;
  std::shared_ptr<detail::ContextLink> link = link_.lock();
  if (!link || !link->postsTo(ctx)) link = request->ownLink = std::make_shared<detail::ContextLink>(ctx);

  // The answer may come on any thread, after the window, this FileSystem or the Context is gone:
  // it holds the request and the link weakly. Only the first call of any copy answers.
  auto finish = [weakRequest = std::weak_ptr<NativeRequest>(request), weakLink = std::weak_ptr<detail::ContextLink>(link),
                 awaiting = awaiting_, serial = request->serial,
                 fired = std::make_shared<std::atomic<bool>>(false)](detail::PickerAnswer answer) {
    if (fired->exchange(true)) return;
    std::uint64_t mine = serial;  // SDL has called back: the next request may open a dialog
    awaiting->compare_exchange_strong(mine, 0);
    const std::shared_ptr<detail::ContextLink> target = weakLink.lock();
    if (!target) return;
    target->post([weakRequest, a = std::move(answer)]() mutable {
      if (const std::shared_ptr<NativeRequest> r = weakRequest.lock()) answerNative(r, std::move(a));
    });
  };
  SDL_Window* parent = nullptr;
  if (auto* platform = dynamic_cast<Platform*>(ctx.platform())) parent = platform->sdlWindow(window.id());
  picker->setParent(parent);
  awaiting_->store(request->serial);
  const bool taken = picker->start(options, std::move(finish));
  picker->setParent(nullptr);
  if (!taken) {
    request->notAwaited();
    return false;
  }
  nativeOpen_ = request;
  // The request now lives as long as the block. Escape in the window abandons it: the way out of
  // a system dialog that never answers (a portal that crashed).
  wb::detail::InputBlockHook::block(window, request, [weakRequest = std::weak_ptr<NativeRequest>(request)] {
    if (const std::shared_ptr<NativeRequest> r = weakRequest.lock()) abandonNative(r);
  });
  return true;
}

void FileSystem::abandonNative(const std::shared_ptr<NativeRequest>& request) {
  NativeRequest& r = *request;
  if (r.answered) return;
  r.answered = true;
  // SDL has not called back and its dialog may still show (one not modal for the window): the
  // flag stays until it does, so the next request opens the WidgetBox dialog, not a second one.
  wb::detail::InputBlockHook::release(*r.window, request.get());
  const std::shared_ptr<FileSystem> keep = std::move(r.keep);
  if (r.fsAlive.expired()) return;
  const std::function<void(const FileDialogResult&)> done = std::move(r.done);
  if (done) done(notAccepted(r.options, nativePathStyle()));
}

void FileSystem::answerNative(const std::shared_ptr<NativeRequest>& request, detail::PickerAnswer answer) {
  NativeRequest& r = *request;
  if (r.answered) return;
  r.answered = true;
  Window& w = *r.window;
  // The request is held here until the end: release() gives up the window's reference.
  wb::detail::InputBlockHook::release(w, request.get());
  const std::shared_ptr<FileSystem> keep = std::move(r.keep);
  if (r.fsAlive.expired()) return;  // a FileSystem that was not shared is gone
  std::function<void(const FileDialogResult&)> done = std::move(r.done);
  const FileDialogOptions& o = r.options;
  const PathStyle style = nativePathStyle();
  if (answer.failed) {
    // No dialog, or a broken one: the WidgetBox dialog, with a file system of its own (this one
    // would ask the system again).
    openFileDialog(w, std::make_shared<FileSystem>(), o, std::move(done));
    return;
  }
  FileDialogResult result = notAccepted(o, style);
  if (answer.filterIndex < o.filters.size()) result.filterIndex = answer.filterIndex;
  if (answer.accepted && !answer.paths.empty()) {
    result.accepted = true;
    for (const std::string& p : answer.paths) result.paths.push_back(normalizePath(p, style));
    result.directory = parentPath(result.paths.front(), style);
  }
  if (result.accepted && o.mode == FileDialogMode::Save) {
    std::string& path = result.paths.front();
    std::string named = wb::detail::withSaveExtension(path, o, result.filterIndex, style);
    if (named != path) {
      const std::optional<FileInfo> there = r.fs->stat(named);
      path = std::move(named);
      if (there && there->kind != FileKind::Directory && o.confirmOverwrite) {
        // The system asked about the name without the extension only.
        wb::detail::askReplace(w, path, style, [onDone = std::move(done), result](bool replace) mutable {
          if (!replace) {
            result.accepted = false;
            result.paths.clear();
          }
          if (onDone) onDone(result);
        });
        return;
      }
    }
  }
  if (done) done(result);
}

void FileSystem::setContextLink(std::weak_ptr<detail::ContextLink> link) { link_ = std::move(link); }

void FileSystem::setSystemPicker(std::unique_ptr<detail::PickerImpl> picker) { picker_ = std::move(picker); }

}  // namespace wb::sdl3
