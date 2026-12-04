#include "icon_image.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb_image.h>

// MSVC reports C4702 (unreachable code) on nanosvg's trailing return after an exhaustive switch,
// and /WX makes it fatal; the code is vendored, so the warning is silenced for its span only (as
// in src/core/image_decode.cpp). It also covers stb_image_write, which src/core does not compile:
// MSVC has built it only once, in a build that failed (on nanosvg), so the span is cautious.
#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(push)
#pragma warning(disable : 4702)
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvg.h>
#include <nanosvgrast.h>
#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(pop)
#endif

namespace wbicon {
namespace {

struct PngSource final : Source {
    Image image;
};

struct SvgSource final : Source {
    NSVGimage* svg = nullptr;
    ~SvgSource() override { nsvgDelete(svg); }
};

bool hasSuffix(const std::string& s, const char* suffix) {
    const std::size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const char c = s[s.size() - n + i];
        const char lower = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        if (lower != suffix[i]) return false;
    }
    return true;
}

double srgbToLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double linearToSrgb(double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055; }

std::uint8_t toByte(double v) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
}

// Premultiplied linear-light RGBA, four doubles per pixel.
struct Linear {
    int width = 0;
    int height = 0;
    std::vector<double> px;
};

Linear toLinear(const Image& im) {
    Linear out;
    out.width = im.width;
    out.height = im.height;
    out.px.resize(static_cast<std::size_t>(im.width) * static_cast<std::size_t>(im.height) * 4);
    double lut[256];
    for (int i = 0; i < 256; ++i) lut[i] = srgbToLinear(i / 255.0);
    for (std::size_t i = 0; i < out.px.size(); i += 4) {
        const double a = im.rgba[i + 3] / 255.0;
        out.px[i] = lut[im.rgba[i]] * a;
        out.px[i + 1] = lut[im.rgba[i + 1]] * a;
        out.px[i + 2] = lut[im.rgba[i + 2]] * a;
        out.px[i + 3] = a;
    }
    return out;
}

Image fromLinear(const Linear& lin) {
    Image out;
    out.width = lin.width;
    out.height = lin.height;
    out.rgba.resize(lin.px.size());
    for (std::size_t i = 0; i < lin.px.size(); i += 4) {
        const double a = lin.px[i + 3];
        if (a <= 0.0) continue;  // transparent black
        out.rgba[i] = toByte(linearToSrgb(lin.px[i] / a));
        out.rgba[i + 1] = toByte(linearToSrgb(lin.px[i + 1] / a));
        out.rgba[i + 2] = toByte(linearToSrgb(lin.px[i + 2] / a));
        out.rgba[i + 3] = toByte(a);
    }
    return out;
}

struct Tap {
    int index;
    double weight;
};

// Per output sample, the source samples and weights: exact area coverage (box) when shrinking or
// keeping the size, bilinear when enlarging.
std::vector<std::vector<Tap>> axisTaps(int from, int to) {
    std::vector<std::vector<Tap>> taps(static_cast<std::size_t>(to));
    const double ratio = static_cast<double>(from) / to;
    for (int o = 0; o < to; ++o) {
        auto& t = taps[static_cast<std::size_t>(o)];
        if (to <= from) {
            const double lo = o * ratio;
            const double hi = (o + 1) * ratio;
            const int first = static_cast<int>(std::floor(lo));
            const int last = std::min(from - 1, static_cast<int>(std::ceil(hi)) - 1);
            for (int i = first; i <= last; ++i) {
                const double w = std::min(hi, i + 1.0) - std::max(lo, static_cast<double>(i));
                if (w > 0.0) t.push_back({i, w / ratio});
            }
        } else {
            const double pos = std::clamp((o + 0.5) * ratio - 0.5, 0.0, from - 1.0);
            const int i0 = static_cast<int>(std::floor(pos));
            const int i1 = std::min(i0 + 1, from - 1);
            const double f = pos - i0;
            t.push_back({i0, 1.0 - f});
            if (f > 0.0) t.push_back({i1, f});
        }
    }
    return taps;
}

Linear resample(const Linear& in, int w, int h) {
    const auto tx = axisTaps(in.width, w);
    const auto ty = axisTaps(in.height, h);
    Linear mid;  // horizontal pass: w x in.height
    mid.width = w;
    mid.height = in.height;
    mid.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(in.height) * 4, 0.0);
    for (int y = 0; y < in.height; ++y) {
        for (int x = 0; x < w; ++x) {
            double* d = &mid.px[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4];
            for (const Tap& t : tx[static_cast<std::size_t>(x)]) {
                const double* s = &in.px[(static_cast<std::size_t>(y) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(t.index)) * 4];
                for (int c = 0; c < 4; ++c) d[c] += s[c] * t.weight;
            }
        }
    }
    Linear out;
    out.width = w;
    out.height = h;
    out.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0.0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            double* d = &out.px[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4];
            for (const Tap& t : ty[static_cast<std::size_t>(y)]) {
                const double* s = &mid.px[(static_cast<std::size_t>(t.index) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4];
                for (int c = 0; c < 4; ++c) d[c] += s[c] * t.weight;
            }
        }
    }
    return out;
}

Image transparent(int size) {
    Image im;
    im.width = size;
    im.height = size;
    im.rgba.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
    return im;
}

// Copies src into dst with its top-left corner at (ox, oy); parts outside dst are dropped.
void paste(Image& dst, const Image& src, int ox, int oy) {
    for (int y = 0; y < src.height; ++y) {
        const int dy = oy + y;
        if (dy < 0 || dy >= dst.height) continue;
        for (int x = 0; x < src.width; ++x) {
            const int dx = ox + x;
            if (dx < 0 || dx >= dst.width) continue;
            std::memcpy(&dst.rgba[(static_cast<std::size_t>(dy) * static_cast<std::size_t>(dst.width) + static_cast<std::size_t>(dx)) * 4],
                        &src.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(src.width) + static_cast<std::size_t>(x)) * 4], 4);
        }
    }
}

int scaledSize(int size, double scale) { return std::max(1, static_cast<int>(std::lround(size * scale))); }

void put16(std::vector<std::uint8_t>& v, unsigned x) {
    v.push_back(static_cast<std::uint8_t>(x & 0xff));
    v.push_back(static_cast<std::uint8_t>((x >> 8) & 0xff));
}
void put32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<std::uint8_t>((x >> (8 * i)) & 0xff));
}

void pngSink(void* ctx, void* data, int size) {
    auto* out = static_cast<std::vector<std::uint8_t>*>(ctx);
    const auto* p = static_cast<const std::uint8_t*>(data);
    out->insert(out->end(), p, p + size);
}

}  // namespace

std::unique_ptr<Source> loadSource(const std::string& path, std::string& error) {
    const bool png = hasSuffix(path, ".png");
    const bool svg = hasSuffix(path, ".svg");
    if (!png && !svg) {
        error = path + ": unsupported source type (use .png or .svg)";
        return nullptr;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = path + ": cannot open file";
        return nullptr;
    }
    std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (png) {
        int w = 0, h = 0, n = 0;
        unsigned char* px = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),
                                                  static_cast<int>(bytes.size()), &w, &h, &n, 4);
        if (!px || w <= 0 || h <= 0) {
            stbi_image_free(px);
            error = path + ": not a valid PNG";
            return nullptr;
        }
        auto src = std::make_unique<PngSource>();
        src->image.width = w;
        src->image.height = h;
        src->image.rgba.assign(px, px + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        stbi_image_free(px);
        return src;
    }
    bytes.push_back('\0');  // nanosvg parses a mutable, NUL-terminated string
    NSVGimage* parsed = nsvgParse(bytes.data(), "px", 96.0f);
    if (!parsed || parsed->width <= 0.0f || parsed->height <= 0.0f) {
        nsvgDelete(parsed);
        error = path + ": not a valid SVG";
        return nullptr;
    }
    auto src = std::make_unique<SvgSource>();
    src->svg = parsed;
    return src;
}

bool isSquare(const Source& s) {
    if (const auto* p = dynamic_cast<const PngSource*>(&s)) return p->image.width == p->image.height;
    const auto* v = dynamic_cast<const SvgSource*>(&s);
    return v && std::fabs(v->svg->width - v->svg->height) <= 1e-4f * std::max(v->svg->width, v->svg->height);
}

int sourceSize(const Source& s) {
    const auto* p = dynamic_cast<const PngSource*>(&s);
    return p ? p->image.width : 0;
}

Image render(const Source& s, int size, double scale) {
    if (size <= 0) return Image{};
    Image canvas = transparent(size);
    const int box = scaledSize(size, scale);
    if (const auto* p = dynamic_cast<const PngSource*>(&s)) {
        const Image& im = p->image;
        const int longest = std::max(im.width, im.height);
        const int w = std::max(1, static_cast<int>(std::lround(static_cast<double>(im.width) * box / longest)));
        const int h = std::max(1, static_cast<int>(std::lround(static_cast<double>(im.height) * box / longest)));
        const Image scaled = fromLinear(resample(toLinear(im), w, h));
        paste(canvas, scaled, (size - w) / 2, (size - h) / 2);
        return canvas;
    }
    const auto* v = dynamic_cast<const SvgSource*>(&s);
    if (!v) return canvas;
    const float k = static_cast<float>(box) / std::max(v->svg->width, v->svg->height);
    const float tx = (static_cast<float>(size) - v->svg->width * k) / 2.0f;
    const float ty = (static_cast<float>(size) - v->svg->height * k) / 2.0f;
    NSVGrasterizer* rast = nsvgCreateRasterizer();
    if (rast) {
        nsvgRasterize(rast, v->svg, tx, ty, k, canvas.rgba.data(), size, size, size * 4);
        nsvgDeleteRasterizer(rast);
    }
    return canvas;
}

Image solid(int size, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    Image im = transparent(size);
    for (std::size_t i = 0; i < im.rgba.size(); i += 4) {
        im.rgba[i] = r;
        im.rgba[i + 1] = g;
        im.rgba[i + 2] = b;
        im.rgba[i + 3] = 255;
    }
    return im;
}

Image over(const Image& top, const Image& bottom) {
    Image out;
    out.width = bottom.width;
    out.height = bottom.height;
    out.rgba.assign(bottom.rgba.size(), 0);
    if (top.width != bottom.width || top.height != bottom.height) return out;
    for (std::size_t i = 0; i < out.rgba.size(); i += 4) {
        const double at = top.rgba[i + 3] / 255.0;
        const double ab = bottom.rgba[i + 3] / 255.0;
        const double a = at + ab * (1.0 - at);
        if (a <= 0.0) continue;
        for (int c = 0; c < 3; ++c) {
            const double v = (top.rgba[i + static_cast<std::size_t>(c)] * at +
                              bottom.rgba[i + static_cast<std::size_t>(c)] * ab * (1.0 - at)) / a;
            out.rgba[i + static_cast<std::size_t>(c)] = toByte(v / 255.0);
        }
        out.rgba[i + 3] = toByte(a);
    }
    return out;
}

bool parseColor(const std::string& hex, std::uint8_t& r, std::uint8_t& g, std::uint8_t& b) {
    if (hex.size() != 7 || hex[0] != '#') return false;
    unsigned v[6];
    for (int i = 0; i < 6; ++i) {
        const char c = hex[static_cast<std::size_t>(i) + 1];
        if (c >= '0' && c <= '9') v[i] = static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') v[i] = static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v[i] = static_cast<unsigned>(c - 'A' + 10);
        else return false;
    }
    r = static_cast<std::uint8_t>(v[0] * 16 + v[1]);
    g = static_cast<std::uint8_t>(v[2] * 16 + v[3]);
    b = static_cast<std::uint8_t>(v[4] * 16 + v[5]);
    return true;
}

std::vector<std::uint8_t> encodePng(const Image& im) {
    std::vector<std::uint8_t> out;
    if (im.width <= 0 || im.height <= 0) return out;
    if (!stbi_write_png_to_func(pngSink, &out, im.width, im.height, 4, im.rgba.data(), im.width * 4)) out.clear();
    return out;
}

std::vector<std::uint8_t> encodePngRgb(const Image& im) {
    std::vector<std::uint8_t> out;
    if (im.width <= 0 || im.height <= 0) return out;
    const std::size_t n = static_cast<std::size_t>(im.width) * static_cast<std::size_t>(im.height);
    std::vector<std::uint8_t> rgb(n * 3);
    for (std::size_t i = 0; i < n; ++i) {
        rgb[i * 3] = im.rgba[i * 4];
        rgb[i * 3 + 1] = im.rgba[i * 4 + 1];
        rgb[i * 3 + 2] = im.rgba[i * 4 + 2];
    }
    if (!stbi_write_png_to_func(pngSink, &out, im.width, im.height, 3, rgb.data(), im.width * 3)) out.clear();
    return out;
}

std::vector<std::uint8_t> encodeIco(const std::vector<Image>& sizes) {
    std::vector<std::vector<std::uint8_t>> pngs;
    for (const Image& im : sizes) {
        pngs.push_back(encodePng(im));
        if (pngs.back().empty()) return {};
    }
    std::vector<std::uint8_t> out;
    put16(out, 0);  // reserved
    put16(out, 1);  // type: icon
    put16(out, static_cast<unsigned>(sizes.size()));
    std::uint32_t offset = static_cast<std::uint32_t>(6 + 16 * sizes.size());
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        out.push_back(sizes[i].width >= 256 ? 0 : static_cast<std::uint8_t>(sizes[i].width));
        out.push_back(sizes[i].height >= 256 ? 0 : static_cast<std::uint8_t>(sizes[i].height));
        out.push_back(0);  // palette colours
        out.push_back(0);  // reserved
        put16(out, 1);     // colour planes
        put16(out, 32);    // bits per pixel
        put32(out, static_cast<std::uint32_t>(pngs[i].size()));
        put32(out, offset);
        offset += static_cast<std::uint32_t>(pngs[i].size());
    }
    for (const auto& p : pngs) out.insert(out.end(), p.begin(), p.end());
    return out;
}

}  // namespace wbicon
