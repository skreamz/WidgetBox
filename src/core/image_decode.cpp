#include "widgetbox/image.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"

// stb_image's memory, held to a per-decode budget: a PNG's zlib stream can inflate far past the
// pixels its header promises (a 400 KB file to 400 MB), and stb grows its output buffer to fit.
// Every block carries its size in a header, so frees and reallocs keep the live total exact.
// Outside a Budget scope the limit is unlimited (stb is called only inside one).
namespace wb::detail::stbmem {
namespace {
constexpr std::size_t kHeader = alignof(std::max_align_t) > sizeof(std::size_t) ? alignof(std::max_align_t)
                                                                                 : sizeof(std::size_t);
thread_local std::size_t tlLimit = std::numeric_limits<std::size_t>::max();
thread_local std::size_t tlLive = 0;

std::size_t sizeOf(void* p) {
    std::size_t n = 0;
    std::memcpy(&n, static_cast<unsigned char*>(p) - kHeader, sizeof n);
    return n;
}

bool fits(std::size_t more) { return tlLive <= tlLimit && more <= tlLimit - tlLive; }

void* tag(void* block, std::size_t n) {
    if (!block) return nullptr;
    std::memcpy(block, &n, sizeof n);
    return static_cast<unsigned char*>(block) + kHeader;
}

[[maybe_unused]] void* allocate(std::size_t n) {
    if (!fits(n)) return nullptr;
    void* p = tag(std::malloc(n + kHeader), n);
    if (p) tlLive += n;
    return p;
}

[[maybe_unused]] void release(void* p) {
    if (!p) return;
    tlLive -= sizeOf(p);
    std::free(static_cast<unsigned char*>(p) - kHeader);
}

// realloc semantics: null p allocates; on failure the old block stays valid and is unchanged.
[[maybe_unused]] void* reallocate(void* p, std::size_t n) {
    if (!p) return allocate(n);
    const std::size_t old = sizeOf(p);
    if (n > old && !fits(n - old)) return nullptr;
    void* q = tag(std::realloc(static_cast<unsigned char*>(p) - kHeader, n + kHeader), n);
    if (q) tlLive = tlLive - old + n;
    return q;
}

// Limits stb's live allocations on this thread to `bytes` while it exists.
struct Budget {
    explicit Budget(std::size_t bytes) { tlLimit = bytes; }
    ~Budget() { tlLimit = std::numeric_limits<std::size_t>::max(); }
    Budget(const Budget&) = delete;
    Budget& operator=(const Budget&) = delete;
};
}  // namespace
}  // namespace wb::detail::stbmem

// stb_image (vendored, third_party/stb): every function has internal linkage (STB_IMAGE_STATIC),
// so nothing it defines can clash with a host's own copy. PNG and JPEG only, from memory only.
// STBI_NO_FAILURE_STRINGS: no shared failure-reason state is written.
// STBI_MAX_DIMENSIONS: stb itself refuses a side above the decoder's own limit.
#define STBI_MALLOC(n) wb::detail::stbmem::allocate(n)
#define STBI_REALLOC(p, n) wb::detail::stbmem::reallocate(p, n)
#define STBI_FREE(p) wb::detail::stbmem::release(p)
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 16384
#include <stb_image.h>

// nanosvg (vendored, third_party/nanosvg). Its C headers are included first, at global scope and
// in nanosvg's own spellings, so its includes inside the namespace below are no-ops on every
// standard library. NANOSVG_CPLUSPLUS and NANOSVGRAST_CPLUSPLUS drop its `extern "C"` blocks:
// C linkage ignores namespaces, so without them nsvgParse and the rest would be global,
// unmangled symbols that clash with a host's own nanosvg. With them, every external symbol is
// mangled into wb::detail::svg.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NANOSVG_CPLUSPLUS
#define NANOSVGRAST_CPLUSPLUS
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
namespace wb::detail::svg {
#include <nanosvg.h>
#include <nanosvgrast.h>
}  // namespace wb::detail::svg

namespace wb {
namespace {

namespace svg = detail::svg;

constexpr int kMaxSide = 16384;
constexpr std::int64_t kMaxArea = std::int64_t{64} * 1024 * 1024;

bool sizeOk(std::int64_t w, std::int64_t h) {
    return w > 0 && h > 0 && w <= kMaxSide && h <= kMaxSide && w * h <= kMaxArea;
}

bool isSpace(std::byte b) {
    const auto c = std::to_integer<unsigned char>(b);
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

bool startsWith(std::span<const std::byte> data, std::string_view prefix) {
    if (data.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (std::to_integer<char>(data[i]) != prefix[i]) return false;
    return true;
}

// The first byte after an optional UTF-8 byte order mark and white space is '<': "<svg", an XML
// declaration, a comment or a DOCTYPE. PNG starts with 0x89 and JPEG with 0xFF.
bool isSvg(std::span<const std::byte> data) {
    if (startsWith(data, "\xEF\xBB\xBF")) data = data.subspan(3);
    std::size_t i = 0;
    while (i < data.size() && isSpace(data[i])) ++i;
    return startsWith(data.subspan(i), "<");
}

// nanosvg's rasteriser does work that its input does not bound. Every shape's fill and its
// stroke are each a pass over every row of the whole image (a scanline clear per row, then
// painting the covered span); every dash and round join becomes edges; every subsample scanline
// walks the edges that cross it; and inserting an edge walks the edges already active on its
// row. workBounded estimates that work in units of about 10 ns at -O2 and refuses an SVG above
// kMaxCost, so the worst accepted SVG decodes in about 0.5 s. The coefficients were measured
// with the limits off:
//   output pixel (allocation, clear, unpremultiply)   4-8 ns
//   painted pixel, solid colour                         8-10 ns
//   painted pixel, gradient                            ~16 ns
//   image row, per pass                                ~12 ns
//   image pixel, per pass (the scanline clear)         ~0.008 ns
//   edge x pixel row it spans                          ~13 ns
//   flattening call (nsvg__flattenCubicBez), per pass  ~10 ns
//   active edges on one row, n of them                 ~0.07 ns x n^2
// An empty 8000 x 8000 SVG alone is about 0.5 s, so the largest accepted SVG is smaller than
// the 64 M px a PNG may have: about 5000 x 5000 with a full-size fill.
constexpr double kMaxCost = 5e7;
constexpr double kCostOutputPixel = 1;  // memory-bound at large sizes
constexpr double kCostPaintPixel = 1;
constexpr double kCostGradientPixel = 2;
constexpr double kCostPassRow = 1.2;
constexpr double kCostPassPixel = 0.001;
constexpr double kCostEdgeRow = 1.3;
constexpr double kCostFlattenCall = 1;  // per pass
constexpr double kCostEdgePair = 0.009;  // per edge^2 over all shapes, an upper bound
// Hard limits that also keep nanosvg's arithmetic defined:
constexpr double kMaxCoord = 1e7;  // |coordinate| in SVG units
// |coordinate| in pixels. The rasteriser keeps an edge's x as int pixels * 1024, and adds its
// slope per subsample row only to edges taller than a row (so |dx| < 1024 * |x1 - x0|): with
// every |x| <= 1e6 px, x, dx and their sum stay inside int (2^31 > 2.05e9).
constexpr double kMaxCoordPx = 1e6;
constexpr std::int64_t kMaxPoints = 1'000'000;  // bezier points over all paths
constexpr double kMaxDashes = 10'000;           // dashes over all strokes
constexpr double kMaxStrokePx = 4096;           // stroke width in pixels
// A dash shorter than this fraction of its shape's largest coordinate is below the float
// precision the rasteriser walks the path in (2^-16 is 128 ulps), and never advances.
constexpr double kMinDashToCoord = 1.0 / 65536;

// Segments per half circle for a round join or cap: nsvg__curveDivs at the rasteriser's tolerance.
double roundDivs(double halfWidthPx) {
    constexpr double kTol = 0.25;  // NSVGrasterizer::tessTol
    const double da = std::acos(halfWidthPx / (halfWidthPx + kTol)) * 2;
    return da > 0 ? std::max(2.0, std::ceil(3.14159265358979 / da)) : 1e12;
}

// Points one cubic flattens to: nanosvg halves it until both control points are within about
// 0.5 px of the chord, each halving quartering that distance, and stops after 10 levels.
double flattenedPoints(const float* p, float scale) {
    const double x0 = p[0], y0 = p[1], dx = p[6] - x0, dy = p[7] - y0;
    const double chord = std::hypot(dx, dy);
    double dev = 0;
    for (int k = 1; k <= 2; ++k) {
        const double ex = p[k * 2] - x0, ey = p[k * 2 + 1] - y0;
        dev += chord > 1e-9 ? std::abs(ex * dy - ey * dx) / chord : std::hypot(ex, ey);
    }
    return std::min(1024.0, 1 + std::sqrt(2 * dev * scale));
}

// Calls nsvg__flattenCubicBez makes for one cubic. Its flatness test, (d2 + d3)^2 <
// tol * chord^2, is never true for a zero chord, so a cubic whose scaled points all coincide
// (a degenerate "L5 5" after "M5 5") recurses all 10 levels: 2047 calls for one point.
double flattenCalls(const float* p, float scale, double points) {
    const auto same = [&](int a, int b) {
        return p[a * 2] * scale == p[b * 2] * scale && p[a * 2 + 1] * scale == p[b * 2 + 1] * scale;
    };
    if (same(0, 3) && same(0, 1) && same(0, 2)) return 2047;
    return 2 * points - 1;
}

bool isGradient(const svg::NSVGpaint& paint) {
    return paint.type == svg::NSVG_PAINT_LINEAR_GRADIENT || paint.type == svg::NSVG_PAINT_RADIAL_GRADIENT;
}

// True when rasterising `image` at `scale` into width x height pixels (both >= 1) stays within
// the limits above.
bool workBounded(const svg::NSVGimage& image, float scale, int width, int height) {
    const double imageW = width, imageH = height;
    double cost = imageW * imageH * kCostOutputPixel;
    std::int64_t points = 0;
    double dashes = 0, edges = 0;
    constexpr double kInf = std::numeric_limits<double>::infinity();
    for (const svg::NSVGshape* shape = image.shapes; shape; shape = shape->next) {
        // length, flattened and the bounds in pixels; maxAbs in SVG units
        double length = 0, flattened = 0, calls = 0, maxAbs = 0;
        double left = kInf, right = -kInf, top = kInf, bottom = -kInf;
        for (const svg::NSVGpath* path = shape->paths; path; path = path->next) {
            if (path->npts < 0) return false;
            points += path->npts;
            if (points > kMaxPoints) return false;
            const float* p = path->pts;
            for (int i = 0; i < path->npts; ++i) {
                const double x = p[i * 2], y = p[i * 2 + 1];
                if (!std::isfinite(x) || !std::isfinite(y)) return false;
                maxAbs = std::max({maxAbs, std::abs(x), std::abs(y)});
                left = std::min(left, x * scale);
                right = std::max(right, x * scale);
                top = std::min(top, y * scale);
                bottom = std::max(bottom, y * scale);
            }
            if (maxAbs > kMaxCoord || maxAbs * scale > kMaxCoordPx) return false;
            for (int i = 0; i + 3 < path->npts; i += 3) {
                for (int k = 0; k < 3; ++k)
                    length += std::hypot(p[(i + k + 1) * 2] - p[(i + k) * 2],
                                         p[(i + k + 1) * 2 + 1] - p[(i + k) * 2 + 1]);
                const double pts = flattenedPoints(p + i * 2, scale);
                flattened += pts;
                calls += flattenCalls(p + i * 2, scale, pts);
            }
            flattened += 1;
        }
        length *= scale;
        if (!(shape->flags & svg::NSVG_FLAGS_VISIBLE) || !(right >= left && bottom >= top)) continue;

        // The pixels a pass paints: the bounds (widened by a stroke), clipped to the image.
        const auto paintCost = [&](double pad, const svg::NSVGpaint& paint) {
            const double w = std::max(0.0, std::min(right + pad, imageW) - std::max(left - pad, 0.0) + 1);
            const double h = std::max(0.0, std::min(bottom + pad, imageH) - std::max(top - pad, 0.0) + 1);
            const double rows = std::min(h, imageH);
            return std::min(w, imageW) * rows * (isGradient(paint) ? kCostGradientPixel : kCostPaintPixel);
        };
        const double passCost = imageH * kCostPassRow + imageW * imageH * kCostPassPixel + calls * kCostFlattenCall;
        double shapeEdges = 0, pad = 0;
        if (shape->fill.type != svg::NSVG_PAINT_NONE) {
            shapeEdges += flattened;
            cost += passCost + paintCost(0, shape->fill);
        }
        const double widthPx = double(shape->strokeWidth) * scale;
        if (shape->stroke.type != svg::NSVG_PAINT_NONE && widthPx > 0.01) {
            if (!(widthPx <= kMaxStrokePx)) return false;
            double runs = 1;  // stroked pieces: 1, or one per dash
            if (shape->strokeDashCount > 0) {
                double period = 0, shortest = kInf;
                for (int i = 0; i < shape->strokeDashCount; ++i) {
                    const double d = shape->strokeDashArray[i];
                    if (!std::isfinite(d) || d < 0) return false;
                    period += d;
                    if (d > 0) shortest = std::min(shortest, d);
                }
                if (!(period > 0) || shortest < maxAbs * kMinDashToCoord) return false;
                runs = std::max(1.0, length * shape->strokeDashCount / (period * scale));
                dashes += runs;
                if (dashes > kMaxDashes) return false;
            }
            const bool round =
                shape->strokeLineJoin == svg::NSVG_JOIN_ROUND || shape->strokeLineCap == svg::NSVG_CAP_ROUND;
            // Both sides of each point and the ends of each run; round joins and caps add their
            // divisions at each.
            shapeEdges += round ? (flattened + runs * 2) * (2 + roundDivs(widthPx / 2)) : (flattened + runs) * 4;
            pad = widthPx;
            cost += passCost + paintCost(pad, shape->stroke);
        }
        // Each edge walks the pixel rows the shape spans.
        const double rows = std::clamp(std::min(bottom + pad, imageH) - std::max(top - pad, 0.0) + 1, 1.0, imageH);
        edges += shapeEdges;
        cost += shapeEdges * rows * kCostEdgeRow;
        if (!(cost + edges * edges * kCostEdgePair <= kMaxCost)) return false;
    }
    return cost + edges * edges * kCostEdgePair <= kMaxCost;
}

std::optional<DecodedImage> decodeSvg(std::span<const std::byte> data, float scale) {
    if (!std::isfinite(scale) || scale <= 0) return std::nullopt;
    // nsvgParse writes into its input and needs a NUL terminator: parse a copy.
    std::string text(reinterpret_cast<const char*>(data.data()), data.size());
    const std::unique_ptr<svg::NSVGimage, void (*)(svg::NSVGimage*)> image(
        svg::nsvgParse(text.data(), "px", 96.f), svg::nsvgDelete);
    if (!image) return std::nullopt;
    const float fw = std::ceil(image->width * scale), fh = std::ceil(image->height * scale);
    // Also false for a negative, NaN or infinite size.
    if (!(fw >= 1 && fh >= 1 && fw <= kMaxSide && fh <= kMaxSide)) return std::nullopt;
    const int w = static_cast<int>(fw), h = static_cast<int>(fh);
    if (!sizeOk(w, h) || !workBounded(*image, scale, w, h)) return std::nullopt;

    const std::unique_ptr<svg::NSVGrasterizer, void (*)(svg::NSVGrasterizer*)> rast(
        svg::nsvgCreateRasterizer(), svg::nsvgDeleteRasterizer);
    if (!rast) return std::nullopt;
    DecodedImage out;
    out.width = w;
    out.height = h;
    out.rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    // Clears the buffer first, and un-premultiplies at the end: straight alpha.
    svg::nsvgRasterize(rast.get(), image.get(), 0, 0, scale, reinterpret_cast<unsigned char*>(out.rgba.data()), w,
                       h, w * 4);
    return out;
}

std::uint32_t bigEndian32(std::span<const std::byte> b) {
    return std::to_integer<std::uint32_t>(b[0]) << 24 | std::to_integer<std::uint32_t>(b[1]) << 16 |
           std::to_integer<std::uint32_t>(b[2]) << 8 | std::to_integer<std::uint32_t>(b[3]);
}

// A copy of a PNG without its empty IDAT chunks, or an empty vector when it has none (or is not
// a PNG). An empty IDAT is valid, but stb copies it into an output buffer it has not allocated
// yet: memcpy(NULL, p, 0), which is undefined. stb skips chunk CRCs, so dropping it is exact.
std::vector<std::byte> withoutEmptyIdat(std::span<const std::byte> data) {
    if (!startsWith(data, "\x89PNG\r\n\x1A\n")) return {};
    std::vector<std::byte> out;
    std::size_t pos = 8, copied = 0;
    // stb reads an 8-byte chunk header, then the data; a truncated CRC is not its concern.
    while (data.size() - pos >= 8) {
        const std::uint32_t len = bigEndian32(data.subspan(pos, 4));
        if (len > data.size() - pos - 8) break;  // truncated: stb reports it
        const std::size_t next = std::min(data.size(), pos + 8 + std::size_t{len} + 4);
        if (len == 0 && startsWith(data.subspan(pos + 4), "IDAT")) {
            out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(copied), data.begin() + static_cast<std::ptrdiff_t>(pos));
            copied = next;
        }
        pos = next;
    }
    if (copied == 0) return {};
    out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(copied), data.end());
    return out;
}

std::optional<DecodedImage> decodeRaster(std::span<const std::byte> data) {
    const std::vector<std::byte> cleaned = withoutEmptyIdat(data);
    if (!cleaned.empty()) data = cleaned;
    if (data.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return std::nullopt;
    const auto* bytes = reinterpret_cast<const stbi_uc*>(data.data());
    const int len = static_cast<int>(data.size());
    int w = 0, h = 0, channels = 0;
    {
        // The header alone, so an oversized image is refused before its pixels are allocated.
        // JPEG's header parse allocates its decoder state (tens of KB).
        const detail::stbmem::Budget headerBudget(std::size_t{1} << 20);
        if (!stbi_info_from_memory(bytes, len, &w, &h, &channels) || !sizeOk(w, h)) return std::nullopt;
    }
    // Everything a valid image needs at once, measured at a peak of 28 bytes per pixel (16-bit
    // RGBA Adam7: the zlib output doubling past its guess, the de-interlaced rows and the 8-bit
    // conversion): 32 bytes per pixel, plus a copy of the compressed data, 8 bytes per row and
    // 1 MiB for the decoders' tables and small images. Far more than that is a zlib bomb.
    const auto px = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    const detail::stbmem::Budget budget(data.size() + px * 32 + static_cast<std::size_t>(h) * 8 +
                                        (std::size_t{1} << 20));
    const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(
        stbi_load_from_memory(bytes, len, &w, &h, &channels, 4), stbi_image_free);
    if (!pixels || !sizeOk(w, h)) return std::nullopt;
    DecodedImage out;
    out.width = w;
    out.height = h;
    const auto* first = reinterpret_cast<const std::byte*>(pixels.get());
    out.rgba.assign(first, first + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    return out;
}

}  // namespace

std::optional<DecodedImage> decodeImage(std::span<const std::byte> data, float svgScale) {
    if (data.empty()) return std::nullopt;
    return isSvg(data) ? decodeSvg(data, svgScale) : decodeRaster(data);
}

ImageAsset::ImageAsset(Context& ctx, const DecodedImage& img, float pixelsPerUnit) {
    // createTexture refuses a non-positive size or a span of the wrong length.
    const TextureId id = ctx.createTexture({img.width, img.height, PixelFormat::RGBA8}, img.rgba);
    if (id == TextureId::Invalid) return;
    ctx_ = &ctx;
    texture_ = id;
    pixelSize_ = {static_cast<float>(img.width), static_cast<float>(img.height)};
    const float k = std::isfinite(pixelsPerUnit) && pixelsPerUnit > 0 ? pixelsPerUnit : 1.f;
    size_ = {pixelSize_.w / k, pixelSize_.h / k};
}

ImageAsset::ImageAsset(ImageAsset&& other) noexcept
    : ctx_(std::exchange(other.ctx_, nullptr)),
      texture_(std::exchange(other.texture_, TextureId::Invalid)),
      pixelSize_(std::exchange(other.pixelSize_, Size{})),
      size_(std::exchange(other.size_, Size{})) {}

ImageAsset& ImageAsset::operator=(ImageAsset&& other) noexcept {
    if (this != &other) {
        release();
        ctx_ = std::exchange(other.ctx_, nullptr);
        texture_ = std::exchange(other.texture_, TextureId::Invalid);
        pixelSize_ = std::exchange(other.pixelSize_, Size{});
        size_ = std::exchange(other.size_, Size{});
    }
    return *this;
}

ImageAsset::~ImageAsset() { release(); }

void ImageAsset::release() noexcept {
    if (ctx_ && texture_ != TextureId::Invalid) ctx_->destroyTexture(texture_);
    ctx_ = nullptr;
    texture_ = TextureId::Invalid;
    pixelSize_ = {};
    size_ = {};
}

std::optional<ImageAsset> loadImage(Context& ctx, std::span<const std::byte> data, float svgScale) {
    const auto img = decodeImage(data, svgScale);
    if (!img) return std::nullopt;
    ImageAsset asset(ctx, *img, isSvg(data) ? svgScale : 1.f);
    if (!asset) return std::nullopt;
    return std::optional<ImageAsset>(std::move(asset));
}

}  // namespace wb
