#pragma once
// Internal: what a system file dialog over a window needs from the core (wb::sdl3::FileSystem),
// shared with the WidgetBox FileDialog.
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

#include "widgetbox/path.hpp"

namespace wb {
class Window;
struct FileDialogOptions;
}

namespace wb::detail {

// Blocks a window's input while a system dialog is open over it. Presses, moves, wheel, text, OS
// drops and screen reader actions stop at the window. What lets go still arrives (key, button and
// pointer releases, an axis read as centred), so nothing stays held. Focus stays where it is.
struct InputBlockHook {
    // The window keeps `owner` until release() or its own destruction, and is blocked while it
    // keeps any. Pointer captures, hover, gestures and touch holds end silently; a drag over the
    // window is cancelled (user code). `onEscape`, when set, is the user's way out: an Escape
    // key-down (not a repeat) in the window runs the newest block's, inside the event's dispatch
    // scope, instead of being dropped (it would normally release the block).
    static void block(Window& w, std::shared_ptr<void> owner, std::function<void()> onEscape = {});
    // Ends owner's block; nothing when it holds none.
    static void release(Window& w, const void* owner);
    static bool blocked(const Window& w);
};

// Save: `path` with FileDialogOptions::defaultExtension, else the first pattern of filter
// `filterIndex` when it is "*.ext", appended when its last name has no extension.
std::string withSaveExtension(std::string path, const FileDialogOptions& options, std::size_t filterIndex,
                              PathStyle style);

// Asks in w whether to replace the file at `path`; `answered` runs once with the answer (false at
// once when the question cannot open), and never once w is destroyed.
void askReplace(Window& w, const std::string& path, PathStyle style, std::function<void(bool)> answered);

}  // namespace wb::detail
