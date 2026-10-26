#include "widgetbox/path.hpp"

#include <array>
#include <cstddef>
#include <vector>

namespace wb {

namespace {

bool isSeparator(char c, PathStyle style) { return c == '/' || (style == PathStyle::Windows && c == '\\'); }

char separatorFor(PathStyle style) { return style == PathStyle::Windows ? '\\' : '/'; }

bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool equalsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (lowerAscii(a[i]) != lowerAscii(b[i])) return false;
    return true;
}

bool namesEqual(std::string_view a, std::string_view b, PathStyle style) {
    return style == PathStyle::Windows ? equalsNoCase(a, b) : a == b;
}

enum class RootKind {
    Relative,       // no root
    Separator,      // "/" (Posix, absolute) or "\\" (Windows, relative to the current drive)
    Drive,          // Windows "C:"
    DriveAbsolute,  // Windows "C:\\"
    Unc,            // Windows "\\\\server\\share"
};

struct Root {
    RootKind kind = RootKind::Relative;
    char drive = 0;
    std::string_view server, share;
    std::size_t length = 0;  // bytes of the raw path the root covers
    bool anchored() const {
        return kind == RootKind::Separator || kind == RootKind::DriveAbsolute || kind == RootKind::Unc;
    }
};

Root parseRoot(std::string_view p, PathStyle style) {
    Root r;
    if (style == PathStyle::Posix) {
        if (!p.empty() && p[0] == '/') {
            r.kind = RootKind::Separator;
            r.length = 1;
        }
        return r;
    }
    if (p.size() >= 2 && isSeparator(p[0], style) && isSeparator(p[1], style)) {
        r.kind = RootKind::Unc;
        std::size_t i = 2;
        std::size_t start = i;
        while (i < p.size() && !isSeparator(p[i], style)) ++i;
        r.server = p.substr(start, i - start);
        while (i < p.size() && isSeparator(p[i], style)) ++i;
        start = i;
        while (i < p.size() && !isSeparator(p[i], style)) ++i;
        r.share = p.substr(start, i - start);
        r.length = i;
    } else if (p.size() >= 2 && isAlpha(p[0]) && p[1] == ':') {
        r.drive = p[0];
        const bool sep = p.size() >= 3 && isSeparator(p[2], style);
        r.kind = sep ? RootKind::DriveAbsolute : RootKind::Drive;
        r.length = sep ? 3 : 2;
    } else if (!p.empty() && isSeparator(p[0], style)) {
        r.kind = RootKind::Separator;
        r.length = 1;
    }
    return r;
}

struct Parsed {
    Root root;
    std::vector<std::string_view> names;  // resolved: no ".", no empty, ".." only leading
};

// Splits and resolves the names after the root, iteratively. Under Windows rules (unless
// `literal`) each name loses its trailing dots and spaces first, and a name of only dots and
// spaces with two or more dots is "..". `literal` reads every name as written: only "." and
// ".." are special.
Parsed parse(std::string_view p, PathStyle style, bool literal = false) {
    Parsed out;
    out.root = parseRoot(p, style);
    const bool anchored = out.root.anchored();
    std::size_t i = out.root.length;
    while (i < p.size()) {
        std::size_t end = i;
        while (end < p.size() && !isSeparator(p[end], style)) ++end;
        std::string_view name = p.substr(i, end - i);
        i = end + 1;
        if (style == PathStyle::Windows && !literal) {
            std::size_t dots = 0;
            bool onlyDotsAndSpaces = true;
            for (const char c : name) {
                if (c == '.') ++dots;
                else if (c != ' ') onlyDotsAndSpaces = false;
            }
            if (onlyDotsAndSpaces) {
                name = dots >= 2 ? std::string_view("..") : std::string_view();
            } else {
                while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.remove_suffix(1);
            }
        }
        if (name.empty() || name == ".") continue;
        if (name == "..") {
            if (!out.names.empty() && out.names.back() != "..") out.names.pop_back();
            else if (!anchored) out.names.push_back(name);
            continue;
        }
        out.names.push_back(name);
    }
    return out;
}

std::string assemble(const Parsed& p, PathStyle style) {
    const char sep = separatorFor(style);
    std::string out;
    switch (p.root.kind) {
    case RootKind::Relative: break;
    case RootKind::Separator: out += sep; break;
    case RootKind::Drive: out += p.root.drive; out += ':'; break;
    case RootKind::DriveAbsolute:
        out += p.root.drive;
        out += ':';
        out += sep;
        break;
    case RootKind::Unc:
        out += "\\\\";
        out += p.root.server;
        if (!p.root.share.empty()) {
            out += '\\';
            out += p.root.share;
        }
        break;
    }
    // A relative Windows result whose first name looks like a drive ("C:" from "a\\..\\C:\\x")
    // would read back as a drive root: ".\\" keeps it a relative name.
    if (style == PathStyle::Windows && p.root.kind == RootKind::Relative && !p.names.empty() &&
        p.names[0].size() >= 2 && isAlpha(p.names[0][0]) && p.names[0][1] == ':')
        out += ".\\";
    for (std::size_t k = 0; k < p.names.size(); ++k) {
        if (k > 0 || p.root.kind == RootKind::Unc) out += sep;
        out += p.names[k];
    }
    if (out.empty()) out = ".";
    return out;
}

bool sameRoot(const Root& a, const Root& b, PathStyle style) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case RootKind::Drive:
    case RootKind::DriveAbsolute: return lowerAscii(a.drive) == lowerAscii(b.drive);
    case RootKind::Unc: return namesEqual(a.server, b.server, style) && namesEqual(a.share, b.share, style);
    default: return true;
    }
}

// A UNC root that is malformed or in the device namespace ("\\\\.\\", "\\\\?\\"), where lexical
// rules do not hold.
bool unusualUnc(const Root& r) {
    if (r.kind != RootKind::Unc) return false;
    if (r.server.empty() || r.share.empty()) return true;
    bool onlyDotsAndSpaces = true;
    for (const char c : r.server) {
        if (c == '?') return true;
        if (c != '.' && c != ' ') onlyDotsAndSpaces = false;
    }
    return onlyDotsAndSpaces;
}

// A Windows name (trailing dots and spaces already gone) that may alias something outside a
// directory: a device name, a stream, or an 8.3 short name.
bool windowsAliasName(std::string_view name) {
    if (name.find(':') != std::string_view::npos) return true;
    for (std::size_t i = 0; i + 1 < name.size(); ++i)
        if (name[i] == '~' && name[i + 1] >= '0' && name[i + 1] <= '9') return true;
    std::string_view base = name.substr(0, name.find('.'));
    while (!base.empty() && base.front() == ' ') base.remove_prefix(1);
    while (!base.empty() && base.back() == ' ') base.remove_suffix(1);
    static constexpr std::array<std::string_view, 6> kDevices{"con", "prn", "aux", "nul", "conin$", "conout$"};
    for (const std::string_view d : kDevices)
        if (equalsNoCase(base, d)) return true;
    if (base.size() >= 4) {
        const std::string_view stem = base.substr(0, 3);
        if (equalsNoCase(stem, "com") || equalsNoCase(stem, "lpt")) {
            const std::string_view tail = base.substr(3);
            if (tail.size() == 1 && tail[0] >= '0' && tail[0] <= '9') return true;
            // Superscript one, two and three (U+00B9, U+00B2, U+00B3) in UTF-8.
            if (tail == "\xC2\xB9" || tail == "\xC2\xB2" || tail == "\xC2\xB3") return true;
        }
    }
    return false;
}

// `rest` (relative, no root) appended to `dir` with one separator between them.
std::string concatRelative(std::string_view dir, std::string_view rest, PathStyle style) {
    std::string out(dir);
    const Root r = parseRoot(dir, style);
    const bool needsSeparator = !out.empty() && !isSeparator(out.back(), style) &&
                                !(r.kind == RootKind::Drive && r.length == dir.size());
    if (needsSeparator) out += separatorFor(style);
    out += rest;
    return out;
}

}  // namespace

std::string normalizePath(std::string_view path, PathStyle style) { return assemble(parse(path, style), style); }

std::string joinPath(std::string_view dir, std::string_view name, PathStyle style) {
    if (name.empty()) return normalizePath(dir, style);
    if (dir.empty() || isAbsolutePath(name, style)) return normalizePath(name, style);
    const Root n = parseRoot(name, style);
    if (n.kind == RootKind::Separator) {  // Windows "\\x": keeps dir's drive or share
        const Root d = parseRoot(dir, style);
        if (d.kind == RootKind::Unc) return normalizePath(std::string(dir.substr(0, d.length)) + std::string(name), style);
        if (d.kind == RootKind::Drive || d.kind == RootKind::DriveAbsolute)
            return normalizePath(std::string(dir.substr(0, 2)) + std::string(name), style);
        return normalizePath(name, style);
    }
    if (n.kind == RootKind::Drive) {  // Windows "C:x": appended only on the same drive
        const Root d = parseRoot(dir, style);
        const bool sameDrive = (d.kind == RootKind::Drive || d.kind == RootKind::DriveAbsolute) &&
                               lowerAscii(d.drive) == lowerAscii(n.drive);
        if (!sameDrive) return normalizePath(name, style);
        return normalizePath(concatRelative(dir, name.substr(2), style), style);
    }
    return normalizePath(concatRelative(dir, name, style), style);
}

std::string parentPath(std::string_view path, PathStyle style) {
    Parsed p = parse(path, style);
    if (!p.names.empty() && p.names.back() != "..") p.names.pop_back();
    else if (!p.root.anchored()) p.names.push_back("..");
    return assemble(p, style);
}

std::string_view fileName(std::string_view path, PathStyle style) {
    const std::size_t rootLength = parseRoot(path, style).length;
    std::size_t end = path.size();
    while (end > rootLength && isSeparator(path[end - 1], style)) --end;
    std::size_t start = end;
    while (start > rootLength && !isSeparator(path[start - 1], style)) --start;
    return path.substr(start, end - start);
}

std::string_view fileExtension(std::string_view name) {
    std::size_t first = 0;
    while (first < name.size() && name[first] == '.') ++first;
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot < first || dot + 1 == name.size()) return {};
    return name.substr(dot);
}

bool isAbsolutePath(std::string_view path, PathStyle style) {
    const RootKind k = parseRoot(path, style).kind;
    if (style == PathStyle::Posix) return k == RootKind::Separator;
    return k == RootKind::DriveAbsolute || k == RootKind::Unc;
}

bool pathsEqual(std::string_view a, std::string_view b, PathStyle style) {
    const Parsed x = parse(a, style), y = parse(b, style);
    if (!sameRoot(x.root, y.root, style) || x.names.size() != y.names.size()) return false;
    for (std::size_t k = 0; k < x.names.size(); ++k)
        if (!namesEqual(x.names[k], y.names[k], style)) return false;
    return true;
}

namespace {

// isPathWithin for one reading of the names (see parse).
bool within(std::string_view root, std::string_view path, PathStyle style, bool literal) {
    const Parsed r = parse(root, style, literal), q = parse(path, style, literal);
    if (!sameRoot(r.root, q.root, style) || q.names.size() < r.names.size()) return false;
    for (std::size_t k = 0; k < q.names.size(); ++k) {
        if (k < r.names.size()) {
            if (!namesEqual(q.names[k], r.names[k], style)) return false;
        } else if (q.names[k] == ".." || (style == PathStyle::Windows && windowsAliasName(q.names[k]))) {
            return false;
        }
    }
    return true;
}

// A Windows path in the NT namespace ("\\??\\...", which Win32 passes through unparsed): its
// first raw name after a separator root is "??".
bool ntPrefix(std::string_view p) {
    const Root r = parseRoot(p, PathStyle::Windows);
    if (r.kind != RootKind::Separator) return false;
    std::size_t end = r.length;
    while (end < p.size() && !isSeparator(p[end], PathStyle::Windows)) ++end;
    return p.substr(r.length, end - r.length) == "??";
}

}  // namespace

bool isPathWithin(std::string_view root, std::string_view path, PathStyle style) {
    if (root.find('\0') != std::string_view::npos || path.find('\0') != std::string_view::npos) return false;
    if (style == PathStyle::Posix) return within(root, path, style, false);
    if (unusualUnc(parseRoot(root, style)) || unusualUnc(parseRoot(path, style))) return false;
    if (ntPrefix(root) || ntPrefix(path)) return false;
    // Windows trims trailing dots and spaces only from the last name, and "..." is a valid
    // name, so the path must be inside under both readings: trimmed, and as written.
    return within(root, path, style, false) && within(root, path, style, true);
}

bool matchesFilePattern(std::string_view name, std::string_view pattern) {
    // One step past the UTF-8 character starting at i.
    const auto nextChar = [&](std::size_t i) {
        ++i;
        while (i < name.size() && (static_cast<unsigned char>(name[i]) & 0xC0) == 0x80) ++i;
        return i;
    };
    constexpr std::size_t kNoStar = std::string_view::npos;
    std::size_t n = 0, p = 0, starP = kNoStar, starN = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            starP = p++;
            starN = n;
        } else if (p < pattern.size() && pattern[p] == '?') {
            n = nextChar(n);
            ++p;
        } else if (p < pattern.size() && lowerAscii(pattern[p]) == lowerAscii(name[n])) {
            ++n;
            ++p;
        } else if (starP != kNoStar) {
            // The last star takes one more character and matching resumes after it.
            p = starP + 1;
            starN = nextChar(starN);
            n = starN;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

}  // namespace wb
