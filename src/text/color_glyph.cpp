#include "color_glyph.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <hb-ot.h>
#if WB_COLOR_VECTORS
#include <hb-raster.h>
#endif

namespace wb::text::detail {
namespace {

constexpr hb_tag_t kColr = HB_TAG('C', 'O', 'L', 'R'), kCpal = HB_TAG('C', 'P', 'A', 'L');
constexpr hb_tag_t kSbix = HB_TAG('s', 'b', 'i', 'x');
constexpr hb_tag_t kCbdt = HB_TAG('C', 'B', 'D', 'T'), kCblc = HB_TAG('C', 'B', 'L', 'C');
constexpr hb_tag_t kSvg = HB_TAG('S', 'V', 'G', ' ');

// The size a COLR glyph is tried at.
constexpr float kProbePx = 64;
constexpr int kProbeSide = 2048;
// A picture whose far edge is this many em from the pen is not a glyph's.
constexpr double kMaxEm = 16;
// The largest PNG decoded: 2048 x 2048 px or as many in another shape (16 MB).
constexpr std::uint32_t kMaxPngSide = 8192, kMaxPngArea = 2048 * 2048;

constexpr int kMaxPaintDepth = 64, kMaxPaints = 16384;

// HarfBuzz looks at every strike of a font for each picture, so a font of more has none that are used.
constexpr std::uint32_t kMaxStrikes = 64;
// It also reads the index subtables of a CBLC strike one by one; this many in all strikes together.
constexpr std::uint64_t kMaxSubtables = 16384;
// The work that may go into tries without ink for one font, in px of a decoded PNG: 16 of the largest
// pictures, some 0.5 s; see kMaxRefused for what may take longer.
constexpr std::int64_t kMaxWaste = std::int64_t{16} * kMaxPngArea;
// What a paint costs beside the px it covers and its outline.
constexpr std::int64_t kPaintWork = 1024;
// The px that HarfBuzz fills for one picture before it gives up (HB_BUDGET_RASTER_PIXELS).
constexpr std::int64_t kMaxFill = std::int64_t{1} << 26;
// The most that is charged for a glyph that was refused for its cost, which may be an honest one: the third
// of them ends the font, not the first.
constexpr std::int64_t kMaxRefused = kMaxWaste / 3 + 1;
// The largest picture kept between find() and draw().
constexpr int kMaxLastArea = 512 * 512;

// A big-endian table, read with every offset checked.
class Table {
public:
    Table(hb_face_t* face, hb_tag_t tag) : blob_(hb_face_reference_table(face, tag)) {
        unsigned n = 0;
        const char* p = hb_blob_get_data(blob_, &n);
        if (p) data_ = std::as_bytes(std::span(p, n));
    }
    ~Table() { hb_blob_destroy(blob_); }
    Table(const Table&) = delete;
    Table& operator=(const Table&) = delete;

    bool has(std::uint64_t at, std::uint64_t n) const { return at <= data_.size() && n <= data_.size() - at; }
    // The big-endian number of `n` bytes at `at`, or 0 outside the table.
    std::uint32_t number(std::uint64_t at, unsigned n) const {
        if (!has(at, n)) return 0;
        std::uint32_t v = 0;
        for (unsigned i = 0; i < n; ++i)
            v = v << 8 | std::to_integer<std::uint32_t>(data_[static_cast<std::size_t>(at) + i]);
        return v;
    }
    std::uint32_t u8(std::uint64_t at) const { return number(at, 1); }
    std::uint32_t u16(std::uint64_t at) const { return number(at, 2); }
    std::uint32_t u24(std::uint64_t at) const { return number(at, 3); }
    std::uint32_t u32(std::uint64_t at) const { return number(at, 4); }

private:
    hb_blob_t* blob_;
    std::span<const std::byte> data_;
};

// Whether all of a COLR v1 glyph is there to draw. HarfBuzz leaves out a paint it cannot read, or one
// inside itself, and draws the rest, which would be a wrong picture.
class PaintCheck {
public:
    PaintCheck(const Table& colr, unsigned colors) : t_(colr), colors_(colors) {}

    // How many paints and gradient stops were looked at.
    int paints() const { return paints_; }

    bool glyph(std::uint32_t gid) {
        const std::uint64_t list = t_.u32(14);
        if (list == 0 || t_.u16(0) < 1) return false;
        std::uint32_t lo = 0, hi = t_.u32(list);
        while (lo < hi) {
            const std::uint32_t mid = lo + (hi - lo) / 2;
            const std::uint64_t record = list + 4 + std::uint64_t{mid} * 6;
            if (!t_.has(record, 6)) return false;
            const std::uint32_t at = t_.u16(record);
            if (at == gid) return child(list, t_.u32(record + 2));
            if (at < gid) lo = mid + 1;
            else hi = mid;
        }
        return false;
    }

private:
    bool child(std::uint64_t base, std::uint32_t offset) { return offset != 0 && paint(base + offset); }

    bool color(std::uint32_t index) const { return index == 0xFFFF || index < colors_; }

    bool colorLine(std::uint64_t at, bool variable) {
        const std::uint64_t stride = variable ? 10 : 6;
        const std::uint32_t n = t_.u16(at + 1);
        if (n == 0 || !t_.has(at, 3 + n * stride)) return false;
        paints_ += static_cast<int>(n);  // many paints may share a long line
        if (paints_ > kMaxPaints) return false;
        for (std::uint32_t i = 0; i < n; ++i)
            if (!color(t_.u16(at + 3 + i * stride + 2))) return false;
        return true;
    }

    bool layers(std::uint64_t at) {
        const std::uint64_t list = t_.u32(18);
        const std::uint32_t n = t_.u8(at + 1);
        if (n == 0) return true;
        const std::uint64_t first = t_.u32(at + 2);
        if (list == 0 || first + n > t_.u32(list) || !t_.has(list + 4 + first * 4, std::uint64_t{n} * 4)) return false;
        for (std::uint32_t i = 0; i < n; ++i)
            if (!child(list, t_.u32(list + 4 + (first + i) * 4))) return false;
        return true;
    }

    bool paint(std::uint64_t at) {
        // The sizes of the formats 1 to 32, whose odd ones (but 1 and 11) end in a variation index.
        static constexpr std::array<std::uint8_t, 33> kSizes{0,  6,  5,  9,  16, 20, 16, 20, 12, 16, 6,
                                                             3,  7,  7,  8,  12, 8,  12, 12, 16, 6,  10,
                                                             10, 14, 6,  10, 10, 14, 8,  12, 12, 16, 8};
        if (depth_ == kMaxPaintDepth || ++paints_ > kMaxPaints || !t_.has(at, 1)) return false;
        const std::uint32_t format = t_.u8(at);
        if (format == 0) return false;
        if (format >= kSizes.size()) return true;  // a later version's: left out, as the format asks
        if (!t_.has(at, kSizes[format])) return false;
        const auto open = std::span(path_).first(static_cast<std::size_t>(depth_));
        if (std::ranges::find(open, at) != open.end()) return false;
        path_[static_cast<std::size_t>(depth_++)] = at;
        const bool ok = parts(at, format);
        --depth_;
        return ok;
    }

    bool parts(std::uint64_t at, std::uint32_t format) {
        switch (format) {
        case 1: return layers(at);
        case 2:
        case 3: return color(t_.u16(at + 1));
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 9: return t_.u24(at + 1) != 0 && colorLine(at + t_.u24(at + 1), format % 2 == 1);
        case 11: return glyph(t_.u16(at + 1));
        case 12:
        case 13:
            if (t_.u24(at + 4) == 0 || !t_.has(at + t_.u24(at + 4), format == 12 ? 24 : 28)) return false;
            break;
        case 32:
            if (!child(at, t_.u24(at + 5))) return false;
            break;
        default: break;
        }
        return child(at, t_.u24(at + 1));
    }

    const Table& t_;
    unsigned colors_;
    int depth_ = 0, paints_ = 0;
    std::array<std::uint64_t, kMaxPaintDepth> path_{};
};

// The layers that COLR version 0 has for `glyph`: nullopt without a record of it.
std::optional<std::uint32_t> layerCount(const Table& colr, std::uint32_t glyph) {
    const std::uint64_t records = colr.u32(4);
    std::uint32_t lo = 0, hi = records == 0 ? 0 : colr.u16(2);
    while (lo < hi) {
        const std::uint32_t mid = lo + (hi - lo) / 2;
        const std::uint64_t record = records + std::uint64_t{mid} * 6;
        if (!colr.has(record, 6)) return std::nullopt;
        const std::uint32_t at = colr.u16(record);
        if (at == glyph) return colr.u16(record + 4);
        if (at < glyph) lo = mid + 1;
        else hi = mid;
    }
    return std::nullopt;
}

// Whether COLR has data for `glyph`: nullopt for none, false when some of it is missing or it is too much.
// `paints` is how many of its paints (layers, in version 0) were looked at.
std::optional<bool> colrGlyph(hb_face_t* face, std::uint32_t glyph, int& paints) {
    const unsigned colors = hb_ot_color_palette_get_colors(face, 0, 0, nullptr, nullptr);
    const Table colr(face, kColr);
    if (hb_ot_color_glyph_has_paint(face, glyph)) {
        PaintCheck check(colr, colors);
        const bool whole = check.glyph(glyph);
        paints = check.paints();
        return whole;
    }
    unsigned n = hb_ot_color_glyph_get_layers(face, glyph, 0, nullptr, nullptr);
    if (n == 0) {
        const std::optional<std::uint32_t> declared = layerCount(colr, glyph);
        if (!declared) return std::nullopt;
        return *declared == 0;
    }
    if (n > static_cast<unsigned>(kMaxPaints)) return false;
    paints = static_cast<int>(n);
    std::vector<hb_ot_color_layer_t> layers(n);
    hb_ot_color_glyph_get_layers(face, glyph, 0, &n, layers.data());
    return n == layers.size() && std::ranges::all_of(layers, [&](const hb_ot_color_layer_t& l) {
               return l.color_index == 0xFFFF || l.color_index < colors;
           });
}

// `face` without the tables in `Hidden`: HarfBuzz asks sbix and CBDT for a glyph's extents first, and
// COLR and the outlines when they have none.
template <hb_tag_t... Hidden>
hb_font_t* fontWithout(hb_face_t* face) {
    const auto table = [](hb_face_t*, hb_tag_t tag, void* whole) -> hb_blob_t* {
        if (tag == HB_TAG_NONE || ((tag == Hidden) || ...)) return nullptr;
        return hb_face_reference_table(static_cast<hb_face_t*>(whole), tag);
    };
    hb_face_t* f = hb_face_create_for_tables(table, hb_face_reference(face),
                                             [](void* whole) { hb_face_destroy(static_cast<hb_face_t*>(whole)); });
    hb_font_t* font = hb_font_create(f);
    hb_face_destroy(f);
    return font;
}

int scaleOf(float px) { return static_cast<int>(std::lround(px * 64.0f)); }

enum class Box { Good, Empty, Bad };

// The box in px of a glyph's extents at 1/64 px, on whole px: `out` rounds away from the glyph, else to
// the nearest px, and to 1 px at least. Bad for one that is upside down, or too far out for a glyph at `px`.
Box pictureBox(hb_font_t* font, std::uint32_t glyph, float px, bool out, ColorBitmap& box) {
    hb_glyph_extents_t e{};
    if (!hb_font_get_glyph_extents(font, glyph, &e) || e.width < 0 || e.height > 0) return Box::Bad;
    const double x0 = e.x_bearing / 64.0, y1 = e.y_bearing / 64.0;
    const double x1 = x0 + e.width / 64.0, y0 = y1 + e.height / 64.0;
    if (std::max({std::abs(x0), std::abs(x1), std::abs(y0), std::abs(y1)}) > kMaxEm * std::max(px, 1.0f))
        return Box::Bad;
    box.left = static_cast<int>(out ? std::floor(x0) : std::round(x0));
    box.top = static_cast<int>(out ? std::ceil(y1) : std::round(y1));
    box.w = out ? static_cast<int>(std::ceil(x1)) - box.left : std::max(1, static_cast<int>(std::lround(x1 - x0)));
    box.h = out ? box.top - static_cast<int>(std::floor(y0)) : std::max(1, static_cast<int>(std::lround(y1 - y0)));
    return e.width == 0 || e.height == 0 ? Box::Empty : Box::Good;
}

// What a point of an outline costs in a picture: its edge is followed row by row and column by column, and
// may be as long as a side.
std::int64_t pointWork(const ColorBitmap& picture) { return 4 + (picture.w + picture.h) / 4; }

#if WB_COLOR_VECTORS
// The work on outlines, in HarfBuzz's units, that the first look at a glyph allows: over seven times that of
// the heaviest glyph of Noto's COLR version 1 font (some 216000).
constexpr std::int64_t kMaxOutlines = 3 << 19;

// The work, in HarfBuzz's units, of reading all outlines of a COLR glyph once, as its extents need them.
// hb_font_get_glyph_extents() does not tell, so this reads them again: only for a glyph without a picture.
std::int64_t outlineWork(hb_font_t* font, std::uint32_t glyph) {
    static hb_draw_funcs_t* const outline = [] {
        hb_draw_funcs_t* f = hb_draw_funcs_create();
        hb_draw_funcs_set_get_budget_remaining_func(
            f, [](hb_draw_funcs_t*, void* left, void*) { return static_cast<std::int64_t*>(left); }, nullptr, nullptr);
        hb_draw_funcs_make_immutable(f);
        return f;
    }();
    static hb_paint_funcs_t* const funcs = [] {
        hb_paint_funcs_t* f = hb_paint_funcs_create();
        const auto read = [](void* left, hb_codepoint_t g, hb_font_t* in) {
            if (*static_cast<std::int64_t*>(left) >= 0) hb_font_draw_glyph(in, g, outline, left);
        };
        static constexpr auto kRead = read;
        hb_paint_funcs_set_push_clip_glyph_func(
            f, [](hb_paint_funcs_t*, void* left, hb_codepoint_t g, hb_font_t* in, void*) { kRead(left, g, in); },
            nullptr, nullptr);
        hb_paint_funcs_set_fill_glyph_func(
            f,
            [](hb_paint_funcs_t*, void* left, hb_codepoint_t g, hb_font_t* in, hb_bool_t, hb_color_t, void*) {
                kRead(left, g, in);
            },
            nullptr, nullptr);
        hb_paint_funcs_make_immutable(f);
        return f;
    }();
    constexpr std::int64_t kMost = std::int64_t{1} << 24;  // where the extents stop too (HB_BUDGET_GLYPH)
    std::int64_t left = kMost;
    hb_font_paint_glyph(font, glyph, funcs, &left, 0, HB_COLOR(0, 0, 0, 0xFF));
    return kMost - std::max(left, std::int64_t{0});
}
#endif

// Gives each clear pixel beside a coloured one the mean colour of its neighbours, so that a scaled
// quad does not mix the black of clear pixels into the edge.
void colorClearEdges(ColorBitmap& b) {
    const auto at = [&](int x, int y) {
        return (static_cast<std::size_t>(y) * static_cast<std::size_t>(b.w) + static_cast<std::size_t>(x)) * 4;
    };
    const auto value = [&](std::size_t i) { return std::to_integer<int>(b.rgba[i]); };
    for (int y = 0; y < b.h; ++y)
        for (int x = 0; x < b.w; ++x) {
            const std::size_t i = at(x, y);
            if (value(i + 3) != 0) continue;
            std::array<int, 3> sum{};
            int n = 0;
            for (int v = std::max(y - 1, 0); v <= std::min(y + 1, b.h - 1); ++v)
                for (int u = std::max(x - 1, 0); u <= std::min(x + 1, b.w - 1); ++u) {
                    const std::size_t j = at(u, v);
                    if (value(j + 3) == 0) continue;
                    for (std::size_t c = 0; c < 3; ++c) sum[c] += value(j + c);
                    ++n;
                }
            for (std::size_t c = 0; c < 3; ++c) b.rgba[i + c] = static_cast<std::byte>(n > 0 ? sum[c] / n : 0);
        }
}

// One axis of a resize: each output pixel's first input pixel and the weights from there on.
struct Weights {
    std::vector<std::size_t> first;
    std::vector<std::vector<float>> weight;
};

// Shrinking averages the input each output pixel covers, a pixel cut by its edge by the part inside.
// Growing mixes the two nearest pixels.
Weights weightsFor(int from, int to) {
    Weights w;
    const double step = static_cast<double>(from) / to;
    for (int i = 0; i < to; ++i) {
        const double mid = (i + 0.5) * step, half = std::max(step, 1.0) / 2;
        const double a = std::clamp(mid - half, 0.0, static_cast<double>(from));
        const double b = std::clamp(mid + half, 0.0, static_cast<double>(from));
        const int lo = std::min(static_cast<int>(a), from - 1);
        const int hi = std::clamp(static_cast<int>(std::ceil(b)), lo + 1, from);
        std::vector<float> part;
        for (int k = lo; k < hi; ++k)
            part.push_back(static_cast<float>((std::min(b, k + 1.0) - std::max(a, static_cast<double>(k))) / (b - a)));
        w.first.push_back(static_cast<std::size_t>(lo));
        w.weight.push_back(std::move(part));
    }
    return w;
}

// Fills `out` (its w and h) with `img` resized in one step, colours weighted by their alpha.
void resize(const DecodedImage& img, ColorBitmap& out) {
    const auto w = static_cast<std::size_t>(out.w), h = static_cast<std::size_t>(out.h);
    const auto iw = static_cast<std::size_t>(img.width), ih = static_cast<std::size_t>(img.height);
    const Weights across = weightsFor(img.width, out.w), down = weightsFor(img.height, out.h);
    std::vector<float> row(w * 4), sums(w * 4);  // premultiplied: an input row at the output's width, and
                                                 // the part of an output row so far
    const auto shrinkRow = [&](std::size_t y) {
        for (std::size_t x = 0; x < w; ++x) {
            std::array<float, 4> to{};
            for (std::size_t k = 0; k < across.weight[x].size(); ++k) {
                const std::byte* const p = &img.rgba[(y * iw + across.first[x] + k) * 4];
                const float a = across.weight[x][k] * static_cast<float>(std::to_integer<int>(p[3]));
                for (std::size_t c = 0; c < 3; ++c) to[c] += a * static_cast<float>(std::to_integer<int>(p[c]));
                to[3] += a;
            }
            std::ranges::copy(to, row.begin() + static_cast<std::ptrdiff_t>(x * 4));
        }
    };
    out.rgba.resize(w * h * 4);
    const auto byteOf = [](float v) { return static_cast<std::byte>(std::clamp(std::lround(v), 0L, 255L)); };
    std::size_t have = ih;  // the input row that is in `row`: the next output row may begin with it
    for (std::size_t y = 0; y < h; ++y) {
        std::ranges::fill(sums, 0.0f);
        for (std::size_t k = 0; k < down.weight[y].size(); ++k) {
            if (have != down.first[y] + k) shrinkRow(have = down.first[y] + k);
            for (std::size_t i = 0; i < sums.size(); ++i) sums[i] += down.weight[y][k] * row[i];
        }
        for (std::size_t x = 0; x < w; ++x) {
            const float* const sum = &sums[x * 4];
            std::byte* const to = &out.rgba[(y * w + x) * 4];
            to[3] = byteOf(sum[3]);
            if (to[3] == std::byte{0}) continue;
            for (std::size_t c = 0; c < 3; ++c) to[c] = byteOf(sum[c] / sum[3]);
        }
    }
}

// The picture in a PNG that is not larger than a glyph's may be. The header must come first: the decoder
// also takes Apple's CgBI chunk before it, but no second header. `work` is what decoding it costs, in px.
std::optional<DecodedImage> decodePng(std::span<const std::byte> data, std::int64_t& work) {
    constexpr std::array<unsigned char, 8> kMagic{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (data.size() < 33 || std::memcmp(data.data(), kMagic.data(), kMagic.size()) != 0) return std::nullopt;
    const auto side = [&](std::size_t at) {
        std::uint32_t v = 0;
        for (std::size_t i = 0; i < 4; ++i) v = v << 8 | std::to_integer<std::uint32_t>(data[at + i]);
        return v;
    };
    if (side(8) != 13 || side(12) != HB_TAG('I', 'H', 'D', 'R')) return std::nullopt;
    const std::uint32_t w = side(16), h = side(20);
    if (w == 0 || h == 0 || w > kMaxPngSide || h > kMaxPngSide || w * h > kMaxPngArea) return std::nullopt;
    // One of 16 bits a channel takes twice the time.
    work = std::int64_t{w} * h * (data[24] == std::byte{16} ? 2 : 1);
    auto img = decodeImage(data);
    if (!img || img->width <= 0 || img->height <= 0) return std::nullopt;
    return img;
}

bool anyInk(std::span<const std::byte> rgba) {
    for (std::size_t i = 3; i < rgba.size(); i += 4)
        if (rgba[i] != std::byte{0}) return true;
    return false;
}

bool hasOutline(hb_font_t* font, std::uint32_t glyph) {
    static hb_draw_funcs_t* const funcs = [] {
        hb_draw_funcs_t* f = hb_draw_funcs_create();
        const auto line = [](hb_draw_funcs_t*, void* drawn, hb_draw_state_t*, float, float, void*) {
            *static_cast<bool*>(drawn) = true;
        };
        // Without the others, curves come as cubic ones.
        const auto cubic = [](hb_draw_funcs_t*, void* drawn, hb_draw_state_t*, float, float, float, float, float,
                              float, void*) { *static_cast<bool*>(drawn) = true; };
        hb_draw_funcs_set_line_to_func(f, line, nullptr, nullptr);
        hb_draw_funcs_set_cubic_to_func(f, cubic, nullptr, nullptr);
        hb_draw_funcs_make_immutable(f);
        return f;
    }();
    bool drawn = false;
    hb_font_draw_glyph(font, glyph, funcs, &drawn);
    return drawn;
}

}  // namespace

std::unique_ptr<ColorGlyphs> ColorGlyphs::load(hb_face_t* face) {
    const auto has = [&](hb_tag_t tag) {
        std::array<hb_tag_t, 32> tags{};
        for (unsigned from = 0;;) {
            auto n = static_cast<unsigned>(tags.size());
            hb_face_get_table_tags(face, from, &n, tags.data());
            if (n == 0) return false;
            if (std::find(tags.begin(), tags.begin() + n, tag) != tags.begin() + n) return true;
            from += n;
        }
    };
    const bool colr = has(kColr), sbix = has(kSbix), cbdt = has(kCbdt);
    if (!colr && !sbix && !cbdt) return nullptr;
    std::unique_ptr<ColorGlyphs> g(new ColorGlyphs());
    g->outline_ = hb_font_create(face);
#if WB_COLOR_VECTORS
    if (colr) g->vector_ = fontWithout<kSbix, kCbdt, kCblc, kSvg>(face);
#endif
    if (!hb_ot_color_has_png(face)) return g;
    const auto strike = [&](std::uint32_t ppem) {
        if (ppem > 0) g->strikes_.push_back(ppem);
    };
    const Table bySbix(face, kSbix), byCblc(face, kCblc);
    const std::uint32_t sbixes = bySbix.u32(4), cblcs = byCblc.u32(4);
    if (sbixes > kMaxStrikes || cblcs > kMaxStrikes) return g;
    for (std::uint32_t i = 0; i < sbixes && bySbix.has(8 + i * 4, 4); ++i)
        strike(bySbix.u16(bySbix.u32(8 + i * 4)));
    for (std::uint32_t i = 0; i < cblcs && byCblc.has(8 + i * 48, 48); ++i)
        strike(std::max(byCblc.u8(8 + i * 48 + 44), byCblc.u8(8 + i * 48 + 45)));
    std::uint64_t subtables = 0;
    for (std::uint32_t i = 0; i < cblcs; ++i) subtables += byCblc.u32(8 + i * 48 + 8);
    if (subtables > kMaxSubtables) {
        g->strikes_.clear();
        return g;
    }
    std::ranges::sort(g->strikes_);
    g->strikes_.erase(std::ranges::unique(g->strikes_).begin(), g->strikes_.end());
    g->bitmap_ = fontWithout<kColr, kCpal, kSvg, HB_TAG('g', 'l', 'y', 'f'), HB_TAG('C', 'F', 'F', ' '),
                             HB_TAG('C', 'F', 'F', '2'), HB_TAG('V', 'A', 'R', 'C')>(face);
    return g;
}

ColorGlyphs::~ColorGlyphs() {
    hb_font_destroy(vector_);
    hb_font_destroy(bitmap_);
    hb_font_destroy(outline_);
}

bool ColorGlyphs::spent() const { return wasted_ >= kMaxWaste; }

ColorGlyphs::Known& ColorGlyphs::known(std::uint32_t glyph, float px) {
    const auto [it, isNew] = known_.try_emplace(glyph);
    if (isNew) find(glyph, px, it->second);
    return it->second;
}

void ColorGlyphs::find(std::uint32_t glyph, float px, Known& k) {
    bool declared = false, clear = false;
    if (vector_) {
        int paints = 0;
        const std::optional<bool> whole = colrGlyph(hb_font_get_face(vector_), glyph, paints);
        declared = whole.has_value();
        Try result = Try::None;
        ColorBitmap picture;
        FirstLook look;
        if (whole.value_or(false) && !spent())
            result = drawVector(glyph, kProbePx, kProbeSide, picture, &look);
        if (result == Try::Ink && !picture.rgba.empty()) {
            k.kind = GlyphKind::Vector;
            return;
        }
        clear = result == Try::Clear;
        // Only here: a good glyph that is too much at a large size says nothing about the font. Reading a
        // paint is little work beside drawing it.
        wasted_ += paints;
        if (result != Try::None) {
            const std::int64_t area = std::int64_t{picture.w} * picture.h;
            const std::int64_t work = look.measured + paints * kPaintWork + area +
                                      std::min(paints * area, kMaxFill) / 2 + look.outlines * pointWork(picture);
            wasted_ += look.refused ? std::min(work, kMaxRefused) : work;
        }
    }
    if (bitmap_) {
        Strike s = strikeFor(glyph, px, k);
        declared = declared || s.result != Try::None;
        clear = clear || s.result == Try::Clear;
        if (s.result == Try::Ink) {
            k.kind = GlyphKind::Bitmap;
            if (s.image->width * s.image->height <= kMaxLastArea) {
                last_ = std::move(s.image);
                lastGlyph_ = glyph;
                lastStrike_ = k.strike;
            }
            return;
        }
    }
    if (clear) k.kind = GlyphKind::Blank;
    else if (declared) k.kind = GlyphKind::Broken;
    else k.kind = hasOutline(outline_, glyph) ? GlyphKind::Outline : GlyphKind::Blank;
}

ColorBitmap ColorGlyphs::draw(std::uint32_t glyph, float px, int maxSide) {
    Known& k = known(glyph, px);
    if (k.kind == GlyphKind::Bitmap) return drawBitmap(glyph, px, maxSide, k);
    ColorBitmap out;
    if (k.kind != GlyphKind::Vector || drawVector(glyph, px, maxSide, out) == Try::Failed) return {};
    return out;
}

ColorGlyphs::Try ColorGlyphs::drawVector([[maybe_unused]] std::uint32_t glyph, [[maybe_unused]] float px,
                                         [[maybe_unused]] int maxSide, [[maybe_unused]] ColorBitmap& out,
                                         [[maybe_unused]] FirstLook* look) {
#if WB_COLOR_VECTORS
    hb_font_set_scale(vector_, scaleOf(px), scaleOf(px));
    const Box box = pictureBox(vector_, glyph, px, true, out);
    if (look && box != Box::Good) look->measured = outlineWork(vector_, glyph);
    if (box != Box::Good) return box == Box::Empty ? Try::Clear : Try::Failed;
    if (out.w > maxSide || out.h > maxSide) return Try::Ink;

    ++tries_;
    hb_raster_paint_t* const paint = hb_raster_paint_create_or_fail();
    if (!paint) return Try::Failed;
    hb_raster_paint_set_scale_factor(paint, 64, 64);
    // Mid grey for the palette index that stands for the text's colour (see text.hpp).
    hb_raster_paint_set_foreground(paint, HB_COLOR(0x80, 0x80, 0x80, 0xFF));
    // HarfBuzz drops what is left of a glyph when its pixel budget is spent, and does not say so.
    // One more row, below the picture, is filled last: it stays empty then.
    const int bottom = out.top - out.h;
    hb_raster_extents_t extents{};
    extents.x_origin = out.left;
    extents.y_origin = bottom - 1;
    extents.width = static_cast<unsigned>(out.w);
    extents.height = static_cast<unsigned>(out.h) + 1;
    hb_raster_paint_set_extents(paint, &extents);
    constexpr std::uint32_t kLast = 0xFF5AA55Au;
    hb_paint_funcs_t* const funcs = hb_raster_paint_get_funcs(paint);
    if (look) hb_paint_set_budget(funcs, paint, kMaxOutlines);
    const bool painted = hb_raster_paint_glyph_or_fail(paint, vector_, glyph) != 0;
    const std::int64_t left = hb_paint_get_budget_remaining(funcs, paint);
    const bool outlinesDone = left >= 0;
    if (look) {
        look->outlines = kMaxOutlines - std::max(left, std::int64_t{0});
        // Measuring took no more than painting, unless that was stopped.
        if (!outlinesDone) look->measured = outlineWork(vector_, glyph);
    }
    const auto unit = [](int v) { return static_cast<float>(v) * 64.0f; };
    hb_paint_push_clip_rectangle(funcs, paint, unit(out.left), unit(bottom - 1), unit(out.left + out.w), unit(bottom));
    hb_paint_color(funcs, paint, false, HB_COLOR(0x5A, 0xA5, 0x5A, 0xFF));
    hb_paint_pop_clip(funcs, paint);
    hb_raster_image_t* const image = hb_raster_paint_render(paint);

    bool ok = false;
    if (image) {
        hb_raster_image_get_extents(image, &extents);
        const std::uint8_t* const rows = hb_raster_image_get_buffer(image);  // bottom row first
        const auto w = static_cast<std::size_t>(out.w), h = static_cast<std::size_t>(out.h);
        const auto texel = [&](std::size_t x, std::size_t row) {
            std::uint32_t v = 0;  // premultiplied, alpha in the top byte, then red, green, blue
            std::memcpy(&v, rows + row * extents.stride + x * 4, 4);
            return v;
        };
        ok = painted && outlinesDone && rows && extents.width == w && extents.height == h + 1 && texel(0, 0) == kLast;
        if (ok) {
            out.rgba.resize(w * h * 4);
            for (std::size_t y = 0; y < h; ++y)
                for (std::size_t x = 0; x < w; ++x) {
                    const std::uint32_t v = texel(x, h - y);
                    const std::uint32_t a = v >> 24;
                    if (a == 0) continue;
                    std::byte* const to = &out.rgba[(y * w + x) * 4];
                    const auto straight = [&](unsigned shift) {
                        return static_cast<std::byte>(std::min(255u, ((v >> shift & 0xFF) * 255 + a / 2) / a));
                    };
                    to[0] = straight(16);
                    to[1] = straight(8);
                    to[2] = straight(0);
                    to[3] = static_cast<std::byte>(a);
                }
            colorClearEdges(out);
        }
        hb_raster_image_destroy(image);
    }
    hb_raster_paint_destroy(paint);
    if (look) look->refused = !ok;
    if (!ok) return Try::Failed;
    return anyInk(out.rgba) ? Try::Ink : Try::Clear;
#else
    return Try::Failed;
#endif
}

ColorGlyphs::Strike ColorGlyphs::decode(std::uint32_t glyph, unsigned ppem, bool allowed) {
    // At the strike's own size its box is as many px as the PNG, whatever size the text has.
    const auto size = static_cast<float>(ppem);
    hb_font_set_scale(bitmap_, scaleOf(size), scaleOf(size));
    hb_font_set_ppem(bitmap_, ppem, ppem);
    hb_blob_t* const png = hb_ot_color_glyph_reference_png(bitmap_, glyph);
    unsigned n = 0;
    const char* const data = hb_blob_get_data(png, &n);
    Strike s;
    if (n > 0 && !allowed) {
        s.result = Try::Failed;
    } else if (n > 0) {
        ++tries_;
        s.ppem = ppem;
        std::int64_t work = 0;
        s.image = decodePng(std::as_bytes(std::span(data, n)), work);
        ColorBitmap box;
        if (!s.image) s.result = Try::Failed;
        else if (!anyInk(s.image->rgba)) s.result = Try::Clear;
        else s.result = pictureBox(bitmap_, glyph, size, false, box) == Box::Good ? Try::Ink : Try::Failed;
        if (s.result != Try::Ink) {
            s.image.reset();
            if (work > 0) wasted_ += work + n;  // else nothing was decoded
        }
    }
    hb_blob_destroy(png);
    return s;
}

ColorGlyphs::Strike ColorGlyphs::strikeFor(std::uint32_t glyph, float px, Known& k) {
    // The strikes from the first one at or above `px` up, then the smaller ones, largest first.
    const auto above = static_cast<std::size_t>(
        std::ranges::lower_bound(strikes_, px, {}, [](unsigned s) { return static_cast<float>(s); }) -
        strikes_.begin());
    Try result = Try::None;
    for (std::size_t i = 0; i < strikes_.size(); ++i) {
        const unsigned ppem = above + i < strikes_.size() ? strikes_[above + i] : strikes_[strikes_.size() - 1 - i];
        const auto bad = std::span(k.badStrikes).first(k.bad);
        if (std::ranges::find(bad, ppem) != bad.end()) continue;
        if (last_ && lastGlyph_ == glyph && lastStrike_ == ppem)
            return {Try::Ink, std::exchange(last_, std::nullopt), ppem};
        // The one that is known to be good needs no budget.
        const bool allowed = ppem == k.strike || (k.bad < kMaxBadStrikes && !spent());
        Strike s = decode(glyph, ppem, allowed);
        if (s.result == Try::Ink) {
            k.strike = static_cast<std::uint16_t>(ppem);
            return s;
        }
        result = std::max(result, s.result);
        if (allowed && s.result != Try::None && k.bad < kMaxBadStrikes)
            k.badStrikes[k.bad++] = static_cast<std::uint16_t>(ppem);
    }
    return {result, std::nullopt, 0};
}

ColorBitmap ColorGlyphs::drawBitmap(std::uint32_t glyph, float px, int maxSide, Known& k) {
    ColorBitmap out;
    const Strike s = strikeFor(glyph, px, k);
    if (!s.image) return {};
    hb_font_set_ppem(bitmap_, s.ppem, s.ppem);
    hb_font_set_scale(bitmap_, scaleOf(px), scaleOf(px));
    if (pictureBox(bitmap_, glyph, px, false, out) == Box::Bad) return {};
    if (out.w > maxSide || out.h > maxSide) return out;
    resize(*s.image, out);
    colorClearEdges(out);
    return out;
}

}  // namespace wb::text::detail
