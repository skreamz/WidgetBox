#pragma once
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

class Context;

// Decoded pixels: straight (non-premultiplied) alpha, sRGB-encoded RGBA8, row-major, top row
// first, as the RendererBackend contract expects. rgba.size() is width * height * 4.
struct DecodedImage {
    int width = 0, height = 0;
    std::vector<std::byte> rgba;
};

// Decodes PNG, JPEG or SVG from memory. Input whose first byte after an optional UTF-8 byte
// order mark and white space is '<' is SVG (with or without an XML declaration, comment or
// DOCTYPE): it is parsed in px at 96 dpi and rasterised to ceil(w * svgScale) x
// ceil(h * svgScale) pixels. Anything else is PNG or JPEG, and svgScale is ignored.
//
// Returns nullopt for empty, corrupt or truncated input, an SVG without a positive finite size,
// a svgScale that is not a positive finite number, or a result wider or taller than 16384 px or
// larger than 64 M px. Hostile input is bounded too:
// - PNG and JPEG may need at most about 32 bytes per pixel while decoding (a zlib bomb gives
//   nullopt).
// - An SVG whose rasterising would take more than about 0.5 s gives nullopt. The estimate
//   counts the output pixels, each fill and stroke pass over the image and the pixels it paints
//   (gradients twice), and the edges it makes. A full-size fill fits up to about 5000 x 5000 px,
//   which is less than the 64 M px a PNG may have. Also refused: coordinates beyond 1e7 (or 1e6
//   px once scaled), more than 1 M path points or 10 000 dashes, a stroke wider than 4096 px,
//   and dashes too fine for their coordinates.
//
// Reads no files.
std::optional<DecodedImage> decodeImage(std::span<const std::byte> data, float svgScale = 1);

// A host's own image loading: decodes the image at `path` (any path scheme the host knows), or
// returns nullopt.
using ImageLoader = std::function<std::optional<DecodedImage>(const std::string& path)>;

// A decoded image uploaded as a Context texture, which it owns: the destructor (and assigning
// over it) destroys the texture. Move-only. Destroy it before its Context.
// pixelsPerUnit maps texture pixels to layout units: size() is pixelSize() / pixelsPerUnit (a
// value that is not a positive finite number counts as 1). An image the Context refuses (an
// empty or inconsistent DecodedImage) gives an empty asset.
class ImageAsset {
public:
    ImageAsset() = default;
    ImageAsset(Context& ctx, const DecodedImage& img, float pixelsPerUnit = 1);
    ImageAsset(ImageAsset&& other) noexcept;
    ImageAsset& operator=(ImageAsset&& other) noexcept;
    ImageAsset(const ImageAsset&) = delete;
    ImageAsset& operator=(const ImageAsset&) = delete;
    ~ImageAsset();

    TextureId texture() const { return texture_; }
    // The texture's size in pixels.
    Size pixelSize() const { return pixelSize_; }
    // The layout size: pixelSize() / pixelsPerUnit.
    Size size() const { return size_; }
    explicit operator bool() const { return texture_ != TextureId::Invalid; }

private:
    void release() noexcept;

    Context* ctx_ = nullptr;
    TextureId texture_ = TextureId::Invalid;
    Size pixelSize_{};
    Size size_{};
};

// decodeImage, then an ImageAsset. An SVG is rasterised at svgScale pixels per unit, which is
// also its pixelsPerUnit, so its size() is the SVG's own size rounded up to whole pixels:
// ceil(w * svgScale) / svgScale. PNG and JPEG are 1 pixel per unit.
// Returns nullopt when decoding or the upload fails.
std::optional<ImageAsset> loadImage(Context& ctx, std::span<const std::byte> data,
                                    float svgScale = 1);

}  // namespace wb
