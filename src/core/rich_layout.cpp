// Rich text layout (FontProvider::shapeRunsFor): the line-breaking engine shared with FontSystem,
// and the default backend built from a provider's caretStopsFor, shapeFor and metricsFor.
#include "widgetbox/detail/rich_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/widget.hpp"

namespace wb {
namespace detail {
namespace {

constexpr std::string_view kEllipsis = "\xE2\x80\xA6";

bool unbounded(float w) { return std::isnan(w) || w == HUGE_VALF; }

float alignFactor(Align a) { return a == Align::Center ? 0.5f : a == Align::End ? 1.0f : 0.0f; }

// A run's text between line breaks, or an inline item.
struct Segment {
    std::size_t run = 0;
    std::uint32_t begin = 0, end = 0;  // bytes of the run's text
    bool item = false;
    bool breakAfter = false;  // a line break ends it
    Size box{};               // an item's size
};

// One break unit: the span from one caret stop to the next, or an item.
struct Unit {
    std::size_t seg = 0;
    std::uint32_t byte = 0, endByte = 0;  // segment-relative (text)
    float x0 = 0;                         // its left edge in the segment laid out alone
};

struct LineInfo {
    std::size_t first = 0, last = 0;  // global unit indices
    float width = 0;                  // visible width
    std::size_t firstSeg = 0;         // the paragraph's first segment (an empty line's metrics)
};

// A layout value in whole physical px (0 when not finite).
int toPx(float v, float scale) {
    const float p = v * scale;
    return std::isfinite(p) ? static_cast<int>(std::lround(std::clamp(p, -1.0e6f, 1.0e6f))) : 0;
}

float finiteOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.0f; }

bool blank(char c) { return static_cast<unsigned char>(c) <= 0x20 || c == 0x7F; }

}  // namespace

std::vector<CaretStop> clusterStops(std::string_view text, const std::vector<CaretStop>& stops,
                                    std::span<const std::uint32_t> clusterStarts) {
    std::vector<std::uint32_t> starts(clusterStarts.begin(), clusterStarts.end());
    std::ranges::sort(starts);
    std::vector<CaretStop> out;
    out.reserve(stops.size());
    for (std::size_t j = 0; j < stops.size(); ++j) {
        const std::uint32_t b = stops[j].byte;
        const bool keep = j == 0 || j + 1 == stops.size() || std::ranges::binary_search(starts, b) ||
                          (b < text.size() && blank(text[b])) || (b > 0 && b <= text.size() && blank(text[b - 1]));
        if (keep) out.push_back(stops[j]);
    }
    return out;
}

GlyphRun layoutRuns(std::span<const TextRun> runs, float scale, const TextOptions& o, RichShaper& shaper) {
    GlyphRun out;
    if (!(scale > 0) || !std::isfinite(scale)) return out;
    const float spacing =
        std::isfinite(o.letterSpacing) ? std::clamp(o.letterSpacing, -kMaxLetterSpacing, kMaxLetterSpacing) : 0.0f;
    const float mult = o.lineHeight > 0 && std::isfinite(o.lineHeight) ? o.lineHeight : 0.0f;

    // Byte offsets of each run's text in the runs laid end to end.
    std::vector<std::uint32_t> base(runs.size() + 1, 0);
    for (std::size_t r = 0; r < runs.size(); ++r)
        base[r + 1] = base[r] + static_cast<std::uint32_t>(runs[r].utf8.size());

    std::vector<Segment> segs;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        const TextRun& run = runs[r];
        if (run.utf8.empty()) {
            const Size box{finiteOr0(run.inlineBox.w), finiteOr0(run.inlineBox.h)};
            if (box.w > 0 || box.h > 0) segs.push_back({r, 0, 0, true, false, box});
            continue;
        }
        const auto paras = splitParagraphs(run.utf8);
        for (std::size_t k = 0; k < paras.size(); ++k)
            segs.push_back({r, static_cast<std::uint32_t>(paras[k].begin), static_cast<std::uint32_t>(paras[k].end),
                            false, k + 1 < paras.size(), {}});
    }
    if (segs.empty()) return out;
    const auto textOf = [&](const Segment& s) { return runs[s.run].utf8.substr(s.begin, s.end - s.begin); };

    // Units (every one carries the letter spacing after it, as layoutText's clusters do) and lines.
    std::vector<Unit> units;
    std::vector<Cluster> cs;
    std::vector<LineInfo> lines;
    // As layoutText: a negative spacing larger than the width leaves a sliver, not "one word per
    // line" (a width <= 0).
    float breakWidth = spacing != 0 && o.maxWidth > 0 && !unbounded(o.maxWidth) ? o.maxWidth + spacing : o.maxWidth;
    if (o.maxWidth > 0 && !(breakWidth > 0)) breakWidth = 1.0f / 1024;
    for (std::size_t s0 = 0; s0 < segs.size();) {
        std::size_t s1 = s0;
        while (s1 + 1 < segs.size() && !segs[s1].breakAfter) ++s1;
        const std::size_t firstUnit = units.size();
        for (std::size_t si = s0; si <= s1; ++si) {
            const Segment& seg = segs[si];
            if (seg.item) {
                units.push_back({si, 0, 0, 0});
                cs.push_back({0, seg.box.w + spacing, false});
                continue;
            }
            const std::string_view text = textOf(seg);
            bool rtl = false;
            const std::vector<CaretStop> stops = shaper.stops(si, runs[seg.run], text, spacing, rtl);
            // One unit per cluster (the stops are at cluster boundaries only, so a ligature is never
            // split): from its stop to the far edge the next stop keeps, leftwards when it reads
            // right to left. A provider that knows neither has stops in one direction. No unit counts
            // as narrower than nothing (a negative spacing can make a cluster so).
            for (std::size_t j = 0; j + 1 < stops.size(); ++j) {
                const char c = stops[j].byte < text.size() ? text[stops[j].byte] : '\0';
                const bool known = !std::isnan(stops[j + 1].before);
                const float farEdge = known ? stops[j + 1].before : stops[j + 1].x;
                float adv = (known ? stops[j].rtl : rtl) ? stops[j].x - farEdge : farEdge - stops[j].x;
                if (j + 2 == stops.size() && c != '\t') adv += spacing;  // the join to what follows
                adv = std::max(adv, 0.0f);
                units.push_back({si, stops[j].byte, stops[j + 1].byte, std::min(stops[j].x, farEdge)});
                cs.push_back({0, std::isfinite(adv) ? adv : 0.0f, c == ' ' || c == '\t'});
            }
        }
        const std::span<const Cluster> para(cs.data() + firstUnit, cs.size() - firstUnit);
        for (const Line& ln : breakLines(para, breakWidth, o.wrap)) {
            bool visible = false;
            for (std::size_t k = ln.first; k < ln.last; ++k) visible = visible || !para[k].space;
            lines.push_back({firstUnit + ln.first, firstUnit + ln.last, visible ? ln.width - spacing : 0.0f, s0});
        }
        s0 = s1 + 1;
    }

    // Each run's room above and below the baseline, in px (with the line height multiplier).
    std::vector<std::optional<std::pair<int, int>>> runAD(runs.size());
    const auto segAD = [&](std::size_t si) -> std::pair<int, int> {
        const Segment& seg = segs[si];
        if (seg.item) return {toPx(seg.box.h, scale), 0};
        auto& cached = runAD[seg.run];
        if (!cached) {
            const FontMetrics m = shaper.metrics(runs[seg.run]);
            const int asc = toPx(m.ascent, scale), lh = toPx(m.lineHeight, scale);
            int pitch = lh;
            if (mult > 0)
                pitch = static_cast<int>(
                    std::lround(std::clamp(static_cast<float>(lh) * mult, 1.0f, 1048576.0f)));
            const int lead = static_cast<int>(std::floor(static_cast<float>(pitch - lh) / 2.0f));
            cached = std::pair{lead + asc, pitch - lead - asc};
        }
        return *cached;
    };

    const std::size_t total = lines.size();
    const std::size_t keepLines =
        o.maxLines > 0 ? std::min(total, static_cast<std::size_t>(o.maxLines)) : total;
    const bool cut = keepLines < total;
    const bool doElide = o.elide && !o.wrap && !unbounded(o.maxWidth);
    const auto globalByte = [&](std::size_t u) -> std::uint32_t {
        if (u >= units.size()) return base.back();
        const Segment& seg = segs[units[u].seg];
        return seg.item ? base[seg.run] : base[seg.run] + seg.begin + units[u].byte;
    };
    // The run an ellipsis on line `li` takes its font from: the line's last text segment, else the
    // last one before it, else the first one.
    const auto ellipsisRun = [&](const LineInfo& ln) -> std::optional<std::size_t> {
        for (std::size_t u = ln.last; u > ln.first; --u)
            if (!segs[units[u - 1].seg].item) return segs[units[u - 1].seg].run;
        const std::size_t from = ln.first < ln.last ? units[ln.first].seg : ln.firstSeg;
        for (std::size_t si = from + 1; si > 0; --si)
            if (si - 1 < segs.size() && !segs[si - 1].item) return segs[si - 1].run;
        for (const Segment& seg : segs)
            if (!seg.item) return seg.run;
        return std::nullopt;
    };

    // Per line: the units kept, its width, and its ellipsis.
    struct Kept {
        std::size_t keep = 0;
        float width = 0;
        std::optional<std::size_t> ellipsis;  // the run of its ellipsis
    };
    std::vector<Kept> kept(keepLines);
    float widest = 0;
    for (std::size_t li = 0; li < keepLines; ++li) {
        const LineInfo& ln = lines[li];
        Kept& k = kept[li];
        k.keep = ln.last - ln.first;
        k.width = ln.width;
        const bool lastShown = o.maxLines > 0 && li + 1 == keepLines;
        const bool overflows = !unbounded(o.maxWidth) && !fitsWidth(ln.width, o.maxWidth);
        if ((lastShown && cut) || ((doElide || (lastShown && !o.wrap)) && overflows)) {
            out.elided = true;
            const std::optional<std::size_t> er = ellipsisRun(ln);
            const float ew = er ? shaper.ellipsisWidth(runs[*er]) : 0.0f;
            const std::span<const Cluster> line(cs.data() + ln.first, ln.last - ln.first);
            k.keep = elideKeep(line, o.maxWidth, ew);
            const bool add = er && (unbounded(o.maxWidth) || fitsWidth(ew, o.maxWidth));
            k.width = 0;
            for (std::size_t i = 0; i < k.keep; ++i) k.width += line[i].advance;
            if (add) {
                k.width += ew;
                k.ellipsis = er;
            } else if (k.keep > 0) {
                k.width -= spacing;
            }
        } else {
            while (k.keep > 0 && cs[ln.first + k.keep - 1].space) --k.keep;  // invisible trailing spaces
        }
        widest = std::max(widest, k.width);
    }
    const float sizeW = std::max(0.0f, std::ceil(widest * scale - 1e-3f)) / scale;
    const float f = alignFactor(o.align);

    int top = 0;  // px
    std::vector<std::optional<Color>> colors;
    bool anyColor = false;
    const auto colorNew = [&](std::size_t before, const std::optional<Color>& c) {
        for (std::size_t i = before; i < out.dst.size(); ++i) colors.push_back(c);
        anyColor = anyColor || (c.has_value() && out.dst.size() > before);
    };
    for (std::size_t li = 0; li < keepLines; ++li) {
        const LineInfo& ln = lines[li];
        const Kept& k = kept[li];
        int asc = 0, des = 0;
        bool any = false;
        for (std::size_t u = ln.first; u < ln.last; ++u) {
            if (u > ln.first && units[u].seg == units[u - 1].seg) continue;
            const auto [a, d] = segAD(units[u].seg);
            asc = any ? std::max(asc, a) : a;
            des = any ? std::max(des, d) : d;
            any = true;
        }
        if (!any) {
            const auto ad = segAD(ln.firstSeg);
            asc = ad.first;
            des = ad.second;
        }
        const int baselinePx = top + asc;
        const float baseline = static_cast<float>(baselinePx) / scale;
        float pen = (sizeW - k.width) * f;
        const std::size_t end = ln.first + k.keep;
        for (std::size_t u = ln.first; u < end;) {
            std::size_t j = u;
            while (j < end && units[j].seg == units[u].seg) ++j;
            const std::size_t si = units[u].seg;
            const Segment& seg = segs[si];
            const TextRun& run = runs[seg.run];
            float adv = 0, w = 0, content = 0;
            for (std::size_t q = u; q < j; ++q) {
                adv += cs[q].advance;
                w += cs[q].advance;
                if (!cs[q].space) content = w;
            }
            if (seg.item) {
                out.inlineBoxes.push_back({seg.run, {pen, baseline - seg.box.h, seg.box.w, seg.box.h}});
            } else {
                const std::size_t before = out.dst.size();
                // The piece's left edge goes at the pen (its first unit's, unless the run is RTL).
                float left = units[u].x0;
                for (std::size_t q = u + 1; q < j; ++q) left = std::min(left, units[q].x0);
                shaper.emit(si, run, textOf(seg), units[u].byte, units[j - 1].endByte, pen - left, baseline,
                            base[seg.run] + seg.begin, out);
                colorNew(before, run.color);
                const float uw = content - spacing;
                if (run.underline && content > 0 && uw > 0) {
                    const int off = std::max(1, toPx(run.size * 0.1f, scale));
                    const int thick = std::max(1, toPx(run.size / 16.0f, scale));
                    out.underlines.push_back({{pen, static_cast<float>(baselinePx + off) / scale, uw,
                                               static_cast<float>(thick) / scale},
                                              run.color});
                }
            }
            pen += adv;
            u = j;
        }
        if (k.ellipsis) {
            const std::size_t before = out.dst.size();
            shaper.emitEllipsis(runs[*k.ellipsis], pen, baseline, globalByte(end), out);
            colorNew(before, runs[*k.ellipsis].color);
        }
        top += std::max(0, asc + des);
    }
    out.size = {sizeW, static_cast<float>(top) / scale};
    out.lineCount = static_cast<int>(keepLines);
    if (anyColor) out.colors = std::move(colors);
    out.atlas = out.pages.empty() ? TextureId::Invalid : out.pages.front();
    return out;
}

namespace {

// The default backend: a provider's public calls. Each segment is shaped once (shapeFor, or
// shapeVariantFor for a variant) and its glyphs are moved into place.
class ProviderShaper final : public RichShaper {
public:
    ProviderShaper(FontProvider& f, float scale, const TextOptions& o, const GlyphVariant* variant)
        : f_(f), scale_(scale), variant_(variant),
          spacing_(std::isfinite(o.letterSpacing) ? std::clamp(o.letterSpacing, -kMaxLetterSpacing, kMaxLetterSpacing)
                                                  : 0.0f) {}

    bool failed() const { return failed_; }

    FontMetrics metrics(const TextRun& run) override { return f_.metricsFor(run.font, run.size, scale_); }

    std::vector<CaretStop> stops(std::size_t segment, const TextRun& run, std::string_view text, float,
                                 bool& rtl) override {
        GlyphRun plain = f_.shapeFor(text, run.font, run.size, scale_, options());
        const std::vector<CaretStop> all = f_.caretStopsFor(text, run.font, run.size, scale_, options());
        // Glyphs come in visual order: a run whose first glyph is its last cluster reads right to
        // left. With one cluster (no spacing inside it), descending stops say so.
        rtl = plain.clusters.size() > 1 ? plain.clusters.front() > plain.clusters.back()
                                        : all.size() > 1 && all.back().x < all.front().x;
        std::vector<CaretStop> out = clusterStops(text, all, plain.clusters);
        if (!variant_) {
            if (segment >= shaped_.size()) shaped_.resize(segment + 1);
            shaped_[segment] = std::move(plain);
        }
        return out;
    }

    void emit(std::size_t segment, const TextRun& run, std::string_view text, std::uint32_t from, std::uint32_t to,
              float dx, float baseline, std::uint32_t clusterBase, GlyphRun& out) override {
        if (segment >= shaped_.size()) shaped_.resize(segment + 1);
        if (!shaped_[segment]) shaped_[segment] = shape(text, run);
        if (!shaped_[segment]) return;
        const float dy = baseline - f_.metricsFor(run.font, run.size, scale_).ascent;
        append(*shaped_[segment], from, to, dx, dy, clusterBase, std::nullopt, out);
    }

    float ellipsisWidth(const TextRun& run) override {
        const std::vector<CaretStop> s = f_.caretStopsFor(kEllipsis, run.font, run.size, scale_, options());
        return s.empty() ? 0.0f : s.back().x;
    }

    void emitEllipsis(const TextRun& run, float x, float baseline, std::uint32_t cluster, GlyphRun& out) override {
        const std::optional<GlyphRun> e = shape(kEllipsis, run);
        if (!e) return;
        const float dy = baseline - f_.metricsFor(run.font, run.size, scale_).ascent;
        append(*e, 0, static_cast<std::uint32_t>(kEllipsis.size()), x, dy, 0, cluster, out);
    }

private:
    TextOptions options() const {
        TextOptions o;
        o.letterSpacing = spacing_;
        return o;
    }

    std::optional<GlyphRun> shape(std::string_view text, const TextRun& run) {
        if (!variant_) return f_.shapeFor(text, run.font, run.size, scale_, options());
        std::optional<GlyphRun> g = f_.shapeVariantFor(text, run.font, run.size, scale_, options(), *variant_);
        if (!g) failed_ = true;
        return g;
    }

    static void append(const GlyphRun& g, std::uint32_t from, std::uint32_t to, float dx, float dy,
                       std::uint32_t clusterBase, std::optional<std::uint32_t> cluster, GlyphRun& out) {
        const std::size_t n = std::min({g.dst.size(), g.uv.size(), g.clusters.size()});
        for (std::size_t i = 0; i < n; ++i) {
            if (g.clusters[i] < from || g.clusters[i] >= to) continue;
            const Rect& d = g.dst[i];
            out.dst.push_back({d.x + dx, d.y + dy, d.w, d.h});
            out.uv.push_back(g.uv[i]);
            out.pages.push_back(i < g.pages.size() ? g.pages[i] : g.atlas);
            out.clusters.push_back(cluster ? *cluster : clusterBase + g.clusters[i]);
            if (out.dst.size() == 1) out.effect = g.effect;
        }
    }

    FontProvider& f_;
    float scale_;
    const GlyphVariant* variant_;
    float spacing_;
    bool failed_ = false;
    std::vector<std::optional<GlyphRun>> shaped_;
};

}  // namespace
}  // namespace detail

GlyphRun FontProvider::shapeRunsFor(std::span<const TextRun> runs, float scale, const TextOptions& opts) {
    detail::ProviderShaper s(*this, scale, opts, nullptr);
    return detail::layoutRuns(runs, scale, opts, s);
}

std::optional<GlyphRun> FontProvider::shapeRunsVariantFor(std::span<const TextRun> runs, float scale,
                                                          const TextOptions& opts, const GlyphVariant& variant) {
    detail::ProviderShaper s(*this, scale, opts, &variant);
    GlyphRun r = detail::layoutRuns(runs, scale, opts, s);
    if (s.failed()) return std::nullopt;
    return r;
}

}  // namespace wb
