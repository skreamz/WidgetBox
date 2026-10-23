#include "widgetbox/image.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"

// stb_image (vendored, third_party/stb): every function has internal linkage (STB_IMAGE_STATIC),
// so nothing it defines can clash with a host's own copy. PNG and JPEG only, from memory only.
// STBI_NO_FAILURE_STRINGS: no shared failure-reason state is written.
// STBI_MAX_DIMENSIONS: stb itself refuses a side above the decoder's own limit.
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

// The first non-space bytes (after an optional UTF-8 byte order mark) are "<svg" or "<?xml".
bool isSvg(std::span<const std::byte> data) {
    if (startsWith(data, "\xEF\xBB\xBF")) data = data.subspan(3);
    std::size_t i = 0;
    while (i < data.size() && isSpace(data[i])) ++i;
    data = data.subspan(i);
    return startsWith(data, "<svg") || startsWith(data, "<?xml");
}

std::optional<DecodedImage> decodeSvg(std::span<const std::byte> data, float scale) {
    if (!std::isfinite(scale) || scale <= 0) return std::nullopt;
    // nsvgParse writes into its input and needs a NUL terminator: parse a copy.
    std::string text(reinterpret_cast<const char*>(data.data()), data.size());
    const std::unique_ptr<svg::NSVGimage, void (*)(svg::NSVGimage*)> image(
        svg::nsvgParse(text.data(), "px", 96.f), svg::nsvgDelete);
    if (!image) return std::nullopt;
    const float fw = std::ceil(image->width * scale), fh = std::ceil(image->height * scale);
    // Also false for NaN and infinity.
    if (!(fw >= 1 && fh >= 1 && fw <= kMaxSide && fh <= kMaxSide)) return std::nullopt;
    const int w = static_cast<int>(fw), h = static_cast<int>(fh);
    if (!sizeOk(w, h)) return std::nullopt;

    const std::unique_ptr<svg::NSVGrasterizer, void (*)(svg::NSVGrasterizer*)> rast(
        svg::nsvgCreateRasterizer(), svg::nsvgDeleteRasterizer);
    if (!rast) return std::nullopt;
    DecodedImage out;
    out.width = w;
    out.height = h;
    out.rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    // Clears the buffer first, and un-premultiplies at the end: straight alpha.
    svg::nsvgRasterize(rast.get(), image.get(), 0, 0, scale, reinterpret_cast<unsigned char*>(out.rgba.data()),
                       w, h, w * 4);
    return out;
}

std::optional<DecodedImage> decodeRaster(std::span<const std::byte> data) {
    if (data.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return std::nullopt;
    const auto* bytes = reinterpret_cast<const stbi_uc*>(data.data());
    const int len = static_cast<int>(data.size());
    int w = 0, h = 0, channels = 0;
    // The header alone, so an oversized image is refused before anything is allocated.
    if (!stbi_info_from_memory(bytes, len, &w, &h, &channels) || !sizeOk(w, h)) return std::nullopt;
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
