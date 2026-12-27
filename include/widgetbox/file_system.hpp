#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/command.hpp"  // Icon
#include "widgetbox/path.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Context;
class Window;

enum class FileKind { File, Directory, Other };

/// One entry of a folder. `name` is the entry's own name (no folder part); `modified` is the last
/// modification time in Unix seconds, when known; `hidden` follows the file system's own rule
/// (a name starting with '.' for the SDL and in-memory file systems).
struct FileInfo {
    std::string name;
    FileKind kind = FileKind::File;
    std::uint64_t size = 0;
    std::optional<std::int64_t> modified{};
    bool hidden = false;
};

/// Why a folder could not be listed, for a dialog that says so in the user's language.
enum class FileError : std::uint8_t {
    NoError,   ///< Listed, or the reason is only in DirectoryListing::error.
    NotFound,  ///< There is no such folder.
    NoAccess,  ///< The user may not read it. sdl3::FileSystem on Windows answers Other for this.
    Other      ///< Something else went wrong.
};

/// The answer to FileSystem::listDirectory: the entries when `ok`, else an error message.
struct DirectoryListing {
    bool ok = false;
    std::string error{};
    std::vector<FileInfo> entries{};
    /// The reason when not `ok`. With one, a file dialog whose Context::strings has a translation of
    /// it shows that in place of `error`; with NoError it shows `error` as it is.
    FileError code = FileError::NoError;
};

/// Which of the well-known folders a FilePlace is.
enum class PlaceKind : std::uint8_t {
    Custom,     ///< Any other: its label is shown as it is.
    Home,       ///< The user's own folder.
    Desktop,    ///< The desktop's folder.
    Documents,  ///< The documents folder.
    Downloads,  ///< The downloads folder.
    Cache       ///< The app's folder for temporary files.
};

/// A labelled location a file dialog offers (home, desktop, a drive, ...).
struct FilePlace {
    std::string label;
    std::string path;
    /// For any kind but Custom, a file dialog whose Context::strings has a translation of the
    /// folder's name shows that in place of `label`.
    PlaceKind kind = PlaceKind::Custom;
};

/// A named set of file name patterns ("*" and "?", see matchesFilePattern). No patterns: all files.
struct FileFilter {
    std::string name;
    std::vector<std::string> patterns;
};

enum class FileDialogMode { Open, OpenMultiple, Save, SelectFolder };

/// What a file dialog (or a system picker) is asked for. See file_dialog.hpp.
struct FileDialogOptions {
    std::string title{};
    FileDialogMode mode = FileDialogMode::Open;
    std::string startDirectory{};
    std::string defaultName{};
    std::vector<FileFilter> filters{};
    std::size_t filterIndex = 0;
    std::string defaultExtension{};
    /// Save: the WidgetBox dialog asks before replacing an existing file. The iOS system picker
    /// (a folder picker, with no name field) cannot ask: it answers the first free
    /// "<stem> (n)<ext>" instead (see sdl3::FileSystem). False: an existing file is replaced. The
    /// desktop's own save dialogs always ask, also when this is false.
    bool confirmOverwrite = true;
    bool showHidden = false;
    std::optional<Icon> folderIcon{}, fileIcon{};
};

/// What a file dialog (or a system picker) answers. `paths` are absolute and normalised in the
/// file system's path style; `directory` is the folder the dialog showed last.
struct FileDialogResult {
    bool accepted = false;
    std::vector<std::string> paths{};
    std::size_t filterIndex = 0;
    std::string directory{};
};

/// The file system a file dialog browses. Held by std::shared_ptr: a dialog keeps its file system
/// alive while a listing is pending. Every member is called on the UI thread.
class FileSystem {
public:
    virtual ~FileSystem() = default;

    /// How this file system's paths are written. Default: Posix.
    virtual PathStyle pathStyle() const { return PathStyle::Posix; }
    /// Labelled locations (home, desktop, documents, downloads, then the roots). Default: none.
    virtual std::vector<FilePlace> places() { return {}; }
    /// What is at `path` (FileInfo::name is its last name; a root such as "/" or "C:\\" has an
    /// empty name), or nullopt when nothing is there or it cannot be read.
    virtual std::optional<FileInfo> stat(std::string_view path) = 0;
    /// Lists the folder at `path`. Calls `done` exactly once, on the UI thread, either before it
    /// returns or later (a host lists on a worker and answers through Context::post); callers
    /// handle both. A folder that cannot be listed answers ok = false with a message, and a
    /// FileError when it knows the reason.
    virtual void listDirectory(std::string_view path, std::function<void(DirectoryListing)> done) = 0;
    /// Creates the folder at `path` and any missing parent folders. True when `path` is a folder
    /// afterwards (also when it already was one); false when `path` or one of its parents is an
    /// existing file, or the folder cannot be created. Default: false (the file system cannot
    /// create folders).
    virtual bool makeDirectory(std::string_view path) {
        (void)path;
        return false;
    }
    /// A modification time as shown to the user. Default: UTC "YYYY-MM-DD HH:MM", computed with
    /// integer arithmetic (times before 1970 included). The file dialog writes the date of a text
    /// in this form as Context::region() does.
    virtual std::string formatTime(std::int64_t unixSeconds) const;
    /// The hand-off point for a system file picker (Android's Storage Access Framework, the iOS
    /// document picker, a native desktop dialog): return true when the host's picker takes the
    /// request, and call `done` once, on the UI thread, when it answers; no WidgetBox dialog is
    /// then drawn. Default: false (declined; `done` is never called). The paths a system picker
    /// answers may be URIs rather than file paths (content:// on Android): open them with the
    /// host's file calls (sdl3::readFile and sdl3::writeFile take them), not by path arithmetic.
    virtual bool showSystemPicker(const FileDialogOptions& options, std::function<void(const FileDialogResult&)> done) {
        (void)options;
        (void)done;
        return false;
    }
    /// As showSystemPicker, for the window the dialog belongs to: openFileDialog calls this one.
    /// Override it for a picker that needs a parent window (a native desktop dialog, over which
    /// `window` should take no input). When `window` is destroyed first, `done` never runs.
    /// Default: showSystemPicker(options, done).
    virtual bool showSystemPickerFor(Window& window, const FileDialogOptions& options,
                                     std::function<void(const FileDialogResult&)> done) {
        (void)window;
        return showSystemPicker(options, std::move(done));
    }
};

/// An in-memory, Posix-style file system: for tests, and for hosts with virtual or asset file
/// systems. The root "/" always exists. Paths are normalised (normalizePath, Posix rules) and must
/// be absolute; a relative path names nothing. Entries are listed in name order; a name starting
/// with '.' is hidden.
class MemoryFileSystem : public FileSystem {
public:
    MemoryFileSystem();
    ~MemoryFileSystem() override;

    /// Adds a folder, creating its missing parents. An existing file at the path, or at a parent,
    /// is replaced by a folder.
    MemoryFileSystem& addDirectory(std::string_view path);
    /// Adds (or replaces) a file, creating its missing parent folders. When a folder is already at
    /// `path` nothing changes (the folder and its contents are kept).
    MemoryFileSystem& addFile(std::string_view path, std::uint64_t size = 0,
                              std::optional<std::int64_t> modified = std::nullopt);
    /// Removes a file, or a folder with everything under it. False when nothing is there, and
    /// for the root.
    bool remove(std::string_view path);
    /// Listing `path` fails with `message` (and FileError::NoError); an empty message clears it.
    MemoryFileSystem& setListError(std::string_view path, std::string message);
    /// With a Context, every listing answers through ctx->post (on a later Context::update), so
    /// the asynchronous path is exercised without threads; with null, listings answer before
    /// listDirectory returns (the default). A pending answer holds no reference to this file
    /// system: it is still delivered after the MemoryFileSystem is destroyed. The Context must
    /// outlive the pending listings (a destroyed Context drops them, and `done` never runs) and
    /// every later listDirectory call while it is set.
    MemoryFileSystem& setDeferred(Context* ctx);
    MemoryFileSystem& setPlaces(std::vector<FilePlace> places);
    /// How many times listDirectory has been called.
    std::size_t listCount() const;

    std::vector<FilePlace> places() override;
    std::optional<FileInfo> stat(std::string_view path) override;
    /// A missing folder, or a file, fails with "No such folder: <path>" (the path as given) and
    /// FileError::NotFound.
    void listDirectory(std::string_view path, std::function<void(DirectoryListing)> done) override;
    /// As FileSystem::makeDirectory: missing parents are created; nothing is created when the
    /// path or a parent is a file.
    bool makeDirectory(std::string_view path) override;

private:
    struct Node;
    Node* find(std::string_view path);
    Node* ensureDirectory(const std::string& normalized);

    std::unique_ptr<Node> root_;
    std::map<std::string, std::string> listErrors_;
    std::vector<FilePlace> places_;
    Context* deferred_ = nullptr;
    std::size_t listCount_ = 0;
};

/// @}

}  // namespace wb
