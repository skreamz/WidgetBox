#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "face.hpp"
#include "glyph_atlas.hpp"
#include "glyph_cache.hpp"
#include "layout.hpp"
#include "shaper.hpp"
#include "widgetbox/text.hpp"

namespace wb::text {
namespace {

constexpr float kMaxPx = 8192;

// Physical px for a request, or 0 when size or scale is not a positive finite number.
float sanitizePx(float size, float scale) {
    if (!std::isfinite(scale) || !(scale > 0)) return 0;
    const float px = size * scale;
    if (!std::isfinite(px) || !(px > 0)) return 0;
    return std::min(px, kMaxPx);
}

FontSystemOptions clampOptions(FontSystemOptions o) {
    o.pageSize = std::clamp(o.pageSize, 32, 8192);
    o.maxPages = std::max(o.maxPages, 1);
    o.maxRasterPx = std::isnan(o.maxRasterPx) ? 256.0f : std::clamp(o.maxRasterPx, 8.0f, 1024.0f);
    return o;
}

}  // namespace

struct FontSystem::Impl {
    struct Entry {
        std::vector<std::byte> bytes;  // owned copy (empty for borrowed embedded data); outlives `face`
        std::unique_ptr<detail::Face> face;
    };

    // Owns the FT_Library; declared before `faces` so every FT_Face dies before it.
    struct Library {
        FT_Library ft = nullptr;
        Library() {
            if (FT_Init_FreeType(&ft) != 0) ft = nullptr;
        }
        ~Library() {
            if (ft) FT_Done_FreeType(ft);
        }
        Library(const Library&) = delete;
        Library& operator=(const Library&) = delete;
    };

    // Members are destroyed in reverse order: the cache, then the atlas (its pages are destroyed
    // through the Context), then the faces (HarfBuzz and FreeType), then the FreeType library.
    Context& ctx;
    FontSystemOptions opts;
    Library library;
    std::vector<Entry> faces;  // index = face index
    std::map<std::string, std::vector<int>, std::less<>> families;
    std::optional<std::string> defaultFamily;  // the first family added
    detail::GlyphAtlas atlas;
    detail::GlyphCache cache{atlas};

    Impl(Context& c, FontSystemOptions o) : ctx(c), opts(clampOptions(o)), atlas(c, opts.pageSize) {}
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    int add(std::string_view family, std::vector<std::byte> owned, std::span<const std::byte> data) {
        auto face = detail::Face::load(library.ft, data);
        if (!face) return -1;
        faces.push_back({std::move(owned), std::move(face)});
        const int index = static_cast<int>(faces.size()) - 1;
        auto it = families.find(family);
        if (it == families.end()) it = families.emplace(std::string(family), std::vector<int>{}).first;
        it->second.push_back(index);
        if (!defaultFamily) defaultFamily = std::string(family);
        return index;
    }

    // The family's face indices; an unknown family falls back to the default one.
    const std::vector<int>* chainIndices(std::string_view family) const {
        auto it = families.find(family);
        if (it == families.end() && defaultFamily) it = families.find(*defaultFamily);
        return it == families.end() ? nullptr : &it->second;
    }

    // A request laid out at its physical px over its family's chain.
    struct Laid {
        float px;
        const std::vector<int>* indices;
        std::vector<detail::Face*> chain;
        detail::TextLayoutPx layout;
    };
    // nullopt when size or scale is unusable or the family chain is empty.
    std::optional<Laid> lay(std::string_view utf8, std::string_view family, float size, float scale,
                            const TextOptions& o);

    std::vector<detail::Face*> chain(const std::vector<int>& indices) const {
        std::vector<detail::Face*> out;
        out.reserve(indices.size());
        for (int i : indices) out.push_back(faces[static_cast<std::size_t>(i)].face.get());
        return out;
    }
};

FontSystem::FontSystem(Context& ctx, FontSystemOptions opts) : impl_(std::make_unique<Impl>(ctx, opts)) {
    if (impl_->opts.embeddedInter) {
        impl_->add("Inter", {}, interRegular());
        impl_->add("Inter SemiBold", {}, interSemiBold());
    }
}

FontSystem::~FontSystem() = default;

int FontSystem::addFont(std::string_view family, std::span<const std::byte> data) {
    std::vector<std::byte> copy(data.begin(), data.end());
    const std::span<const std::byte> view(copy);  // the heap buffer survives the move into Entry
    return impl_->add(family, std::move(copy), view);
}

std::vector<ShapedGlyph> FontSystem::shapeLine(std::string_view utf8, std::string_view family, float size,
                                               float scale) {
    const float px = sanitizePx(size, scale);
    const std::vector<int>* indices = impl_->chainIndices(family);
    if (px == 0 || !indices) return {};
    const auto chain = impl_->chain(*indices);
    const auto shaped = detail::shapeParagraph(chain, utf8, 0, utf8.size(), px);
    std::vector<ShapedGlyph> out;
    out.reserve(shaped.size());
    for (const auto& g : shaped) {
        out.push_back({(*indices)[static_cast<std::size_t>(g.chainIndex)], g.glyph, g.cluster, g.advance / scale,
                       g.dx / scale, g.dy / scale});
    }
    return out;
}

FontMetrics FontSystem::metrics(std::string_view family, float size, float scale) {
    const float px = sanitizePx(size, scale);
    const std::vector<int>* indices = impl_->chainIndices(family);
    if (px == 0 || !indices || indices->empty()) return {};
    const auto m = detail::lineMetrics(*impl_->faces[static_cast<std::size_t>(indices->front())].face, px);
    return {static_cast<float>(m.ascent) / scale, static_cast<float>(m.descent) / scale,
            static_cast<float>(m.lineHeight) / scale};
}

namespace {

// measure() and shape() report the same size: whole px wide (ceil), lineCount lines tall.
Size layoutSize(const detail::TextLayoutPx& l, float scale) {
    return {std::ceil(l.width) / scale,
            static_cast<float>(l.lineCount) * static_cast<float>(l.metrics.lineHeight) / scale};
}

}  // namespace

std::optional<FontSystem::Impl::Laid> FontSystem::Impl::lay(std::string_view utf8, std::string_view family,
                                                            float size, float scale, const TextOptions& o) {
    const float px = sanitizePx(size, scale);
    const std::vector<int>* indices = chainIndices(family);
    if (px == 0 || !indices || indices->empty()) return std::nullopt;
    Laid out{px, indices, chain(*indices), {}};
    out.layout = detail::layoutText(out.chain, utf8, px, o.maxWidth * scale, o.wrap, o.elide);
    return out;
}

Size FontSystem::measure(std::string_view utf8, std::string_view family, float size, float scale,
                         const TextOptions& opts) {
    const auto laid = impl_->lay(utf8, family, size, scale, opts);
    return laid ? layoutSize(laid->layout, scale) : Size{};
}

GlyphRun FontSystem::shape(std::string_view utf8, std::string_view family, float size, float scale,
                           const TextOptions& opts) {
    const auto laid = impl_->lay(utf8, family, size, scale, opts);
    if (!laid) return {};
    const float px = laid->px;
    const auto& l = laid->layout;
    const auto& chain = laid->chain;
    const auto& indices = *laid->indices;

    GlyphRun run;
    run.size = layoutSize(l, scale);
    run.lineCount = l.lineCount;
    run.elided = l.elided;
    run.dst.reserve(l.glyphs.size());
    run.uv.reserve(l.glyphs.size());
    run.pages.reserve(l.glyphs.size());
    run.clusters.reserve(l.glyphs.size());
    for (const auto& g : l.glyphs) {
        // Above maxRasterPx every bucket shares one bitmap, so snap the pen to the nearest pixel.
        const bool oneBucket = px > impl_->opts.maxRasterPx;
        const float fx = oneBucket ? std::round(g.x) : std::floor(g.x);
        const int bucket = oneBucket ? 0 : std::clamp(static_cast<int>((g.x - fx) * 4.0f), 0, 3);
        const auto ci = static_cast<std::size_t>(g.chainIndex);
        const auto& c = impl_->cache.get(*chain[ci], indices[ci], g.glyph, px, bucket, impl_->opts.maxRasterPx);
        if (!c.slot) continue;
        // Scale the bitmap from raster px to px, keeping every edge on a whole physical pixel
        // (k == 1 for all but oversized glyphs, so then nothing is rounded but dy).
        const float k = px / c.rasterPx;
        const float x = fx + std::round(static_cast<float>(c.left) * k);
        const float y = static_cast<float>(g.baseline) + std::round(g.dy) - std::round(static_cast<float>(c.top) * k);
        const float w = std::max(1.0f, std::round(static_cast<float>(c.w) * k));
        const float h = std::max(1.0f, std::round(static_cast<float>(c.h) * k));
        run.dst.push_back({x / scale, y / scale, w / scale, h / scale});
        run.uv.push_back(c.slot->uv);
        run.pages.push_back(c.slot->page);
        run.clusters.push_back(g.cluster);
    }
    run.atlas = run.pages.empty() ? TextureId::Invalid : run.pages.front();
    return run;
}

void FontSystem::beginFrame() {
    // Only here may slots be recycled: within a frame pages are only appended, so every glyph
    // already queued in this frame's DrawList stays valid even past maxPages.
    if (impl_->atlas.pages().size() <= static_cast<std::size_t>(impl_->opts.maxPages)) return;
    impl_->cache.clear();  // every cached slot points into the pages reset() recycles
    impl_->atlas.reset();
}

std::size_t FontSystem::pageCount() const { return impl_->atlas.pages().size(); }

std::span<const TextureId> FontSystem::pages() const { return impl_->atlas.pages(); }

std::size_t FontSystem::cachedGlyphCount() const { return impl_->cache.size(); }

FontSystem& install(Context& ctx, FontSystemOptions opts) {
    auto fs = std::make_unique<FontSystem>(ctx, opts);
    FontSystem& ref = *fs;
    ctx.setFontProvider(std::move(fs));
    return ref;
}

}  // namespace wb::text
