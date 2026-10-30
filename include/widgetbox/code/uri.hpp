#pragma once
// widgetbox::code file URIs: what the LSP client names documents and the workspace root with
// (and what a host converts a definition's uri back with). No OS calls: paths are strings.

#include <optional>
#include <string>
#include <string_view>

namespace wb::code {

// A file: URI for an absolute path. Backslashes become '/'; a drive path "C:/x" becomes
// "file:///C:/x", a UNC path "//server/share" becomes "file://server/share", a POSIX path "/a b"
// becomes "file:///a%20b". Bytes outside A-Z a-z 0-9 - . _ ~ / (and a drive's colon) are
// percent-encoded in upper-case hex (UTF-8 bytes one by one).
std::string pathToUri(std::string_view absolutePath);

// The path of a file: URI (the scheme is case-insensitive), percent-decoded; a query or fragment
// is dropped. An empty authority or "localhost" is local; another authority gives "//host/path".
// A drive path comes back without the leading '/' and with an upper-case letter: "file:///C:/x"
// and "file:///c%3A/x" both give "C:/x". nullopt for another scheme or an invalid escape.
std::optional<std::string> uriToPath(std::string_view uri);

}  // namespace wb::code
