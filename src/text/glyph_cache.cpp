#include "glyph_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include FT_GLYPH_H
#include FT_OUTLINE_H
#include FT_STROKER_H

namespace wb::text::detail {
namespace {

struct Bitmap {
    int left = 0, top = 0, w = 0, h = 0;
    std::vector<std::byte> coverage;  // tight w*h rows
};

// A copy of a grayscale FreeType bitmap whose top-left is at (left, top), y up; empty for any
// other pixel mode or an empty bitmap.
Bitmap copyBitmap(const FT_Bitmap& bm, int left, int top) {
    Bitmap out;
    if (bm.pixel_mode != FT_PIXEL_MODE_GRAY || bm.width == 0 || bm.rows == 0 || !bm.buffer) return out;
    out.left = left;
    out.top = top;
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

// The glyph slot's outline stroked outward by `radius` px (round caps and joins) and rendered:
// the outside border only, so the result is the glyph grown by `radius`, filled through. Empty on
// any FreeType error.
Bitmap strokeOutward(FT_GlyphSlot slot, float radius) {
    Bitmap out;
    FT_Glyph g = nullptr;
    if (FT_Get_Glyph(slot, &g) != 0) return out;
    FT_Stroker stroker = nullptr;
    bool ok = FT_Stroker_New(slot->library, &stroker) == 0;
    if (ok) {
        FT_Stroker_Set(stroker, static_cast<FT_Fixed>(std::lround(radius * 64.0f)), FT_STROKER_LINECAP_ROUND,
                       FT_STROKER_LINEJOIN_ROUND, 0);
        // inside = false: the outside border; destroy = true: g is replaced on success.
        ok = FT_Glyph_StrokeBorder(&g, stroker, false, true) == 0;
        FT_Stroker_Done(stroker);
    }
    ok = ok && FT_Glyph_To_Bitmap(&g, FT_RENDER_MODE_NORMAL, nullptr, true) == 0;
    if (ok && g->format == FT_GLYPH_FORMAT_BITMAP) {
        const auto* b = reinterpret_cast<const FT_BitmapGlyphRec*>(g);
        out = copyBitmap(b->bitmap, b->left, b->top);
    }
    FT_Done_Glyph(g);
    return out;
}

// `in` blurred by a Gaussian of sigma = radius / 2, separably (rows, then columns), padded by
// 3 sigma on every side so nothing is cut; left and top move out by the padding.
Bitmap blurred(const Bitmap& in, float radius) {
    if (in.w <= 0 || in.h <= 0 || !(radius > 0)) return in;
    const float sigma = radius * 0.5f;
    const int k = std::max(1, static_cast<int>(std::ceil(radius * 1.5f)));
    std::vector<float> kernel(static_cast<std::size_t>(2 * k + 1));
    float sum = 0;
    for (int j = -k; j <= k; ++j) {
        const auto d = static_cast<float>(j);
        const float v = std::exp(-(d * d) / (2.0f * sigma * sigma));
        kernel[static_cast<std::size_t>(j + k)] = v;
        sum += v;
    }
    for (float& v : kernel) v /= sum;

    Bitmap out;
    out.left = in.left - k;
    out.top = in.top + k;
    out.w = in.w + 2 * k;
    out.h = in.h + 2 * k;
    const auto W = static_cast<std::size_t>(out.w), H = static_cast<std::size_t>(out.h);
    const auto w = static_cast<std::size_t>(in.w);
    // Rows: output column x reads input columns x - 2k .. x (kernel index j reads x - 2k + j).
    std::vector<float> rows(W * static_cast<std::size_t>(in.h), 0.0f);
    for (int y = 0; y < in.h; ++y) {
        const std::size_t src = static_cast<std::size_t>(y) * w;
        const std::size_t dst = static_cast<std::size_t>(y) * W;
        for (int x = 0; x < in.w; ++x) {
            const auto c = static_cast<float>(std::to_integer<int>(in.coverage[src + static_cast<std::size_t>(x)]));
            if (c == 0) continue;
            // Input column x spreads to output columns x .. x + 2k.
            for (int j = 0; j <= 2 * k; ++j)
                rows[dst + static_cast<std::size_t>(x + j)] += c * kernel[static_cast<std::size_t>(j)];
        }
    }
    // Columns: input row y spreads to output rows y .. y + 2k.
    std::vector<float> acc(W * H, 0.0f);
    for (int y = 0; y < in.h; ++y) {
        const std::size_t src = static_cast<std::size_t>(y) * W;
        for (int j = 0; j <= 2 * k; ++j) {
            const float kj = kernel[static_cast<std::size_t>(j)];
            const std::size_t dst = static_cast<std::size_t>(y + j) * W;
            for (std::size_t x = 0; x < W; ++x) acc[dst + x] += rows[src + x] * kj;
        }
    }
    out.coverage.resize(W * H);
    for (std::size_t i = 0; i < W * H; ++i)
        out.coverage[i] = static_cast<std::byte>(std::clamp(static_cast<int>(std::lround(acc[i])), 0, 255));
    return out;
}

// Renders `glyph` at `rasterPx` with its outline shifted right by `shift26` (26.6 px), slanted
// and emboldened as `synth` says (as HarfBuzz's synthetic bold and slant: the emboldened outline
// keeps its left and bottom edges and grows right and up), then stroked outward by `strokePx`
// and blurred by `blurPx` (both raster px; 0 for none). An empty bitmap (w or h of 0) on any
// FreeType error or a non-grayscale result.
Bitmap rasterize(FT_Face ft, std::uint32_t glyph, float rasterPx, FT_Pos shift26, Synthesis synth, float strokePx,
                 float blurPx) {
    Bitmap out;
    const long size26 = std::lround(rasterPx * 64.0f);
    if (size26 <= 0 || FT_Set_Char_Size(ft, 0, static_cast<FT_F26Dot6>(size26), 72, 72) != 0) return out;
    FT_Vector delta{shift26, 0};
    FT_Matrix slant{0x10000, static_cast<FT_Fixed>(std::lround(kSyntheticSlant * 65536.0f)), 0, 0x10000};
    FT_Set_Transform(ft, synth.oblique ? &slant : nullptr, &delta);
    bool ok = FT_Load_Glyph(ft, glyph, FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP) == 0;
    FT_Set_Transform(ft, nullptr, nullptr);  // applied by the load
    if (ok && synth.boldDelta > 0 && ft->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
        const auto strength = static_cast<FT_Pos>(std::lround(synth.embolden() * rasterPx * 64.0f));
        ok = FT_Outline_EmboldenXY(&ft->glyph->outline, strength, strength) == 0;
    }
    if (!ok) return out;
    if (strokePx > 0 && ft->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
        out = strokeOutward(ft->glyph, strokePx);
    } else {
        if (FT_Render_Glyph(ft->glyph, FT_RENDER_MODE_NORMAL) != 0) return out;
        out = copyBitmap(ft->glyph->bitmap, ft->glyph->bitmap_left, ft->glyph->bitmap_top);
    }
    return blurPx > 0 ? blurred(out, blurPx) : out;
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
                                   float maxRasterPx, Synthesis synth, VariantQ variant) {
    // A glyph scaled up from a smaller raster cannot place a subpixel shift exactly anyway, so
    // all its buckets share one bitmap.
    bucket = px > maxRasterPx ? 0 : std::clamp(bucket, 0, 3);
    synth.boldDelta = std::clamp(synth.boldDelta, 0, 1000);
    const GlyphKey key{faceIndex,
                       glyph,
                       static_cast<std::uint32_t>(std::lround(px * 64.0f)),
                       static_cast<std::uint8_t>(bucket),
                       static_cast<std::int16_t>(synth.boldDelta),
                       synth.oblique,
                       std::min(variant.outline, kMaxVariantQ),
                       std::min(variant.blur, kMaxVariantQ)};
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
    // The variant's radii are quarter px of the final quad: in raster px, times rasterPx / px.
    const auto rasterOf = [&](std::uint16_t q, float r) { return static_cast<float>(q) * 0.25f * r / px; };
    const auto render = [&](float r) {
        return rasterize(face.ft(), glyph, r, shiftFor(r), synth, rasterOf(key.outlineQ, r), rasterOf(key.blurQ, r));
    };
    Bitmap bm = render(rasterPx);

    // Too big for a page even when empty: shrink until the padded bitmap fits. Each step aims
    // 2 px under the page so hinting and anti-aliased edges cannot push it back over.
    const int page = atlas_.pageSize();
    const auto oversized = [&] { return bm.w > 0 && bm.h > 0 && std::max(bm.w, bm.h) + 2 > page; };
    for (int i = 0; i < 8 && oversized(); ++i) {
        rasterPx = snap(rasterPx * static_cast<float>(page - 4) / static_cast<float>(std::max(bm.w, bm.h) + 2));
        if (rasterPx < 1) break;
        bm = render(rasterPx);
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
