#pragma once

#include <string>
#include <string_view>

namespace wb {

/// @addtogroup editor
/// @{

/// Lexical path helpers. Nothing here asks the OS anything: no file is opened, no symbolic link
/// or short name is resolved, and the current directory is never consulted. Every helper takes
/// the rules to apply, so Windows rules work (and are tested) on every host.
///
/// Posix rules: '/' is the only separator; a leading '/' is the root (several collapse to one);
/// every other byte, '\\' and ':' included, is part of a name; names compare byte for byte.
///
/// Windows rules: '/' and '\\' are both separators and '\\' is written. A path's root is one of
///   "C:\\"            a drive with a separator (absolute),
///   "C:"              a drive alone (relative to that drive's current directory),
///   "\\\\server\\share" a UNC share (absolute; ".." never climbs above the share),
///   "\\"              a separator alone (relative to the current drive),
/// or nothing (a relative path). Names compare ASCII case-insensitively, and each name loses its
/// trailing dots and spaces before it is compared or resolved ("a. " is "a"), as Windows itself
/// does; a name made only of dots and spaces with two or more dots ("...", ".. ") counts as "..".
enum class PathStyle { Posix, Windows };

/// The rules of the platform this was compiled for: Windows when _WIN32 is defined, else Posix.
/// A compile-time answer; no OS call.
constexpr PathStyle nativePathStyle() {
#ifdef _WIN32
    return PathStyle::Windows;
#else
    return PathStyle::Posix;
#endif
}

/// The path with "." and empty names dropped and ".." resolved lexically: ".." removes the name
/// before it; with none before it, it is dropped after an absolute or separator root ("/../x"
/// gives "/x") and kept otherwise ("a/../../b" gives "../b", "C:.." stays "C:.."). The root is
/// kept; a trailing separator is dropped (except the root's own). An empty result is "." for a
/// relative path. Under Windows rules a relative result whose first name looks like a drive is
/// written after ".\\" ("a\\..\\C:\\x" gives ".\\C:\\x"), so it never reads back as a root.
/// Iterative: any length or depth is fine.
std::string normalizePath(std::string_view path, PathStyle style);

/// `name` appended to the directory `dir`, normalised. An absolute `name` replaces `dir`. Under
/// Windows rules a separator-rooted name ("\\x") keeps dir's drive or share, and a drive-relative
/// name ("C:x") is appended when dir is on that drive and replaces dir otherwise. An empty
/// `name` gives dir normalised; an empty `dir` gives name normalised.
std::string joinPath(std::string_view dir, std::string_view name, PathStyle style);

/// The normalised directory holding `path`. The root's parent is the root ("/" stays "/",
/// "C:\\" stays "C:\\", "\\\\srv\\share\\d" gives "\\\\srv\\share"); a relative path's parent is
/// lexical ("a" gives ".", ".." gives "../..").
std::string parentPath(std::string_view path, PathStyle style);

/// The last name of `path` as written (trailing separators ignored), a view into `path`; empty
/// when the path is only a root. Not normalised: "a/.." gives "..".
std::string_view fileName(std::string_view path, PathStyle style);

/// The extension of a file name, from its last '.' (".png" for "shot.png", ".gz" for
/// "a.tar.gz"). Empty when there is none, when the name ends with the '.', and for dot files
/// such as ".profile" (leading dots do not start an extension).
std::string_view fileExtension(std::string_view name);

/// Posix: a leading '/'. Windows: a drive with a separator ("C:\\") or a UNC path ("\\\\srv\\s");
/// "C:x" and "\\x" depend on the current drive or directory and are not absolute.
bool isAbsolutePath(std::string_view path, PathStyle style);

/// Whether the two paths name the same place lexically: equal after normalizePath, roots and
/// names compared under the style's rules (ASCII case-insensitive under Windows rules).
bool pathsEqual(std::string_view a, std::string_view b, PathStyle style);

/// Whether `path` lies inside the directory `root` (or is `root`), lexically, after both are
/// normalised: the same kind of root (both relative, or the same drive, share or separator
/// root), root's names as a prefix of path's, and no ".." past them. A relative root is relative
/// to the current directory ("" is the current directory): it never contains an absolute or
/// rooted path, nor one that starts with "..". Meant for confinement, so it refuses too much
/// rather than too little: false when either path holds a NUL byte. Under Windows rules the
/// path must be inside under two readings of its names: trimmed as described above, and as
/// written (only "." and ".." special), because Win32 trims trailing dots and spaces only from
/// the last name and "..." is a valid name; so "C:\\Root \\x" and "C:\\a\\...\\Root\\x" are not
/// inside "C:\\Root", nor is "C:\\Root.\\x". Names compare ASCII case-insensitively, which
/// assumes case-insensitive directories (a directory made case-sensitive, as WSL can, is not
/// modelled). It is also false under Windows rules when a name past the root is a device
/// name (CON, PRN, AUX, NUL, CONIN$, CONOUT$, COM0-COM9, LPT0-LPT9 and COM or LPT with a superscript
/// 1, 2 or 3; any case, any extension, trailing spaces ignored), holds a ':' (an alternate data
/// stream), or looks like an 8.3 short name ('~' followed by a digit), since each can name something
/// outside the root; and when either path is in the device namespace ("\\\\.\\" or "\\\\?\\") or the
/// NT namespace (a first name "??" after a separator root, as in "\\??\\UNC\\srv"), or a UNC path
/// lacks its server or share. Symbolic links are not resolved: confine a directory you control.
bool isPathWithin(std::string_view root, std::string_view path, PathStyle style);

/// Whether the file name `name` matches `pattern`, where `'*'` matches any run of characters
/// (also none) and '?' exactly one UTF-8 character; every other byte matches itself, ASCII
/// case-insensitively on every platform (`"*.png"` matches "SHOT.PNG"). The whole name must match.
bool matchesFilePattern(std::string_view name, std::string_view pattern);

/// @}

}  // namespace wb
