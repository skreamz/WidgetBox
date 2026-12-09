#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/image.hpp"
#include "widgetbox/path.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/theme.hpp"

namespace wb {

/// @addtogroup theming
/// @{

/// One problem found while parsing a theme file. Lines and columns are 1-based; columns count
/// bytes (after a leading UTF-8 BOM).
struct ThemeDiagnostic {
    enum class Severity { Error, Warning } severity = Severity::Error;
    std::string file;
    int line = 0, column = 0;
    std::string message;
    /// "<file>:<line>:<column>: error: <message>" (or "warning:"); "<file>: error: <message>"
    /// when line is 0 (a problem with a whole file, such as an unreadable theme file).
    std::string format() const;
};

/// Reads a whole file; nullopt when it cannot be read.
using FileReader = std::function<std::optional<std::string>(const std::string& path)>;

/// A theme image, already uploaded: the texture, its size in pixels and its density (texture
/// pixels per layout unit; ThemeFile gives an SVG rasterised at ThemeParseOptions::imageScale that
/// scale). A density written in the theme (image("a.png", 2x)) multiplies this one.
struct ResolvedImage {
    TextureId texture{TextureId::Invalid};
    Size textureSize{};
    float density = 1;
};
/// Turns a theme image path (already joined to the theme file's directory) into a texture;
/// nullopt when the image cannot be loaded.
using ImageResolver = std::function<std::optional<ResolvedImage>(const std::string& path)>;

/// An `@font` statement: the family name and the font file's path (joined to the theme file's
/// directory), and where the statement names it: the theme file and the 1-based line and column
/// of the path string (diagnostics about the font point there). The parser only records it;
/// loading is the caller's.
struct ThemeFontRef {
    std::string family, path;
    std::string file{};
    int line = 0, column = 0;
};

/// How parseTheme names its source and reads what the theme refers to: imports, images,
/// shaders, textures, and the directory those files must stay in.
struct ThemeParseOptions {
    /// The name of the source text, used in diagnostics and to resolve relative imports and
    /// images. A name in angle brackets (the default) is not a file.
    std::string path = "<memory>";
    /// Reads `@import` files. Empty: an `@import` is an error.
    FileReader read{};
    /// Loads skin images. Empty: an image() is an error.
    ImageResolver resolveImage{};
    /// Resolves a `shader:` property's name to a custom shader (ThemeFile passes
    /// Context::shaderByName). ShaderId::Invalid, or no resolver, gives the Warning
    /// "unknown shader '<name>'" and the property is ignored.
    std::function<ShaderId(std::string_view name)> resolveShader{};
    /// Resolves a texture("name") to an interned TextureName and whether it resolved now
    /// (ThemeFile passes Context::resolveTextureName, so every parse asks the host again). Called
    /// once per distinct name per parse. Unset: a texture() is the Error "texture() needs a
    /// texture resolver (none was given)". An unresolved name (false) is the Warning "unknown
    /// texture '<name>'" and the skin is kept: it draws nothing until the name resolves (a
    /// Context::refreshTextureName, or a resolver set later), with no theme reload. A
    /// TextureName::Invalid result (Context::resolveTextureName called from inside the Context's
    /// own resolver returns {Invalid, false}) is that Warning too, and the kept skin names nothing
    /// until the next parse. A throw is the Error "texture resolver threw: <what()>".
    std::function<std::pair<TextureName, bool>(std::string_view name)> resolveTextureName{};
    /// The scale image-set() chooses for: the smallest density at or above it, else the largest.
    /// A value that is not a positive finite number counts as 1. ThemeFile passes
    /// Context::largestWindowScale().
    float imageScale = 1;
    /// Confines the files a theme names. When set, an `@import`, image() or `@font` path that,
    /// joined and normalised (joinThemePath), is not inside this directory is the Error
    /// "'<path>' is outside the theme root '<root>'" and is neither read nor resolved. The test
    /// is isPathWithin(root, path, pathStyle) (path.hpp): lexical, on normalised paths, so give
    /// the root in the same form as the theme's path (both relative to one directory, or both
    /// absolute); "" is the current directory, so it refuses absolute paths and paths that start
    /// with "..". Under Windows rules names compare case-insensitively, trailing dots and spaces
    /// are ignored, and device names, streams and 8.3 short names past the root are refused.
    /// Symbolic links are not resolved. Unset (the default): a theme can read every file the
    /// process can, and diagnostics may quote a little of a file that is not a theme.
    std::optional<std::string> root{};
    /// The path rules the root check applies (path.hpp). Under Posix rules a drive "C:" is an
    /// ordinary name and '\\' an ordinary character, so "C:/themes" is a relative root there.
    PathStyle pathStyle = nativePathStyle();
};

/// What parseTheme gives back: the theme (when it parsed), the diagnostics, and the files and
/// fonts the theme named.
struct ThemeParseResult {
    /// Null unless ok().
    std::shared_ptr<Theme> theme;
    std::vector<ThemeDiagnostic> diagnostics;
    /// Every path read, in first-read order, each once: the root (when the options' path names a
    /// file), imports and images, including the ones that could not be read.
    std::vector<std::string> files;
    std::vector<ThemeFontRef> fonts;
    /// Whether an image-set() chose by imageScale (so a parse at another scale may differ).
    bool scaleDependent = false;
    /// True when no diagnostic is an Error (Warnings are allowed).
    bool ok() const;
};

/// Parses .wbtheme text into a Theme (see docs/guides/theming.md for the grammar). Locale-free
/// and deterministic; files are read only through `options.read` and `options.resolveImage`.
ThemeParseResult parseTheme(std::string_view source, const ThemeParseOptions& options = {});

/// Resolves `relative` against the file `baseFile`: an absolute `relative` (a leading '/' or
/// '\\', or a drive "X:") is kept as is; otherwise it is appended to baseFile's directory (up to
/// its last '/' or '\\'), or kept as is when baseFile has no directory part. The result is then
/// normalised lexically: "." segments are dropped and ".." removes the segment before it, so
/// ("a/b.wbtheme", "../c") gives "c" (Android asset paths accept neither). A ".." with nothing
/// before it is kept on a relative path ("../c" stays "../c") and dropped after an absolute root
/// ("/../c" gives "/c"). Each kept segment keeps the separator that preceded it.
std::string joinThemePath(std::string_view baseFile, std::string_view relative);

/// The default ThemeFileOptions::maxFileBytes and readFileBytes cap: 64 MiB.
inline constexpr std::size_t kDefaultMaxFileBytes = std::size_t{64} << 20;

/// Reads a whole regular file in binary with std::ifstream, in 64 KiB chunks. `path` is UTF-8
/// (on Windows it is converted to UTF-16 to open it). nullopt when it is not a regular file (a
/// directory, a FIFO or a device such as /dev/zero, checked before opening, so a FIFO never
/// blocks), cannot be opened, cannot be read to the end, or holds more than maxBytes bytes.
/// Files whose size the OS does not know in advance (such as /proc files) read to their real end.
std::optional<std::string> readFileBytes(const std::string& path, std::size_t maxBytes = kDefaultMaxFileBytes);

/// How a ThemeFile watches, reads and confines its files, loads its images and fonts, and
/// reports diagnostics.
struct ThemeFileOptions {
    /// Poll the files for changes on a Context timer (see ThemeFile). pollSeconds that is not a
    /// positive finite number counts as 0.25.
    bool watch = true;
    double pollSeconds = 0.25;
    /// Reads the theme file, its imports, its images (decoded with decodeImage) and its fonts.
    /// Empty means readFileBytes with maxFileBytes.
    FileReader read{};
    /// The largest file ThemeFile accepts, in bytes: a larger one counts as unreadable ("cannot
    /// read"). The default reader stops reading past it; with a custom `read`, a larger result
    /// is discarded (cap the read itself to bound its memory, as App::loadTheme's does).
    std::size_t maxFileBytes = kDefaultMaxFileBytes;
    /// Confines the files the theme names (imports, images, fonts) to this directory; see
    /// ThemeParseOptions::root, checked under nativePathStyle() rules. The theme file's own path
    /// is the caller's and is not checked.
    /// Unset (the default): a theme file can read any file the process can.
    std::optional<std::string> root{};
    /// Replaces decoding for theme images. The request has the joined path and svgScale =
    /// Context::largestWindowScale(); the loaded image draws at the density it reports. A message
    /// becomes an Error at the image (with "cannot load image"), so the theme is not applied.
    /// Empty means decodeImage over `read`. Change detection still hashes each image path through
    /// `read`, so an image the host loader finds but `read` cannot open is not watched (edits to
    /// it need reload()).
    ImageLoader imageLoader{};
    /// Registers an `@font`: the family, the joined path and the file's bytes. Called once per
    /// (family, path) for the ThemeFile's life. Returns std::nullopt when the font is registered,
    /// or a message, which becomes a Warning at the `@font` (in diagnostics() and onDiagnostics);
    /// either way it is not called again for that font (a later parse repeats the Warning while
    /// the font file is unchanged). Empty: each `@font` gives the Warning
    /// "fonts need a loader: '<path>' is not loaded".
    std::function<std::optional<std::string>(const ThemeFontRef&, std::span<const std::byte>)> loadFont{};
    /// Called after a parse that produced diagnostics (Errors or Warnings), once per distinct
    /// content: polling the same broken content again does not call it again.
    std::function<void(std::span<const ThemeDiagnostic>)> onDiagnostics{};
};

/// A theme file loaded into one live Theme, with hot reload by content polling.
///
/// The constructor parses the file at once. theme() is one object for the ThemeFile's whole
/// life: a successful reload copies the new content into it with Theme::assign, so every widget
/// using it (Context::setTheme(file.theme()) or a scoped Widget::setTheme) re-resolves on the
/// next Context::update(). If the first parse fails, the theme holds themes::dark()'s content,
/// so the app still runs while the file is fixed.
///
/// Watching: with options.watch, a Context timer calls poll() every pollSeconds. poll() reads
/// every file the last parse read (the file, its imports, images and fonts; after a failed parse
/// also the last good parse's files) and hashes the bytes (FNV-1a 64; a missing file has its own
/// value). A changed set of hashes is applied only once the same set has been seen on two
/// consecutive polls, so a half-saved file is never applied; the parse then uses exactly the
/// bytes that poll read. A file the parse reads for the first time (such as a newly added
/// `@import`) is read then and is not stability-checked: if it is mid-save the parse may fail or
/// apply it, and the next stable content of it is applied by later polls. A change shows 0.25 to
/// 0.5 s after the save.
///
/// Cost: each poll reads and hashes every watched file, about 1 to 2 ms per MB on a desktop
/// with the files cached (more on a slow disk or device), and keeps the bytes only on a poll that
/// may parse. With large images
/// or fonts, use watch = false (and reload() on demand) or a larger pollSeconds.
///
/// A failed parse keeps the previous theme, sets ok() false and reports through onDiagnostics
/// (once per distinct content). Polling never re-parses content it already parsed.
///
/// A read, imageLoader or loadFont callback that throws is caught: the file counts as unreadable
/// (or the image or font as not loaded) and the parse gets the Error "... threw: <what()>", so
/// the theme is not applied. Its hashes are still recorded, so the poll timer does not retry
/// the same content. Inside poll() a throwing read counts as a missing file. No exception from
/// these callbacks leaves the constructor, reload(), poll() or Context::update().
///
/// Font diagnostics are located at the `@font`'s path in the theme file (ThemeFontRef::file, line
/// and column) and name the font file in the message.
///
/// Scale: every parse uses imageScale = ctx.largestWindowScale() (image-set() chooses by it) and
/// rasterises SVG images at that scale, with ResolvedImage::density = that scale, so they draw
/// texel-exact at it (PNG and JPEG have density 1). options.imageLoader is asked with svgScale =
/// that scale, and its images have the density it reports. When Context::windowScalesChanged is
/// emitted (inside update(), before styles) and the last applied parse used an SVG, an image-set
/// or an image from options.imageLoader at another scale, the ThemeFile parses again: a
/// reload with the retire rule below and `reloaded` emitted, so the same update paints crisp.
///
/// Texture names: each parse resolves its texture() names through Context::resolveTextureName,
/// once per name, so a reload asks the host's resolver again. Without a Context resolver every
/// texture() is the Warning "unknown texture '<name>'"; the skin is kept and draws once a resolver
/// set later resolves the name (setTextureResolver marks every name pending). A resolver that
/// throws is the Error "texture resolver threw: <what()>" (the theme is not applied).
///
/// Units: in a theme file the slices, and an image()'s region and frames gap, are in 1x image
/// units, multiplied by the image's total density (the raster density, such as an SVG's scale,
/// times any written Nx) into texture pixels, so one theme draws the same art at every scale. A
/// texture() name's region and gap are in the resolved texture's pixels (relative to its region).
///
/// Textures: ThemeFile owns the textures its skins use. A failed parse destroys the ones it
/// created. A successful reload keeps the replaced
/// textures until the next Context::update() (a zero-delay timer destroys them there), which
/// also re-resolves every widget before anything paints again, so no frame, painted or prepared,
/// draws a destroyed texture. The destructor destroys every texture it owns.
///
/// Trust: a theme file can read any file the process can. Its `@import`, image() and `@font` paths
/// may be absolute or climb with "..", and its diagnostics quote up to 64 bytes of each name they
/// parsed (file paths in full). Load theme files you trust, or set options.root to confine them.
/// Only regular files are read (never a FIFO or a device), each up to options.maxFileBytes.
///
/// Fonts are registered once per (family, path). A changed font file gives the Warning "font files
/// are not reloaded; restart to apply", because a FontProvider only appends faces.
///
/// Lifetime: destroy a ThemeFile before its Context, and render no frame afterwards while widgets
/// still use its theme (the theme then names destroyed textures, which draw nothing). wb::App
/// destroys its ThemeFiles right before its Context. A ThemeFile may be destroyed from its own
/// `reloaded` slots and onDiagnostics; the other callbacks must not destroy it or call reload()
/// or poll(). UI thread only.
class ThemeFile {
public:
    ThemeFile(Context& ctx, std::string path, ThemeFileOptions options = {});
    ~ThemeFile();
    ThemeFile(const ThemeFile&) = delete;
    ThemeFile& operator=(const ThemeFile&) = delete;
    ThemeFile(ThemeFile&&) = delete;
    ThemeFile& operator=(ThemeFile&&) = delete;

    /// The same object for the ThemeFile's whole life.
    std::shared_ptr<Theme> theme() const { return theme_; }
    /// Whether the last parse had no Error.
    bool ok() const { return ok_; }
    /// The last parse's diagnostics.
    std::span<const ThemeDiagnostic> diagnostics() const { return diagnostics_; }
    const std::string& path() const { return path_; }

    /// Re-reads every file and parses now (no stability check). Returns whether it applied.
    bool reload();
    /// One timer step (see above). Returns whether it reloaded.
    bool poll();

    /// Emitted after each successful reload (not for the constructor's parse).
    Signal<> reloaded;

private:
    /// Each file's hash; nullopt for a file that could not be read.
    using Hashes = std::map<std::string, std::optional<std::uint64_t>>;
    using Snapshot = std::map<std::string, std::optional<std::string>>;
    bool parse(Snapshot snapshot, bool initial);
    void armPoll();
    void retire(std::vector<ImageAsset> old);

    Context& ctx_;
    std::string path_;
    ThemeFileOptions options_;
    std::shared_ptr<Theme> theme_;
    bool ok_ = false;
    std::vector<ThemeDiagnostic> diagnostics_;
    Hashes watched_;                     ///< what poll() compares against
    std::vector<std::string> lastGood_;  ///< the last successful parse's files
    std::optional<Hashes> pending_;      ///< a changed set seen once, waiting for a second poll
    std::optional<std::uint64_t> lastKey_;  ///< the last parse's content (see onDiagnostics)
    /// A font loadFont was called for: the hash of the file it got, and its Warning (repeated by
    /// later parses), if it returned one.
    struct FontRecord {
        std::optional<std::uint64_t> hash;
        std::optional<std::string> warning;
    };
    /// The fonts loadFont was called for, by (family, path).
    std::map<std::pair<std::string, std::string>, FontRecord> fonts_;
    std::vector<ImageAsset> textures_;
    std::vector<ImageAsset> retired_;
    TimerId pollTimer_ = TimerId::Invalid;
    TimerId retireTimer_ = TimerId::Invalid;
    /// The last applied parse rasterised an SVG or chose from an image-set, at parsedScale_.
    bool scaleDependent_ = false;
    float parsedScale_ = 1;
    ScopedConnection scaleConnection_;
    /// Set false by the destructor: a callback that destroyed this ThemeFile is detected.
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

/// @}

}  // namespace wb
