// file: URIs (built with or without the LSP client).
#include "widgetbox/code/uri.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace wb::code {

namespace {

bool isAlpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

bool isUnreserved(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
           c == '_' || c == '~';
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Percent-decodes `s`; nullopt when a '%' is not followed by two hex digits.
std::optional<std::string> decode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') {
            out += s[i];
            continue;
        }
        const int hi = i + 1 < s.size() ? hexValue(s[i + 1]) : -1;
        const int lo = i + 2 < s.size() ? hexValue(s[i + 2]) : -1;
        if (hi < 0 || lo < 0) return std::nullopt;
        out += static_cast<char>(hi * 16 + lo);
        i += 2;
    }
    return out;
}

// Whether `s` holds an encoded '/' (%2F) or, with `backslash`, an encoded '\\' (%5C), in either
// case.
bool hasEncodedSeparator(std::string_view s, bool backslash) {
    for (std::size_t i = 0; i + 2 < s.size(); ++i) {
        if (s[i] != '%') continue;
        const char a = s[i + 1], b = s[i + 2];
        if (a == '2' && (b == 'F' || b == 'f')) return true;
        if (backslash && a == '5' && (b == 'C' || b == 'c')) return true;
    }
    return false;
}

// '\\' is a separator on Windows, and in a drive or UNC path everywhere; elsewhere it is an
// ordinary byte of a POSIX file name.
#ifdef _WIN32
constexpr bool kBackslashSeparates = true;
#else
constexpr bool kBackslashSeparates = false;
#endif

// Valid UTF-8 (no overlong forms, surrogates or code points past U+10FFFF) with no NUL.
bool validPathText(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto b = static_cast<unsigned char>(s[i]);
        if (b == 0) return false;
        if (b < 0x80) {
            ++i;
            continue;
        }
        std::size_t n = 0;
        std::uint32_t cp = 0, min = 0;
        if ((b & 0xE0) == 0xC0) {
            n = 1, cp = b & 0x1F, min = 0x80;
        } else if ((b & 0xF0) == 0xE0) {
            n = 2, cp = b & 0x0F, min = 0x800;
        } else if ((b & 0xF8) == 0xF0) {
            n = 3, cp = b & 0x07, min = 0x10000;
        } else {
            return false;
        }
        if (i + n >= s.size()) return false;
        for (std::size_t k = 1; k <= n; ++k) {
            const auto c = static_cast<unsigned char>(s[i + k]);
            if ((c & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (c & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += n + 1;
    }
    return true;
}

bool equalsIgnoringCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

}  // namespace

std::string pathToUri(std::string_view absolutePath) {
    std::string p(absolutePath);
    const bool drive = p.size() >= 2 && p[1] == ':' && isAlpha(p[0]);
    bool rewrite = drive || p.starts_with("\\\\");
    if constexpr (kBackslashSeparates) rewrite = true;  // not in the condition: MSVC C4127
    if (rewrite) {
        for (char& c : p)
            if (c == '\\') c = '/';
    }
    const bool unc = p.starts_with("//");
    // "file:" + "//server/share"; "file:///" + "C:/x"; "file://" + "/a/b".
    std::string out = unc ? "file:" : (drive || !p.starts_with('/')) ? "file:///" : "file://";
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto c = static_cast<unsigned char>(p[i]);
        if (isUnreserved(c) || c == '/' || (drive && i == 1)) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

std::optional<std::string> uriToPath(std::string_view uri) {
    if (uri.size() < 5 || !equalsIgnoringCase(uri.substr(0, 5), "file:")) return std::nullopt;
    std::string_view rest = uri.substr(5);
    rest = rest.substr(0, rest.find_first_of("?#"));  // a query or fragment is not part of the path
    // An encoded separator would make one segment two (or a host part of the path); an encoded
    // '\\' is refused where '\\' separates (on Windows; in drive and UNC paths, below).
    if (hasEncodedSeparator(rest, kBackslashSeparates)) return std::nullopt;
    const bool encodedBackslash = hasEncodedSeparator(rest, true);
    std::string_view authority;
    if (rest.starts_with("//")) {
        rest.remove_prefix(2);
        const std::size_t slash = rest.find('/');
        authority = rest.substr(0, slash);
        rest = slash == std::string_view::npos ? std::string_view() : rest.substr(slash);
    } else if (!rest.starts_with('/')) {
        return std::nullopt;  // "file:x" is relative
    }
    const std::optional<std::string> host = decode(authority);
    std::optional<std::string> path = decode(rest);
    if (!host || !path || !validPathText(*host) || !validPathText(*path)) return std::nullopt;
    if (!host->empty() && !equalsIgnoringCase(*host, "localhost")) {
        if (encodedBackslash) return std::nullopt;  // a UNC path
        return "//" + *host + (path->empty() ? std::string("/") : *path);
    }
    std::string& out = *path;
    // "/C:/x" and "/c:" are drive paths.
    if (out.size() >= 3 && out[0] == '/' && isAlpha(out[1]) && out[2] == ':' && (out.size() == 3 || out[3] == '/')) {
        if (encodedBackslash) return std::nullopt;
        out.erase(0, 1);
        if (out[0] >= 'a' && out[0] <= 'z') out[0] = static_cast<char>(out[0] - 'a' + 'A');
    }
    if (out.empty()) out = "/";
    return out;
}

}  // namespace wb::code
