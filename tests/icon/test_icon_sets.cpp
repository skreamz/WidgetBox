#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Private, static copy of the decoder: an independent check of what the sets wrote.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb_image.h>

#include "icon_image.hpp"
#include "icon_sets.hpp"

namespace fs = std::filesystem;

namespace {

std::string tmp(const std::string& name) { return std::string(WB_ICON_TEST_TMP_DIR) + "/" + name; }

std::vector<std::uint8_t> readBytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string readText(const std::string& path) {
    const auto b = readBytes(path);
    return std::string(b.begin(), b.end());
}

void writeBytes(const std::string& path, const std::vector<std::uint8_t>& b) {
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

void writeText(const std::string& path, const std::string& s) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream f(path, std::ios::binary);
    f << s;
}

wbicon::Image gradient(int w, int h) {
    wbicon::Image im;
    im.width = w;
    im.height = h;
    im.rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    for (std::size_t i = 0; i < im.rgba.size(); i += 4) {
        im.rgba[i] = static_cast<std::uint8_t>(i % 251);
        im.rgba[i + 1] = 80;
        im.rgba[i + 2] = 200;
        im.rgba[i + 3] = (i / 4) % 7 == 0 ? 0 : 255;  // some transparent pixels
    }
    return im;
}

std::string makePng(const std::string& name, int w, int h) {
    const std::string path = tmp(name);
    writeBytes(path, wbicon::encodePng(gradient(w, h)));
    return path;
}

std::unique_ptr<wbicon::Source> load(const std::string& path) {
    std::string err;
    auto s = wbicon::loadSource(path, err);
    REQUIRE_MESSAGE(s, err);
    return s;
}

// Decodes a PNG file; fills w and h, returns the RGBA pixels (empty when it is not a PNG).
std::vector<std::uint8_t> decode(const std::string& path, int& w, int& h) {
    const auto b = readBytes(path);
    int n = 0;
    unsigned char* p = stbi_load_from_memory(b.data(), static_cast<int>(b.size()), &w, &h, &n, 4);
    if (!p) return {};
    std::vector<std::uint8_t> out(p, p + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    stbi_image_free(p);
    return out;
}

bool contains(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

const char* const kDensities[] = {"mdpi", "hdpi", "xhdpi", "xxhdpi", "xxxhdpi"};
const int kLayerPx[] = {108, 162, 216, 324, 432};

wbicon::Background colorBg(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    wbicon::Background bg;
    bg.r = r;
    bg.g = g;
    bg.b = b;
    return bg;
}

wbicon::Background imageBg(const std::string& path) {
    wbicon::Background bg;
    bg.isColor = false;
    bg.image = load(path);
    return bg;
}

// Runs the built tool; returns its exit code and captures stderr into err.
int runTool(const std::string& args, std::string& err) {
    const std::string errFile = tmp("cli-stderr.txt");
    std::string cmd = std::string("\"") + WB_ICON_CLI + "\" " + args + " 2> \"" + errFile + "\" > \"" + tmp("cli-stdout.txt") + "\"";
#ifdef _WIN32
    cmd = "\"" + cmd + "\"";
#endif
    const int rc = std::system(cmd.c_str());
    err = readText(errFile);
#ifdef _WIN32
    return rc;
#else
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
#endif
}

}  // namespace

TEST_CASE("icon sets: Android densities and adaptive XML") {
    const std::string dir = tmp("android1");
    fs::remove_all(dir);
    const auto src = load(makePng("src64.png", 64, 64));
    std::string err;
    {
        REQUIRE_MESSAGE(wbicon::writeAndroid(*src, colorBg(0x12, 0xab, 0xEF), dir, err), err);
        for (int i = 0; i < 5; ++i) {
            int w = 0, h = 0;
            const auto px = decode(dir + "/mipmap-" + kDensities[i] + "/ic_launcher_foreground.png", w, h);
            CHECK(w == kLayerPx[i]);
            CHECK(h == kLayerPx[i]);
            CHECK_FALSE(fs::exists(dir + "/mipmap-" + kDensities[i] + "/ic_launcher_background.png"));
        }
        const std::string xml = readText(dir + "/mipmap-anydpi-v26/ic_launcher.xml");
        CHECK(contains(xml, "<adaptive-icon"));
        CHECK(contains(xml, "@color/ic_launcher_background"));
        CHECK(contains(xml, "@mipmap/ic_launcher_foreground"));
        CHECK(contains(xml, "<monochrome android:drawable=\"@mipmap/ic_launcher_foreground\"/>"));
        CHECK(contains(readText(dir + "/mipmap-anydpi-v26/ic_launcher_round.xml"), "@color/ic_launcher_background"));
        CHECK(contains(readText(dir + "/values/ic_launcher_background.xml"),
                       "<color name=\"ic_launcher_background\">#12ABEF</color>"));
    }
    {
        const auto bgSrc = makePng("bg32.png", 32, 32);
        REQUIRE_MESSAGE(wbicon::writeAndroid(*src, imageBg(bgSrc), dir, err), err);
        for (int i = 0; i < 5; ++i) {
            int w = 0, h = 0;
            decode(dir + "/mipmap-" + kDensities[i] + "/ic_launcher_background.png", w, h);
            CHECK(w == kLayerPx[i]);
            CHECK(h == kLayerPx[i]);
        }
        CHECK(contains(readText(dir + "/mipmap-anydpi-v26/ic_launcher.xml"), "@mipmap/ic_launcher_background"));
        CHECK_FALSE(fs::exists(dir + "/values/ic_launcher_background.xml"));
    }
}

TEST_CASE("icon sets: the Android foreground keeps the 66/108 safe zone") {
    // A fully opaque source, so any transparency in the layer is margin.
    wbicon::Image solid;
    solid.width = solid.height = 64;
    solid.rgba.assign(64u * 64u * 4u, 255);
    const std::string srcPath = tmp("solid64.png");
    writeBytes(srcPath, wbicon::encodePng(solid));
    const std::string dir = tmp("android-safe");
    fs::remove_all(dir);
    std::string err;
    REQUIRE_MESSAGE(wbicon::writeAndroid(*load(srcPath), colorBg(0, 0, 0), dir, err), err);
    int w = 0, h = 0;
    const auto px = decode(dir + "/mipmap-xhdpi/ic_launcher_foreground.png", w, h);
    REQUIRE(w == 216);
    REQUIRE(h == 216);
    // 216 * 66 / 108 = 132 px of artwork centred in the layer: a 42 px margin on every side.
    auto alpha = [&](int x, int y) { return px[(static_cast<std::size_t>(y) * 216u + static_cast<std::size_t>(x)) * 4u + 3u]; };
    for (int i = 0; i < 216; ++i) {
        for (int m = 0; m < 40; ++m) {
            CHECK(alpha(m, i) == 0);
            CHECK(alpha(215 - m, i) == 0);
            CHECK(alpha(i, m) == 0);
            CHECK(alpha(i, 215 - m) == 0);
        }
    }
    CHECK(alpha(108, 108) == 255);
    CHECK(alpha(45, 108) == 255);
    CHECK(alpha(170, 108) == 255);
}

TEST_CASE("icon sets: iOS catalog is complete and opaque") {
    const std::string cat = tmp("ios1/Assets.xcassets");
    const std::string dir = cat + "/AppIcon.appiconset";
    fs::remove_all(tmp("ios1"));
    const auto src = load(makePng("src128.png", 128, 128));
    std::string err;
    REQUIRE_MESSAGE(wbicon::writeIos(*src, colorBg(10, 20, 30), dir, err), err);
    CHECK(fs::exists(cat + "/Contents.json"));
    const std::string json = readText(dir + "/Contents.json");

    struct Entry { const char* idiom; const char* pts; double ptsN; int scale; };
    const Entry entries[] = {
        {"iphone", "20", 20, 2}, {"iphone", "20", 20, 3}, {"iphone", "29", 29, 2}, {"iphone", "29", 29, 3},
        {"iphone", "40", 40, 2}, {"iphone", "40", 40, 3}, {"iphone", "60", 60, 2}, {"iphone", "60", 60, 3},
        {"ipad", "20", 20, 1},   {"ipad", "20", 20, 2},   {"ipad", "29", 29, 1},   {"ipad", "29", 29, 2},
        {"ipad", "40", 40, 1},   {"ipad", "40", 40, 2},   {"ipad", "76", 76, 1},   {"ipad", "76", 76, 2},
        {"ipad", "83.5", 83.5, 2}, {"ios-marketing", "1024", 1024, 1},
    };
    for (const Entry& e : entries) {
        const std::string file = std::string("icon-") + e.pts + "@" + std::to_string(e.scale) + "x.png";
        const std::string line = std::string("{\"size\":\"") + e.pts + "x" + e.pts + "\",\"idiom\":\"" + e.idiom +
                                 "\",\"filename\":\"" + file + "\",\"scale\":\"" + std::to_string(e.scale) + "x\"}";
        CHECK_MESSAGE(contains(json, line), line);
        int w = 0, h = 0;
        const auto px = decode(dir + "/" + file, w, h);
        const int expect = static_cast<int>(e.ptsN * e.scale + 0.5);
        CHECK(w == expect);
        CHECK(h == expect);
        bool opaque = !px.empty();
        for (std::size_t i = 3; i < px.size(); i += 4) opaque = opaque && px[i] == 255;
        CHECK_MESSAGE(opaque, file);
        // No alpha channel (ITMS-90717): the IHDR colour type (byte 25) is 2, RGB.
        const auto bytes = readBytes(dir + "/" + file);
        REQUIRE(bytes.size() > 25);
        CHECK_MESSAGE(bytes[25] == 2, file);
    }
}

TEST_CASE("icon sets: desktop ico and png") {
    const std::string dir = tmp("desktop1");
    fs::remove_all(dir);
    const auto src = load(makePng("src300.png", 300, 300));
    std::string err;
    REQUIRE_MESSAGE(wbicon::writeDesktop(*src, dir, err), err);
    int w = 0, h = 0;
    decode(dir + "/icon-256.png", w, h);
    CHECK(w == 256);
    CHECK(h == 256);
    const auto ico = readBytes(dir + "/icon.ico");
    REQUIRE(ico.size() > 6 + 7 * 16);
    CHECK(ico[2] == 1);  // type icon
    CHECK(ico[4] == 7);  // seven entries
    const int widths[] = {16, 24, 32, 48, 64, 128, 256};
    for (int i = 0; i < 7; ++i) {
        const int stored = ico[static_cast<std::size_t>(6 + 16 * i)];
        CHECK((stored == 0 ? 256 : stored) == widths[i]);
    }
}

TEST_CASE("icon sets: a second run removes stale files") {
    const std::string dir = tmp("android2/res");
    fs::remove_all(tmp("android2"));
    writeText(dir + "/values/strings.xml", "<resources/>");
    const auto src = load(makePng("src64.png", 64, 64));
    std::string err;
    REQUIRE_MESSAGE(wbicon::writeAndroid(*src, imageBg(makePng("bg32.png", 32, 32)), dir, err), err);
    CHECK(fs::exists(dir + "/mipmap-xhdpi/ic_launcher_background.png"));
    REQUIRE_MESSAGE(wbicon::writeAndroid(*src, colorBg(1, 2, 3), dir, err), err);
    for (const char* d : kDensities) CHECK_FALSE(fs::exists(dir + "/mipmap-" + d + "/ic_launcher_background.png"));
    CHECK(fs::exists(dir + "/values/ic_launcher_background.xml"));
    CHECK(readText(dir + "/values/strings.xml") == "<resources/>");
}

TEST_CASE("icon CLI: exit codes and messages") {
    std::string err;
    const std::string out = tmp("cli-out");
    fs::remove_all(out);
    CHECK(runTool("--help", err) == 0);
    CHECK(runTool("--set android --source x --out y --bogus", err) == 2);
    const std::string wide = makePng("wide.png", 64, 32);
    CHECK(runTool("--set android --source \"" + wide + "\" --out \"" + out + "\"", err) == 2);
    CHECK(contains(err, "widgetbox_icon: "));
    CHECK(contains(err, "not square"));

    const std::string sq = makePng("sq32.png", 32, 32);
    CHECK(runTool("--set bogus --source \"" + sq + "\" --out \"" + out + "\"", err) == 2);
    CHECK(runTool("--set ios --source \"" + sq + "\" --background nonsense --out \"" + out + "\"", err) == 2);
    CHECK(runTool("--set ios --source \"" + tmp("missing.png") + "\" --out \"" + out + "\"", err) == 2);

    CHECK(runTool("--set ios --source \"" + sq + "\" --background \"#336699\" --out \"" + out + "\"", err) == 0);
    CHECK(contains(err, "widgetbox_icon: warning: "));
    CHECK(contains(err, "is 32 px; the largest ios icon is 1024 px (upscaled)"));
    CHECK(fs::exists(out + "/AppIcon.appiconset/Contents.json"));
}
