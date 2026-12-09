#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/image.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

// A host that links its own nanosvg and stb_image beside WidgetBox. These are the C-linkage
// symbols an unwrapped copy of either library would define. If widgetbox_core exported any of
// them, linking this executable (which pulls in image_decode.cpp through decodeImage) would fail
// with a duplicate definition. The host's copies must also stay the ones the host calls.
extern "C" {
struct NSVGimage;
struct NSVGrasterizer;
struct NSVGpath;
NSVGimage* nsvgParse(char* input, const char* units, float dpi);
NSVGimage* nsvgParseFromFile(const char* filename, const char* units, float dpi);
NSVGpath* nsvgDuplicatePath(NSVGpath* p);
void nsvgDelete(NSVGimage* image);
NSVGrasterizer* nsvgCreateRasterizer();
void nsvgRasterize(NSVGrasterizer* r, NSVGimage* image, float tx, float ty, float scale, unsigned char* dst,
                   int w, int h, int stride);
void nsvgDeleteRasterizer(NSVGrasterizer* r);
unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp,
                                     int req_comp);
int stbi_info_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp);
void stbi_image_free(void* retval_from_stbi_load);
}

namespace {
int hostCalls = 0;
}  // namespace

extern "C" {
NSVGimage* nsvgParse(char*, const char*, float) { ++hostCalls; return nullptr; }
NSVGimage* nsvgParseFromFile(const char*, const char*, float) { ++hostCalls; return nullptr; }
NSVGpath* nsvgDuplicatePath(NSVGpath*) { ++hostCalls; return nullptr; }
void nsvgDelete(NSVGimage*) { ++hostCalls; }
NSVGrasterizer* nsvgCreateRasterizer() { ++hostCalls; return nullptr; }
void nsvgRasterize(NSVGrasterizer*, NSVGimage*, float, float, float, unsigned char*, int, int, int) { ++hostCalls; }
void nsvgDeleteRasterizer(NSVGrasterizer*) { ++hostCalls; }
unsigned char* stbi_load_from_memory(const unsigned char*, int, int*, int*, int*, int) { ++hostCalls; return nullptr; }
int stbi_info_from_memory(const unsigned char*, int, int*, int*, int*) { ++hostCalls; return 0; }
void stbi_image_free(void*) { ++hostCalls; }
}

namespace {

std::vector<std::byte> readAsset(std::string_view name) {
    std::ifstream in(std::string(WB_TEST_ASSETS_DIR) + "/" + std::string(name), std::ios::binary);
    REQUIRE_MESSAGE(in.good(), "cannot open test asset " << name);
    const std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto b = std::as_bytes(std::span(s));
    return {b.begin(), b.end()};
}

std::vector<std::byte> bytesOf(std::string_view s) {
    const auto b = std::as_bytes(std::span(s));
    return {b.begin(), b.end()};
}

using Rgba = std::array<int, 4>;

Rgba pixel(const wb::DecodedImage& img, int x, int y) {
    const auto i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) + static_cast<std::size_t>(x)) * 4;
    return {std::to_integer<int>(img.rgba[i]), std::to_integer<int>(img.rgba[i + 1]),
            std::to_integer<int>(img.rgba[i + 2]), std::to_integer<int>(img.rgba[i + 3])};
}

}  // namespace

TEST_CASE("a PNG decodes to straight-alpha RGBA in row order") {
    const auto img = wb::decodeImage(readAsset("quadrants.png"));
    REQUIRE(img);
    CHECK(img->width == 4);
    CHECK(img->height == 4);
    REQUIRE(img->rgba.size() == 4u * 4u * 4u);
    CHECK(pixel(*img, 0, 0) == Rgba{255, 0, 0, 255});
    CHECK(pixel(*img, 3, 0) == Rgba{0, 255, 0, 255});
    CHECK(pixel(*img, 0, 3) == Rgba{0, 0, 255, 255});
    CHECK(pixel(*img, 3, 3) == Rgba{255, 255, 255, 128});
}

TEST_CASE("an SVG rasterises at its scale") {
    const auto svg = readAsset("dot.svg");
    const auto one = wb::decodeImage(svg);
    REQUIRE(one);
    CHECK(one->width == 8);
    CHECK(one->height == 8);
    CHECK(one->rgba.size() == 8u * 8u * 4u);
    CHECK(pixel(*one, 4, 4) == Rgba{0, 255, 0, 255});

    const auto big = wb::decodeImage(svg, 2.5f);
    REQUIRE(big);
    CHECK(big->width == 20);  // ceil(8 * 2.5)
    CHECK(big->height == 20);
    CHECK(pixel(*big, 10, 10) == Rgba{0, 255, 0, 255});

    // Leading whitespace and an XML declaration still mark SVG.
    const auto xml = wb::decodeImage(bytesOf(
        "  \n<?xml version=\"1.0\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"3\" height=\"2\">"
        "<rect width=\"3\" height=\"2\" fill=\"#0000FF\"/></svg>"));
    REQUIRE(xml);
    CHECK(xml->width == 3);
    CHECK(xml->height == 2);
    CHECK(pixel(*xml, 1, 1) == Rgba{0, 0, 255, 255});
}

TEST_CASE("isSvgImage detects SVG by content, as decodeImage does") {
    CHECK(wb::isSvgImage(bytesOf("<svg/>")));
    CHECK(wb::isSvgImage(bytesOf("\xEF\xBB\xBF \n\t<?xml version=\"1.0\"?><svg/>")));
    CHECK_FALSE(wb::isSvgImage(bytesOf("\x89PNG\r\n")));
    CHECK_FALSE(wb::isSvgImage(bytesOf("   ")));
    CHECK_FALSE(wb::isSvgImage({}));
}

TEST_CASE("corrupt, truncated, empty and oversized inputs give nullopt") {
    const auto png = readAsset("quadrants.png");
    CHECK_FALSE(wb::decodeImage(bytesOf("this is not an image at all")));
    CHECK_FALSE(wb::decodeImage(std::span(png).first(png.size() / 2)));
    CHECK_FALSE(wb::decodeImage(std::span(png).first(8)));  // the signature alone
    CHECK_FALSE(wb::decodeImage({}));
    CHECK_FALSE(wb::decodeImage(bytesOf("   ")));
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"20000\" height=\"8\">"
        "<rect width=\"8\" height=\"8\" fill=\"#00FF00\"/></svg>")));
    // 16384 a side passes the side limit, but not the 64 M px area limit.
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16384\" height=\"16384\"></svg>")));
    CHECK_FALSE(wb::decodeImage(bytesOf("<svg xmlns=\"http://www.w3.org/2000/svg\"></svg>")));  // no size
    CHECK_FALSE(wb::decodeImage(bytesOf("<svg")));
    // A negative size (once aborted on a std::clamp precondition before the size check).
    CHECK_FALSE(wb::decodeImage(bytesOf("<svg width=\"10\" height=\"-5\"><rect width=\"5\" height=\"5\" fill=\"#f00\"/></svg>")));

    // A PNG header claiming 20000 px wide is refused before anything is allocated.
    auto wide = png;
    wide[16] = std::byte{0}, wide[17] = std::byte{0}, wide[18] = std::byte{0x4E}, wide[19] = std::byte{0x20};
    CHECK_FALSE(wb::decodeImage(wide));

    // A scale that is not a positive finite number.
    const auto svg = readAsset("dot.svg");
    CHECK_FALSE(wb::decodeImage(svg, 0));
    CHECK_FALSE(wb::decodeImage(svg, -1));
    CHECK_FALSE(wb::decodeImage(svg, std::nanf("")));
    CHECK_FALSE(wb::decodeImage(svg, 3000));  // 24000 px a side
}

TEST_CASE("an SVG prologue of a comment or a DOCTYPE still marks SVG") {
    const auto comment = wb::decodeImage(bytesOf(
        "<!-- an icon -->\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" height=\"4\">"
        "<rect width=\"4\" height=\"4\" fill=\"#FF0000\"/></svg>"));
    REQUIRE(comment);
    CHECK(comment->width == 4);
    CHECK(pixel(*comment, 2, 2) == Rgba{255, 0, 0, 255});
    const auto doctype = wb::decodeImage(bytesOf(
        "<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.1//EN\" \"http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd\">\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" height=\"4\">"
        "<rect width=\"4\" height=\"4\" fill=\"#FF0000\"/></svg>"));
    REQUIRE(doctype);
    CHECK(doctype->width == 4);
    CHECK(pixel(*doctype, 2, 2) == Rgba{255, 0, 0, 255});
}

TEST_CASE("an SVG whose rasterising work is unbounded gives nullopt") {
    // 50 000 dashes on one 30 px image (several seconds unchecked).
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg width=\"30\" height=\"30\"><path d=\"M0 0 L1000 0\" stroke=\"#000\" stroke-width=\"2\" "
        "stroke-dasharray=\"0.01,0.01\"/></svg>")));
    // Dashes far from the origin: below the coordinates' float precision a dash never advances
    // (a hang unchecked).
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg width=\"30\" height=\"30\"><path d=\"M9999991 1 L29 3 Z\" fill=\"#f00\" stroke=\"#0f0\" "
        "stroke-width=\"2\" stroke-dasharray=\"1,2\"/></svg>")));
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg width=\"30\" height=\"30\"><path d=\"M1000000 1 L1000010 1\" stroke=\"#0f0\" "
        "stroke-dasharray=\"0.01,0.01\"/></svg>")));
    // Beyond 1e6 px the rasteriser's fixed-point edge x overflows int (found by fuzzing).
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg width=\"30\" height=\"30\"><path d=\"M2500000 1 L29 3 L5 29 Z\" fill=\"#f00\"/></svg>")));
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg width=\"30\" height=\"30\"><path d=\"M200000 1 L29 3 L5 29 Z\" fill=\"#f00\"/></svg>"), 10));
    CHECK(wb::decodeImage(bytesOf(
        "<svg width=\"30\" height=\"30\"><path d=\"M900000 1 L29 3 L5 29 Z\" fill=\"#f00\"/></svg>")));
    // Coordinates beyond 1e7.
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg width=\"30\" height=\"30\"><path d=\"M0 0 L20000000 0 L0 5 Z\" fill=\"#f00\"/></svg>")));
    // A stroke too wide to divide its round joins.
    CHECK_FALSE(wb::decodeImage(bytesOf(
        "<svg width=\"30\" height=\"30\"><path d=\"M0 0 L10 10\" stroke=\"#f00\" stroke-width=\"10000000\" "
        "stroke-linejoin=\"round\" stroke-linecap=\"round\"/></svg>")));
    // More than a million path points.
    std::string many = "<svg width=\"30\" height=\"30\"><path fill=\"#f00\" d=\"M0 0";
    for (int i = 0; i < 400000; ++i) many += (i & 1) ? " L0 0" : " L1 1";
    many += "\"/></svg>";
    CHECK_FALSE(wb::decodeImage(bytesOf(many)));

    // Every fill and stroke is a pass over the whole image, whatever its size (each found slow
    // at -O2 with only the edge limits: 176 s, over 60 s, 5.2 s and 19 s).
    const auto repeat = [](std::string_view head, std::string_view shape, int n) {
        std::string svg(head);
        for (int i = 0; i < n; ++i) svg += shape;
        return svg + "</svg>";
    };
    CHECK_FALSE(wb::decodeImage(bytesOf(repeat("<svg width=\"8000\" height=\"8000\">",
                                               "<rect width=\"8000\" height=\"8000\" fill=\"#f00\"/>", 490))));
    CHECK_FALSE(wb::decodeImage(
        bytesOf(repeat("<svg width=\"30\" height=\"30\">", "<rect width=\"30\" height=\"30\" fill=\"#f00\"/>", 400)),
        266));
    CHECK_FALSE(wb::decodeImage(
        bytesOf(repeat("<svg width=\"8000\" height=\"8000\">", "<rect width=\"1\" height=\"1\"/>", 9900))));
    CHECK_FALSE(wb::decodeImage(bytesOf(repeat(
        "<svg width=\"4000\" height=\"4000\"><defs><linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"#000\"/>"
        "<stop offset=\"1\" stop-color=\"#0f0\"/></linearGradient></defs>",
        "<rect width=\"4000\" height=\"4000\" fill=\"url(#g)\"/>", 50))));
    // An empty SVG at the 64 M px area limit is already about 0.5 s.
    CHECK_FALSE(wb::decodeImage(bytesOf("<svg width=\"8000\" height=\"8000\"></svg>")));

    // Ordinary dashes and strokes still draw, and so does a large full-size fill.
    const auto large = wb::decodeImage(bytesOf(
        "<svg width=\"2000\" height=\"2000\"><rect width=\"2000\" height=\"2000\" fill=\"#0f0\"/></svg>"));
    REQUIRE(large);
    CHECK(pixel(*large, 1999, 1999) == Rgba{0, 255, 0, 255});
    const auto dashed = wb::decodeImage(bytesOf(
        "<svg width=\"8\" height=\"8\"><path d=\"M0 4 L8 4\" stroke=\"#0000FF\" stroke-width=\"8\" "
        "stroke-dasharray=\"2,2\"/></svg>"));
    REQUIRE(dashed);
    CHECK(pixel(*dashed, 1, 4) == Rgba{0, 0, 255, 255});
    CHECK(pixel(*dashed, 3, 4)[3] == 0);
}

namespace {

// Integer text, so the generated SVGs do not depend on the C locale's decimal point.
std::string num(double v) { return std::to_string(std::lround(v)); }

// A deterministic icon-like SVG: `shapes` blobs (8 cubics each), circles and rounded rects at
// `size` px over a 512 x 512 view box, every fourth filled with a gradient, every fifth stroked.
std::string iconSvg(int shapes, int size, double radius) {
    std::uint32_t seed = 12345;
    const auto next = [&seed](double lo, double hi) {
        seed = seed * 1664525u + 1013904223u;
        return lo + (hi - lo) * double(seed >> 8) / double(1u << 24);
    };
    std::string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + std::to_string(size) + "\" height=\"" +
                      std::to_string(size) +
                      "\" viewBox=\"0 0 512 512\"><defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">"
                      "<stop offset=\"0\" stop-color=\"#3af\"/><stop offset=\"1\" stop-color=\"#03a\"/></linearGradient>"
                      "<radialGradient id=\"r\"><stop offset=\"0\" stop-color=\"#fff\"/>"
                      "<stop offset=\"1\" stop-color=\"#000\" stop-opacity=\"0\"/></radialGradient></defs>";
    for (int i = 0; i < shapes; ++i) {
        const double cx = next(0, 512), cy = next(0, 512), r = next(radius * 0.3, radius);
        const std::string fill = i % 4 == 0 ? "url(#g)" : i % 4 == 1 ? "url(#r)" : "#4a7";
        const std::string extra = i % 5 == 0 ? " stroke=\"#222\" stroke-width=\"3\" stroke-linejoin=\"round\"" : "";
        if (i % 3 == 0) {
            std::string d = "M" + num(cx + r) + " " + num(cy);
            for (int j = 0; j < 8; ++j) {
                const double a0 = j * 0.785398, a1 = (j + 1) * 0.785398;
                d += " C" + num(cx + r * std::cos(a0 + 0.3)) + " " + num(cy + r * std::sin(a0 + 0.3)) + " " +
                     num(cx + r * std::cos(a1 - 0.3)) + " " + num(cy + r * std::sin(a1 - 0.3)) + " " +
                     num(cx + r * std::cos(a1)) + " " + num(cy + r * std::sin(a1));
            }
            svg += "<path d=\"" + d + " Z\" fill=\"" + fill + "\"" + extra + "/>";
        } else if (i % 3 == 1) {
            svg += "<circle cx=\"" + num(cx) + "\" cy=\"" + num(cy) + "\" r=\"" + num(r) + "\" fill=\"" + fill + "\"" +
                   extra + "/>";
        } else {
            svg += "<rect x=\"" + num(cx - r) + "\" y=\"" + num(cy - r / 2) + "\" width=\"" + num(2 * r) +
                   "\" height=\"" + num(r) + "\" rx=\"" + num(r / 5) + "\" fill=\"" + fill + "\"" + extra + "/>";
        }
    }
    return svg + "</svg>";
}

}  // namespace

TEST_CASE("icon-sized SVGs with hundreds of shapes decode") {
    for (const auto& [shapes, size, radius] : {std::tuple{300, 512, 80.0}, std::tuple{500, 512, 80.0},
                                               std::tuple{300, 512, 220.0}, std::tuple{300, 1024, 80.0},
                                               std::tuple{200, 256, 220.0}}) {
        CAPTURE(shapes);
        CAPTURE(size);
        CAPTURE(radius);
        const auto img = wb::decodeImage(bytesOf(iconSvg(shapes, size, radius)));
        REQUIRE(img);
        CHECK(img->width == size);
        CHECK(img->height == size);
    }
}

TEST_CASE("crossing edges, near-zero chords and parser blow-ups give nullopt") {
    // A 200 px even-odd star of 8000 crossing edges: nanosvg sorts every subsample row's active
    // edges by bubble sort (1.4 s unchecked).
    std::string star = "<svg width=\"200\" height=\"200\"><path fill-rule=\"evenodd\" fill=\"#f00\" d=\"M100 0";
    for (int i = 0; i < 8000; ++i)
        star += " L" + num(100 + 100 * std::sin(i * 2.39996)) + " " + num(100 - 100 * std::cos(i * 2.39996));
    CHECK_FALSE(wb::decodeImage(bytesOf(star + " Z\"/></svg>")));

    // Cubics whose ends are an ulp apart recurse to the full depth like zero-length ones.
    std::string ulp = "<svg width=\"30\" height=\"30\"><path fill=\"#f00\" d=\"M5 5";
    for (int i = 0; i < 20000; ++i) ulp += " C5.0000005 5 5.0000005 5.0000005 5 5";
    CHECK_FALSE(wb::decodeImage(bytesOf(ulp + "\"/></svg>")));

    // Over 1 MiB of source.
    CHECK_FALSE(wb::decodeImage(bytesOf("<svg width=\"8\" height=\"8\"><!--" + std::string(std::size_t{1} << 20, ' ') +
                                        "--><rect width=\"8\" height=\"8\"/></svg>")));

    // Gradient stops times the shapes that reference them: nanosvg copies the stops per shape
    // inside the parser (a 1.7 MB file reached 3 GB).
    std::string stops = "<svg width=\"30\" height=\"30\"><defs><linearGradient id=\"g\">";
    for (int i = 0; i < 5000; ++i) stops += "<stop offset=\"0\" stop-color=\"#000\"/>";
    stops += "</linearGradient></defs>";
    for (int i = 0; i < 50; ++i) stops += "<rect width=\"30\" height=\"30\" fill=\"url(#g)\"/>";
    CHECK_FALSE(wb::decodeImage(bytesOf(stops + "</svg>")));
}

TEST_CASE("a PNG with an empty IDAT chunk decodes") {
    // Valid PNG, but stb would memcpy zero bytes into a null buffer (UBSan: nonnull-attribute).
    const auto img = wb::decodeImage(readAsset("empty-idat.png"));
    REQUIRE(img);
    CHECK(img->width == 1);
    CHECK(pixel(*img, 0, 0) == Rgba{255, 0, 0, 255});

    // An empty IDAT whose CRC is cut off (found by fuzzing): truncated, nullopt, no copy to null.
    auto cut = readAsset("empty-idat.png");
    cut.resize(8 + 25 + 8);  // signature, IHDR, then the empty IDAT's header alone
    CHECK_FALSE(wb::decodeImage(cut));
}

TEST_CASE("a 16-bit interlaced RGBA PNG decodes within the memory budget") {
    // stb peaks at about 28 bytes per pixel for this format (zlib output doubling past its guess).
    const auto img = wb::decodeImage(readAsset("rgba16-interlaced.png"));
    REQUIRE(img);
    CHECK(img->width == 1024);
    CHECK(img->height == 1024);
    CHECK(pixel(*img, 0, 0) == Rgba{255, 255, 128, 255});
    CHECK(pixel(*img, 1023, 0) == Rgba{0, 255, 128, 255});
    CHECK(pixel(*img, 1023, 1023) == Rgba{0, 0x12, 128, 255});
}

TEST_CASE("a PNG that inflates past its own pixel size gives nullopt") {
    // 1x1, but its 8 KB of zlib data inflates to 8 MiB.
    CHECK_FALSE(wb::decodeImage(readAsset("zbomb.png")));
    CHECK(wb::decodeImage(readAsset("quadrants.png")));
}

TEST_CASE("an ImageAsset registers a texture and destroys it with itself") {
    wb::Context ctx;
    const auto img = wb::decodeImage(readAsset("quadrants.png"));
    REQUIRE(img);
    const std::size_t before = wb::test::registeredTextures(ctx);
    {
        wb::ImageAsset a(ctx, *img, 2);
        CHECK(a);
        CHECK(a.texture() != wb::TextureId::Invalid);
        CHECK(wb::test::registeredTextures(ctx) == before + 1);
        CHECK(a.pixelSize() == wb::Size{4, 4});
        CHECK(a.size() == wb::Size{2, 2});

        // Moving hands the texture over: the moved-from asset destroys nothing.
        const wb::TextureId id = a.texture();
        wb::ImageAsset b(std::move(a));
        CHECK(b.texture() == id);
        CHECK_FALSE(a);  // NOLINT(bugprone-use-after-move)
        CHECK(wb::test::registeredTextures(ctx) == before + 1);
        wb::ImageAsset c;
        CHECK_FALSE(c);
        CHECK(c.texture() == wb::TextureId::Invalid);
        c = std::move(b);
        CHECK(c.texture() == id);
        CHECK(wb::test::registeredTextures(ctx) == before + 1);
    }
    CHECK(wb::test::registeredTextures(ctx) == before);

    // Assigning over a live asset destroys its old texture.
    {
        wb::ImageAsset a(ctx, *img), b(ctx, *img);
        CHECK(wb::test::registeredTextures(ctx) == before + 2);
        a = std::move(b);
        CHECK(wb::test::registeredTextures(ctx) == before + 1);
    }
    CHECK(wb::test::registeredTextures(ctx) == before);

    // An empty image registers nothing.
    const wb::ImageAsset none(ctx, wb::DecodedImage{});
    CHECK_FALSE(none);
    CHECK(wb::test::registeredTextures(ctx) == before);
}

TEST_CASE("an Image built from an asset measures the asset's layout size") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{100, 100}});
    auto asset = wb::loadImage(ctx, readAsset("dot.svg"), 2);
    REQUIRE(asset);
    CHECK(asset->pixelSize() == wb::Size{16, 16});
    CHECK(asset->size() == wb::Size{8, 8});
    auto& image = w.root().add<wb::Canvas>().add<wb::Image>(*asset);
    ctx.update(0);
    CHECK(image.texture() == asset->texture());
    CHECK(image.bounds().w == doctest::Approx(8));
    CHECK(image.bounds().h == doctest::Approx(8));

    // A raster image is one pixel per unit, whatever the scale.
    auto png = wb::loadImage(ctx, readAsset("quadrants.png"), 2);
    REQUIRE(png);
    CHECK(png->size() == wb::Size{4, 4});
    CHECK_FALSE(wb::loadImage(ctx, bytesOf("junk")));
}

TEST_CASE("decodeImage runs on several threads at once") {
    const auto png = readAsset("quadrants.png"), svg = readAsset("dot.svg"), bomb = readAsset("zbomb.png");
    std::vector<std::thread> threads;
    std::array<int, 4> good{};
    for (std::size_t t = 0; t < good.size(); ++t)
        threads.emplace_back([&, t] {
            for (int i = 0; i < 50; ++i) {
                const auto a = wb::decodeImage(png), b = wb::decodeImage(svg, 2), c = wb::decodeImage(bomb);
                if (a && a->width == 4 && b && b->width == 16 && !c) ++good[t];
            }
        });
    for (auto& t : threads) t.join();
    for (int g : good) CHECK(g == 50);
}

TEST_CASE("a host's own nanosvg and stb_image link beside widgetbox core") {
    hostCalls = 0;
    std::string text = "<svg/>";
    CHECK(nsvgParse(text.data(), "px", 96) == nullptr);  // the host's copy
    CHECK(hostCalls == 1);
    CHECK(wb::decodeImage(readAsset("dot.svg")));
    CHECK(wb::decodeImage(readAsset("quadrants.png")));
    CHECK(hostCalls == 1);  // WidgetBox never calls the host's copies
}
