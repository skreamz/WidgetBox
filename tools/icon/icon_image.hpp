// widgetbox_icon: the image core. Straight-alpha sRGB RGBA images, PNG/SVG sources, resampling,
// compositing and PNG/ICO encoding. Host-only tooling; not installed, not a public API.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wbicon {

struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;  // straight alpha, sRGB, width * height * 4 bytes
};

// Opaque: a decoded PNG, or a parsed SVG rasterised per size. Implemented in icon_image.cpp.
struct Source {
    virtual ~Source() = default;
};

// Loads a .png or .svg. On failure returns null and sets error.
std::unique_ptr<Source> loadSource(const std::string& path, std::string& error);
bool isSquare(const Source&);
int sourceSize(const Source&);  // PNG: its width; SVG: 0 (any size)

// Renders the source centred in a size x size image, scaled to size*scale with a transparent
// margin. PNG: gamma-correct box filter on premultiplied alpha in linear light (bilinear when
// enlarging). SVG: rasterised directly at the target size.
Image render(const Source&, int size, double scale = 1.0);

Image solid(int size, std::uint8_t r, std::uint8_t g, std::uint8_t b);
Image over(const Image& top, const Image& bottom);  // Porter-Duff over in straight sRGB, same size
bool parseColor(const std::string& hex, std::uint8_t& r, std::uint8_t& g, std::uint8_t& b);  // "#RRGGBB"

std::vector<std::uint8_t> encodePng(const Image&);  // RGBA (colour type 6)
// RGB (colour type 2): alpha is dropped, so the image must already be opaque. The App Store
// rejects iOS icons with an alpha channel (ITMS-90717) even when every pixel is opaque.
std::vector<std::uint8_t> encodePngRgb(const Image&);
std::vector<std::uint8_t> encodeIco(const std::vector<Image>& sizes);  // PNG-compressed entries

}  // namespace wbicon
