// Internal: the system file picker behind sdl3::FileSystem::showSystemPicker, and its pure
// helpers (tested on every platform).
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <SDL3/SDL_dialog.h>

#include "widgetbox/file_system.hpp"

namespace wb {
class Context;
}

namespace wb::sdl3 {

// The selected filter's patterns as bare lowercase extensions ("*.PNG" -> "png", "*.tar.gz" ->
// "tar.gz"). "*" or "*.*" anywhere in the filter, a filter with no patterns, an index out of
// range and no filters all give an empty list: any type. A pattern that is not "*.<ext>" is
// skipped.
std::vector<std::string> pickerExtensions(const std::vector<FileFilter>& filters, std::size_t index);

// SDL_DialogFileFilter's pattern: the filter's extensions joined by ';' ("png;jpg"), or "*" when
// it allows any type (see pickerExtensions).
std::string sdlFilterPattern(const FileFilter& filter);

namespace detail {

// A Context to post to from any thread, while it lives. wb::App owns one and detaches it before
// its Context is destroyed; a FileSystem holds it weakly (the weak token).
class ContextLink {
public:
    explicit ContextLink(Context& ctx) : ctx_(&ctx) {}
    ContextLink(const ContextLink&) = delete;
    ContextLink& operator=(const ContextLink&) = delete;

    // Thread-safe. Context::post while attached; false (the job dropped) after detach().
    bool post(std::function<void()> job);
    // UI thread, before the Context is destroyed. A post() running on another thread finishes
    // first, so never call it inside an SDL event watch (see post() in file_picker.cpp).
    void detach();
    // Whether it posts to `ctx` (UI thread).
    bool postsTo(const Context& ctx);

private:
    std::mutex mutex_;
    Context* ctx_;
};

// One platform's system picker (Android: SDL_ShowFileDialogWithProperties; iOS: the native
// module's document picker). sdl3::FileSystem asks it one request at a time.
// A picker's answer: a FileDialogResult, and whether the system dialog failed after it showed
// (then accepted is false and the FileSystem opens the WidgetBox dialog instead).
struct PickerAnswer : FileDialogResult {
    bool failed = false;
    PickerAnswer() = default;
    PickerAnswer(FileDialogResult r) : FileDialogResult(std::move(r)) {}  // NOLINT: implicit on purpose
};

class PickerImpl {
public:
    using Finish = std::function<void(PickerAnswer)>;
    virtual ~PickerImpl() = default;
    // The window the next requests belong to (null: none). Only the desktop's dialogs use it.
    virtual void setParent(SDL_Window* window) { (void)window; }
    // UI thread. True when the system picker takes the request: `finish` is then called exactly
    // once, from any thread, with the answer (a cancel is accepted = false); it may be called
    // after this PickerImpl is destroyed. Only the first call of `finish` (or of any copy of it)
    // answers; later calls are ignored. False: declined, `finish` is never called.
    virtual bool start(const FileDialogOptions& options, Finish finish) = 0;
};

// This platform's picker: null on the desktop (showSystemPicker declines). On Android the SDL
// picker below (file_picker_android.cpp); on iOS the document picker below over
// native::showDocumentPicker, with the view of the window that has keyboard focus (else SDL's
// first window), or null when built without widgetbox::native.
std::unique_ptr<PickerImpl> makeSystemPicker();

// The desktop's native dialogs through SDL (Windows, macOS, Linux): makeSdlPicker over
// SDL_ShowFileDialogWithProperties with `desktop` set, `openNames` false on Linux. Null on phones,
// and when nativeDialogsPossible(SDL_GetCurrentVideoDriver()) is false.
std::unique_ptr<PickerImpl> makeNativePicker();

// Whether a video driver shows windows a system dialog can belong to: false for none (null), the
// offscreen, dummy and evdev drivers, so a test or a headless run never opens a real dialog.
bool nativeDialogsPossible(const char* videoDriver);

// What the SDL picker calls: SDL itself on Android, a fake in the tests.
struct SdlPickerHooks {
  // SDL_ShowFileDialogWithProperties. Null: every request is declined.
  void (*show)(SDL_FileDialogType, SDL_DialogFileCallback, void*, SDL_PropertiesID) = nullptr;
  // Runs a request's answer (the call of `finish`) once SDL is done with the request: SDL's
  // callback hands the answer over before SDL has cleared its own state for the next request.
  // Called on the thread of SDL's callback. Null: the answer is given inside the callback.
  std::function<void(std::function<void()>)> afterCallback;
  // Save only, with a non-empty defaultName: called with it just before `show`, and with nullptr
  // just after (Android: the document title SDL's Java does not pass). May be null.
  std::function<void(const char*)> saveTitle;
  // The desktop's dialogs: SelectFolder as SDL_FILEDIALOG_OPENFOLDER (with no filters), the
  // title when the request has one, the parent window (setParent), and the location: the start
  // folder (normalised, in nativePathStyle()) joined with the default name, or the folder ending
  // in a separator when there is no name (SelectFolder never takes one); the name alone without a
  // folder. Off: Android's rules above.
  bool desktop = false;
  // Desktop: whether Open and OpenMultiple take the default name in the location. On Linux's portal
  // SDL before 3.4.22 reads an Open location as a folder, and later ones drop the name, so there it
  // is left out.
  bool openNames = true;
};

// The system picker through SDL's file dialog (see SdlPickerHooks::desktop for the desktop's
// differences). Open is SDL_FILEDIALOG_OPENFILE, OpenMultiple the
// same with SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, Save SDL_FILEDIALOG_SAVEFILE with
// SDL_PROP_FILE_DIALOG_LOCATION_STRING set to defaultName; SelectFolder is declined (SDL 3.4 has
// no folder picker on Android). Each filter is passed as sdlFilterPattern. The answer: SDL's
// list as `paths` (on Android the content:// URIs it gives; empty names, as zenity answers a
// cancel, are left out), accepted; an empty list (a cancel) or an error not accepted, with no
// paths, the error logged once and marked as `failed`. An error SDL reports inside
// `show` (an invalid filter pattern, another SDL dialog open, no activity to pick with) declines
// the request instead, so the WidgetBox dialog opens. If SDL never calls back (it always does on
// every path of SDL 3.4.22's Android dialog, unless the process dies), `finish` is never called.
std::unique_ptr<PickerImpl> makeSdlPicker(SdlPickerHooks hooks);

// What the document picker calls: native::showDocumentPicker on iOS, a fake in the tests.
struct DocumentPickerHooks {
  using Done = std::function<void(bool accepted, std::vector<std::string> paths)>;
  // Shows the system picker for `mode` (Save and SelectFolder: one folder; Open and OpenMultiple:
  // files of `extensions`, empty = any) and calls `done` once with the answer, from any thread.
  // False: it cannot present (declined, `done` is never called). Null: every request is declined.
  std::function<bool(FileDialogMode mode, std::vector<std::string> extensions, Done done)> show;
  // Save with confirmOverwrite: whether a file or folder is at `path` (iOS: SDL_GetPathInfo).
  // Called from `done`'s thread. Null: nothing exists, so defaultName is used as is.
  std::function<bool(const std::string& path)> exists;
};

// The system picker through a document picker (iOS). Open and OpenMultiple pass pickerExtensions
// of the selected filter and answer the picked paths. SelectFolder answers the picked folder;
// Save answers joinPath(folder, name) (Posix rules). The folder picker has no name field, so
// Save is declined (before `show`) when defaultName is not a plain name: empty or blank, "." or
// "..", or containing '/' or '\\'. With confirmOverwrite (the default) `name` is the first of
// defaultName, "<stem> (1)<ext>", "<stem> (2)<ext>", ... that `exists` says is free (the
// extension starts at the last '.', unless that is the first character; none free up to 9999 is
// a cancel); without it, defaultName, which replaces an existing file. Every answer keeps the
// request's filterIndex; one not accepted, or with no paths, is a cancel: accepted = false, no
// paths.
std::unique_ptr<PickerImpl> makeDocumentPicker(DocumentPickerHooks hooks);

}  // namespace detail
}  // namespace wb::sdl3
