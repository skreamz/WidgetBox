#pragma once
// Private: the colour pictures of a font's glyphs (COLR v1 and v0, sbix, CBDT), drawn at any size
// as straight RGBA.
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <hb.h>

// hb_paint_get_budget_remaining is of HarfBuzz 14.5.
#if WB_HARFBUZZ_RASTER && HB_VERSION_ATLEAST(14, 5, 0)
#define WB_COLOR_VECTORS 1
#else
#define WB_COLOR_VECTORS 0
#endif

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
    Blank,    // nothing: neither a picture nor an outline, or a picture without ink
    Vector,   // COLR
    Bitmap,   // a PNG of sbix or CBDT
    Broken,   // it has colour data that gives no picture
};

// Fonts are untrusted. A COLR glyph is drawn only when all of its paints and colours are there, none
// refers to itself, and it is at most 64 paints deep and 16384 paints and gradient stops long; HarfBuzz
// gives up at a budget of outline and pixel work, which draw() notices, and find() gives it a smaller one for
// outlines, far above what real glyphs need. A PNG's size is read before it is decoded. Three strikes that
// give no ink end the search for a glyph's picture. The work on glyphs that show nothing is added up for the
// font, layer by layer in both versions of COLR, reading outlines to find the box too: when it comes to about
// half a second (optimized), the font gets no more tries, and its other colour glyphs count as broken. A
// glyph refused for its cost is charged a third of that at most, whatever it took, so the worst font takes
// about a second in all. Glyphs with ink are not counted.
class ColorGlyphs {
public:
    // Whether COLR glyphs are drawn: it takes HarfBuzz's raster library. Without it a font counts as
    // having no COLR table.
    static constexpr bool kVectors = WB_COLOR_VECTORS;
    // Null for a face without a colour table.
    static std::unique_ptr<ColorGlyphs> load(hb_face_t* face);
    ~ColorGlyphs();
    ColorGlyphs(const ColorGlyphs&) = delete;
    ColorGlyphs& operator=(const ColorGlyphs&) = delete;

    // How the face draws `glyph` at every size: found once, by drawing a small picture (or decoding a
    // strike, the best one for `px` first), and remembered, a failure too.
    GlyphKind kind(std::uint32_t glyph, float px) { return known(glyph, px).kind; }
    // Whether `glyph` is drawn as a picture.
    bool hasPicture(std::uint32_t glyph, float px) {
        const GlyphKind k = kind(glyph, px);
        return k == GlyphKind::Vector || k == GlyphKind::Bitmap;
    }
    // The picture of a glyph that has one at `px` pixels per em. When a side is over `maxSide` only
    // the size is given. No size at all: it cannot be drawn at `px`, a smaller size may do.
    ColorBitmap draw(std::uint32_t glyph, float px, int maxSide);
    // Lets go of the picture that is kept from kind() for draw(), which may be 1 MB.
    void trim() { last_.reset(); }
    // For tests: how many pictures were decoded or painted so far.
    std::size_t tries() const { return tries_; }

private:
    static constexpr std::size_t kMaxBadStrikes = 3;
    // What was found out about a glyph.
    struct Known {
        GlyphKind kind = GlyphKind::Outline;
        std::uint8_t bad = 0;      // how many of `badStrikes` there are
        std::uint16_t strike = 0;  // the ppem of one with a picture
        std::array<std::uint16_t, kMaxBadStrikes> badStrikes{};  // those without
    };
    // What came of a try.
    enum class Try : std::uint8_t { None, Failed, Clear, Ink };
    // What the strikes of a glyph have: Clear when one gives a picture, but none gives ink.
    struct Strike {
        Try result = Try::None;
        std::optional<DecodedImage> image;  // with Ink
        unsigned ppem = 0;                  // with Ink
    };

    // The work of a first look at a COLR glyph that has no picture, in HarfBuzz's units for outlines.
    struct FirstLook {
        std::int64_t measured = 0;  // to find its box, when `outlines` does not cover that
        std::int64_t outlines = 0;  // to paint it
        bool refused = false;       // painting was given up: it is too much
    };

    ColorGlyphs() = default;
    Known& known(std::uint32_t glyph, float px);
    void find(std::uint32_t glyph, float px, Known& k);
    // `out` has the picture, or its size alone when a side is over `maxSide` (the result is Ink then too).
    // With `look` it is find()'s try, which may do less work on outlines and tells what it did.
    Try drawVector(std::uint32_t glyph, float px, int maxSide, ColorBitmap& out, FirstLook* look = nullptr);
    ColorBitmap drawBitmap(std::uint32_t glyph, float px, int maxSide, Known& k);
    // The best strike for `px` with ink, among those not known to be bad.
    Strike strikeFor(std::uint32_t glyph, float px, Known& k);
    // The picture of `glyph` in one strike. Unless `allowed` it only says whether there is data (Failed).
    Strike decode(std::uint32_t glyph, unsigned ppem, bool allowed);
    bool spent() const;

    hb_font_t* vector_ = nullptr;   // without the bitmap tables, or null: no COLR, or no raster library
    hb_font_t* bitmap_ = nullptr;   // without outlines and COLR, or null: no PNG tables
    hb_font_t* outline_ = nullptr;  // the face as it is
    std::vector<unsigned> strikes_;  // the ppem of each bitmap strike, ascending
    std::unordered_map<std::uint32_t, Known> known_;
    std::int64_t wasted_ = 0;  // the work, about in px, of tries that gave no ink
    std::size_t tries_ = 0;
    // The picture that find() decoded last, for the draw() that mostly follows. Small ones only.
    std::optional<DecodedImage> last_;
    std::uint32_t lastGlyph_ = 0;
    unsigned lastStrike_ = 0;
};

}  // namespace wb::text::detail
