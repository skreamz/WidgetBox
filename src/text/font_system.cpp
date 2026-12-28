#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "face.hpp"
#include "glyph_atlas.hpp"
#include "glyph_cache.hpp"
#include "layout.hpp"
#include "shaper.hpp"
#include "widgetbox/detail/rich_layout.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"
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
    std::size_t pageLimit;          // effectiveMaxPages(): opts.maxPages, raised up to 4 times that
    std::uint64_t generation = 0;   // evictions so far
    std::uint64_t fontsGeneration = 0;  // faces addFont added
    bool lastFrameEvicted = false;  // the previous beginFrame evicted: that frame began empty

    Impl(Context& c, FontSystemOptions o)
        : ctx(c), opts(clampOptions(o)), atlas(c, opts.pageSize), pageLimit(static_cast<std::size_t>(opts.maxPages)) {}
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

    // The faces a FontKey shapes with: its family's chain, best match first, and the synthesis
    // each face is drawn with. Empty when the family has no faces.
    struct Pick {
        std::vector<int> indices;  // face indices
        std::vector<detail::Face*> chain;
        std::vector<detail::Synthesis> synth;
    };
    Pick pick(const FontKey& key) const;
    // pick(key), with each chain face's HarfBuzz synthesis set for it.
    Pick prepare(const FontKey& key) const {
        Pick p = pick(key);
        for (std::size_t k = 0; k < p.chain.size(); ++k) p.chain[k]->setSynthesis(p.synth[k]);
        return p;
    }

    // A request laid out at its physical px over its font's chain.
    struct Laid {
        float px;
        Pick pick;
        detail::TextLayoutPx layout;
    };
    // nullopt when size or scale is unusable or the family chain is empty.
    std::optional<Laid> lay(std::string_view utf8, const FontKey& font, float size, float scale,
                            const TextOptions& o);
    // shapeFor's run, each glyph drawn from its `variant` bitmap.
    GlyphRun shapeRun(std::string_view utf8, const FontKey& font, float size, float scale, const TextOptions& o,
                      detail::VariantQ variant);
    // Rasterizes glyph `glyph` of chain face `chainIndex` (of `p`) with its pen at `gx` px and
    // its baseline at `baseline` px (plus `dy`), and appends its quad (layout units) to `run`;
    // nothing when it has no bitmap.
    void place(const Pick& p, int chainIndex, std::uint32_t glyph, float px, float gx, int baseline, float dy,
               detail::VariantQ variant, std::uint32_t cluster, float scale, GlyphRun& run);
    // The backend of shapeRunsFor (wb::detail::layoutRuns).
    struct RunShaper;
};

namespace {

// CSS font matching's weight order for a request of `want`: 0 for an exact match, then lower is
// better. From 400 to 500, the weights up to 500 above it come first (ascending), then those
// below (descending), then those above 500. Below 400 the lighter ones come first (descending),
// above 500 the heavier ones (ascending), then the other side.
int weightRank(int want, int w) {
    if (w == want) return 0;
    if (want >= 400 && want <= 500) {
        if (w > want && w <= 500) return w - want;
        if (w < want) return 10000 + (want - w);
        return 20000 + (w - 500);
    }
    if (want < 400) return w < want ? want - w : 10000 + (w - want);
    return w > want ? w - want : 10000 + (want - w);
}

}  // namespace

// CSS font matching within the family's design group: the faces whose own design family (name ID
// 16, else 1) is that of the family's first face (just the first face when it names none). Among
// them, the faces of the requested slant if there are any (else all of them), then the nearest
// weight among those (weightRank). Every group face of that weight and slant goes first, in the
// order added, then the family's other faces in the order added (the fallback chain): faces of
// other design families (an icon font, a CJK fallback) are never promoted. A face lighter than 600
// asked for 600 or more is emboldened by the difference, and an upright face asked for italic is
// slanted. With the defaults (400, upright) and a family of regular upright faces this is the
// family's chain unchanged and nothing is synthesised.
FontSystem::Impl::Pick FontSystem::Impl::pick(const FontKey& key) const {
    Pick out;
    const std::vector<int>* all = chainIndices(key.family);
    if (!all || all->empty()) return out;
    const int want = std::clamp(key.weight, 100, 900);
    const auto face = [&](int i) -> const detail::Face& { return *faces[static_cast<std::size_t>(i)].face; };
    const int first = all->front();
    const std::string& design = face(first).designFamily();
    const auto inGroup = [&](int i) { return i == first || (!design.empty() && face(i).designFamily() == design); };
    const bool slantFound =
        std::ranges::any_of(*all, [&](int i) { return inGroup(i) && face(i).italic() == key.italic; });
    const bool slant = slantFound ? key.italic : !key.italic;
    int bestRank = INT_MAX, bestWeight = 400;
    for (int i : *all) {
        if (!inGroup(i) || face(i).italic() != slant) continue;
        const int r = weightRank(want, face(i).weight());
        if (r < bestRank) {
            bestRank = r;
            bestWeight = face(i).weight();
        }
    }
    const auto matched = [&](int i) {
        return inGroup(i) && face(i).italic() == slant && face(i).weight() == bestWeight;
    };
    out.indices.reserve(all->size());
    for (int i : *all)
        if (matched(i)) out.indices.push_back(i);
    for (int i : *all)
        if (!matched(i)) out.indices.push_back(i);
    out.chain.reserve(out.indices.size());
    out.synth.reserve(out.indices.size());
    for (int i : out.indices) {
        detail::Face& f = *faces[static_cast<std::size_t>(i)].face;
        out.chain.push_back(&f);
        out.synth.push_back({want >= 600 && f.weight() < 600 ? want - f.weight() : 0, key.italic && !f.italic()});
    }
    return out;
}

FontSystem::FontSystem(Context& ctx, FontSystemOptions opts) : impl_(std::make_unique<Impl>(ctx, opts)) {
    if (impl_->opts.embeddedInter) {
        impl_->add("Inter", {}, interRegular());
        const int semiBold = impl_->add("Inter SemiBold", {}, interSemiBold());
        // Inter's weight 600 too, so FontKey{"Inter", 600} (or bold) draws the real face.
        const auto inter = impl_->families.find(std::string_view{"Inter"});
        if (semiBold >= 0 && inter != impl_->families.end()) inter->second.push_back(semiBold);
    }
}

FontSystem::~FontSystem() = default;

int FontSystem::addFont(std::string_view family, std::span<const std::byte> data) {
    std::vector<std::byte> copy(data.begin(), data.end());
    const std::span<const std::byte> view(copy);  // the heap buffer survives the move into Entry
    const int face = impl_->add(family, std::move(copy), view);
    if (face >= 0) ++impl_->fontsGeneration;
    return face;
}

bool FontSystem::hasFamily(std::string_view family) const {
    const auto it = impl_->families.find(family);
    return it != impl_->families.end() && !it->second.empty();
}

std::vector<ShapedGlyph> FontSystem::shapeLine(std::string_view utf8, std::string_view family, float size,
                                               float scale) {
    const float px = sanitizePx(size, scale);
    if (px == 0) return {};
    const Impl::Pick p = impl_->prepare(FontKey{family});
    if (p.chain.empty()) return {};
    const auto shaped = detail::shapeParagraph(p.chain, utf8, 0, utf8.size(), px).glyphs;
    std::vector<ShapedGlyph> out;
    out.reserve(shaped.size());
    for (const auto& g : shaped) {
        out.push_back({p.indices[static_cast<std::size_t>(g.chainIndex)], g.glyph, g.cluster, g.advance / scale,
                       g.dx / scale, g.dy / scale});
    }
    return out;
}

FontMetrics FontSystem::metrics(std::string_view family, float size, float scale) {
    return metricsFor(FontKey{family}, size, scale);
}

FontMetrics FontSystem::metricsFor(const FontKey& font, float size, float scale) {
    const float px = sanitizePx(size, scale);
    if (px == 0) return {};
    const Impl::Pick p = impl_->prepare(font);
    if (p.chain.empty()) return {};
    const auto m = detail::lineMetrics(*p.chain.front(), px);
    return {static_cast<float>(m.ascent) / scale, static_cast<float>(m.descent) / scale,
            static_cast<float>(m.lineHeight) / scale};
}

namespace {

// measure() and shape() report the same size: whole px wide (ceil), lineCount line pitches tall.
Size layoutSize(const detail::TextLayoutPx& l, float scale) {
    return {std::ceil(l.width) / scale, static_cast<float>(l.lineCount) * static_cast<float>(l.linePitch) / scale};
}

// TextOptions::letterSpacing in px: NaN, an infinity or a product that overflows count as 0.
float spacingPx(const TextOptions& o, float scale) {
    if (!std::isfinite(o.letterSpacing)) return 0.0f;
    const float s = std::clamp(o.letterSpacing, -kMaxLetterSpacing, kMaxLetterSpacing) * scale;
    return std::isfinite(s) ? s : 0.0f;
}

}  // namespace

std::optional<FontSystem::Impl::Laid> FontSystem::Impl::lay(std::string_view utf8, const FontKey& font, float size,
                                                            float scale, const TextOptions& o) {
    const float px = sanitizePx(size, scale);
    if (px == 0) return std::nullopt;
    Laid out{px, prepare(font), {}};
    if (out.pick.chain.empty()) return std::nullopt;
    out.layout = detail::layoutText(out.pick.chain, utf8, px, o.maxWidth * scale, o.wrap, o.elide,
                                    {spacingPx(o, scale), o.lineHeight, o.maxLines, {o.direction, o.singleRun}});
    return out;
}

Size FontSystem::measure(std::string_view utf8, std::string_view family, float size, float scale,
                         const TextOptions& opts) {
    return measureFor(utf8, FontKey{family}, size, scale, opts);
}

Size FontSystem::measureFor(std::string_view utf8, const FontKey& font, float size, float scale,
                            const TextOptions& opts) {
    const auto laid = impl_->lay(utf8, font, size, scale, opts);
    return laid ? layoutSize(laid->layout, scale) : Size{};
}

GlyphRun FontSystem::shape(std::string_view utf8, std::string_view family, float size, float scale,
                           const TextOptions& opts) {
    return shapeFor(utf8, FontKey{family}, size, scale, opts);
}

GlyphRun FontSystem::shapeFor(std::string_view utf8, const FontKey& font, float size, float scale,
                              const TextOptions& opts) {
    return impl_->shapeRun(utf8, font, size, scale, opts, {});
}

namespace {

// A GlyphVariant radius in quarter physical px (VariantQ): NaN, an infinity, 0 or less is 0, and
// it is capped at detail::kMaxVariantQ.
std::uint16_t quarterPx(float v, float scale) {
    const float q = v * scale * 4.0f;
    if (!(q > 0)) return 0;
    return static_cast<std::uint16_t>(std::lround(std::min(q, static_cast<float>(detail::kMaxVariantQ))));
}

}  // namespace

GlyphRun FontSystem::Impl::shapeRun(std::string_view utf8, const FontKey& font, float size, float scale,
                                    const TextOptions& o, detail::VariantQ variant) {
    const auto laid = lay(utf8, font, size, scale, o);
    if (!laid) return {};
    const float px = laid->px;
    const auto& l = laid->layout;

    GlyphRun run;
    run.size = layoutSize(l, scale);
    run.lineCount = l.lineCount;
    run.elided = l.elided;
    run.dst.reserve(l.glyphs.size());
    run.uv.reserve(l.glyphs.size());
    run.pages.reserve(l.glyphs.size());
    run.clusters.reserve(l.glyphs.size());
    for (const auto& g : l.glyphs)
        place(laid->pick, g.chainIndex, g.glyph, px, g.x, g.baseline, g.dy, variant, g.cluster, scale, run);
    run.atlas = run.pages.empty() ? TextureId::Invalid : run.pages.front();
    return run;
}

void FontSystem::Impl::place(const Pick& p, int chainIndex, std::uint32_t glyph, float px, float gx, int baseline,
                             float dy, detail::VariantQ variant, std::uint32_t cluster, float scale, GlyphRun& run) {
    // Above maxRasterPx every bucket shares one bitmap, so snap the pen to the nearest pixel.
    const bool oneBucket = px > opts.maxRasterPx;
    const float fx = oneBucket ? std::round(gx) : std::floor(gx);
    const int bucket = oneBucket ? 0 : std::clamp(static_cast<int>((gx - fx) * 4.0f), 0, 3);
    const auto ci = static_cast<std::size_t>(chainIndex);
    const auto& c = cache.get(*p.chain[ci], p.indices[ci], glyph, px, bucket, opts.maxRasterPx, p.synth[ci], variant);
    if (!c.slot) return;
    // Scale the bitmap from raster px to px, keeping every edge on a whole physical pixel
    // (k == 1 for all but oversized glyphs, so then nothing is rounded but dy).
    const float k = px / c.rasterPx;
    const float x = fx + std::round(static_cast<float>(c.left) * k);
    const float y = static_cast<float>(baseline) + std::round(dy) - std::round(static_cast<float>(c.top) * k);
    const float w = std::max(1.0f, std::round(static_cast<float>(c.w) * k));
    const float h = std::max(1.0f, std::round(static_cast<float>(c.h) * k));
    run.dst.push_back({x / scale, y / scale, w / scale, h / scale});
    run.uv.push_back(c.slot->uv);
    run.pages.push_back(c.slot->page);
    run.clusters.push_back(cluster);
}

std::optional<GlyphRun> FontSystem::shapeVariantFor(std::string_view utf8, const FontKey& font, float size,
                                                    float scale, const TextOptions& opts, const GlyphVariant& variant) {
    return impl_->shapeRun(utf8, font, size, scale, opts,
                           {quarterPx(variant.outline, scale), quarterPx(variant.blur, scale)});
}

void FontSystem::beginFrame() {
    // Only here may slots be recycled: within a frame pages are only appended, so every glyph
    // already queued in this frame's DrawList stays valid even past the limit.
    auto& m = *impl_;
    const std::size_t touched = m.atlas.touchedPages();
    m.atlas.clearTouched();
    // The previous frame began on an evicted (one empty page) atlas, so every page it touched
    // holds its own glyphs: that frame alone needs `touched` pages. Evicting again would only
    // re-rasterize the same glyphs next frame, so raise the limit instead (up to a cap).
    const std::size_t cap = 4 * static_cast<std::size_t>(m.opts.maxPages);
    if (m.lastFrameEvicted && touched > m.pageLimit) m.pageLimit = std::min(touched, cap);
    m.lastFrameEvicted = false;
    if (m.atlas.pages().size() <= m.pageLimit) return;
    m.cache.clear();  // every cached slot points into the pages reset() recycles
    m.atlas.reset();
    ++m.generation;
    m.lastFrameEvicted = true;
}

FontTrim FontSystem::trimMemory(std::span<const TextureId> inUse) {
    auto& m = *impl_;
    const std::size_t dropped = m.atlas.dropUnused(inUse);
    if (dropped == 0) return {};
    m.cache.forgetDroppedPages();
    // Runs shaped before hold slots on the dropped pages: they must shape again.
    ++m.generation;
    const auto side = static_cast<std::size_t>(m.opts.pageSize);
    return {dropped, dropped * side * side};
}

std::uint64_t FontSystem::atlasGeneration() const { return impl_->generation; }
std::uint64_t FontSystem::fontsGeneration() const { return impl_->fontsGeneration; }

std::size_t FontSystem::effectiveMaxPages() const { return impl_->pageLimit; }

namespace {

// Whether a code point inside a cluster (not its first) gets a caret stop of its own: not a
// combining mark (Mn, Mc, Me), not U+200D ZERO WIDTH JOINER, not a variation selector
// (U+FE00..U+FE0F, U+E0100..U+E01EF).
bool ownsCaretStop(char32_t cp) {
    if (cp == 0x200D || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xE0100 && cp <= 0xE01EF)) return false;
    switch (hb_unicode_general_category(hb_unicode_funcs_get_default(), static_cast<hb_codepoint_t>(cp))) {
    case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK: return false;
    default: return true;
    }
}

bool isRegionalIndicator(char32_t cp) { return cp >= 0x1F1E6 && cp <= 0x1F1FF; }
// Extended_Pictographic, approximately: the emoji and symbol blocks.
bool isPictographic(char32_t cp) {
    return (cp >= 0x2600 && cp <= 0x27BF) || (cp >= 0x1F000 && cp <= 0x1FAFF) || cp == 0x00A9 || cp == 0x00AE ||
           (cp >= 0x2190 && cp <= 0x21FF) || (cp >= 0x2B00 && cp <= 0x2BFF);
}
bool isHangulLead(char32_t cp) { return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0xA960 && cp <= 0xA97F); }
bool isHangulVowel(char32_t cp) { return (cp >= 0x1160 && cp <= 0x11A7) || (cp >= 0xD7B0 && cp <= 0xD7C6); }
bool isHangulTrail(char32_t cp) { return (cp >= 0x11A8 && cp <= 0x11FF) || (cp >= 0xD7CB && cp <= 0xD7FF); }
bool isHangulSyllable(char32_t cp) { return cp >= 0xAC00 && cp <= 0xD7A3; }
bool isHangulLV(char32_t cp) { return isHangulSyllable(cp) && (cp - 0xAC00) % 28 == 0; }

// A cheap subset of the UAX #29 grapheme rules, for code points HarfBuzz may leave in clusters
// of their own: whether `cp` continues the character before it, so it gets no caret stop.
// `prev` is the code point before it (0 at the start), `base` the last one before it that is not
// a mark, selector, modifier or ZWJ, and `riBefore` the number of regional indicators directly
// before it.
bool continuesGrapheme(char32_t prev, char32_t base, char32_t cp, int riBefore) {
    if (prev == 0) return false;
    if (cp >= 0x1F3FB && cp <= 0x1F3FF) return true;    // emoji modifiers (skin tones)
    if (cp >= 0xE0020 && cp <= 0xE007F) return true;    // tags (subdivision flags)
    if (prev == 0x200D && isPictographic(cp) && isPictographic(base)) return true;  // GB11
    if (isRegionalIndicator(cp)) return riBefore % 2 == 1;  // the second of a pair (GB12/13)
    // GB6-8: L x (L | V | LV | LVT); (LV | V) x (V | T); (LVT | T) x T.
    if (isHangulLead(prev)) return isHangulLead(cp) || isHangulVowel(cp) || isHangulSyllable(cp);
    if (isHangulLV(prev) || isHangulVowel(prev)) return isHangulVowel(cp) || isHangulTrail(cp);
    if (isHangulSyllable(prev) || isHangulTrail(prev)) return isHangulTrail(cp);
    return false;
}

}  // namespace

std::vector<CaretStop> FontSystem::caretStops(std::string_view utf8, std::string_view family, float size,
                                              float scale) {
    return caretStopsFor(utf8, FontKey{family}, size, scale, {});
}

namespace {

// caretStopsFor's stops with every x 0, for text that cannot be shaped: a stop at each code point.
std::vector<CaretStop> flatStops(std::string_view utf8, detail::ReadingOrder order) {
    const auto end = static_cast<std::uint32_t>(utf8.size());
    std::vector<CaretStop> out;
    for (std::size_t i = 0; i < utf8.size();) {
        out.push_back({static_cast<std::uint32_t>(i), 0, 0, false});
        wb::detail::decodeUtf8(utf8, i);
    }
    const wb::detail::BidiParagraph levels = wb::detail::readingOrder(utf8, order.direction, order.singleRun);
    const std::vector<wb::detail::BidiRun> line = wb::detail::visualRuns(levels, utf8, 0, end);
    for (const wb::detail::BidiRun& r : line)
        for (auto it = std::ranges::lower_bound(out, r.begin, {}, &CaretStop::byte);
             it != out.end() && it->byte < r.end; ++it)
            it->rtl = (r.level & 1) != 0;
    out.push_back({end, 0, 0, out.empty() ? levels.base == 1 : out.back().rtl});
    return out;
}

// caretStopsFor's stops from the text's shaped glyphs, `spacing` px between clusters.
std::vector<CaretStop> stopsFromGlyphs(std::string_view utf8, const detail::ShapedParagraph& shaped,
                                       detail::ReadingOrder order, float spacing, float scale) {
    const auto& glyphs = shaped.glyphs;
    if (glyphs.empty()) return flatStops(utf8, order);  // empty text, unusable size or scale, or no faces
    const auto end = static_cast<std::uint32_t>(utf8.size());

    // Each cluster's glyphs from `left` over `advance`, and its box [lo, hi): with the spacing beside
    // it, so that the boxes of a line touch. First from left to right, then in logical (byte) order.
    struct Span {
        std::uint32_t byte;
        float left, advance;
        bool rtl;
        float lo, hi;
    };
    std::vector<Span> spans;
    spans.reserve(glyphs.size());
    float pen = 0;
    for (const auto& g : glyphs) {
        if (!spans.empty() && spans.back().byte == g.cluster) {
            Span& sp = spans.back();
            sp.left = std::min(sp.left, pen);
            sp.advance += g.advance;
            sp.hi = sp.left + sp.advance;
            pen += g.advance;
            continue;
        }
        if (spans.empty()) {
            spans.push_back({g.cluster, pen, g.advance, g.rtl, pen, pen + g.advance});
        } else {
            Span& prev = spans.back();
            if (detail::spacedApart(utf8[prev.byte] == '\t', utf8[g.cluster] == '\t', shaped.rtl)) pen += spacing;
            // The spacing belongs to the cluster it follows in reading order. Where the direction
            // changes, that is the order of the paragraph.
            const bool toLeft = prev.rtl == g.rtl ? !g.rtl : !shaped.rtl;
            const float edge = toLeft ? pen : prev.hi;
            prev.hi = edge;
            spans.push_back({g.cluster, pen, g.advance, g.rtl, edge, pen + g.advance});
        }
        pen += g.advance;
    }
    if (!shaped.levels.runs.empty()) std::ranges::stable_sort(spans, {}, &Span::byte);
    if (spans.front().byte != 0)  // HarfBuzz starts at 0
        spans.insert(spans.begin(), {0, 0, 0, spans.front().rtl, 0, 0});

    // The code points (by start byte) that continue the character before them.
    std::vector<bool> continues(utf8.size() + 1, false);
    {
        char32_t prev = 0, base = 0;
        int ri = 0;
        for (std::size_t i = 0; i < utf8.size();) {
            const std::size_t at = i;
            const char32_t cp = wb::detail::decodeUtf8(utf8, i);
            continues[at] = continuesGrapheme(prev, base, cp, ri);
            ri = isRegionalIndicator(cp) ? ri + 1 : 0;
            if (ownsCaretStop(cp) && !(cp >= 0x1F3FB && cp <= 0x1F3FF)) base = cp;  // not ZWJ, marks, modifiers
            prev = cp;
        }
    }

    std::vector<CaretStop> out;
    for (std::size_t c = 0; c < spans.size(); ++c) {
        const Span& sp = spans[c];
        const std::size_t spanEnd = c + 1 < spans.size() ? spans[c + 1].byte : utf8.size();
        // A code point that continues the character before it has no stop, but one that starts a cluster
        // elsewhere on the line (a skin tone after a Hebrew letter, say) needs it: no box covers both.
        const bool apart = c > 0 && (spans[c - 1].rtl != sp.rtl ||
                                     (sp.rtl ? spans[c - 1].lo != sp.hi : spans[c - 1].hi != sp.lo));
        std::vector<std::uint32_t> bytes;  // the cluster start, then each code point owning a stop
        for (std::size_t i = sp.byte; i < spanEnd;) {
            const auto at = static_cast<std::uint32_t>(i);
            const char32_t cp = wb::detail::decodeUtf8(utf8.substr(0, spanEnd), i);
            if (continues[at] && !(apart && at == sp.byte)) continue;
            if (at == sp.byte || ownsCaretStop(cp)) bytes.push_back(at);
        }
        const float k = static_cast<float>(bytes.size());
        for (std::size_t j = 0; j < bytes.size(); ++j) {
            const float d = sp.advance * static_cast<float>(j) / k;
            float x = sp.rtl ? sp.left + sp.advance - d : sp.left + d;
            if (j == 0) x = sp.rtl ? sp.hi : sp.lo;
            x /= scale;
            // Where the cluster before ends, which is here unless the direction changes.
            float before = x;
            if (j == 0 && c > 0) before = (spans[c - 1].rtl ? spans[c - 1].lo : spans[c - 1].hi) / scale;
            out.push_back({bytes[j], x, before, sp.rtl});
        }
    }
    const Span& last = spans.back();
    const float x = (last.rtl ? last.lo : last.hi) / scale;
    out.push_back({end, x, x, last.rtl});
    return out;
}

}  // namespace

std::vector<CaretStop> FontSystem::caretStopsFor(std::string_view utf8, const FontKey& font, float size, float scale,
                                                 const TextOptions& opts) {
    const float spacing = spacingPx(opts, scale);
    const float px = sanitizePx(size, scale);
    const detail::ReadingOrder order{opts.direction, opts.singleRun};
    detail::ShapedParagraph shaped;
    if (px > 0) {
        const Impl::Pick p = impl_->prepare(font);
        if (!p.chain.empty()) shaped = detail::shapeParagraph(p.chain, utf8, 0, utf8.size(), px, order);
    }
    return stopsFromGlyphs(utf8, shaped, order, spacing, scale);
}

// Each segment is shaped once, in stops(); emit() places the glyphs of a range of it.
struct FontSystem::Impl::RunShaper final : wb::detail::RichShaper {
    struct Seg {
        float px = 0;
        Pick pick;
        detail::ShapedParagraph shaped;
        std::vector<float> pens;  // each glyph's pen x in px, letter spacing included
    };

    RunShaper(Impl& impl, FontSystem& fs, float s, detail::VariantQ v) : m(impl), fonts(fs), scale(s), variant(v) {}

    FontMetrics metrics(const TextRun& run) override { return fonts.FontSystem::metricsFor(run.font, run.size, scale); }

    std::vector<CaretStop> stops(std::size_t segment, const TextRun& run, const wb::detail::RichPiece& piece,
                                 float spacing) override {
        if (segment >= segs.size()) segs.resize(segment + 1);
        Seg& s = segs[segment];
        TextOptions o;
        o.letterSpacing = spacing;
        const float sp = spacingPx(o, scale);
        const std::string_view text = piece.text;
        const detail::ReadingOrder order{piece.rtl ? TextDirection::RightToLeft : TextDirection::LeftToRight, true};
        s.px = sanitizePx(run.size, scale);
        if (s.px > 0) {
            s.pick = m.prepare(run.font);
            // Shaped where it stands, so that letters join over its edges, whatever the font beyond them.
            if (!s.pick.chain.empty())
                s.shaped =
                    detail::shapeParagraph(s.pick.chain, piece.around, piece.at, piece.at + text.size(), s.px, order);
            for (auto& g : s.shaped.glyphs) g.cluster -= piece.at;
        }
        const auto& glyphs = s.shaped.glyphs;
        float pen = 0;
        std::uint32_t prev = UINT32_MAX;
        s.pens.reserve(glyphs.size());
        for (const auto& g : glyphs) {
            // The spacing between clusters, as caretStopsFor places it.
            if (prev != UINT32_MAX && g.cluster != prev &&
                detail::spacedApart(text[prev] == '\t', text[g.cluster] == '\t', s.shaped.rtl))
                pen += sp;
            prev = g.cluster;
            s.pens.push_back(pen);
            pen += g.advance;
        }
        std::vector<std::uint32_t> starts;
        starts.reserve(glyphs.size());
        for (const auto& g : glyphs) starts.push_back(g.cluster);
        return wb::detail::clusterStops(text, stopsFromGlyphs(text, s.shaped, order, sp, scale), starts);
    }

    float spacingFor(float asked) override { return asked; }

    float tabStep(const TextRun& run) override {
        const float px = sanitizePx(run.size, scale);
        if (px == 0) return 0;
        const Pick p = m.prepare(run.font);
        return p.chain.empty() ? 0.0f : detail::tabStepPx(p.chain, px) / scale;
    }

    void emit(std::size_t segment, const TextRun&, const wb::detail::RichPiece&, std::uint32_t from, std::uint32_t to,
              float dx, float baseline, std::uint32_t clusterBase, GlyphRun& out) override {
        if (segment >= segs.size()) return;
        const Seg& s = segs[segment];
        const int base = baselinePx(baseline);
        for (std::size_t i = 0; i < s.shaped.glyphs.size(); ++i) {
            const auto& g = s.shaped.glyphs[i];
            if (g.cluster < from || g.cluster >= to) continue;
            m.place(s.pick, g.chainIndex, g.glyph, s.px, s.pens[i] + g.dx + dx * scale, base, g.dy, variant,
                    clusterBase + g.cluster, scale, out);
        }
    }

    float ellipsisWidth(const TextRun& run) override {
        const Ellipsis e = ellipsis(run);
        float w = 0;
        for (const auto& g : e.glyphs) w += g.advance;
        return w / scale;
    }

    void emitEllipsis(const TextRun& run, float x, float baseline, std::uint32_t cluster, GlyphRun& out) override {
        const Ellipsis e = ellipsis(run);
        float pen = x * scale;
        for (const auto& g : e.glyphs) {
            m.place(e.pick, g.chainIndex, g.glyph, e.px, pen + g.dx, baselinePx(baseline), g.dy, variant, cluster,
                    scale, out);
            pen += g.advance;
        }
    }

    static constexpr std::string_view kEllipsisText = "\xE2\x80\xA6";

    struct Ellipsis {
        float px = 0;
        Pick pick;
        std::vector<detail::ShapedGlyphPx> glyphs;
    };
    Ellipsis ellipsis(const TextRun& run) {
        Ellipsis e;
        e.px = sanitizePx(run.size, scale);
        if (e.px > 0) {
            e.pick = m.prepare(run.font);
            if (!e.pick.chain.empty())
                e.glyphs = detail::shapeParagraph(e.pick.chain, kEllipsisText, 0, kEllipsisText.size(), e.px).glyphs;
        }
        return e;
    }

    int baselinePx(float baseline) const {
        const float b = baseline * scale;
        return std::isfinite(b) ? static_cast<int>(std::lround(std::clamp(b, -1.0e6f, 1.0e6f))) : 0;
    }

    Impl& m;
    FontSystem& fonts;
    float scale;
    detail::VariantQ variant;
    std::vector<Seg> segs;
};

GlyphRun FontSystem::shapeRunsFor(std::span<const TextRun> runs, float scale, const TextOptions& opts) {
    Impl::RunShaper s(*impl_, *this, scale, {});
    return wb::detail::layoutRuns(runs, scale, opts, s);
}

std::optional<GlyphRun> FontSystem::shapeRunsVariantFor(std::span<const TextRun> runs, float scale,
                                                        const TextOptions& opts, const GlyphVariant& variant) {
    Impl::RunShaper s(*impl_, *this, scale, {quarterPx(variant.outline, scale), quarterPx(variant.blur, scale)});
    return wb::detail::layoutRuns(runs, scale, opts, s);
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
