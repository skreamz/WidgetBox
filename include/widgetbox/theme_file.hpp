#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/theme.hpp"

namespace wb {

// One problem found while parsing a theme file. Lines and columns are 1-based; columns count
// bytes (after a leading UTF-8 BOM).
struct ThemeDiagnostic {
    enum class Severity { Error, Warning } severity = Severity::Error;
    std::string file;
    int line = 0, column = 0;
    std::string message;
    // "<file>:<line>:<column>: error: <message>" (or "warning:").
    std::string format() const;
};

// Reads a whole file; nullopt when it cannot be read.
using FileReader = std::function<std::optional<std::string>(const std::string& path)>;

// A theme image, already uploaded: the texture and its size in pixels.
struct ResolvedImage {
    TextureId texture{TextureId::Invalid};
    Size textureSize{};
};
// Turns a theme image path (already joined to the theme file's directory) into a texture;
// nullopt when the image cannot be loaded.
using ImageResolver = std::function<std::optional<ResolvedImage>(const std::string& path)>;

// An @font statement: the family name and the font file's path (joined to the theme file's
// directory). The parser only records it; loading is the caller's.
struct ThemeFontRef {
    std::string family, path;
};

struct ThemeParseOptions {
    // The name of the source text, used in diagnostics and to resolve relative imports and
    // images. A name in angle brackets (the default) is not a file.
    std::string path = "<memory>";
    // Reads @import files. Empty: an @import is an error.
    FileReader read{};
    // Loads skin images. Empty: an image() is an error.
    ImageResolver resolveImage{};
};

struct ThemeParseResult {
    // Null unless ok().
    std::shared_ptr<Theme> theme;
    std::vector<ThemeDiagnostic> diagnostics;
    // Every path read, in first-read order, each once: the root (when the options' path names a
    // file), imports and images, including the ones that could not be read.
    std::vector<std::string> files;
    std::vector<ThemeFontRef> fonts;
    // True when no diagnostic is an Error (Warnings are allowed).
    bool ok() const;
};

// Parses .wbtheme text into a Theme (see docs/guides/theming.md for the grammar). Locale-free
// and deterministic; files are read only through `options.read` and `options.resolveImage`.
ThemeParseResult parseTheme(std::string_view source, const ThemeParseOptions& options = {});

// Resolves `relative` against the file `baseFile`: an absolute `relative` (a leading '/' or
// '\\', or a drive "X:") is returned as is; otherwise it is appended to baseFile's directory
// (up to its last '/' or '\\'), or returned as is when baseFile has no directory part.
std::string joinThemePath(std::string_view baseFile, std::string_view relative);

}  // namespace wb
