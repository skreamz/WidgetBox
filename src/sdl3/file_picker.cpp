#include "file_picker.hpp"

#include <SDL3/SDL.h>

#include <string>
#include <utility>

#include "widgetbox/context.hpp"
#include "widgetbox/path.hpp"
#if defined(SDL_PLATFORM_IOS) && WB_SDL3_HAS_NATIVE
#include "widgetbox/native.hpp"
#endif

namespace wb::sdl3 {

namespace {

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

}  // namespace

std::vector<std::string> pickerExtensions(const std::vector<FileFilter>& filters, std::size_t index) {
  std::vector<std::string> out;
  if (index >= filters.size()) return out;
  for (const std::string& pattern : filters[index].patterns) {
    if (pattern == "*" || pattern == "*.*") return {};
    if (pattern.size() < 3 || pattern[0] != '*' || pattern[1] != '.') continue;
    std::string ext;
    ext.reserve(pattern.size() - 2);
    for (std::size_t i = 2; i < pattern.size(); ++i) ext += lowerAscii(pattern[i]);
    out.push_back(std::move(ext));
  }
  return out;
}

std::string sdlFilterPattern(const FileFilter& filter) {
  const std::vector<std::string> exts = pickerExtensions({filter}, 0);
  if (exts.empty()) return "*";
  std::string out;
  for (const std::string& ext : exts) {
    if (!out.empty()) out += ';';
    out += ext;
  }
  return out;
}

namespace detail {

// The lock is held across Context::post, whose wake pushes an SDL event (SDL_PushEvent takes SDL's
// event-queue lock), so that detach() cannot return while a post is still using the Context. So
// detach() must never run where SDL's event lock is held (inside an SDL event watch or filter):
// it would wait for a post that waits for that lock. Counting posts in flight and posting without
// the lock would not help: detach() would still have to wait for them. wb::App detaches from its
// destructor, outside any event watch.
bool ContextLink::post(std::function<void()> job) {
  const std::lock_guard lock(mutex_);
  if (!ctx_) return false;
  ctx_->post(std::move(job));
  return true;
}

void ContextLink::detach() {
  const std::lock_guard lock(mutex_);
  ctx_ = nullptr;
}

bool ContextLink::postsTo(const Context& ctx) {
  const std::lock_guard lock(mutex_);
  return ctx_ == &ctx;
}

bool nativeDialogsPossible(const char* videoDriver) {
  if (!videoDriver) return false;
  for (const char* none : {"offscreen", "dummy", "evdev"})
    if (SDL_strcmp(videoDriver, none) == 0) return false;
  return true;
}

namespace {

// One SDL dialog request, alive until SDL's callback (which owns a reference) has answered. SDL
// may read the filter array until then.
struct SdlRequest {
  PickerImpl::Finish finish;
  std::function<void(std::function<void()>)> afterCallback;
  std::size_t filterIndex = 0;
  std::vector<std::string> names, patterns;
  std::vector<SDL_DialogFileFilter> filters;
  std::mutex mutex;
  bool starting = true;  // `show` has not returned yet
  bool failedInShow = false;
};

void SDLCALL sdlAnswered(void* userdata, const char* const* filelist, int filter) {
  const std::unique_ptr<std::shared_ptr<SdlRequest>> held(static_cast<std::shared_ptr<SdlRequest>*>(userdata));
  const std::shared_ptr<SdlRequest> request = *held;
  if (!filelist) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "wb::sdl3: system picker: %s", SDL_GetError());
    const std::lock_guard lock(request->mutex);
    if (request->starting) {
      request->failedInShow = true;  // start() declines: `finish` is never called
      return;
    }
  }
  PickerAnswer result;
  result.failed = !filelist;
  result.filterIndex = filter >= 0 && static_cast<std::size_t>(filter) < request->filters.size()
    ? static_cast<std::size_t>(filter)
    : request->filterIndex;
  for (const char* const* f = filelist; f && *f; ++f)
    if (**f) result.paths.emplace_back(*f);
  result.accepted = !result.paths.empty();
  auto answer = [request, answered = std::move(result)]() mutable { request->finish(std::move(answered)); };
  if (request->afterCallback) request->afterCallback(std::move(answer));
  else answer();
}

class SdlPicker final : public PickerImpl {
public:
  explicit SdlPicker(SdlPickerHooks hooks) : hooks_(std::move(hooks)) {}

  void setParent(SDL_Window* window) override { parent_ = window; }

  bool start(const FileDialogOptions& options, Finish finish) override {
    if (!hooks_.show) return false;
    SDL_FileDialogType type = SDL_FILEDIALOG_OPENFILE;
    bool many = false;
    switch (options.mode) {
      case FileDialogMode::Open: break;
      case FileDialogMode::OpenMultiple: many = true; break;
      case FileDialogMode::Save: type = SDL_FILEDIALOG_SAVEFILE; break;
      case FileDialogMode::SelectFolder:
        if (!hooks_.desktop) return false;
        type = SDL_FILEDIALOG_OPENFOLDER;
        break;
    }
    auto request = std::make_shared<SdlRequest>();
    request->finish = std::move(finish);
    request->afterCallback = hooks_.afterCallback;
    request->filterIndex = options.filterIndex;
    if (type != SDL_FILEDIALOG_OPENFOLDER) {
      for (const FileFilter& filter : options.filters) {
        request->names.push_back(filter.name);
        request->patterns.push_back(sdlFilterPattern(filter));
      }
    }
    for (std::size_t i = 0; i < request->names.size(); ++i)
      request->filters.push_back({request->names[i].c_str(), request->patterns[i].c_str()});

    const SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) return false;
    if (!request->filters.empty()) {
      SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, request->filters.data());
      SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, static_cast<Sint64>(request->filters.size()));
    }
    if (many) SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, true);
    const bool titled = !hooks_.desktop && type == SDL_FILEDIALOG_SAVEFILE && !options.defaultName.empty();
    if (titled) SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, options.defaultName.c_str());
    if (hooks_.desktop) {
      if (!options.title.empty()) SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, options.title.c_str());
      if (parent_) SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, parent_);
      const std::string location = desktopLocation(options, type);
      if (!location.empty()) SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, location.c_str());
    }

    if (titled && hooks_.saveTitle) hooks_.saveTitle(options.defaultName.c_str());
    // SDL calls back exactly once, which deletes this reference.
    hooks_.show(type, &sdlAnswered, new std::shared_ptr<SdlRequest>(request), props);
    if (titled && hooks_.saveTitle) hooks_.saveTitle(nullptr);
    SDL_DestroyProperties(props);  // SDL copied what it needs (the filters stay in `request`)

    const std::lock_guard lock(request->mutex);
    request->starting = false;
    return !request->failedInShow;
  }

private:
  // See SdlPickerHooks::desktop.
  std::string desktopLocation(const FileDialogOptions& options, SDL_FileDialogType type) const {
    constexpr PathStyle style = nativePathStyle();
    const bool named = type == SDL_FILEDIALOG_SAVEFILE || (type == SDL_FILEDIALOG_OPENFILE && hooks_.openNames);
    const std::string name = named ? options.defaultName : std::string();
    if (options.startDirectory.empty()) return name;
    const std::string folder = normalizePath(options.startDirectory, style);
    if (!name.empty()) return joinPath(folder, name, style);
    const char sep = style == PathStyle::Windows ? '\\' : '/';
    return !folder.empty() && folder.back() == sep ? folder : folder + sep;
  }

  SdlPickerHooks hooks_;
  SDL_Window* parent_ = nullptr;
};

}  // namespace

std::unique_ptr<PickerImpl> makeSdlPicker(SdlPickerHooks hooks) { return std::make_unique<SdlPicker>(std::move(hooks)); }

namespace {

// A Save name the folder picker can join under the picked folder: not empty (after trimming
// blanks), not "." or "..", and without a separator.
bool safeSaveName(const std::string& name) {
  if (name.find_first_not_of(" \t") == std::string::npos) return false;
  if (name == "." || name == "..") return false;
  return name.find_first_of("/\\") == std::string::npos;
}

// The first of `name`, "<stem> (1)<ext>", "<stem> (2)<ext>", ... with no entry in `folder`. The
// extension starts at the last '.', unless that is the first character. Empty when every
// candidate up to kMaxCopies is taken.
std::string freeSaveName(const std::string& folder, const std::string& name,
                         const std::function<bool(const std::string&)>& exists) {
  constexpr int kMaxCopies = 9999;
  if (!exists || !exists(joinPath(folder, name, PathStyle::Posix))) return name;
  const std::size_t dot = name.rfind('.');
  const std::size_t split = dot == std::string::npos || dot == 0 ? name.size() : dot;
  const std::string stem = name.substr(0, split), ext = name.substr(split);
  for (int n = 1; n <= kMaxCopies; ++n) {
    std::string candidate = stem + " (" + std::to_string(n) + ")" + ext;
    if (!exists(joinPath(folder, candidate, PathStyle::Posix))) return candidate;
  }
  return {};
}

class DocumentPicker final : public PickerImpl {
public:
  explicit DocumentPicker(DocumentPickerHooks hooks) : hooks_(std::move(hooks)) {}

  bool start(const FileDialogOptions& options, Finish finish) override {
    if (!hooks_.show) return false;
    std::vector<std::string> extensions;
    switch (options.mode) {
      case FileDialogMode::Open:
      case FileDialogMode::OpenMultiple: extensions = pickerExtensions(options.filters, options.filterIndex); break;
      case FileDialogMode::Save:
        if (!safeSaveName(options.defaultName)) return false;
        break;
      case FileDialogMode::SelectFolder: break;
    }
    const bool saving = options.mode == FileDialogMode::Save;
    auto answer = [onFinish = std::move(finish), mode = options.mode, name = saving ? options.defaultName : std::string(),
                   exists = saving && options.confirmOverwrite ? hooks_.exists : nullptr,
                   filterIndex = options.filterIndex](bool accepted, std::vector<std::string> paths) {
      FileDialogResult result;
      result.filterIndex = filterIndex;
      result.accepted = accepted && !paths.empty();
      if (result.accepted) {
        if (mode == FileDialogMode::Save) {
          const std::string unused = freeSaveName(paths.front(), name, exists);
          if (unused.empty()) result.accepted = false;
          else result.paths.push_back(joinPath(paths.front(), unused, PathStyle::Posix));
        } else if (mode == FileDialogMode::SelectFolder) {
          result.paths.push_back(std::move(paths.front()));
        } else {
          result.paths = std::move(paths);
        }
      }
      onFinish(std::move(result));
    };
    return hooks_.show(options.mode, std::move(extensions), std::move(answer));
  }

private:
  DocumentPickerHooks hooks_;
};

}  // namespace

std::unique_ptr<PickerImpl> makeDocumentPicker(DocumentPickerHooks hooks) {
  return std::make_unique<DocumentPicker>(std::move(hooks));
}

#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
std::unique_ptr<PickerImpl> makeNativePicker() { return nullptr; }
#else
std::unique_ptr<PickerImpl> makeNativePicker() {
  if (!nativeDialogsPossible(SDL_GetCurrentVideoDriver())) return nullptr;
  SdlPickerHooks hooks;
  hooks.show = &SDL_ShowFileDialogWithProperties;
  hooks.desktop = true;
#if defined(SDL_PLATFORM_WINDOWS) || defined(SDL_PLATFORM_MACOS)
  hooks.openNames = true;
#else
  hooks.openNames = false;
#endif
  return makeSdlPicker(std::move(hooks));
}
#endif

#if defined(SDL_PLATFORM_IOS)
#if WB_SDL3_HAS_NATIVE
namespace {

// The UIView of the window with keyboard focus, else of SDL's first window; null without one.
void* mainView() {
  SDL_Window* window = SDL_GetKeyboardFocus();
  if (!window) {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    if (windows && count > 0) window = windows[0];
    SDL_free(windows);
  }
  if (!window) return nullptr;
  void* uiWindow = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
  return native::viewOfWindow(native::HandleKind::UIKit, uiWindow);
}

}  // namespace

std::unique_ptr<PickerImpl> makeSystemPicker() {
  DocumentPickerHooks hooks;
  // UIKit answers on the main thread, SDL's on iOS; FileSystem still posts the answer.
  hooks.show = [](FileDialogMode mode, std::vector<std::string> extensions, DocumentPickerHooks::Done done) {
    void* view = mainView();
    if (!view) return false;
    const native::PickerRequest request{mode, std::move(extensions), mode == FileDialogMode::OpenMultiple};
    return native::showDocumentPicker(view, request, std::move(done));
  };
  // Runs in the answer, on the main thread, after the picked folder's scoped access has started.
  hooks.exists = [](const std::string& path) { return SDL_GetPathInfo(path.c_str(), nullptr); };
  return makeDocumentPicker(std::move(hooks));
}
#else
std::unique_ptr<PickerImpl> makeSystemPicker() { return nullptr; }
#endif
#elif !defined(SDL_PLATFORM_ANDROID)
std::unique_ptr<PickerImpl> makeSystemPicker() { return nullptr; }
#endif
// Android: file_picker_android.cpp.

}  // namespace detail
}  // namespace wb::sdl3
