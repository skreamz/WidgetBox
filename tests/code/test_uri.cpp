// file: URIs (uri.hpp): paths to URIs and back, POSIX, Windows drives and UNC shares.

#include <doctest/doctest.h>

#include <optional>
#include <string>

#include "widgetbox/code/uri.hpp"

using wb::code::pathToUri;
using wb::code::uriToPath;

TEST_CASE("POSIX paths percent-encode") {
    CHECK(pathToUri("/a b") == "file:///a%20b");
    CHECK(pathToUri("/tmp/wb root") == "file:///tmp/wb%20root");
    CHECK(pathToUri("/x/y-z_1.~/f") == "file:///x/y-z_1.~/f");
    CHECK(pathToUri("/a#b?c%d") == "file:///a%23b%3Fc%25d");
    CHECK(pathToUri("/caf\xC3\xA9") == "file:///caf%C3%A9");
    CHECK(pathToUri("/a:b") == "file:///a%3Ab");  // only a drive's colon is kept
    CHECK(pathToUri("/") == "file:///");
}

TEST_CASE("Windows drive and UNC paths") {
    CHECK(pathToUri("C:/x") == "file:///C:/x");
    CHECK(pathToUri("C:\\Users\\me\\a b.txt") == "file:///C:/Users/me/a%20b.txt");
    CHECK(pathToUri("d:/src") == "file:///d:/src");
    CHECK(pathToUri("//server/share/f.cs") == "file://server/share/f.cs");
    CHECK(pathToUri("\\\\server\\share\\a b") == "file://server/share/a%20b");
}

TEST_CASE("uriToPath decodes and rejects other schemes and bad escapes") {
    CHECK(uriToPath("file:///a%20b") == std::optional<std::string>("/a b"));
    CHECK(uriToPath("FILE:///a") == std::optional<std::string>("/a"));
    CHECK(uriToPath("File://localhost/etc/x") == std::optional<std::string>("/etc/x"));
    CHECK(uriToPath("file://LocalHost/etc/x") == std::optional<std::string>("/etc/x"));
    CHECK(uriToPath("file:///C:/x") == std::optional<std::string>("C:/x"));
    CHECK(uriToPath("file:///c%3A/x") == std::optional<std::string>("C:/x"));
    CHECK(uriToPath("file:///c:") == std::optional<std::string>("C:"));
    CHECK(uriToPath("file://server/share/a%20b") == std::optional<std::string>("//server/share/a b"));
    CHECK(uriToPath("file:///caf%c3%a9") == std::optional<std::string>("/caf\xC3\xA9"));
    CHECK(uriToPath("file:/a/b") == std::optional<std::string>("/a/b"));
    CHECK(uriToPath("file:///a%23b#frag") == std::optional<std::string>("/a#b"));
    CHECK(uriToPath("file:///a?q=1") == std::optional<std::string>("/a"));
    CHECK_FALSE(uriToPath("http://example.com/a"));
    CHECK_FALSE(uriToPath("untitled:Untitled-1"));
    CHECK_FALSE(uriToPath("/a/b"));
    CHECK_FALSE(uriToPath(""));
    CHECK_FALSE(uriToPath("file:///a%2"));
    CHECK_FALSE(uriToPath("file:///a%zz"));
    CHECK_FALSE(uriToPath("file:///a%"));
    CHECK_FALSE(uriToPath("file://ser%4/x"));
}

TEST_CASE("round trips over a table of 12 paths") {
    const char* const paths[] = {
        "/",
        "/a b/c d.txt",
        "/tmp/wb root",
        "/x/#hash/%percent",
        "/q?uery/and&amp=1",
        "/caf\xC3\xA9/na\xC3\xAFve \xF0\x9F\x98\x80.lua",
        "/a+b/c,d;e=f@g!h$i'j(k)l*m",
        "C:/Users/me/project",
        "D:/My Files/#1 %2.cs",
        "Z:",
        "//server/share/folder",
        "//build-01/drop/caf\xC3\xA9 #1",
    };
    int n = 0;
    for (const char* p : paths) {
        CAPTURE(p);
        const std::string uri = pathToUri(p);
        CHECK(uri.starts_with("file:"));
        for (const char c : uri) CHECK(static_cast<unsigned char>(c) < 0x80);  // ASCII only
        CHECK(uri.find(' ') == std::string::npos);
        CHECK(uriToPath(uri) == std::optional<std::string>(p));
        ++n;
    }
    CHECK(n == 12);
}
