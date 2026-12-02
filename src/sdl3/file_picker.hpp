// Internal: the system file picker behind sdl3::FileSystem::showSystemPicker, and its pure
// helpers (tested on every platform).
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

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
    // first.
    void detach();

private:
    std::mutex mutex_;
    Context* ctx_;
};

// One platform's system picker (Android: SDL_ShowFileDialogWithProperties; iOS: the native
// module's document picker). sdl3::FileSystem asks it one request at a time.
class PickerImpl {
public:
    using Finish = std::function<void(FileDialogResult)>;
    virtual ~PickerImpl() = default;
    // UI thread. True when the system picker takes the request: `finish` is then called exactly
    // once, from any thread, with the answer (a cancel is accepted = false); it may be called
    // after this PickerImpl is destroyed. Only the first call of `finish` (or of any copy of it)
    // answers; later calls are ignored. False: declined, `finish` is never called.
    virtual bool start(const FileDialogOptions& options, Finish finish) = 0;
};

// This platform's picker: null on the desktop (showSystemPicker declines). On Android and iOS
// the platform's picker; for now one that declines every request, so the WidgetBox dialog opens.
std::unique_ptr<PickerImpl> makeSystemPicker();

}  // namespace detail
}  // namespace wb::sdl3
