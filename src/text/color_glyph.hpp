#pragma once
// Private: the colour pictures of a font's glyphs (COLR v1 and v0, sbix, CBDT), drawn at any size
// as straight RGBA.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <hb.h>

#include "widgetbox/image.hpp"

namespace wb::text::detail {

// A picture whose top-left is at (left, top) from the pen, `top` y-up from the baseline, in whole px.
struct ColorBitmap {
    int left = 0, top = 0, w = 0, h = 0;
    std::vector<std::byte> rgba;  // straight, tight rows; empty when the picture was not drawn
};

// How a face draws a glyph.
enum class GlyphKind : std::uint8_t {
    Outline,  // the plain outline
    Blank,    // neither a picture nor an outline
    Vector,   // COLR
    Bitmap,   // a PNG of sbix or CBDT
    Broken,   // it has colour data that gives no picture
};

// Fonts are untrusted. A COLR glyph is drawn only when all of its paints and colours are there, none
// refers to itself, and it is at most 64 paints deep and 16384 long; HarfBuzz gives up at a budget of
// outline and pixel work, which draw() notices. A PNG's size is read before it is decoded.
class ColorGlyphs {
public:
    // Whether COLR glyphs are drawn: it takes HarfBuzz's raster library. Without it a font counts as
    // having no COLR table.
    static constexpr bool kVectors = WB_HARFBUZZ_RASTER;
    // Null for a face without a colour table.
    static std::unique_ptr<ColorGlyphs> load(hb_face_t* face);
    ~ColorGlyphs();
    ColorGlyphs(const ColorGlyphs&) = delete;
    ColorGlyphs& operator=(const ColorGlyphs&) = delete;

    // How the face draws `glyph`: found once, by drawing a small picture (or decoding the strike for
    // `px`), and remembered, a failure too.
    GlyphKind kind(std::uint32_t glyph, float px);
    // Whether `glyph` is drawn as a picture.
    bool hasPicture(std::uint32_t glyph, float px) {
        const GlyphKind k = kind(glyph, px);
        return k == GlyphKind::Vector || k == GlyphKind::Bitmap;
    }
    // The picture of a glyph that has one at `px` pixels per em. When a side is over `maxSide` only
    // the size is given. No size at all: it cannot be drawn at `px`, a smaller size may do.
    ColorBitmap draw(std::uint32_t glyph, float px, int maxSide);

private:
    ColorGlyphs() = default;
    ColorBitmap drawVector(std::uint32_t glyph, float px, int maxSide);
    ColorBitmap drawBitmap(std::uint32_t glyph, float px, int maxSide);
    // The PNG of `glyph` in the best strike for `px` that gives a picture, and its box. `declared`
    // becomes true when a strike has data for the glyph, good or not.
    std::optional<DecodedImage> strikeFor(std::uint32_t glyph, float px, ColorBitmap& box, bool& declared);
    GlyphKind find(std::uint32_t glyph, float px);

    hb_font_t* vector_ = nullptr;   // without the bitmap tables, or null: no COLR, or no raster library
    hb_font_t* bitmap_ = nullptr;   // without outlines and COLR, or null: no PNG tables
    hb_font_t* outline_ = nullptr;  // the face as it is
    std::vector<unsigned> strikes_;     // the ppem of each bitmap strike, ascending
    std::unordered_map<std::uint32_t, GlyphKind> kinds_;
    std::unordered_set<std::uint64_t> badStrikes_;  // glyph << 32 | ppem of a PNG that gave no picture
};

}  // namespace wb::text::detail
