#include "shaper.hpp"

#include <algorithm>
#include <climits>

#include "widgetbox/detail/text_layout.hpp"

namespace wb::text::detail {
namespace {

struct Run {
    std::size_t begin, end;
};

bool isNeutral(hb_script_t s) {
    return s == HB_SCRIPT_COMMON || s == HB_SCRIPT_INHERITED || s == HB_SCRIPT_UNKNOWN;
}

std::vector<Run> itemize(std::string_view text, std::size_t begin, std::size_t end) {
    std::vector<Run> runs;
    hb_unicode_funcs_t* uf = hb_unicode_funcs_get_default();
    const std::string_view s = text.substr(0, end);  // decoding never crosses `end`
    hb_script_t current = HB_SCRIPT_INVALID;         // INVALID: only neutrals so far
    std::size_t runBegin = begin;
    for (std::size_t i = begin; i < end;) {
        const std::size_t at = i;
        const hb_script_t sc = hb_unicode_script(uf, static_cast<hb_codepoint_t>(wb::detail::decodeUtf8(s, i)));
        if (isNeutral(sc)) continue;
        if (current == HB_SCRIPT_INVALID) {
            current = sc;
        } else if (sc != current) {
            runs.push_back({runBegin, at});
            runBegin = at;
            current = sc;
        }
    }
    if (runBegin < end) runs.push_back({runBegin, end});
    return runs;
}

std::vector<ShapedGlyphPx> shapeWith(Face& face, int chainIndex, std::string_view text, Run r, float px) {
    hb_buffer_t* buf = hb_buffer_create();
    hb_buffer_add_utf8(buf, text.data(), static_cast<int>(text.size()), static_cast<unsigned>(r.begin),
                       static_cast<int>(r.end - r.begin));
    hb_buffer_guess_segment_properties(buf);
    face.setPx(px);
    hb_shape(face.hb(), buf, nullptr, 0);
    unsigned n = 0;
    const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &n);
    const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
    std::vector<ShapedGlyphPx> out;
    out.reserve(n);
    for (unsigned k = 0; k < n; ++k) {
        out.push_back({chainIndex, info[k].codepoint, info[k].cluster, static_cast<float>(pos[k].x_advance) / 64.0f,
                       static_cast<float>(pos[k].x_offset) / 64.0f, -static_cast<float>(pos[k].y_offset) / 64.0f});
    }
    hb_buffer_destroy(buf);
    return out;
}

std::size_t countNotdef(const std::vector<ShapedGlyphPx>& g) {
    return static_cast<std::size_t>(std::ranges::count(g, 0u, &ShapedGlyphPx::glyph));
}

std::vector<ShapedGlyphPx> shapeItem(std::span<Face* const> chain, std::size_t i, std::string_view text, Run r,
                                     float px) {
    std::vector<ShapedGlyphPx> glyphs = shapeWith(*chain[i], static_cast<int>(i), text, r, px);
    if (i + 1 >= chain.size() || countNotdef(glyphs) == 0) return glyphs;

    std::vector<ShapedGlyphPx> out;
    out.reserve(glyphs.size());
    for (std::size_t k = 0; k < glyphs.size();) {
        if (glyphs[k].glyph != 0) {
            out.push_back(glyphs[k++]);
            continue;
        }
        // A maximal group [k, g) of consecutive .notdef glyphs (output order).
        std::size_t g = k;
        std::uint32_t subBegin = glyphs[k].cluster;
        while (g < glyphs.size() && glyphs[g].glyph == 0) subBegin = std::min(subBegin, glyphs[g++].cluster);
        std::size_t subEnd = r.end;
        for (const auto& x : glyphs)
            if (x.glyph != 0 && x.cluster > subBegin) subEnd = std::min<std::size_t>(subEnd, x.cluster);

        std::vector<ShapedGlyphPx> repl = shapeItem(chain, i + 1, text, {subBegin, subEnd}, px);
        if (countNotdef(repl) < g - k)
            out.insert(out.end(), repl.begin(), repl.end());
        else
            out.insert(out.end(), glyphs.begin() + static_cast<std::ptrdiff_t>(k),
                       glyphs.begin() + static_cast<std::ptrdiff_t>(g));
        k = g;
    }
    return out;
}

}  // namespace

std::vector<ShapedGlyphPx> shapeParagraph(std::span<Face* const> chain, std::string_view text, std::size_t begin,
                                          std::size_t end, float px) {
    end = std::min(end, text.size());
    if (chain.empty() || begin >= end || text.size() > static_cast<std::size_t>(INT_MAX)) return {};
    std::vector<ShapedGlyphPx> out;
    for (Run r : itemize(text, begin, end)) {
        auto g = shapeItem(chain, 0, text, r, px);
        out.insert(out.end(), g.begin(), g.end());
    }
    return out;
}

}  // namespace wb::text::detail
