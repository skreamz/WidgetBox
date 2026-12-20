#pragma once
// Private: rasterized glyphs (FreeType) keyed by face, glyph, size and subpixel bucket, stored
// in the paged GlyphAtlas.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include "face.hpp"
#include "glyph_atlas.hpp"

namespace wb::text::detail {

// `face` is the FontSystem face index (addFont's return value), not a chain index. `px26` is the
// requested px in 26.6 fixed point. `bucket` is the quarter-pixel x offset, 0..3; it is always 0
// when px > maxRasterPx (the bitmap is scaled up, so there is one copy, not four). `boldDelta`
// and `oblique` are the face's Synthesis for the request that drew it.
struct GlyphKey {
    int face;
    std::uint32_t glyph;
    std::uint32_t px26;
    std::uint8_t bucket;
    std::int16_t boldDelta = 0;
    bool oblique = false;
    bool operator==(const GlyphKey&) const = default;
};

struct GlyphKeyHash {
    std::size_t operator()(const GlyphKey& k) const noexcept {
        std::uint64_t h = static_cast<std::uint32_t>(k.face);
        h = h * 0x9E3779B97F4A7C15ull ^ k.glyph;
        h = h * 0x9E3779B97F4A7C15ull ^ k.px26;
        h = h * 0x9E3779B97F4A7C15ull ^ k.bucket;
        h = h * 0x9E3779B97F4A7C15ull ^ (static_cast<std::uint64_t>(static_cast<std::uint16_t>(k.boldDelta)) << 1 |
                                         (k.oblique ? 1u : 0u));
        return static_cast<std::size_t>(h ^ (h >> 32));
    }
};

// `left`, `top`, `w` and `h` are the FreeType bitmap's (top is y-up from the baseline) in whole
// raster px. `rasterPx` is the size actually rasterized: the requested px, capped at
// maxRasterPx and shrunk further (up to 8 times) while the padded bitmap is bigger than a page; a
// quad scales the bitmap by px / rasterPx. `slot` is empty for a blank glyph, or for one that
// still does not fit or would need a raster size under 1 px (unreachable at sane settings).
struct CachedGlyph {
    std::optional<AtlasSlot> slot;
    int left = 0, top = 0, w = 0, h = 0;
    float rasterPx = 0;
};

class GlyphCache {
public:
    explicit GlyphCache(GlyphAtlas& atlas) : atlas_(atlas) {}
    GlyphCache(const GlyphCache&) = delete;
    GlyphCache& operator=(const GlyphCache&) = delete;

    // The glyph at `px` pixels per em, shifted right by bucket / 4 px (no shift above
    // maxRasterPx) and synthesised by `synth` (emboldened, slanted), rasterizing it on a miss.
    // Marks the glyph's atlas page as touched.
    // The reference stays valid until clear() or forgetDroppedPages() (which erases the glyphs
    // of dropped pages and renumbers the others' pageIndex); a later get() does not invalidate it.
    const CachedGlyph& get(Face& face, int faceIndex, std::uint32_t glyph, float px, int bucket, float maxRasterPx,
                           Synthesis synth = {});
    void clear() { glyphs_.clear(); }
    // After GlyphAtlas::dropUnused: forgets the glyphs whose page is gone and renumbers the
    // others' pageIndex. Blank glyphs (no slot) stay.
    void forgetDroppedPages();
    std::size_t size() const { return glyphs_.size(); }

private:
    GlyphAtlas& atlas_;
    std::unordered_map<GlyphKey, CachedGlyph, GlyphKeyHash> glyphs_;
};

}  // namespace wb::text::detail
