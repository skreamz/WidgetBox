#pragma once
/// @file
/// widgetbox::code file URIs: what the LSP client names documents and the workspace root with
/// (and what a host converts a definition's uri back with). No OS calls: paths are strings.

#include <optional>
#include <string>
#include <string_view>

namespace wb::code {

/// @addtogroup editor
/// @{

/// A file: URI for an absolute path. Backslashes become '/' in a drive path, in a path starting
/// with two backslashes and, on Windows, in every path (elsewhere '\' is an ordinary file-name
/// byte, encoded as %5C). A drive path "C:/x" becomes "file:///C:/x", a UNC path "//server/share"
/// becomes "file://server/share", a POSIX path "/a b" becomes "file:///a%20b". Bytes outside A-Z
/// a-z 0-9 - . _ ~ / (and a drive's colon) are percent-encoded in upper-case hex (UTF-8 bytes one
/// by one).
std::string pathToUri(std::string_view absolutePath);

/// The path of a file: URI (the scheme is case-insensitive), percent-decoded; a query or fragment
/// is dropped. An empty authority or "localhost" is local; another authority gives "//host/path".
/// A drive path comes back without the leading '/' and with an upper-case letter: "file:///C:/x"
/// and "file:///c%3A/x" both give "C:/x", so a path with a lower-case drive letter does not
/// round-trip ("c:/x" -> "file:///c:/x" -> "C:/x"). A uri from a server is untrusted: nullopt for
/// another scheme, an invalid escape, an encoded NUL, an encoded '/' (%2F), an encoded '\' (%5C)
/// on Windows or in a drive or UNC path, a relative path ("file:x") or text that is not valid
/// UTF-8. ".." segments are kept as they are (not resolved): a host that must stay inside a
/// folder checks the path itself.
std::optional<std::string> uriToPath(std::string_view uri);

/// @}

}  // namespace wb::code
