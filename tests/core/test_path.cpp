// Lexical path helpers (widgetbox/path.hpp) under Posix and Windows rules, on every host.
#include <doctest/doctest.h>

#include <string>
#include <string_view>

#include "widgetbox/path.hpp"

namespace {

using wb::PathStyle;
constexpr PathStyle kPosix = PathStyle::Posix;
constexpr PathStyle kWin = PathStyle::Windows;

}  // namespace

TEST_CASE("nativePathStyle is the compile-time platform answer") {
#ifdef _WIN32
    CHECK(wb::nativePathStyle() == kWin);
#else
    CHECK(wb::nativePathStyle() == kPosix);
#endif
}

TEST_CASE("normalizePath resolves dot segments and keeps the root") {
    CHECK(wb::normalizePath("/a/./b/../c", kPosix) == "/a/c");
    CHECK(wb::normalizePath("/../x", kPosix) == "/x");
    CHECK(wb::normalizePath("a/../../b", kPosix) == "../b");
    CHECK(wb::normalizePath("", kPosix) == ".");
    CHECK(wb::normalizePath("a/..", kPosix) == ".");
    CHECK(wb::normalizePath("/", kPosix) == "/");
    CHECK(wb::normalizePath("//a//b/", kPosix) == "/a/b");
    CHECK(wb::normalizePath("a\\b/../c", kPosix) == "c");  // '\\' is an ordinary character
    CHECK(wb::normalizePath("C:/a/../..", kPosix) == ".");  // "C:" is an ordinary segment

    CHECK(wb::normalizePath("C:/a\\b/..", kWin) == "C:\\a");
    CHECK(wb::normalizePath("\\\\srv\\share\\..\\x", kWin) == "\\\\srv\\share\\x");
    CHECK(wb::normalizePath("//srv/share/a/../..", kWin) == "\\\\srv\\share");
    CHECK(wb::normalizePath("C:", kWin) == "C:");
    CHECK(wb::normalizePath("C:/", kWin) == "C:\\");
    CHECK(wb::normalizePath("C:\\..\\..", kWin) == "C:\\");
    CHECK(wb::normalizePath("C:a\\..\\..", kWin) == "C:..");  // drive-relative keeps ".."
    CHECK(wb::normalizePath("\\a\\..\\..\\b", kWin) == "\\b");
    CHECK(wb::normalizePath("a. \\b..\\...\\c", kWin) == "a\\c");  // trailing dots and spaces go; "..." is ".."
    CHECK(wb::normalizePath("a\\. \\b", kWin) == "a\\b");
}

TEST_CASE("parentPath stops at the root and keeps a UNC share") {
    CHECK(wb::parentPath("/", kPosix) == "/");
    CHECK(wb::parentPath("/a", kPosix) == "/");
    CHECK(wb::parentPath("/a/b/", kPosix) == "/a");
    CHECK(wb::parentPath("a", kPosix) == ".");
    CHECK(wb::parentPath("..", kPosix) == "../..");
    CHECK(wb::parentPath("C:\\", kWin) == "C:\\");
    CHECK(wb::parentPath("C:\\a", kWin) == "C:\\");
    CHECK(wb::parentPath("\\\\srv\\share\\d", kWin) == "\\\\srv\\share");
    CHECK(wb::parentPath("\\\\srv\\share", kWin) == "\\\\srv\\share");
    CHECK(wb::parentPath("C:/x/y", kWin) == "C:\\x");
}

TEST_CASE("joinPath, fileName and fileExtension") {
    CHECK(wb::joinPath("/a/b", "c.txt", kPosix) == "/a/b/c.txt");
    CHECK(wb::joinPath("/a/b", "../c", kPosix) == "/a/c");
    CHECK(wb::joinPath("/a/b", "/etc", kPosix) == "/etc");  // an absolute name replaces dir
    CHECK(wb::joinPath("", "x", kPosix) == "x");
    CHECK(wb::joinPath("a", "", kPosix) == "a");
    CHECK(wb::joinPath("C:\\a", "b/c", kWin) == "C:\\a\\b\\c");
    CHECK(wb::joinPath("C:\\a", "D:\\x", kWin) == "D:\\x");
    CHECK(wb::joinPath("C:\\a", "\\\\srv\\s\\x", kWin) == "\\\\srv\\s\\x");
    CHECK(wb::joinPath("C:\\a", "\\x", kWin) == "C:\\x");  // rooted: keeps dir's drive
    CHECK(wb::joinPath("\\\\srv\\s\\a", "\\x", kWin) == "\\\\srv\\s\\x");
    CHECK(wb::joinPath("C:\\a", "c:b", kWin) == "C:\\a\\b");  // same drive, drive-relative
    CHECK(wb::joinPath("C:\\a", "D:b", kWin) == "D:b");

    CHECK(wb::fileName("/a/b.txt", kPosix) == "b.txt");
    CHECK(wb::fileName("/a/b/", kPosix) == "b");
    CHECK(wb::fileName("/", kPosix) == "");
    CHECK(wb::fileName("name", kPosix) == "name");
    CHECK(wb::fileName("a\\b", kPosix) == "a\\b");
    CHECK(wb::fileName("C:\\a/b.txt", kWin) == "b.txt");
    CHECK(wb::fileName("C:b", kWin) == "b");
    CHECK(wb::fileName("C:\\", kWin) == "");
    CHECK(wb::fileName("\\\\srv\\share", kWin) == "");
    CHECK(wb::fileName("\\\\srv\\share\\f", kWin) == "f");

    CHECK(wb::fileExtension("shot.png") == ".png");
    CHECK(wb::fileExtension("a.tar.gz") == ".gz");
    CHECK(wb::fileExtension(".profile").empty());
    CHECK(wb::fileExtension("..").empty());
    CHECK(wb::fileExtension("README").empty());
    CHECK(wb::fileExtension("a.").empty());
    CHECK(wb::fileExtension(".config.json") == ".json");

    CHECK(wb::isAbsolutePath("/a", kPosix));
    CHECK_FALSE(wb::isAbsolutePath("a", kPosix));
    CHECK_FALSE(wb::isAbsolutePath("C:\\a", kPosix));
    CHECK(wb::isAbsolutePath("C:\\a", kWin));
    CHECK(wb::isAbsolutePath("c:/", kWin));
    CHECK(wb::isAbsolutePath("\\\\srv\\share", kWin));
    CHECK_FALSE(wb::isAbsolutePath("C:a", kWin));
    CHECK_FALSE(wb::isAbsolutePath("\\a", kWin));
    CHECK_FALSE(wb::isAbsolutePath("", kWin));
}

TEST_CASE("pathsEqual compares normalised paths, case-insensitively under Windows rules only") {
    CHECK(wb::pathsEqual("/a/./b/", "/a/b", kPosix));
    CHECK_FALSE(wb::pathsEqual("/A", "/a", kPosix));
    CHECK(wb::pathsEqual("C:/Dir/x.", "c:\\DIR\\X", kWin));
    CHECK(wb::pathsEqual("\\\\SRV\\Share\\a", "//srv/share/A", kWin));
    CHECK_FALSE(wb::pathsEqual("C:\\a", "C:a", kWin));
}

TEST_CASE("isPathWithin compares case-insensitively under Windows rules only") {
    CHECK(wb::isPathWithin("C:\\Root", "c:\\root\\X", kWin));
    CHECK(wb::isPathWithin("C:\\Root", "C:/ROOT/x/../y", kWin));
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "D:\\Root\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Rooted\\x", kWin));
    CHECK(wb::isPathWithin("\\\\srv\\share\\t", "\\\\SRV\\SHARE\\T\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("\\\\srv\\share", "\\\\srv\\other\\x", kWin));
    CHECK(wb::isPathWithin("/Root", "/Root/x", kPosix));
    CHECK_FALSE(wb::isPathWithin("/Root", "/root/x", kPosix));
    CHECK_FALSE(wb::isPathWithin("/Root", "/Root/../x", kPosix));
    CHECK_FALSE(wb::isPathWithin("/Root", "/Rooted", kPosix));
}

TEST_CASE("isPathWithin refuses dot-dot with trailing dots or spaces under Windows rules") {
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\.. \\x", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\...\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\a.\\..\\..\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\. .\\x", kWin));
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root\\a. \\x", kWin));  // "a. " is read as "a"
    // Win32 trims only the last name, so a trimmed name matched against the root is refused.
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root.\\x", kWin));
    // Under Posix rules those are ordinary names.
    CHECK(wb::isPathWithin("/Root", "/Root/.. /x", kPosix));
    CHECK(wb::isPathWithin("/Root", "/Root/.../x", kPosix));
}

TEST_CASE("isPathWithin under Windows rules also holds when names are read literally") {
    // Win32 trims trailing dots and spaces only from the last name, and "..." is a valid name:
    // each of these can name a directory outside C:\\Root.
    for (const char* p : {"C:\\Root \\x", "C:\\Root..\\x", "C:\\Root. .\\x", "C:\\a\\...\\Root\\x",
                          "C:\\...\\Root\\x", "C:\\a\\.. \\Root\\x", "C:\\ \\Root\\x", "C:\\. \\Root\\x"}) {
        CAPTURE(p);
        CHECK_FALSE(wb::isPathWithin("C:\\Root", p, kWin));
    }
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\a\\. .\\Root\\x", kWin));
    // Names past the root that both readings keep inside are still accepted.
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root\\a. \\x", kWin));
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root\\x.", kWin));
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root\\a\\..\\b", kWin));
}

TEST_CASE("isPathWithin refuses the NT prefix under Windows rules") {
    CHECK_FALSE(wb::isPathWithin("\\", "\\??\\UNC\\evil\\s\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("/", "/?" "?/UNC/evil/s/x", kWin));
    CHECK_FALSE(wb::isPathWithin("\\", "\\??\\..\\x", kWin));
    CHECK(wb::isPathWithin("\\", "\\a\\x", kWin));
    CHECK(wb::isPathWithin("/", "/?" "?/x", kPosix));
}

TEST_CASE("normalizePath under Windows rules never turns a later drive name into a root") {
    CHECK(wb::normalizePath("a\\..\\C:\\x", kWin) == ".\\C:\\x");
    CHECK(wb::normalizePath("a\\..\\C:x", kWin) == ".\\C:x");
    CHECK_FALSE(wb::isAbsolutePath(wb::normalizePath("a\\..\\C:\\x", kWin), kWin));
    CHECK(wb::normalizePath(wb::normalizePath("a\\..\\C:\\x", kWin), kWin) == ".\\C:\\x");
    CHECK(wb::normalizePath("\\a\\..\\C:\\x", kWin) == "\\C:\\x");
    CHECK(wb::normalizePath("C:a\\..\\D:x", kWin) == "C:D:x");
    CHECK(wb::parentPath("a\\..\\C:\\x\\y", kWin) == ".\\C:\\x");
    CHECK(wb::normalizePath("a/../C:/x", kPosix) == "C:/x");  // Posix: an ordinary name
}

TEST_CASE("isPathWithin refuses device names and streams under Windows rules") {
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\nul.txt", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\COM1", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\a:b", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\PROGRA~1\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\sub\\Con", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\aux .png", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\lpt9.x.y", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\prn.", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\CONIN$", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\com\xC2\xB9", kWin));  // COM superscript one
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "C:\\Root\\x::$DATA", kWin));
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root\\console.txt", kWin));
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root\\COM10", kWin));
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root\\a~b", kWin));
    // A device, stream or short name that resolves away is not past the root.
    CHECK(wb::isPathWithin("C:\\Root", "C:\\Root\\nul\\..\\x", kWin));
    // Device-namespace prefixes are refused as a whole.
    CHECK_FALSE(wb::isPathWithin("\\\\?\\C:\\Root", "\\\\?\\C:\\Root\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("C:\\Root", "\\\\.\\C:\\Root\\x", kWin));
    // Under Posix rules those are ordinary names.
    CHECK(wb::isPathWithin("/Root", "/Root/nul.txt", kPosix));
    CHECK(wb::isPathWithin("/Root", "/Root/a:b", kPosix));
}

TEST_CASE("isPathWithin refuses a NUL byte in either path") {
    using namespace std::string_view_literals;
    CHECK_FALSE(wb::isPathWithin("/root", "/root/..\0/x"sv, kPosix));
    CHECK_FALSE(wb::isPathWithin("/root\0"sv, "/root/x", kPosix));
    CHECK_FALSE(wb::isPathWithin("C:\\root", "C:\\root\\a\0b"sv, kWin));
}

TEST_CASE("isPathWithin keeps relative-root semantics in both styles") {
    for (const PathStyle s : {kPosix, kWin}) {
        CAPTURE(static_cast<int>(s));
        CHECK(wb::isPathWithin("", "a/b", s));
        CHECK(wb::isPathWithin("", "a/../b", s));
        CHECK_FALSE(wb::isPathWithin("", "../a", s));
        CHECK_FALSE(wb::isPathWithin("", "a/../../b", s));
        CHECK_FALSE(wb::isPathWithin("", "/a", s));
        CHECK_FALSE(wb::isPathWithin("t", "/t/x", s));
        CHECK(wb::isPathWithin("t", "t/x", s));
        CHECK(wb::isPathWithin("../shared", "../shared/x", s));
        CHECK_FALSE(wb::isPathWithin("../shared", "../x", s));
        CHECK_FALSE(wb::isPathWithin("/t", "t/x", s));
    }
    CHECK_FALSE(wb::isPathWithin("C:/themes", "C:\\themes\\x.wbtheme", kPosix));
    CHECK(wb::isPathWithin("C:/themes", "C:\\themes\\x.wbtheme", kWin));
    CHECK_FALSE(wb::isPathWithin("", "C:\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("", "C:x", kWin));
    CHECK_FALSE(wb::isPathWithin("", "\\x", kWin));
    CHECK_FALSE(wb::isPathWithin("C:", "C:\\x", kWin));
}

TEST_CASE("matchesFilePattern matches star and question mark case-insensitively") {
    CHECK(wb::matchesFilePattern("SHOT.PNG", "*.png"));
    CHECK(wb::matchesFilePattern("a1.txt", "a?.txt"));
    CHECK_FALSE(wb::matchesFilePattern("ab.txt", "a?b*"));
    CHECK(wb::matchesFilePattern("anything", "*"));
    CHECK(wb::matchesFilePattern("", "*"));
    CHECK_FALSE(wb::matchesFilePattern("", "?"));
    CHECK(wb::matchesFilePattern("", ""));
    CHECK_FALSE(wb::matchesFilePattern("a", ""));
    CHECK(wb::matchesFilePattern("a.b.c", "*.*.c"));
    CHECK_FALSE(wb::matchesFilePattern("shot.png.bak", "*.png"));
    CHECK(wb::matchesFilePattern("x\xC3\xA9.txt", "x?.txt"));  // '?' is one UTF-8 character
    // Many stars over a long name stay linear-ish (no exponential backtracking).
    CHECK_FALSE(wb::matchesFilePattern(std::string(2000, 'a'), "*a*a*a*a*a*a*a*a*b"));
}

TEST_CASE("a 4000-byte name and a 2000-segment path normalise without recursion") {
    const std::string name(4000, 'n');
    CHECK(wb::normalizePath("/a//" + name + "//./", kPosix) == "/a/" + name);
    CHECK(wb::normalizePath("C:\\\\" + name + "\\\\", kWin) == "C:\\" + name);
    CHECK(wb::fileName("/a/" + name, kPosix) == name);
    CHECK(wb::isPathWithin("/a", "/a/" + name, kPosix));

    std::string deep, posixExpected, winExpected;
    for (int i = 0; i < 2000; ++i) {
        deep += "ab//";
        posixExpected += i == 0 ? "ab" : "/ab";
        winExpected += i == 0 ? "ab" : "\\ab";
    }
    CHECK(wb::normalizePath(deep, kPosix) == posixExpected);
    CHECK(wb::normalizePath(deep, kWin) == winExpected);
    CHECK(wb::isPathWithin("ab", deep, kPosix));
    CHECK(wb::parentPath(deep, kPosix) == posixExpected.substr(0, posixExpected.size() - 3));

    std::string up = deep;
    for (int i = 0; i < 2000; ++i) up += "../";
    CHECK(wb::normalizePath(up, kPosix) == ".");
    CHECK(wb::normalizePath(up + "../x", kWin) == "..\\x");
    CHECK_FALSE(wb::isPathWithin("", up + "../x", kPosix));
    CHECK(wb::isPathWithin("", up + "x", kWin));
}
