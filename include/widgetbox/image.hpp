#pragma once
#include <cstddef>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

class Context;

/// Decoded pixels: straight (non-premultiplied) alpha, sRGB-encoded RGBA8, row-major, top row
/// first, as the RendererBackend contract expects. rgba.size() is width * height * 4.
struct DecodedImage {
    int width = 0, height = 0;
    std::vector<std::byte> rgba;
};

/// Decodes PNG, JPEG or SVG from memory. Input whose first byte after an optional UTF-8 byte
/// order mark and white space is '<' is SVG (with or without an XML declaration, comment or
/// DOCTYPE): it is parsed in px at 96 dpi and rasterised to ceil(w * svgScale) x
/// ceil(h * svgScale) pixels. Anything else is PNG or JPEG, and svgScale is ignored.
///
/// Returns nullopt for empty, corrupt or truncated input, an SVG without a positive finite size,
/// a svgScale that is not a positive finite number, or a result wider or taller than 16384 px or
/// larger than 64 M px.
///
/// Hostile input. Decoding is bounded against the known pathological inputs:
/// - PNG and JPEG may need at most about 32 bytes per pixel while decoding (a zlib bomb gives
///   nullopt). The largest valid image (64 M px) still takes seconds and over 1 GB.
/// - An SVG source is at most 1 MiB, with at most 200 000 gradient stops times gradient
///   references (the parser copies stops per shape).
/// - An SVG whose rasterising is estimated above about 0.6 s (at -O2 on a desktop) gives nullopt.
///   The estimate counts the output pixels, each fill and stroke pass over the image and the
///   pixels it paints (gradients 1.5 times), the curve flattening (2047 calls for a near-zero
///   chord), and per pixel row the edges active on it and their pairs (crossing edges are sorted
///   by bubble sort). Icons of hundreds of shapes at 512 px fit; a full-size fill fits up to about
///   5000 x 5000 px, less than a PNG may have.
/// - Also refused: coordinates beyond 1e7 (or 1e6 px once scaled), more than 1 M path points or
///   10 000 dashes, a stroke wider than 4096 px, and dashes too fine for their coordinates.
/// Theme images are expected to be trusted developer assets, decoded on the UI thread. Decode
/// untrusted images off the UI thread (decodeImage is safe on any thread), then upload the
/// result with ImageAsset on the UI thread. The residual risk: the SVG estimate is calibrated, not
/// proven, so an unknown pathological input may still take seconds (up to a few times the
/// budget, or more on a slow device) or a few hundred MB of memory; and the vendored decoders are
/// not fuzzed beyond the project's own runs.
///
/// Reads no files.
std::optional<DecodedImage> decodeImage(std::span<const std::byte> data, float svgScale = 1);

/// What an ImageLoader is asked for. Fields may be added at the end.
struct ImageRequest {
    /// The image's path, in any path scheme the host knows (a ThemeFile passes the theme path
    /// joined to the theme file's directory).
    std::string path;
    /// The raster scale wanted for a scalable image (an SVG): pass it to decodeImage as svgScale
    /// and report it as LoadedImage::density. A positive finite number. Bitmaps ignore it.
    float svgScale = 1;
};

/// An image an ImageLoader decoded. Fields may be added at the end.
struct LoadedImage {
    /// The decoded pixels.
    DecodedImage image;
    /// Texture pixels per layout unit: ImageRequest::svgScale for an SVG rasterised at it, 1 for
    /// a plain bitmap, 2 for a bitmap drawn for 2x. A value that is not a positive finite number
    /// counts as 1.
    float density = 1;
};

/// Whether decodeImage reads `data` as SVG: its first byte after an optional UTF-8 byte order mark
/// and white space is '<'. A host image loader uses it to report an SVG's density.
bool isSvgImage(std::span<const std::byte> data);

/// A host's own image loading: decodes the image the request names, or returns a message saying
/// why it cannot (the message is reported to the user, for example as a theme diagnostic).
using ImageLoader = std::function<std::expected<LoadedImage, std::string>(const ImageRequest&)>;

/// A decoded image uploaded as a Context texture, which it owns: the destructor (and assigning
/// over it) destroys the texture. Move-only. Destroy it before its Context.
/// pixelsPerUnit maps texture pixels to layout units: size() is pixelSize() / pixelsPerUnit (a
/// value that is not a positive finite number counts as 1). An image the Context refuses (an
/// empty or inconsistent DecodedImage) gives an empty asset.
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
    /// The texture's size in pixels.
    Size pixelSize() const { return pixelSize_; }
    /// The layout size: pixelSize() / pixelsPerUnit.
    Size size() const { return size_; }
    explicit operator bool() const { return texture_ != TextureId::Invalid; }

private:
    void release() noexcept;

    Context* ctx_ = nullptr;
    TextureId texture_ = TextureId::Invalid;
    Size pixelSize_{};
    Size size_{};
};

/// decodeImage, then an ImageAsset. An SVG is rasterised at svgScale pixels per unit, which is
/// also its pixelsPerUnit, so its size() is the SVG's own size rounded up to whole pixels:
/// ceil(w * svgScale) / svgScale. PNG and JPEG are 1 pixel per unit.
/// Returns nullopt when decoding or the upload fails.
std::optional<ImageAsset> loadImage(Context& ctx, std::span<const std::byte> data,
                                    float svgScale = 1);

/// @}

}  // namespace wb
