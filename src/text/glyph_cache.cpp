#include "glyph_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include FT_OUTLINE_H

namespace wb::text::detail {
namespace {

struct Bitmap {
    int left = 0, top = 0, w = 0, h = 0;
    std::vector<std::byte> coverage;  // tight w*h rows
};

// Renders `glyph` at `rasterPx` with its outline shifted right by `shift26` (26.6 px), slanted
// and emboldened as `synth` says (as HarfBuzz's synthetic bold and slant: the emboldened outline
// keeps its left and bottom edges and grows right and up). An empty bitmap (w or h of 0) on any
// FreeType error or a non-grayscale result.
Bitmap rasterize(FT_Face ft, std::uint32_t glyph, float rasterPx, FT_Pos shift26, Synthesis synth) {
    Bitmap out;
    const long size26 = std::lround(rasterPx * 64.0f);
    if (size26 <= 0 || FT_Set_Char_Size(ft, 0, static_cast<FT_F26Dot6>(size26), 72, 72) != 0) return out;
    FT_Vector delta{shift26, 0};
    FT_Matrix slant{0x10000, static_cast<FT_Fixed>(std::lround(kSyntheticSlant * 65536.0f)), 0, 0x10000};
    FT_Set_Transform(ft, synth.oblique ? &slant : nullptr, &delta);
    bool ok = FT_Load_Glyph(ft, glyph, FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP) == 0;
    if (ok && synth.boldDelta > 0 && ft->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
        const auto strength = static_cast<FT_Pos>(std::lround(synth.embolden() * rasterPx * 64.0f));
        ok = FT_Outline_EmboldenXY(&ft->glyph->outline, strength, strength) == 0;
    }
    ok = ok && FT_Render_Glyph(ft->glyph, FT_RENDER_MODE_NORMAL) == 0;
    FT_Set_Transform(ft, nullptr, nullptr);
    if (!ok) return out;
    const FT_Bitmap& bm = ft->glyph->bitmap;
    if (bm.pixel_mode != FT_PIXEL_MODE_GRAY || bm.width == 0 || bm.rows == 0 || !bm.buffer) return out;
    out.left = ft->glyph->bitmap_left;
    out.top = ft->glyph->bitmap_top;
    out.w = static_cast<int>(bm.width);
    out.h = static_cast<int>(bm.rows);
    const auto uw = static_cast<std::size_t>(out.w), uh = static_cast<std::size_t>(out.h);
    const auto stride = static_cast<std::size_t>(bm.pitch < 0 ? -bm.pitch : bm.pitch);
    out.coverage.resize(uw * uh);
    for (std::size_t row = 0; row < uh; ++row) {
        // A negative pitch means the rows are stored bottom-up.
        const std::size_t src = bm.pitch < 0 ? uh - 1 - row : row;
        const auto* p = reinterpret_cast<const std::byte*>(bm.buffer + src * stride);
        std::copy_n(p, uw, out.coverage.begin() + static_cast<std::ptrdiff_t>(row * uw));
    }
    return out;
}

}  // namespace

void GlyphCache::forgetDroppedPages() {
    const std::span<const TextureId> pages = atlas_.pages();
    for (auto it = glyphs_.begin(); it != glyphs_.end();) {
        std::optional<AtlasSlot>& slot = it->second.slot;
        if (!slot) {
            ++it;
            continue;
        }
        const auto page = std::ranges::find(pages, slot->page);
        if (page == pages.end()) {
            it = glyphs_.erase(it);
            continue;
        }
        slot->pageIndex = static_cast<std::size_t>(page - pages.begin());
        ++it;
    }
}

const CachedGlyph& GlyphCache::get(Face& face, int faceIndex, std::uint32_t glyph, float px, int bucket,
                                   float maxRasterPx, Synthesis synth) {
    // A glyph scaled up from a smaller raster cannot place a subpixel shift exactly anyway, so
    // all its buckets share one bitmap.
    bucket = px > maxRasterPx ? 0 : std::clamp(bucket, 0, 3);
    synth.boldDelta = std::clamp(synth.boldDelta, 0, 1000);
    const GlyphKey key{faceIndex,
                       glyph,
                       static_cast<std::uint32_t>(std::lround(px * 64.0f)),
                       static_cast<std::uint8_t>(bucket),
                       static_cast<std::int16_t>(synth.boldDelta),
                       synth.oblique};
    if (auto it = glyphs_.find(key); it != glyphs_.end()) {
        if (it->second.slot) atlas_.touch(it->second.slot->pageIndex);
        return it->second;
    }

    // Rasterize at the 26.6 size FreeType will actually use, so px / rasterPx is exact.
    const auto snap = [](float v) { return static_cast<float>(std::lround(v * 64.0f)) / 64.0f; };
    float rasterPx = snap(std::min(px, maxRasterPx));
    // The subpixel shift is bucket / 4 px of the final quad, i.e. that times rasterPx / px here.
    const auto shiftFor = [&](float r) {
        return static_cast<FT_Pos>(std::lround(static_cast<float>(bucket) * 16.0f * r / px));
    };
    Bitmap bm = rasterize(face.ft(), glyph, rasterPx, shiftFor(rasterPx), synth);

    // Too big for a page even when empty: shrink until the padded bitmap fits. Each step aims
    // 2 px under the page so hinting and anti-aliased edges cannot push it back over.
    const int page = atlas_.pageSize();
    const auto oversized = [&] { return bm.w > 0 && bm.h > 0 && std::max(bm.w, bm.h) + 2 > page; };
    for (int i = 0; i < 8 && oversized(); ++i) {
        rasterPx = snap(rasterPx * static_cast<float>(page - 4) / static_cast<float>(std::max(bm.w, bm.h) + 2));
        if (rasterPx < 1) break;
        bm = rasterize(face.ft(), glyph, rasterPx, shiftFor(rasterPx), synth);
    }

    CachedGlyph g;
    g.left = bm.left;
    g.top = bm.top;
    g.w = bm.w;
    g.h = bm.h;
    g.rasterPx = rasterPx;
    if (bm.w > 0 && bm.h > 0 && !oversized() && rasterPx >= 1) g.slot = atlas_.add(bm.w, bm.h, bm.coverage);
    if (g.slot) atlas_.touch(g.slot->pageIndex);
    return glyphs_.emplace(key, std::move(g)).first->second;
}

}  // namespace wb::text::detail
