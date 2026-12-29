// Rich text layout (FontProvider::shapeRunsFor): the line-breaking engine shared with FontSystem,
// and the default backend built from a provider's caretStopsFor, shapeFor and metricsFor.
#include "widgetbox/detail/rich_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/widget.hpp"

namespace wb {
namespace detail {
namespace {

constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
// What an inline item counts as in the rules for direction: U+FFFC, a neutral character.
constexpr std::string_view kItem = "\xEF\xBF\xBC";

bool unbounded(float w) { return std::isnan(w) || w == HUGE_VALF; }

float alignFactor(Align a) { return a == Align::Center ? 0.5f : a == Align::End ? 1.0f : 0.0f; }

// A run's text between line breaks, or an inline item. In a paragraph with right-to-left text, the
// part of such a text at one level, or one tab of it.
struct Segment {
    std::size_t run = 0;
    std::uint32_t begin = 0, end = 0;  // bytes of the run's text
    bool item = false;
    bool breakAfter = false;  // a line break ends it
    Size box{};               // an item's size
    std::uint32_t at = 0;     // where it starts in Para::text, if there is one
    bool rtl = false;         // its level's direction, then that of its stops
    bool tab = false;         // one tab, which no shaper sees
};

// A paragraph: the runs between two line breaks, laid end to end.
struct Para {
    bool ordered = false;  // it has levels: its lines are put in reading order
    std::string text;      // the runs' text, kItem for each item, when order, line breaks or an ellipsis need it
    BidiParagraph levels;
    float spacing = 0;
    std::size_t unitEnd = 0;  // global index after its last unit
    std::uint32_t end = 0;    // the byte after it (its line break, if any) in the runs laid end to end

    bool rtl() const { return ordered && levels.base == 1; }
};

// One break unit: the span from one caret stop to the next, or an item.
struct Unit {
    std::size_t seg = 0;
    std::uint32_t byte = 0, endByte = 0;  // segment-relative (text)
    float x0 = 0;                         // its left edge in the segment laid out alone
    bool wide = true;                     // it has a width: letter spacing does not see one without
    bool joins = true;                    // no other with width comes after it in its segment
    bool spaced = true;                   // its advance holds the letter spacing after it: wide, and no tab
};

struct LineInfo {
    std::size_t first = 0, last = 0;  // global unit indices
    float width = 0;                  // visible width
    std::size_t firstSeg = 0;         // the paragraph's first segment (an empty line's metrics)
    std::size_t para = 0;
};

// Units of one segment that stand side by side on a line.
struct Block {
    std::size_t first = 0, last = 0;  // global unit indices, in text order
};

// A layout value in whole physical px (0 when not finite).
int toPx(float v, float scale) {
    const float p = v * scale;
    return std::isfinite(p) ? static_cast<int>(std::lround(std::clamp(p, -1.0e6f, 1.0e6f))) : 0;
}

float finiteOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.0f; }

// The last unit with width in [first, last), or `last`.
std::size_t lastWide(const std::vector<Unit>& units, std::size_t first, std::size_t last) {
    for (std::size_t u = last; u > first; --u)
        if (units[u - 1].wide) return u - 1;
    return last;
}

// Whether letter spacing follows what has width in [first, last), which a line's end leaves out.
bool endsSpaced(const std::vector<Unit>& units, std::size_t first, std::size_t last) {
    const std::size_t u = lastWide(units, first, last);
    return u < last && units[u].spaced;
}

// The parts of `part` (a run's text in the paragraph) that are at one level, each tab apart: its advance
// depends on what stands before it in the run, which the part it is in does not hold.
void cutAtLevels(const Segment& part, std::string_view text, const BidiParagraph& levels, std::vector<Segment>& out) {
    if (part.item || part.begin == part.end) {
        out.push_back(part);
        return;
    }
    const std::uint32_t end = part.at + (part.end - part.begin);
    auto level = std::ranges::upper_bound(levels.runs, part.at, {}, &BidiRun::end);
    for (std::uint32_t i = part.at; i < end;) {
        while (level->end <= i) ++level;
        const bool tab = text[i] == '\t';
        std::uint32_t stop = i + 1;
        if (!tab) {
            stop = std::min(end, level->end);
            const std::size_t next = text.substr(i, stop - i).find('\t');
            if (next != std::string_view::npos) stop = i + static_cast<std::uint32_t>(next);
        }
        Segment s = part;
        s.begin = part.begin + (i - part.at);
        s.end = part.begin + (stop - part.at);
        s.at = i;
        s.rtl = (level->level & 1) != 0;
        s.tab = tab;
        out.push_back(s);
        i = stop;
    }
}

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

GlyphRun layoutRuns(std::span<const TextRun> runs, float scale, const TextOptions& o, RichShaper& shaper,
                    const WordBreaker* words) {
    GlyphRun out;
    if (!(scale > 0) || !std::isfinite(scale)) return out;
    const float spacing =
        std::isfinite(o.letterSpacing) ? std::clamp(o.letterSpacing, -kMaxLetterSpacing, kMaxLetterSpacing) : 0.0f;
    const float mult = o.lineHeight > 0 && std::isfinite(o.lineHeight) ? o.lineHeight : 0.0f;

    // Byte offsets of each run's text in the runs laid end to end.
    std::vector<std::uint32_t> base(runs.size() + 1, 0);
    for (std::size_t r = 0; r < runs.size(); ++r)
        base[r + 1] = base[r] + static_cast<std::uint32_t>(runs[r].utf8.size());

    std::vector<Segment> parts;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        const TextRun& run = runs[r];
        if (run.utf8.empty()) {
            const Size box{finiteOr0(run.inlineBox.w), finiteOr0(run.inlineBox.h)};
            if (box.w > 0 || box.h > 0) parts.push_back({r, 0, 0, true, false, box});
            continue;
        }
        const auto paras = splitParagraphs(run.utf8);
        for (std::size_t k = 0; k < paras.size(); ++k)
            parts.push_back({r, static_cast<std::uint32_t>(paras[k].begin), static_cast<std::uint32_t>(paras[k].end),
                             false, k + 1 < paras.size(), {}});
    }
    if (parts.empty()) return out;
    const bool mayOrder = o.direction == TextDirection::RightToLeft ||
                          std::ranges::any_of(runs, [](const TextRun& r) { return needsBidi(r.utf8); });
    const bool mayWrap = o.wrap && !unbounded(o.maxWidth);
    const bool mayElide = o.elide || o.maxLines > 0;

    // Units (each with width but a tab carries the letter spacing after it, as layoutText's clusters do)
    // and lines.
    std::vector<Unit> units;
    std::vector<Cluster> cs;
    std::vector<LineInfo> lines;
    std::vector<Segment> segs;
    std::vector<Para> paragraphs;
    const auto pieceOf = [&](const Segment& s, const Para& p) -> RichPiece {
        const std::string_view text = runs[s.run].utf8.substr(s.begin, s.end - s.begin);
        if (!p.ordered) return {text, text, 0, false};
        return {text, p.text, s.at, s.rtl};
    };
    for (std::size_t p0 = 0; p0 < parts.size();) {
        std::size_t p1 = p0 + 1;
        while (p1 < parts.size() && !parts[p1 - 1].breakAfter) ++p1;
        const std::span<Segment> own(parts.data() + p0, p1 - p0);
        p0 = p1;
        const std::size_t firstUnit = units.size(), s0 = segs.size();
        Para para;
        para.end = base[own.back().run] + own.back().end;
        if (mayOrder || mayWrap || mayElide) {
            for (Segment& s : own) {
                s.at = static_cast<std::uint32_t>(para.text.size());
                para.text += s.item ? kItem : runs[s.run].utf8.substr(s.begin, s.end - s.begin);
            }
        }
        if (mayOrder) {
            para.levels = readingOrder(para.text, o.direction, o.singleRun);
            para.ordered = !para.levels.runs.empty();
        }
        if (para.ordered)
            for (const Segment& s : own) cutAtLevels(s, para.text, para.levels, segs);
        else
            segs.insert(segs.end(), own.begin(), own.end());
        para.spacing = spacing;
        if (para.ordered && spacing != 0) {
            const auto text = std::ranges::find(own, false, &Segment::item);
            para.spacing = shaper.spacingFor(spacing, runs[text != own.end() ? text->run : own.front().run]);
        }
        const float gap = para.spacing;
        // As layoutText: a negative spacing larger than the width leaves a sliver, not "one piece per
        // line" (a width <= 0).
        float breakWidth = gap != 0 && o.maxWidth > 0 && !unbounded(o.maxWidth) ? o.maxWidth + gap : o.maxWidth;
        if (o.maxWidth > 0 && !(breakWidth > 0)) breakWidth = 1.0f / 1024;

        float runPen = 0;  // where the segment starts in its run: tabs are measured from the run's start
        for (std::size_t si = s0; si < segs.size(); ++si) {
            Segment& seg = segs[si];
            if (si == s0 || seg.run != segs[si - 1].run) runPen = 0;
            if (seg.item) {
                units.push_back({si, 0, 0, 0});
                cs.push_back({seg.at, seg.box.w + gap, false});
                continue;
            }
            if (seg.tab) {
                const float adv = tabAdvance(runPen, shaper.tabStep(runs[seg.run]));
                units.push_back({si, 0, 1, 0, true, true, false});
                cs.push_back({seg.at, adv, true});
                runPen += adv;
                continue;
            }
            const RichPiece piece = pieceOf(seg, para);
            const std::vector<CaretStop> stops = shaper.stops(si, runs[seg.run], piece, gap);
            seg.rtl = !stops.empty() && stops.front().rtl;
            // One unit per cluster (the stops are at cluster boundaries only, so a ligature is never
            // split): from its stop to the next one, leftwards when it reads right to left. No unit
            // counts as narrower than nothing (a negative spacing can make a cluster so).
            std::size_t joined = 0;  // after the last one with width: that one joins what follows
            for (std::size_t j = 0; j + 1 < stops.size(); ++j)
                if (stops[j].x != stops[j + 1].x) joined = j + 1;
            for (std::size_t j = 0; j + 1 < stops.size(); ++j) {
                const std::string_view unit =
                    piece.text.substr(std::min<std::size_t>(stops[j].byte, piece.text.size()),
                                      std::size_t{stops[j + 1].byte} - stops[j].byte);
                const float farEdge = stops[j + 1].x;
                const bool tab = unit.starts_with('\t'), wide = tab || farEdge != stops[j].x;
                float adv = seg.rtl ? stops[j].x - farEdge : farEdge - stops[j].x;
                if (j + 1 == joined && !tab) adv += gap;
                runPen += adv;
                adv = std::max(adv, 0.0f);
                units.push_back({si, stops[j].byte, stops[j + 1].byte, std::min(stops[j].x, farEdge), wide,
                                 j + 1 >= joined, wide && !tab});
                cs.push_back({seg.at + stops[j].byte, std::isfinite(adv) ? adv : 0.0f, isBlank(unit)});
            }
        }
        const std::span<Cluster> line(cs.data() + firstUnit, cs.size() - firstUnit);
        for (const Line& ln : breakLines(line, para.text, 0, words, breakWidth, o.wrap)) {
            std::size_t end = ln.last;
            while (end > ln.first && line[end - 1].space) --end;
            const float after = endsSpaced(units, firstUnit + ln.first, firstUnit + end) ? gap : 0.0f;
            lines.push_back({firstUnit + ln.first, firstUnit + ln.last, end > ln.first ? ln.width - after : 0.0f, s0,
                             paragraphs.size()});
        }
        para.unitEnd = units.size();
        paragraphs.push_back(std::move(para));
    }

    // Each run's room above and below the baseline, in px (with the line height multiplier).
    std::vector<std::optional<std::pair<int, int>>> runAD(runs.size());
    const auto textAD = [&](std::size_t run) -> std::pair<int, int> {
        auto& cached = runAD[run];
        if (!cached) {
            const FontMetrics m = shaper.metrics(runs[run]);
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
    const auto segAD = [&](std::size_t si) -> std::pair<int, int> {
        if (segs[si].item) return {toPx(segs[si].box.h, scale), 0};
        return textAD(segs[si].run);
    };

    const std::size_t total = lines.size();
    const std::size_t keepLines =
        o.maxLines > 0 ? std::min(total, static_cast<std::size_t>(o.maxLines)) : total;
    const bool cut = keepLines < total;
    const bool doElide = o.elide && !o.wrap && !unbounded(o.maxWidth);
    // Where unit `u` starts, or the paragraph's end when it is the one after its last.
    const auto globalByte = [&](std::size_t u, const Para& para) -> std::uint32_t {
        if (u >= para.unitEnd) return para.end;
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
        float ellipsisWidth = 0;
    };
    std::vector<Kept> kept(keepLines);
    float widest = 0;
    for (std::size_t li = 0; li < keepLines; ++li) {
        const LineInfo& ln = lines[li];
        const Para& para = paragraphs[ln.para];
        Kept& k = kept[li];
        k.keep = ln.last - ln.first;
        k.width = ln.width;
        const bool lastShown = o.maxLines > 0 && li + 1 == keepLines;
        const bool overflows = !unbounded(o.maxWidth) && !fitsWidth(ln.width, o.maxWidth);
        if ((lastShown && cut) || ((doElide || (lastShown && !o.wrap)) && overflows)) {
            out.elided = true;
            const std::optional<std::size_t> er = ellipsisRun(ln);
            const float ew = er ? shaper.ellipsisWidth(runs[*er]) : 0.0f;
            const std::span<Cluster> line(cs.data() + ln.first, ln.last - ln.first);
            k.keep = elideKeep(line, para.text, 0, o.maxWidth, ew);
            const bool add = er && (unbounded(o.maxWidth) || fitsWidth(ew, o.maxWidth));
            k.width = 0;
            for (std::size_t i = 0; i < k.keep; ++i) k.width += line[i].advance;
            if (add) {
                k.width += ew;
                k.ellipsis = er;
                k.ellipsisWidth = ew;
            } else if (endsSpaced(units, ln.first, ln.first + k.keep)) {
                k.width -= para.spacing;
            }
        } else if (o.singleRun && para.rtl()) {  // its blanks keep their room, at its left
            k.width = 0;
            for (std::size_t u = ln.first; u < ln.last; ++u) k.width += cs[u].advance;
            if (endsSpaced(units, ln.first, ln.last)) k.width -= para.spacing;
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
    // Where a unit starts in its paragraph's text (when ordered).
    const auto unitAt = [&](std::size_t u) { return segs[units[u].seg].at + units[u].byte; };
    std::vector<Block> blocks;                        // of one line, from left to right
    std::vector<std::size_t> inkEnd(runs.size(), 0);  // per run: the unit after its last one with ink
    const auto addBlocks = [&](std::size_t first, std::size_t last, bool rtl) {
        const std::size_t from = blocks.size();
        for (std::size_t u = first; u < last;) {
            std::size_t j = u;
            while (j < last && units[j].seg == units[u].seg) ++j;
            blocks.push_back({u, j});
            u = j;
        }
        if (rtl) std::reverse(blocks.begin() + static_cast<std::ptrdiff_t>(from), blocks.end());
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
        if (k.ellipsis) {
            const auto [a, d] = textAD(*k.ellipsis);
            asc = std::max(asc, a);
            des = std::max(des, d);
        }
        const int baselinePx = top + asc;
        const float baseline = static_cast<float>(baselinePx) / scale;
        const Para& para = paragraphs[ln.para];
        const auto lineIndex = static_cast<std::uint32_t>(li);
        const float lineX = (sizeW - k.width) * f;
        float pen = lineX;
        const std::size_t end = ln.first + k.keep;
        blocks.clear();
        if (!para.ordered) {
            addBlocks(ln.first, end, false);
        } else if (end > ln.first) {
            const auto to = end < para.unitEnd ? unitAt(end) : static_cast<std::uint32_t>(para.text.size());
            const std::vector<BidiRun> shown = visualRuns(para.levels, para.text, unitAt(ln.first), to);
            const auto unitFrom = [&](std::uint32_t byte) {
                std::size_t lo = ln.first, hi = end;
                while (lo < hi) {
                    const std::size_t mid = lo + (hi - lo) / 2;
                    if (unitAt(mid) < byte) lo = mid + 1;
                    else hi = mid;
                }
                return lo;
            };
            for (const BidiRun& r : shown) addBlocks(unitFrom(r.begin), unitFrom(r.end), (r.level & 1) != 0);
        }
        for (std::size_t u = ln.first; u < end; ++u)
            if (!cs[u].space) inkEnd[segs[units[u].seg].run] = u + 1;

        // A block's advance holds the letter spacing after it in reading order: at its right in a
        // left-to-right paragraph, and at its left in a right-to-left one, so the line's first
        // block with width starts that much further left. A tab has none.
        const auto lead = [&](const Block& b) {
            return para.rtl() && endsSpaced(units, b.first, b.last) ? para.spacing : 0.0f;
        };
        const auto ellipsis = [&] {
            const std::size_t before = out.dst.size();
            shaper.emitEllipsis(runs[*k.ellipsis], pen, baseline, globalByte(end, para), out);
            colorNew(before, runs[*k.ellipsis].color);
        };
        // It ends the line: at the left when the paragraph reads right to left.
        if (k.ellipsis && para.rtl()) {
            ellipsis();
            pen += k.ellipsisWidth;
        } else {
            const auto first =
                std::ranges::find_if(blocks, [&](const Block& b) { return lastWide(units, b.first, b.last) < b.last; });
            if (first != blocks.end()) pen -= lead(*first);
        }
        std::optional<std::size_t> underlined;  // the run whose last underline reaches the next block
        for (const Block& b : blocks) {
            const std::size_t si = units[b.first].seg;
            const Segment& seg = segs[si];
            const TextRun& run = runs[seg.run];
            float adv = 0, content = 0;  // content: without the blanks that end the run on this line
            std::size_t ink = b.first;   // the unit after it
            for (std::size_t q = b.first; q < b.last; ++q) {
                adv += cs[q].advance;
                if (q >= inkEnd[seg.run]) continue;
                content = adv;
                ink = q + 1;
            }
            const float x = pen + lead(b);
            pen += adv;
            if (seg.item) {
                out.inlineBoxes.push_back({seg.run, {x, baseline - seg.box.h, seg.box.w, seg.box.h}, lineIndex});
                underlined.reset();
                continue;
            }
            if (!seg.tab) {
                const std::size_t before = out.dst.size();
                // The block's left edge goes at x: that of its first unit, or of its last one with width
                // when it reads right to left, whose room begins with the spacing to the next such one
                // if the segment has any.
                float left = units[b.first].x0;
                if (seg.rtl) {
                    const std::size_t u = std::min(lastWide(units, b.first, b.last), b.last - 1);
                    left = units[u].x0;
                    if (units[u].wide && !units[u].joins) left += para.spacing;
                }
                shaper.emit(si, run, pieceOf(seg, para), units[b.first].byte, units[b.last - 1].endByte, x - left,
                            baseline, base[seg.run] + seg.begin, out);
                colorNew(before, run.color);
            }
            if (!(adv > 0)) continue;  // an invisible mark parts nothing
            const float gap = endsSpaced(units, b.first, ink) ? para.spacing : 0.0f;
            const float uw = content - gap;
            if (!run.underline || !(content > 0) || !(uw > 0)) {
                underlined.reset();
                continue;
            }
            // Blanks left out stand after the rest in reading order.
            const bool all = content == adv, right = !seg.rtl;
            const float ux = all || right ? x : x + (adv - content);
            if (underlined == seg.run && (all || right)) {
                Rect& joined = out.underlines.back().rect;
                joined.w = ux + uw - joined.x;
            } else {
                const int off = std::max(1, toPx(run.size * 0.1f, scale));
                const int thick = std::max(1, toPx(run.size / 16.0f, scale));
                out.underlines.push_back({{ux, static_cast<float>(baselinePx + off) / scale, uw,
                                           static_cast<float>(thick) / scale},
                                          run.color, lineIndex});
            }
            if (all || !right) underlined = seg.run;
            else underlined.reset();
        }
        if (k.ellipsis && !para.rtl()) ellipsis();
        out.lines.push_back({lineX, k.width, static_cast<std::uint32_t>(out.dst.size()), para.rtl()});
        top += std::max(0, asc + des);
    }
    // As the runs are, whatever order a line shows them in.
    if (mayOrder) std::ranges::sort(out.inlineBoxes, {}, &InlineBox::run);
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

    std::vector<CaretStop> stops(std::size_t segment, const TextRun& run, const RichPiece& piece,
                                 float) override {
        GlyphRun plain = f_.shapeFor(piece.text, run.font, run.size, scale_, options(piece.rtl));
        std::vector<CaretStop> all = f_.caretStopsFor(piece.text, run.font, run.size, scale_, options(piece.rtl));
        const bool tiles = oneWay(piece, plain, all);
        std::vector<CaretStop> out = tiles ? clusterStops(piece.text, all, plain.clusters) : std::move(all);
        if (segment >= shaped_.size()) shaped_.resize(segment + 1);
        // A provider that does not know singleRun can leave the blanks at a right-to-left piece's end
        // out of its quads, though its stops give them room.
        if (tiles && !out.empty() && out.front().rtl) {
            TextOptions line;
            line.letterSpacing = spacingFor(spacing_, run);
            const float room = trailingBlankRoom(piece.text, out, line);
            if (plain.size.w + room / 2 < out.front().x) shaped_[segment].shift = room;
        }
        if (!variant_) shaped_[segment].glyphs = std::move(plain);
        return out;
    }

    float spacingFor(float asked, const TextRun& run) override {
        if (asked == 0) return 0;
        if (!spaces_ || !(probed_ == run.font) || probedSize_ != run.size) {
            const auto width = [&](const TextOptions& o) {
                const std::vector<CaretStop> s = f_.caretStopsFor("nn", run.font, run.size, scale_, o);
                return s.empty() ? 0.0f : s.back().x;
            };
            spaces_ = width(options(false)) != width({});
            probed_ = run.font;
            probedSize_ = run.size;
        }
        return *spaces_ ? asked : 0.0f;
    }

    float tabStep(const TextRun& run) override {
        // A line's first tab ends at the first stop.
        const std::vector<CaretStop> s = f_.caretStopsFor("\t", run.font, run.size, scale_, {});
        return s.empty() ? 0.0f : s.back().x;
    }

    void emit(std::size_t segment, const TextRun& run, const RichPiece& piece, std::uint32_t from, std::uint32_t to,
              float dx, float baseline, std::uint32_t clusterBase, GlyphRun& out) override {
        if (segment >= shaped_.size()) return;
        Shaped& s = shaped_[segment];
        if (!s.glyphs) s.glyphs = shape(piece.text, run, piece.rtl);
        if (!s.glyphs) return;
        const float dy = baseline - f_.metricsFor(run.font, run.size, scale_).ascent;
        const std::vector<std::uint32_t>& clusters = s.glyphs->clusters;
        if (!s.order)
            s.order = std::ranges::is_sorted(clusters)                          ? Order::Rising
                      : std::ranges::is_sorted(clusters, std::ranges::greater{}) ? Order::Falling
                                                                                 : Order::Mixed;
        std::size_t first = 0, last = clusters.size();
        if (s.order != Order::Mixed)
            std::tie(first, last) = glyphsIn(from, to, clusters.size(), s.order == Order::Falling,
                                             [&](std::size_t i) { return clusters[i]; });
        append(*s.glyphs, first, last, from, to, dx + s.shift, dy, clusterBase, std::nullopt, out);
    }

    float ellipsisWidth(const TextRun& run) override {
        const std::vector<CaretStop> s = f_.caretStopsFor(kEllipsis, run.font, run.size, scale_, options(false));
        return s.empty() ? 0.0f : s.back().x;
    }

    void emitEllipsis(const TextRun& run, float x, float baseline, std::uint32_t cluster, GlyphRun& out) override {
        const std::optional<GlyphRun> e = shape(kEllipsis, run, false);
        if (!e) return;
        const float dy = baseline - f_.metricsFor(run.font, run.size, scale_).ascent;
        append(*e, 0, e->dst.size(), 0, static_cast<std::uint32_t>(kEllipsis.size()), x, dy, 0, cluster, out);
    }

private:
    enum class Order { Rising, Falling, Mixed };  // of the clusters, in the order the quads come in
    struct Shaped {
        std::optional<GlyphRun> glyphs;
        std::optional<Order> order;
        float shift = 0;  // from its quads to its stops
    };

    TextOptions options(bool rtl) const {
        TextOptions o;
        o.letterSpacing = spacing_;
        o.direction = rtl ? TextDirection::RightToLeft : TextDirection::LeftToRight;
        o.singleRun = true;
        return o;
    }

    std::optional<GlyphRun> shape(std::string_view text, const TextRun& run, bool rtl) {
        if (!variant_) return f_.shapeFor(text, run.font, run.size, scale_, options(rtl));
        std::optional<GlyphRun> g = f_.shapeVariantFor(text, run.font, run.size, scale_, options(rtl), *variant_);
        if (!g) failed_ = true;
        return g;
    }

    // Makes `all` what RichShaper::stops promises. A provider that leaves out CaretStop::before and
    // rtl has text in one direction, whichever it chose. False, with stops at the ends only, when the
    // provider placed the piece in more than one direction: only as a whole does it cover its glyphs.
    bool oneWay(const RichPiece& piece, const GlyphRun& plain, std::vector<CaretStop>& all) const {
        if (all.empty()) return true;
        const bool known = std::ranges::none_of(all, [](const CaretStop& s) { return std::isnan(s.before); });
        if (!known) {
            // Glyphs come in visual order: text whose first glyph is its last cluster reads right to
            // left. With one cluster (no spacing inside it), descending stops say so.
            const bool rtl = plain.clusters.size() > 1 ? plain.clusters.front() > plain.clusters.back()
                                                       : all.back().x < all.front().x;
            for (CaretStop& s : all) {
                s.before = s.x;
                s.rtl = rtl;
            }
        }
        if (!piece.rtl && !needsBidi(piece.text)) return true;
        const bool rtl = all.front().rtl;
        const float slack = std::max(0.0f, -spacing_) + 1e-3f;  // a negative spacing can pull a stop back
        // One direction starts at the text's edge, and leaves no glyph without room.
        bool same = known || std::fabs(rtl ? all.back().x : all.front().x) <= slack;
        std::vector<std::uint32_t> drawn;
        if (!known) {
            drawn = plain.clusters;
            std::ranges::sort(drawn);
        }
        float right = plain.size.w;
        for (std::size_t j = 0; j < all.size(); ++j) {
            const CaretStop& s = all[j];
            same = same && s.rtl == rtl && s.before == s.x;
            if (j > 0) {
                const float back = rtl ? s.x - all[j - 1].x : all[j - 1].x - s.x;
                same = same && back <= slack && (back < 0 || !std::ranges::binary_search(drawn, all[j - 1].byte));
            }
            right = std::max({right, s.x, s.before});
        }
        if (same) return true;
        all = {{0, 0, 0, false}, {static_cast<std::uint32_t>(piece.text.size()), right, right, false}};
        return false;
    }

    // Appends those of the quads [first, last) whose cluster is in [from, to).
    static void append(const GlyphRun& g, std::size_t first, std::size_t last, std::uint32_t from, std::uint32_t to,
                       float dx, float dy, std::uint32_t clusterBase, std::optional<std::uint32_t> cluster,
                       GlyphRun& out) {
        const std::size_t n = std::min({last, g.dst.size(), g.uv.size(), g.clusters.size()});
        for (std::size_t i = first; i < n; ++i) {
            if (g.clusters[i] < from || g.clusters[i] >= to) continue;
            const Rect& d = g.dst[i];
            out.dst.push_back({d.x + dx, d.y + dy, d.w, d.h});
            out.uv.push_back(g.uv[i]);
            out.pages.push_back(i < g.pages.size() ? g.pages[i] : g.atlas);
            out.clusters.push_back(cluster ? *cluster : clusterBase + g.clusters[i]);
            const bool picture = i < g.colorGlyphs.size() && g.colorGlyphs[i] != 0;
            if (picture) out.colorGlyphs.resize(out.dst.size() - 1);  // those before it, when it is the first
            if (picture || !out.colorGlyphs.empty()) out.colorGlyphs.push_back(picture ? 1 : 0);
            if (out.dst.size() == 1) out.effect = g.effect;
        }
    }

    FontProvider& f_;
    float scale_;
    const GlyphVariant* variant_;
    float spacing_;
    bool failed_ = false;
    std::optional<bool> spaces_;  // whether the provider applies TextOptions::letterSpacing in `probed_`
    FontKey probed_;
    float probedSize_ = 0;
    std::vector<Shaped> shaped_;
};

}  // namespace
}  // namespace detail

GlyphRun FontProvider::shapeRunsFor(std::span<const TextRun> runs, float scale, const TextOptions& opts) {
    detail::ProviderShaper s(*this, scale, opts, nullptr);
    return detail::layoutRuns(runs, scale, opts, s, wordBreaker());
}

std::optional<GlyphRun> FontProvider::shapeRunsVariantFor(std::span<const TextRun> runs, float scale,
                                                          const TextOptions& opts, const GlyphVariant& variant) {
    detail::ProviderShaper s(*this, scale, opts, &variant);
    GlyphRun r = detail::layoutRuns(runs, scale, opts, s, wordBreaker());
    if (s.failed()) return std::nullopt;
    return r;
}

}  // namespace wb
