#include "shaper.hpp"

#include <algorithm>
#include <climits>

#include "widgetbox/detail/text_layout.hpp"

namespace wb::text::detail {
namespace {

struct Range {
    std::size_t begin, end;
};

bool isNeutral(hb_script_t s) {
    return s == HB_SCRIPT_COMMON || s == HB_SCRIPT_INHERITED || s == HB_SCRIPT_UNKNOWN;
}

bool isMark(hb_unicode_funcs_t* uf, hb_codepoint_t cp) {
    switch (hb_unicode_general_category(uf, cp)) {
    case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK: return true;
    default: return false;
    }
}

bool isRtl(hb_script_t s) { return hb_script_get_horizontal_direction(s) == HB_DIRECTION_RTL; }

// Script runs. Neutrals (Common, Unknown) join the preceding run, except that neutrals between
// an RTL run and a following non-RTL run join the following run, so "a ש b" keeps the space
// before "b" on its side. Combining marks (Inherited script, or general category M of any script,
// e.g. Hebrew points) always stay with what precedes them, so a base and its marks are never split
// across runs. Leading neutrals join the first strong run.
std::vector<Range> itemize(std::string_view text, std::size_t begin, std::size_t end) {
    std::vector<Range> runs;
    hb_unicode_funcs_t* uf = hb_unicode_funcs_get_default();
    const std::string_view s = text.substr(0, end);  // decoding never crosses `end`
    hb_script_t current = HB_SCRIPT_INVALID;         // INVALID: only neutrals so far
    std::size_t runBegin = begin;
    std::size_t neutralBegin = end;                  // start of the trailing Common/Unknown sequence
    for (std::size_t i = begin; i < end;) {
        const std::size_t at = i;
        const auto cp = static_cast<hb_codepoint_t>(wb::detail::decodeUtf8(s, i));
        const hb_script_t sc = hb_unicode_script(uf, cp);
        if (sc == HB_SCRIPT_INHERITED || isMark(uf, cp)) continue;
        if (isNeutral(sc)) {
            if (neutralBegin == end) neutralBegin = at;
            continue;
        }
        if (current == HB_SCRIPT_INVALID) {
            current = sc;
        } else if (sc != current) {
            const std::size_t cut = (isRtl(current) && !isRtl(sc) && neutralBegin != end) ? neutralBegin : at;
            runs.push_back({runBegin, cut});
            runBegin = cut;
            current = sc;
        }
        neutralBegin = end;
    }
    if (runBegin < end) runs.push_back({runBegin, end});
    return runs;
}

class RunShaper {
public:
    RunShaper(std::span<Face* const> chain, std::string_view text, Range run, float px)
        : chain_(chain), text_(text), px_(px) {
        // One set of segment properties per script run, so a sub-range made only of neutrals or
        // marks keeps the run's direction when it is reshaped with a fallback face.
        hb_buffer_t* buf = hb_buffer_create();
        hb_buffer_add_utf8(buf, text_.data(), static_cast<int>(text_.size()), static_cast<unsigned>(run.begin),
                           static_cast<int>(run.end - run.begin));
        hb_buffer_guess_segment_properties(buf);
        hb_buffer_get_segment_properties(buf, &props_);
        hb_buffer_destroy(buf);
    }

    std::vector<ShapedGlyphPx> shape(Range run) { return fillGaps(shapeWith(0, run), run, 0); }

private:
    std::vector<ShapedGlyphPx> shapeWith(std::size_t k, Range r) {
        hb_buffer_t* buf = hb_buffer_create();
        hb_buffer_add_utf8(buf, text_.data(), static_cast<int>(text_.size()), static_cast<unsigned>(r.begin),
                           static_cast<int>(r.end - r.begin));
        hb_buffer_set_segment_properties(buf, &props_);
        Face& face = *chain_[k];
        face.setPx(px_);
        hb_shape(face.hb(), buf, nullptr, 0);
        unsigned n = 0;
        const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &n);
        const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
        std::vector<ShapedGlyphPx> out;
        out.reserve(n);
        for (unsigned g = 0; g < n; ++g) {
            const float dy = pos[g].y_offset == 0 ? 0.0f : -static_cast<float>(pos[g].y_offset) / 64.0f;
            out.push_back({static_cast<int>(k), info[g].codepoint, info[g].cluster,
                           static_cast<float>(pos[g].x_advance) / 64.0f, static_cast<float>(pos[g].x_offset) / 64.0f,
                           dy});
        }
        hb_buffer_destroy(buf);
        return out;
    }

    // `r` shaped with face k or, failing that, with the faces after it. Below the last face the
    // range is shaped with the primary, so uncovered code points show the primary's .notdef.
    std::vector<ShapedGlyphPx> resolve(Range r, std::size_t k) {
        if (k >= chain_.size()) return shapeWith(0, r);
        return fillGaps(shapeWith(k, r), r, k);
    }

    // Replaces each maximal span of clusters that contain a .notdef (whole clusters: a base and
    // its marks, as HarfBuzz merges them) with that span resolved by the faces after k. Each
    // cluster therefore comes from exactly one face, and no glyph is emitted twice.
    std::vector<ShapedGlyphPx> fillGaps(std::vector<ShapedGlyphPx> glyphs, Range r, std::size_t k) {
        if (std::ranges::none_of(glyphs, [](const ShapedGlyphPx& g) { return g.glyph == 0; })) return glyphs;

        struct ClusterInfo {
            std::uint32_t start;
            bool bad;
        };
        std::vector<ClusterInfo> clusters;
        for (const auto& g : glyphs) clusters.push_back({g.cluster, g.glyph == 0});
        std::ranges::sort(clusters, {}, &ClusterInfo::start);
        std::vector<ClusterInfo> merged;
        for (const auto& c : clusters) {
            if (!merged.empty() && merged.back().start == c.start)
                merged.back().bad = merged.back().bad || c.bad;
            else
                merged.push_back(c);
        }
        std::vector<Range> spans;  // logical order, disjoint
        for (std::size_t i = 0; i < merged.size(); ++i) {
            if (!merged[i].bad) continue;
            std::size_t j = i;
            while (j < merged.size() && merged[j].bad) ++j;
            spans.push_back({merged[i].start, j < merged.size() ? merged[j].start : r.end});
            i = j;
        }

        std::vector<bool> emitted(spans.size(), false);
        std::vector<ShapedGlyphPx> out;
        out.reserve(glyphs.size());
        for (const auto& g : glyphs) {
            auto it = std::ranges::upper_bound(spans, std::size_t{g.cluster}, {}, &Range::begin);
            const bool inSpan = it != spans.begin() && g.cluster < std::prev(it)->end;
            if (!inSpan) {
                out.push_back(g);
                continue;
            }
            const auto s = static_cast<std::size_t>(std::prev(it) - spans.begin());
            if (emitted[s]) continue;
            emitted[s] = true;
            const auto repl = resolve(spans[s], k + 1);
            out.insert(out.end(), repl.begin(), repl.end());
        }
        return out;
    }

    std::span<Face* const> chain_;
    std::string_view text_;
    float px_;
    hb_segment_properties_t props_{};
};

}  // namespace

std::vector<ShapedGlyphPx> shapeParagraph(std::span<Face* const> chain, std::string_view text, std::size_t begin,
                                          std::size_t end, float px) {
    end = std::min(end, text.size());
    if (chain.empty() || begin >= end || text.size() > static_cast<std::size_t>(INT_MAX)) return {};
    std::vector<ShapedGlyphPx> out;
    for (Range r : itemize(text, begin, end)) {
        auto g = RunShaper(chain, text, r, px).shape(r);
        out.insert(out.end(), g.begin(), g.end());
    }
    return out;
}

}  // namespace wb::text::detail
