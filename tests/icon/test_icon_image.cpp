#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Private, static copy of the decoder: an independent check of what encodePng wrote.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb_image.h>

#include "icon_image.hpp"

namespace {

std::string tmp(const std::string& name) { return std::string(WB_ICON_TEST_TMP_DIR) + "/" + name; }

void writeBytes(const std::string& path, const std::vector<std::uint8_t>& b) {
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

void writeText(const std::string& path, const std::string& s) {
    std::ofstream f(path, std::ios::binary);
    f << s;
}

wbicon::Image make(int w, int h, std::vector<std::uint8_t> rgba) {
    wbicon::Image im;
    im.width = w;
    im.height = h;
    im.rgba = std::move(rgba);
    return im;
}

std::unique_ptr<wbicon::Source> savePng(const std::string& name, const wbicon::Image& im) {
    const std::string path = tmp(name);
    writeBytes(path, wbicon::encodePng(im));
    std::string err;
    auto src = wbicon::loadSource(path, err);
    REQUIRE_MESSAGE(src, err);
    return src;
}

const std::uint8_t* px(const wbicon::Image& im, int x, int y) {
    return &im.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(im.width) + static_cast<std::size_t>(x)) * 4];
}

unsigned u32le(const std::vector<std::uint8_t>& v, std::size_t at) {
    return v[at] | (v[at + 1] << 8) | (v[at + 2] << 16) | (static_cast<unsigned>(v[at + 3]) << 24);
}

}  // namespace

TEST_CASE("icon: a solid PNG stays exact at every size") {
    auto src = savePng("solid.png", wbicon::solid(64, 0x33, 0x66, 0x99));
    CHECK(wbicon::isSquare(*src));
    CHECK(wbicon::sourceSize(*src) == 64);
    for (int size : {48, 17, 128}) {
        const wbicon::Image im = wbicon::render(*src, size);
        REQUIRE(im.width == size);
        REQUIRE(im.height == size);
        bool exact = true;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const std::uint8_t* p = px(im, x, y);
                exact = exact && p[0] == 0x33 && p[1] == 0x66 && p[2] == 0x99 && p[3] == 255;
            }
        CHECK_MESSAGE(exact, "size " << size);
    }
}

TEST_CASE("icon: downsampling averages in linear light") {
    auto src = savePng("checker.png", make(2, 2, {0, 0, 0, 255, 255, 255, 255, 255,
                                                  255, 255, 255, 255, 0, 0, 0, 255}));
    const wbicon::Image im = wbicon::render(*src, 1);
    CHECK(px(im, 0, 0)[0] == doctest::Approx(187).epsilon(1.0 / 187));
    CHECK(px(im, 0, 0)[0] != 128);
    CHECK(px(im, 0, 0)[3] == 255);
}

TEST_CASE("icon: transparent pixels do not darken edges") {
    auto src = savePng("edge.png", make(2, 2, {255, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    const wbicon::Image im = wbicon::render(*src, 1);
    CHECK(px(im, 0, 0)[0] == 255);
    CHECK(px(im, 0, 0)[1] == 0);
    CHECK(px(im, 0, 0)[2] == 0);
    CHECK(std::abs(int(px(im, 0, 0)[3]) - 64) <= 1);
}

TEST_CASE("icon: render with scale leaves a transparent margin") {
    auto src = savePng("margin.png", wbicon::solid(64, 10, 20, 30));
    const wbicon::Image im = wbicon::render(*src, 108, 66.0 / 108.0);
    CHECK(px(im, 0, 0)[3] == 0);
    CHECK(px(im, 20, 54)[3] == 0);
    CHECK(px(im, 54, 54)[3] == 255);
}

TEST_CASE("icon: over flattens onto a background") {
    wbicon::Image top = wbicon::solid(4, 255, 255, 255);
    for (std::size_t i = 3; i < top.rgba.size(); i += 4) top.rgba[i] = 128;
    const wbicon::Image out = wbicon::over(top, wbicon::solid(4, 0, 0, 0));
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            CHECK(px(out, x, y)[3] == 255);
            CHECK(std::abs(int(px(out, x, y)[0]) - 128) <= 1);
        }
}

TEST_CASE("icon: PNG round-trips through stb_image") {
    const wbicon::Image im = make(2, 1, {1, 2, 3, 255, 200, 100, 50, 128});
    const std::vector<std::uint8_t> png = wbicon::encodePng(im);
    int w = 0, h = 0, n = 0;
    unsigned char* got = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &w, &h, &n, 4);
    REQUIRE(got);
    CHECK(w == 2);
    CHECK(h == 1);
    CHECK(std::vector<std::uint8_t>(got, got + 8) == im.rgba);
    stbi_image_free(got);
}

TEST_CASE("icon: RGB PNG drops alpha and keeps colour") {
    const wbicon::Image im = make(2, 1, {1, 2, 3, 255, 200, 100, 50, 255});
    const std::vector<std::uint8_t> png = wbicon::encodePngRgb(im);
    REQUIRE(png.size() > 25);
    CHECK(png[24] == 8);  // IHDR bit depth
    CHECK(png[25] == 2);  // IHDR colour type: RGB, no alpha channel
    int w = 0, h = 0, n = 0;
    unsigned char* got = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &w, &h, &n, 4);
    REQUIRE(got);
    CHECK(n == 3);
    CHECK(w == 2);
    CHECK(h == 1);
    CHECK(std::vector<std::uint8_t>(got, got + 8) == im.rgba);
    stbi_image_free(got);
    CHECK(wbicon::encodePng(im)[25] == 6);  // the RGBA encoder: colour type 6
}

TEST_CASE("icon: ICO directory lists each size") {
    const int sizes[] = {16, 24, 32, 48, 64, 128, 256};
    std::vector<wbicon::Image> images;
    for (int s : sizes) images.push_back(wbicon::solid(s, 1, 2, 3));
    const std::vector<std::uint8_t> ico = wbicon::encodeIco(images);
    REQUIRE(ico.size() > 6 + 16 * 7);
    CHECK(ico[0] == 0);
    CHECK(ico[1] == 0);
    CHECK(ico[2] == 1);
    CHECK(ico[3] == 0);
    CHECK(ico[4] == 7);
    CHECK(ico[5] == 0);
    for (std::size_t i = 0; i < 7; ++i) {
        const std::size_t e = 6 + 16 * i;
        CHECK(ico[e] == (sizes[i] == 256 ? 0 : sizes[i]));
        CHECK(ico[e + 1] == (sizes[i] == 256 ? 0 : sizes[i]));
        const unsigned off = u32le(ico, e + 12);
        REQUIRE(off + 4 <= ico.size());
        CHECK(ico[off] == 0x89);
        CHECK(ico[off + 1] == 'P');
        CHECK(ico[off + 2] == 'N');
        CHECK(ico[off + 3] == 'G');
    }
}

TEST_CASE("icon: an SVG renders crisp at any size") {
    const std::string path = tmp("red.svg");
    writeText(path, "<svg viewBox=\"0 0 10 10\"><rect width=\"10\" height=\"10\" fill=\"#ff0000\"/></svg>");
    std::string err;
    auto src = wbicon::loadSource(path, err);
    REQUIRE_MESSAGE(src, err);
    CHECK(wbicon::sourceSize(*src) == 0);
    CHECK(wbicon::isSquare(*src));
    for (int size : {16, 1024}) {
        const wbicon::Image im = wbicon::render(*src, size);
        bool red = true;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const std::uint8_t* p = px(im, x, y);
                red = red && p[0] == 255 && p[1] == 0 && p[2] == 0 && p[3] == 255;
            }
        CHECK_MESSAGE(red, "size " << size);
    }
}

TEST_CASE("icon: errors") {
    std::string err;
    CHECK_FALSE(wbicon::loadSource(tmp("missing.png"), err));
    CHECK_FALSE(err.empty());

    err.clear();
    writeText(tmp("photo.jpg"), "not a jpeg");
    CHECK_FALSE(wbicon::loadSource(tmp("photo.jpg"), err));
    CHECK_FALSE(err.empty());

    err.clear();
    writeText(tmp("bad.png"), "this is not a png");
    CHECK_FALSE(wbicon::loadSource(tmp("bad.png"), err));
    CHECK_FALSE(err.empty());

    auto wide = savePng("wide.png", wbicon::solid(64, 1, 2, 3));
    CHECK(wbicon::isSquare(*wide));
    std::vector<std::uint8_t> rgba(64 * 32 * 4, 255);
    auto rect = savePng("rect.png", make(64, 32, rgba));
    CHECK_FALSE(wbicon::isSquare(*rect));

    std::uint8_t r = 0, g = 0, b = 0;
    CHECK(wbicon::parseColor("#336699", r, g, b));
    CHECK(r == 0x33);
    CHECK(g == 0x66);
    CHECK(b == 0x99);
    CHECK_FALSE(wbicon::parseColor("336699", r, g, b));
    CHECK_FALSE(wbicon::parseColor("#33669", r, g, b));
    CHECK_FALSE(wbicon::parseColor("#GG0000", r, g, b));
}
