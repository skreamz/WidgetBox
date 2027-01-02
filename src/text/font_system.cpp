#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "face.hpp"
#include "font_file.hpp"
#include "glyph_atlas.hpp"
#include "glyph_cache.hpp"
#include "layout.hpp"
#include "shaper.hpp"
#include "system_fonts.hpp"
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
        // What `face` reads, which outlives it: a copy, a file, or neither for the embedded data.
        std::vector<std::byte> bytes;
        std::unique_ptr<detail::FontFile> file;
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
    std::vector<int> fallbacks;                // after the faces of every family
    bool systemEmoji = false;                  // addSystemEmoji added one of them
    detail::GlyphAtlas atlas;
    detail::GlyphCache cache{atlas};
    std::size_t pageLimit;          // effectiveMaxPages(): opts.maxPages, raised up to 4 times that
    std::uint64_t generation = 0;   // evictions so far
    std::uint64_t fontsGeneration = 0;  // faces the app added
    bool lastFrameEvicted = false;  // the previous beginFrame evicted: that frame began empty

    Impl(Context& c, FontSystemOptions o)
        : ctx(c), opts(clampOptions(o)), atlas(c, opts.pageSize), pageLimit(static_cast<std::size_t>(opts.maxPages)) {}
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    // The index of a face of `entry`, whose bytes are `data`, or -1.
    int addFace(Entry entry, std::span<const std::byte> data, int faceIndex) {
        entry.face = detail::Face::load(library.ft, data, faceIndex);
        if (!entry.face) return -1;
        faces.push_back(std::move(entry));
        return static_cast<int>(faces.size()) - 1;
    }
    int addCopy(std::span<const std::byte> data) {
        std::vector<std::byte> copy(data.begin(), data.end());
        const std::span<const std::byte> view(copy);  // the heap buffer survives the move into Entry
        return addFace({std::move(copy), nullptr, nullptr}, view, 0);
    }
    int addFile(const std::filesystem::path& path, int faceIndex) {
        auto file = detail::FontFile::open(path);
        if (!file) return -1;
        const std::span<const std::byte> view = file->bytes();
        return addFace({{}, std::move(file), nullptr}, view, faceIndex);
    }
    // Puts face `index` last in `family`, or in the fallbacks. Both pass -1 on.
    int join(std::string_view family, int index) {
        if (index < 0) return -1;
        auto it = families.find(family);
        if (it == families.end()) it = families.emplace(std::string(family), std::vector<int>{}).first;
        it->second.push_back(index);
        if (!defaultFamily) defaultFamily = std::string(family);
        return index;
    }
    int joinFallbacks(int index) {
        if (index >= 0) {
            fallbacks.push_back(index);
            ++fontsGeneration;
        }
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
                            const TextOptions& o, const WordBreaker* words);
    // shapeFor's run, each glyph drawn from its `variant` bitmap.
    GlyphRun shapeRun(std::string_view utf8, const FontKey& font, float size, float scale, const TextOptions& o,
                      detail::VariantQ variant, const WordBreaker* words);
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
// slanted. The fallbacks of all families come after them. Where the family's first face is an emoji font, its
// first other face stands for it: an emoji font has no weights to choose from, and the shaper takes emoji
// from it wherever it is. With the defaults (400, upright) and a family of regular upright faces this is the
// family's chain unchanged and nothing is synthesised.
FontSystem::Impl::Pick FontSystem::Impl::pick(const FontKey& key) const {
    Pick out;
    const std::vector<int>* all = chainIndices(key.family);
    static const std::vector<int> kNone;
    if (!all) all = &kNone;  // no family yet
    const int want = std::clamp(key.weight, 100, 900);
    const auto face = [&](int i) -> const detail::Face& { return *faces[static_cast<std::size_t>(i)].face; };
    const auto letters = std::ranges::find_if(*all, [&](int i) { return !face(i).isEmojiFont(); });
    const int first = letters != all->end() ? *letters : all->empty() ? -1 : all->front();
    const std::string_view design = first < 0 ? std::string_view{} : face(first).designFamily();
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
    out.indices.reserve(all->size() + fallbacks.size());
    for (int i : *all)
        if (matched(i)) out.indices.push_back(i);
    for (int i : *all)
        if (!matched(i)) out.indices.push_back(i);
    out.indices.insert(out.indices.end(), fallbacks.begin(), fallbacks.end());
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
        impl_->join("Inter", impl_->addFace({}, interRegular(), 0));
        const int semiBold = impl_->join("Inter SemiBold", impl_->addFace({}, interSemiBold(), 0));
        // Inter's weight 600 too, so FontKey{"Inter", 600} (or bold) draws the real face.
        const auto inter = impl_->families.find(std::string_view{"Inter"});
        if (semiBold >= 0 && inter != impl_->families.end()) inter->second.push_back(semiBold);
    }
}

FontSystem::~FontSystem() = default;

int FontSystem::addFont(std::string_view family, std::span<const std::byte> data) {
    const int face = impl_->join(family, impl_->addCopy(data));
    if (face >= 0) ++impl_->fontsGeneration;
    return face;
}

int FontSystem::addFontFile(std::string_view family, const std::filesystem::path& file, int faceIndex) {
    const int face = impl_->join(family, impl_->addFile(file, faceIndex));
    if (face >= 0) ++impl_->fontsGeneration;
    return face;
}

int FontSystem::addFallbackFont(std::span<const std::byte> data) {
    return impl_->joinFallbacks(impl_->addCopy(data));
}

int FontSystem::addFallbackFontFile(const std::filesystem::path& file, int faceIndex) {
    return impl_->joinFallbacks(impl_->addFile(file, faceIndex));
}

bool detail::SystemFonts::addEmoji(FontSystem& fonts, const std::function<std::vector<FontPlace>()>& find) {
    FontSystem::Impl& m = *fonts.impl_;
    if (m.systemEmoji) return true;
    const std::vector<FontPlace> places = find();
    for (std::size_t i = 0; i < places.size() && !m.systemEmoji; ++i) {
        const int face = m.addFile(places[i].file, places[i].faceIndex);
        if (face < 0) continue;
        // Its last face: nothing has seen it yet.
        if (!m.faces.back().face->drawsEmoji()) {
            m.faces.pop_back();
            continue;
        }
        m.joinFallbacks(face);
        m.systemEmoji = true;
    }
    return m.systemEmoji;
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
    const auto m = detail::lineMetrics(*p.chain[detail::primaryFace(p.chain)], px);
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
                                                            float scale, const TextOptions& o,
                                                            const WordBreaker* words) {
    const float px = sanitizePx(size, scale);
    if (px == 0) return std::nullopt;
    Laid out{px, prepare(font), {}};
    if (out.pick.chain.empty()) return std::nullopt;
    out.layout = detail::layoutText(out.pick.chain, utf8, px, o.maxWidth * scale, o.wrap, o.elide,
                                    {spacingPx(o, scale), o.lineHeight, o.maxLines, {o.direction, o.singleRun}, words,
                                     o.keepKoreanWords});
    return out;
}

Size FontSystem::measure(std::string_view utf8, std::string_view family, float size, float scale,
                         const TextOptions& opts) {
    return measureFor(utf8, FontKey{family}, size, scale, opts);
}

Size FontSystem::measureFor(std::string_view utf8, const FontKey& font, float size, float scale,
                            const TextOptions& opts) {
    const auto laid = impl_->lay(utf8, font, size, scale, opts, wordBreaker());
    return laid ? layoutSize(laid->layout, scale) : Size{};
}

GlyphRun FontSystem::shape(std::string_view utf8, std::string_view family, float size, float scale,
                           const TextOptions& opts) {
    return shapeFor(utf8, FontKey{family}, size, scale, opts);
}

GlyphRun FontSystem::shapeFor(std::string_view utf8, const FontKey& font, float size, float scale,
                              const TextOptions& opts) {
    return impl_->shapeRun(utf8, font, size, scale, opts, {}, wordBreaker());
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
                                    const TextOptions& o, detail::VariantQ variant, const WordBreaker* words) {
    const auto laid = lay(utf8, font, size, scale, o, words);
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
    run.lines.reserve(l.lines.size());
    std::size_t i = 0;
    for (const auto& line : l.lines) {
        for (; i < line.glyphEnd; ++i) {
            const auto& g = l.glyphs[i];
            place(laid->pick, g.chainIndex, g.glyph, px, g.x, g.baseline, g.dy, variant, g.cluster, scale, run);
        }
        // Blanks and the like have no quad.
        run.lines.push_back({line.width / scale, static_cast<std::uint32_t>(run.dst.size()), line.rtl});
    }
    run.atlas = run.pages.empty() ? TextureId::Invalid : run.pages.front();
    return run;
}

void FontSystem::Impl::place(const Pick& p, int chainIndex, std::uint32_t glyph, float px, float gx, int baseline,
                             float dy, detail::VariantQ variant, std::uint32_t cluster, float scale, GlyphRun& run) {
    const auto ci = static_cast<std::size_t>(chainIndex);
    detail::ColorGlyphs* const color = p.chain[ci]->color();
    const detail::GlyphKind kind = color ? color->kind(glyph, px) : detail::GlyphKind::Outline;
    if (kind == detail::GlyphKind::Blank) return;  // it may have an outline that its clear picture replaces
    // Above maxRasterPx every bucket shares one bitmap, and a picture has one alone, so snap the pen to
    // the nearest pixel.
    const bool oneBucket =
        px > opts.maxRasterPx || kind == detail::GlyphKind::Vector || kind == detail::GlyphKind::Bitmap;
    const float fx = oneBucket ? std::round(gx) : std::floor(gx);
    const int bucket = oneBucket ? 0 : std::clamp(static_cast<int>((gx - fx) * 4.0f), 0, 3);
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
    // Left empty until the first picture, for the many runs without one.
    if (c.color) run.colorGlyphs.resize(run.dst.size() - 1);
    if (c.color || !run.colorGlyphs.empty()) run.colorGlyphs.push_back(c.color ? 1 : 0);
}

std::optional<GlyphRun> FontSystem::shapeVariantFor(std::string_view utf8, const FontKey& font, float size,
                                                    float scale, const TextOptions& opts, const GlyphVariant& variant) {
    return impl_->shapeRun(utf8, font, size, scale, opts,
                           {quarterPx(variant.outline, scale), quarterPx(variant.blur, scale), variant.silhouette},
                           wordBreaker());
}

void FontSystem::beginFrame() {
    // Only here may slots be recycled: within a frame pages are only appended, so every glyph
    // already queued in this frame's DrawList stays valid even past the limit.
    auto& m = *impl_;
    const std::size_t size = m.atlas.limitedUnits();
    // The previous frame began on an evicted (one empty page) atlas, so every page there is now holds
    // its glyphs, or is the one it began with: that frame alone needs them. Evicting again would only
    // re-rasterize the same glyphs next frame, so raise the limit instead (up to a cap).
    const std::size_t cap = 4 * static_cast<std::size_t>(m.opts.maxPages);
    if (m.lastFrameEvicted && size > m.pageLimit) m.pageLimit = std::min(size, cap);
    m.lastFrameEvicted = false;
    if (size <= m.pageLimit) return;
    m.cache.clear();  // every cached slot points into the pages reset() recycles
    m.atlas.reset();
    ++m.generation;
    m.lastFrameEvicted = true;
}

FontTrim FontSystem::trimMemory(std::span<const TextureId> inUse) {
    auto& m = *impl_;
    for (auto& f : m.faces)
        if (auto* const color = f.face->color()) color->trim();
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

std::vector<CaretStop> FontSystem::caretStops(std::string_view utf8, std::string_view family, float size,
                                              float scale) {
    return caretStopsFor(utf8, FontKey{family}, size, scale, {});
}

namespace {

// Whether HarfBuzz keeps `one`, a code point, with whatever it follows (a mark, a joiner, a skin tone).
bool followsAny(std::string_view one) {
    if (static_cast<unsigned char>(one[0]) < 0x80 || one.size() > 4) return false;
    std::array<char, 5> pair{'a'};
    std::ranges::copy(one, pair.begin() + 1);
    return wb::detail::nextGrapheme({pair.data(), one.size() + 1}, 0) > 1;
}

// caretStopsFor's stops with every x 0, for text that cannot be shaped: a stop at each character.
std::vector<CaretStop> flatStops(std::string_view utf8, detail::ReadingOrder order) {
    const auto end = static_cast<std::uint32_t>(utf8.size());
    std::vector<CaretStop> out;
    for (std::size_t i = 0; i < utf8.size(); i = wb::detail::nextGrapheme(utf8, i))
        out.push_back({static_cast<std::uint32_t>(i), 0, 0, false});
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
        float pen, left, advance;
        bool rtl;
        float lo, hi;
    };
    const std::vector<float> pens = detail::spacedPens(shaped, utf8, spacing);
    std::vector<Span> spans;
    spans.reserve(glyphs.size());
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        const auto& g = glyphs[i];
        if (spans.empty() || spans.back().byte != g.cluster)
            spans.push_back({g.cluster, pens[i], pens[i], 0, g.rtl, pens[i], pens[i]});
        Span& sp = spans.back();
        sp.left = std::min(sp.left, pens[i]);
        sp.advance += g.advance;
        sp.hi = sp.left + sp.advance;
    }
    // The spacing belongs to the cluster it follows in reading order. Where the direction changes, that
    // is the order of the paragraph. What has no width stands between the boxes of its neighbours.
    std::size_t prev = spans.size();  // the last span with width
    for (std::size_t i = 0; i < spans.size(); ++i) {
        Span& sp = spans[i];
        float edge = prev < spans.size() ? spans[prev].hi : sp.pen;
        if (sp.advance != 0 || utf8[sp.byte] == '\t') {
            if (prev < spans.size()) {
                const bool toLeft = spans[prev].rtl == sp.rtl ? !sp.rtl : !shaped.rtl;
                if (toLeft) edge = sp.pen;
                spans[prev].hi = edge;
                for (std::size_t k = prev + 1; k < i; ++k) spans[k].left = spans[k].lo = spans[k].hi = edge;
            }
            sp.lo = edge;
            prev = i;
        } else {
            sp.left = sp.lo = sp.hi = edge;
        }
    }
    if (!shaped.levels.runs.empty()) std::ranges::stable_sort(spans, {}, &Span::byte);
    if (spans.front().byte != 0)  // HarfBuzz starts at 0
        spans.insert(spans.begin(), {0, 0, 0, 0, spans.front().rtl, 0, 0});

    wb::detail::CharacterStarts starts(utf8);
    std::vector<CaretStop> out;
    for (std::size_t c = 0; c < spans.size(); ++c) {
        const Span& sp = spans[c];
        const std::size_t spanEnd = c + 1 < spans.size() ? spans[c + 1].byte : utf8.size();
        // A code point inside a character has no stop, but one that starts a cluster elsewhere on the
        // line (a skin tone after a Hebrew letter, say) needs it: no box covers both. A mark after a
        // tab or a control character is a character by the rules, but shares that one's box here.
        const bool apart = c > 0 && (spans[c - 1].rtl != sp.rtl ||
                                     (sp.rtl ? spans[c - 1].lo != sp.hi : spans[c - 1].hi != sp.lo));
        std::vector<std::uint32_t> bytes;  // where the cluster's stops are
        for (std::size_t i = sp.byte; i < spanEnd;) {
            const auto at = static_cast<std::uint32_t>(i);
            wb::detail::decodeUtf8(utf8.substr(0, spanEnd), i);
            const bool starting = starts.at(at) && (at == sp.byte || !followsAny(utf8.substr(at, i - at)));
            if (starting || (apart && at == sp.byte)) bytes.push_back(at);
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
        if (!p.chain.empty()) {
            shaped = detail::shapeParagraph(p.chain, utf8, 0, utf8.size(), px, order);
            detail::spaceTabs(shaped, utf8, spacing, detail::tabStepPx(p.chain, px));
        }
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
            if (!s.pick.chain.empty())
                detail::spaceTabs(s.shaped, text, sp, detail::tabStepPx(s.pick.chain, s.px));
        }
        const auto& glyphs = s.shaped.glyphs;
        s.pens = detail::spacedPens(s.shaped, text, sp);
        std::vector<std::uint32_t> starts;
        starts.reserve(glyphs.size());
        for (const auto& g : glyphs) starts.push_back(g.cluster);
        return wb::detail::clusterStops(text, stopsFromGlyphs(text, s.shaped, order, sp, scale), starts);
    }

    float spacingFor(float asked, const TextRun&) override { return asked; }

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
        const auto& glyphs = s.shaped.glyphs;
        const auto [first, last] = wb::detail::glyphsIn(from, to, glyphs.size(), s.shaped.rtl,
                                                        [&](std::size_t i) { return glyphs[i].cluster; });
        for (std::size_t i = first; i < last; ++i) {
            const auto& g = glyphs[i];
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
    return wb::detail::layoutRuns(runs, scale, opts, s, wordBreaker());
}

std::optional<GlyphRun> FontSystem::shapeRunsVariantFor(std::span<const TextRun> runs, float scale,
                                                        const TextOptions& opts, const GlyphVariant& variant) {
    Impl::RunShaper s(*impl_, *this, scale,
                      {quarterPx(variant.outline, scale), quarterPx(variant.blur, scale), variant.silhouette});
    return wb::detail::layoutRuns(runs, scale, opts, s, wordBreaker());
}

std::size_t FontSystem::pageCount() const { return impl_->atlas.units(); }

std::span<const TextureId> FontSystem::pages() const { return impl_->atlas.pages(); }

std::size_t FontSystem::cachedGlyphCount() const { return impl_->cache.size(); }

FontSystem& install(Context& ctx, FontSystemOptions opts) {
    auto fs = std::make_unique<FontSystem>(ctx, opts);
    FontSystem& ref = *fs;
    ctx.setFontProvider(std::move(fs));
    return ref;
}

FontSystem* installed(Context& ctx) noexcept { return dynamic_cast<FontSystem*>(&ctx.fonts()); }

}  // namespace wb::text
