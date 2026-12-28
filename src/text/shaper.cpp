#include "shaper.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/detail/text_layout.hpp"

namespace wb::text::detail {
namespace {

struct Range {
    std::size_t begin, end;
};

struct Run {
    Range range;
    hb_script_t script;  // the run's strong script, or Common when it has none
    bool rtl;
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

// Appends the script runs of text[begin, end), which is of one level. Neutrals (Common, Unknown) join
// the preceding run. Combining marks (Inherited script, or general category M of any script, e.g.
// Hebrew points) always stay with what precedes them, so a base and its marks are never split
// across runs. Leading neutrals join the first strong run. A range with no strong character at
// all is one Common run.
void itemize(std::string_view text, std::size_t begin, std::size_t end, bool rtl, std::vector<Run>& runs) {
    hb_unicode_funcs_t* uf = hb_unicode_funcs_get_default();
    const std::string_view s = text.substr(0, end);  // decoding never crosses `end`
    hb_script_t current = HB_SCRIPT_INVALID;         // INVALID: only neutrals so far
    std::size_t runBegin = begin;
    for (std::size_t i = begin; i < end;) {
        const std::size_t at = i;
        const auto cp = static_cast<hb_codepoint_t>(wb::detail::decodeUtf8(s, i));
        const hb_script_t sc = hb_unicode_script(uf, cp);
        if (sc == HB_SCRIPT_INHERITED || isMark(uf, cp) || isNeutral(sc)) continue;
        if (current != HB_SCRIPT_INVALID && sc != current) {
            runs.push_back({{runBegin, at}, current, rtl});
            runBegin = at;
        }
        current = sc;
    }
    if (runBegin < end)
        runs.push_back({{runBegin, end}, current == HB_SCRIPT_INVALID ? HB_SCRIPT_COMMON : current, rtl});
}

constexpr char32_t kJoiner = 0x200D, kKeycap = 0x20E3, kAsPlain = 0xFE0E, kAsPicture = 0xFE0F;

bool canBeEmoji(char32_t cp) { return wb::detail::emojiKind(cp) != wb::detail::EmojiKind::None; }

// Whether a character of `s` may want colour, for the many texts without one: one pass over the bytes that
// decodes only what starts as an emoji, a selector, a joiner or a keycap can.
bool mayWantColor(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto b = static_cast<unsigned char>(s[i]);
        if (b != 0xE2 && b != 0xEF && b != 0xF0) {
            ++i;
            continue;
        }
        const char32_t cp = wb::detail::decodeUtf8(s, i);
        if (cp == kAsPicture || cp == kKeycap || wb::detail::emojiKind(cp) == wb::detail::EmojiKind::Emoji) return true;
        if (cp == kJoiner && i < s.size()) {
            std::size_t next = i;
            if (canBeEmoji(wb::detail::decodeUtf8(s, next))) return true;
        }
    }
    return false;
}

// What a face must give for a cluster to come from it, beside all of its glyphs.
enum class Need : std::uint8_t {
    Any,
    Plain,     // no picture for a character that can be an emoji (a digit does not count)
    Picture,   // one picture and nothing else
    Pictures,  // pictures and nothing else
};
struct Stage {
    std::size_t face;  // in the chain
    Need need;
};

// The faces of a chain in the order they are tried.
struct FaceOrder {
    std::vector<Stage> plain;        // for plain text: every face
    std::vector<std::size_t> color;  // for emoji in colour: the faces with pictures

    explicit FaceOrder(std::span<Face* const> chain) {
        plain.reserve(chain.size());
        for (std::size_t k = 0; k < chain.size(); ++k) {
            if (chain[k]->color()) color.push_back(k);
            if (!chain[k]->isEmojiFont()) plain.push_back({k, chain[k]->color() ? Need::Plain : Need::Any});
        }
        for (const std::size_t k : color) plain.push_back({k, Need::Any});
    }
};

class RunShaper {
public:
    // With `emoji` the run may have characters that want colour.
    RunShaper(std::span<Face* const> chain, const FaceOrder& order, bool emoji, std::string_view text, Run run,
              float px)
        : chain_(chain), order_(order), emoji_(emoji), text_(text), px_(px), run_(run.range) {
        // Script and direction come from the itemizer, never guessed. The direction is the level's even
        // where the script reads the other way: HarfBuzz then lays the letters out backwards, and
        // mirrors brackets in every right-to-left run. Only the language is guessed (the default
        // language). Every sub-range reshaped with a fallback face uses these same properties.
        hb_buffer_t* buf = hb_buffer_create();
        hb_buffer_set_script(buf, run.script);
        hb_buffer_set_direction(buf, run.rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        hb_buffer_guess_segment_properties(buf);
        hb_buffer_get_segment_properties(buf, &props_);
        hb_buffer_destroy(buf);
    }

    std::vector<ShapedGlyphPx> shape() { return emoji_ ? shapeMixed() : shapePlain(run_); }

private:
    // Characters that stand together: plain text still to be shaped, or glyphs of a colour font.
    struct Piece {
        Range range;
        bool plain;
        std::vector<ShapedGlyphPx> glyphs{};
    };

    std::vector<ShapedGlyphPx> shapePlain(Range r) { return fillGaps(shapeWith(order_.plain[0], r), r, 0); }

    // First the characters that a colour font has, then the plain text between them, each stretch whole.
    std::vector<ShapedGlyphPx> shapeMixed() {
        const std::string_view s = text_.substr(0, run_.end);
        std::vector<Piece> pieces;  // logical order
        Range wanted{run_.begin, run_.begin};
        const auto flush = [&] {
            if (wanted.begin < wanted.end) fromColorFonts(wanted, 0, pieces);
        };
        for (std::size_t i = run_.begin; i < run_.end;) {
            const std::size_t end = wb::detail::nextGrapheme(s, i);
            if (wantsColor(s.substr(i, end - i))) {
                wanted.end = end;
            } else {
                flush();
                addPlain({i, end}, pieces);
                wanted = {end, end};
            }
            i = end;
        }
        flush();
        if (HB_DIRECTION_IS_BACKWARD(props_.direction)) std::ranges::reverse(pieces);
        std::vector<ShapedGlyphPx> out;
        for (const Piece& p : pieces) append(out, p.plain ? shapePlain(p.range) : p.glyphs);
        return out;
    }

    static void append(std::vector<ShapedGlyphPx>& to, const std::vector<ShapedGlyphPx>& glyphs) {
        to.insert(to.end(), glyphs.begin(), glyphs.end());
    }

    static void addPlain(Range r, std::vector<Piece>& out) {
        if (!out.empty() && out.back().plain) out.back().range.end = r.end;
        else out.push_back({r, true});
    }

    // `r`, characters that all want colour: each from the first colour face, from the `f`th on, that has it as
    // one picture, the others by fromParts.
    void fromColorFonts(Range r, std::size_t f, std::vector<Piece>& out) {
        if (f == order_.color.size()) {
            const std::string_view s = text_.substr(0, r.end);
            for (std::size_t i = r.begin; i < r.end;) {
                const std::size_t end = wb::detail::nextGrapheme(s, i);
                fromParts({i, end}, out);
                i = end;
            }
            return;
        }
        const std::vector<ShapedGlyphPx> glyphs = shapeWith({order_.color[f], Need::Picture}, r);
        const std::vector<Span> spans = spansOf(glyphs, r);
        // `out` may get more than one piece for a span: where each glyph goes is known by its cluster.
        std::vector<std::size_t> pieceOf(spans.size(), SIZE_MAX);
        for (std::size_t i = 0; i < spans.size(); ++i) {
            if (spans[i].bad) {
                fromColorFonts(spans[i].range, f + 1, out);
                continue;
            }
            pieceOf[i] = out.size();
            out.push_back({spans[i].range, false});
        }
        for (const ShapedGlyphPx& g : glyphs) {
            const std::size_t p = pieceOf[spanAt(spans, g.cluster)];
            if (p != SIZE_MAX) out[p].glyphs.push_back(g);
        }
    }

    // `r`, a character that no face has as one picture: in as few parts as a colour font has pictures for, or
    // as plain text when none has any.
    void fromParts(Range r, std::vector<Piece>& out) {
        const std::string_view s = text_.substr(0, r.end);
        const auto end = [&](std::size_t i, bool joined) {
            // The next emoji: any, or only one after a joiner.
            char32_t before = wb::detail::decodeUtf8(s, i);
            while (i < r.end) {
                std::size_t next = i;
                const char32_t cp = wb::detail::decodeUtf8(s, next);
                if (canBeEmoji(cp) && (!joined || before == kJoiner)) break;
                before = cp;
                i = next;
            }
            return i;
        };
        std::vector<Piece> parts;
        bool color = false;
        const auto add = [&](Range part, Need need) {
            for (const std::size_t f : order_.color) {
                std::vector<ShapedGlyphPx> glyphs = shapeWith({f, need}, part);
                if (glyphs.empty() || std::ranges::any_of(glyphs, &isMissing)) continue;
                parts.push_back({part, false, std::move(glyphs)});
                return color = true;
            }
            return false;
        };
        // One code point and its selector was tried already. A keycap is not divided: its digit would be the
        // emoji font's on its own.
        const bool keycap = static_cast<unsigned char>(s[r.begin]) < 0x80;
        if ((keycap || end(r.begin, false) < r.end) && !add(r, Need::Pictures) && !keycap)
            for (std::size_t i = r.begin; i < r.end;) {
                const std::size_t next = end(i, true);
                if (add({i, next}, Need::Pictures)) {
                    i = next;
                    continue;
                }
                while (i < next) {
                    const std::size_t one = end(i, false);
                    if (!add({i, one}, Need::Picture)) parts.push_back({{i, one}, true});
                    i = one;
                }
            }
        if (!color) return addPlain(r, out);
        for (Piece& p : parts) {
            if (p.plain) p.glyphs = shapePlain(p.range);
            p.plain = false;
            // Still one character.
            for (ShapedGlyphPx& g : p.glyphs) g.cluster = static_cast<std::uint32_t>(r.begin);
            out.push_back(std::move(p));
        }
    }

    static bool isMissing(const ShapedGlyphPx& g) { return g.glyph == 0; }

    // `r` in one face. The glyphs of a cluster that lacks what the stage needs are all 0.
    std::vector<ShapedGlyphPx> shapeWith(Stage stage, Range r) {
        const std::size_t k = stage.face;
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
        if (face.color()) checkPictures(face, stage.need, out, r);
        return out;
    }

    // Whether `cp` shows something in any font that has it. A variation selector is a mark, and a private
    // use character may be a blank of the font's own.
    static bool isVisible(hb_codepoint_t cp) {
        // The Hangul fillers and the empty Braille pattern.
        if (cp == 0x115F || cp == 0x1160 || cp == 0x3164 || cp == 0xFFA0 || cp == 0x2800) return false;
        hb_unicode_funcs_t* uf = hb_unicode_funcs_get_default();
        switch (hb_unicode_general_category(uf, cp)) {
        case HB_UNICODE_GENERAL_CATEGORY_CONTROL:
        case HB_UNICODE_GENERAL_CATEGORY_FORMAT:
        case HB_UNICODE_GENERAL_CATEGORY_UNASSIGNED:
        case HB_UNICODE_GENERAL_CATEGORY_PRIVATE_USE:
        case HB_UNICODE_GENERAL_CATEGORY_SURROGATE:
        case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
        case HB_UNICODE_GENERAL_CATEGORY_LINE_SEPARATOR:
        case HB_UNICODE_GENERAL_CATEGORY_PARAGRAPH_SEPARATOR:
        case HB_UNICODE_GENERAL_CATEGORY_SPACE_SEPARATOR: return false;
        default: return true;
        }
    }

    // The glyphs of a colour font. One whose picture cannot be made is missing in this face, and so is a
    // cluster of a visible character that shows nothing: its colour data may be of a kind that is not
    // drawn (an SVG table). A picture is not emboldened, so its advance is the font's own.
    void checkPictures(Face& face, Need need, std::vector<ShapedGlyphPx>& glyphs, Range r) {
        ColorGlyphs& color = *face.color();
        float bold = 0;
        hb_font_get_synthetic_bold(face.hb(), &bold, nullptr, nullptr);
        int scale = 0;
        hb_font_get_scale(face.hb(), &scale, nullptr);
        const float wider = std::round(static_cast<float>(scale) * bold) / 64.0f;
        const std::string_view s = text_.substr(0, r.end);
        for (std::size_t i = 0; i < glyphs.size();) {
            std::size_t end = i;
            bool ink = false, outlines = false;
            int pictures = 0;
            for (; end < glyphs.size() && glyphs[end].cluster == glyphs[i].cluster; ++end) {
                ShapedGlyphPx& g = glyphs[end];
                if (g.glyph == 0) {
                    ink = outlines = true;
                    continue;
                }
                const GlyphKind kind = color.kind(g.glyph, px_);
                ink = ink || kind != GlyphKind::Blank;
                if (kind == GlyphKind::Broken) g.glyph = 0;
                if (isPicture(kind)) {
                    ++pictures;
                    if (g.advance != 0) g.advance -= wider;
                } else if (kind != GlyphKind::Blank) {
                    outlines = true;
                }
            }
            std::size_t at = glyphs[i].cluster;
            const char32_t cp = wb::detail::decodeUtf8(s, at);
            bool good = ink || !isVisible(static_cast<hb_codepoint_t>(cp));
            if (need == Need::Plain) good = good && (pictures == 0 || !prefersPlain(cp));
            if (need == Need::Picture) good = pictures == 1 && !outlines;
            if (need == Need::Pictures) good = pictures > 0 && !outlines;
            if (!good)
                for (std::size_t k = i; k < end; ++k) glyphs[k].glyph = 0;
            i = end;
        }
    }

    static bool isPicture(GlyphKind kind) { return kind == GlyphKind::Vector || kind == GlyphKind::Bitmap; }

    // Whether `cp`, in plain text, is better without colour. A font of coloured letters keeps its digits.
    static bool prefersPlain(char32_t cp) { return cp >= 0x80 && canBeEmoji(cp); }

    // Whether the face draws `cp` by itself, as the stage needs it.
    bool covers(Stage stage, hb_codepoint_t cp) const {
        Face& face = *chain_[stage.face];
        hb_codepoint_t gid = 0;
        if (!hb_font_get_nominal_glyph(face.hb(), cp, &gid) || gid == 0) return false;
        ColorGlyphs* const color = face.color();
        if (!color) return true;
        const GlyphKind kind = color->kind(gid, px_);
        if (stage.need == Need::Plain && isPicture(kind) && prefersPlain(cp)) return false;
        return kind != GlyphKind::Broken && (kind != GlyphKind::Blank || !isVisible(cp));
    }

    // `r` (whose clusters start at `starts`), plain text, shaped at stage k or, failing that, at those
    // after it. Below the last one no face covers these clusters whole: see byBase.
    std::vector<ShapedGlyphPx> resolve(Range r, const std::vector<std::uint32_t>& starts, std::size_t k) {
        if (k >= order_.plain.size()) return byBase(r, starts);
        return fillGaps(shapeWith(order_.plain[k], r), r, k);
    }

    // Each cluster goes to the first face that covers its base (first) code point, so a mark that
    // face lacks shows as that face's .notdef. A base no face covers stays with the primary, so it
    // shows the primary's .notdef. Consecutive clusters with the same face are shaped together.
    std::vector<ShapedGlyphPx> byBase(Range r, const std::vector<std::uint32_t>& starts) {
        const std::string_view s = text_.substr(0, r.end);
        std::vector<std::pair<std::size_t, Range>> pieces;  // (face, range) in logical order
        for (std::size_t c = 0; c < starts.size(); ++c) {
            std::size_t i = starts[c];
            const auto cp = static_cast<hb_codepoint_t>(wb::detail::decodeUtf8(s, i));
            std::size_t face = order_.plain[0].face;
            for (const Stage& stage : order_.plain) {
                if (covers(stage, cp)) {
                    face = stage.face;
                    break;
                }
            }
            const std::size_t end = c + 1 < starts.size() ? starts[c + 1] : r.end;
            if (!pieces.empty() && pieces.back().first == face)
                pieces.back().second.end = end;
            else
                pieces.push_back({face, {starts[c], end}});
        }
        if (HB_DIRECTION_IS_BACKWARD(props_.direction)) std::ranges::reverse(pieces);
        std::vector<ShapedGlyphPx> out;
        for (const auto& [face, range] : pieces) append(out, shapeWith({face, Need::Any}, range));
        return out;
    }

    // Neighbouring clusters that are all missing (one of their glyphs is), or all there.
    struct Span {
        Range range;
        bool bad;
        std::vector<std::uint32_t> starts;  // of the clusters
    };
    // The clusters of `r`, shaped to `glyphs`, in logical order.
    static std::vector<Span> spansOf(const std::vector<ShapedGlyphPx>& glyphs, Range r) {
        struct ClusterInfo {
            std::uint32_t start;
            bool bad;
        };
        std::vector<ClusterInfo> clusters;
        clusters.reserve(glyphs.size());
        for (const auto& g : glyphs) {
            if (!clusters.empty() && clusters.back().start == g.cluster)
                clusters.back().bad = clusters.back().bad || isMissing(g);
            else
                clusters.push_back({g.cluster, isMissing(g)});
        }
        std::ranges::sort(clusters, {}, &ClusterInfo::start);
        std::vector<Span> spans;
        for (const auto& c : clusters) {
            if (spans.empty() || spans.back().bad != c.bad) {
                if (!spans.empty()) spans.back().range.end = c.start;
                spans.push_back({{c.start, r.end}, c.bad, {}});
            }
            spans.back().starts.push_back(c.start);
        }
        return spans;
    }
    // The span of the cluster that starts at `byte`.
    static std::size_t spanAt(const std::vector<Span>& spans, std::uint32_t byte) {
        const auto after =
            std::ranges::upper_bound(spans, std::size_t{byte}, {}, [](const Span& s) { return s.range.begin; });
        return static_cast<std::size_t>(after - spans.begin()) - 1;
    }

    // Replaces each maximal span of clusters that contain a .notdef (whole clusters: a base and
    // its marks, as HarfBuzz merges them) with that span resolved by the stages after k. Each
    // cluster therefore comes from exactly one face, and no glyph is emitted twice.
    std::vector<ShapedGlyphPx> fillGaps(std::vector<ShapedGlyphPx> glyphs, Range r, std::size_t k) {
        if (std::ranges::none_of(glyphs, &isMissing)) return glyphs;
        const std::vector<Span> spans = spansOf(glyphs, r);
        std::vector<bool> emitted(spans.size(), false);
        std::vector<ShapedGlyphPx> out;
        out.reserve(glyphs.size());
        for (const auto& g : glyphs) {
            const std::size_t s = spanAt(spans, g.cluster);
            if (!spans[s].bad) {
                out.push_back(g);
                continue;
            }
            if (emitted[s]) continue;
            emitted[s] = true;
            append(out, resolve(spans[s].range, spans[s].starts, k + 1));
        }
        return out;
    }

    std::span<Face* const> chain_;
    const FaceOrder& order_;
    bool emoji_;
    std::string_view text_;
    float px_;
    Range run_;
    hb_segment_properties_t props_{};
};

// The first face with a space, those that are no emoji fonts before the others, or null.
Face* faceWithSpace(std::span<Face* const> chain, std::size_t& index, hb_codepoint_t& gid) {
    for (const bool emoji : {false, true})
        for (index = 0; index < chain.size(); ++index)
            if (chain[index]->isEmojiFont() == emoji && hb_font_get_nominal_glyph(chain[index]->hb(), ' ', &gid))
                return chain[index];
    return nullptr;
}

// The first face, trying `preferred` and then faceWithSpace, that has a space glyph. `g`
// becomes that face's space glyph with a zero advance (a tab's is set by applyTabStops).
// Returns false if no face has one.
bool spaceGlyph(std::span<Face* const> chain, int preferred, ShapedGlyphPx& g) {
    auto k = static_cast<std::size_t>(preferred);
    hb_codepoint_t gid = 0;
    if (!hb_font_get_nominal_glyph(chain[k]->hb(), ' ', &gid) && !faceWithSpace(chain, k, gid)) return false;
    g = {static_cast<int>(k), gid, g.cluster, 0.0f, 0.0f, 0.0f, g.rtl};
    return true;
}

// Fonts map control characters (Cc) to .notdef, which would draw a box. Every glyph of a control
// cluster becomes a zero-advance space glyph, which has no quad. Returns the index (into the
// result) of each tab cluster's first glyph, which applyTabStops gives the tab's advance.
std::vector<std::size_t> blankControls(std::span<Face* const> chain, std::string_view text,
                                       std::vector<ShapedGlyphPx>& glyphs) {
    std::vector<ShapedGlyphPx> out;
    std::vector<std::size_t> tabs;
    out.reserve(glyphs.size());
    std::uint32_t lastTab = UINT32_MAX;
    for (auto g : glyphs) {
        std::size_t i = g.cluster;
        const char32_t cp = wb::detail::decodeUtf8(text, i);
        if (wb::detail::isControl(cp)) {
            if (!spaceGlyph(chain, g.chainIndex, g)) continue;  // no face has a space: drop it
            if (cp == U'\t' && g.cluster != lastTab) {
                lastTab = g.cluster;
                tabs.push_back(out.size());
            }
        }
        out.push_back(g);
    }
    glyphs = std::move(out);
    return tabs;
}

// Gives each tab glyph the advance to the next tab stop after its pen x. The pen is measured in
// logical (byte) order from the start of the paragraph. Rule L1 gives a tab the paragraph's level,
// so all the text before it, and nothing else, stands between it and the edge the line starts at.
void applyTabStops(std::span<Face* const> chain, float px, std::vector<ShapedGlyphPx>& glyphs,
                   const std::vector<std::size_t>& tabs) {
    if (tabs.empty()) return;
    const float step = tabStepPx(chain, px);
    std::vector<bool> isTab(glyphs.size(), false);
    for (std::size_t t : tabs) isTab[t] = true;
    std::vector<std::size_t> order(glyphs.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::ranges::stable_sort(order, {}, [&](std::size_t i) { return glyphs[i].cluster; });
    float pen = 0;
    for (std::size_t i : order) {
        if (isTab[i]) glyphs[i].advance = wb::detail::tabAdvance(pen, step);
        pen += glyphs[i].advance;
    }
}

// Calls each(cluster, rtl) for the clusters that start in [from, to), left to right as one line.
template <class Fn>
void eachInOrder(const std::vector<ShapedParagraph::Cluster>& clusters, const wb::detail::BidiParagraph& levels,
                 std::string_view paragraph, std::size_t from, std::size_t to, Fn&& each) {
    const std::vector<wb::detail::BidiRun> runs = wb::detail::visualRuns(
        levels, paragraph, static_cast<std::uint32_t>(from), static_cast<std::uint32_t>(to));
    for (const wb::detail::BidiRun& r : runs) {
        const auto first = std::ranges::lower_bound(clusters, r.begin, {}, &ShapedParagraph::Cluster::byte);
        const auto last = std::ranges::lower_bound(clusters, r.end, {}, &ShapedParagraph::Cluster::byte);
        if (r.level & 1)
            for (auto it = last; it != first;) each(*--it, true);
        else
            for (auto it = first; it != last; ++it) each(*it, false);
    }
}

}  // namespace

ShapedParagraph shapeParagraph(std::span<Face* const> chain, std::string_view text, std::size_t begin,
                               std::size_t end, float px, ReadingOrder order) {
    ShapedParagraph p;
    p.rtl = order.direction == TextDirection::RightToLeft;
    end = std::min(end, text.size());
    if (chain.empty() || begin >= end || text.size() > static_cast<std::size_t>(INT_MAX)) return p;
    const std::string_view paragraph = text.substr(begin, end - begin);
    std::vector<Run> runs;
    p.levels = wb::detail::readingOrder(paragraph, order.direction, order.singleRun);
    p.rtl = p.levels.base == 1;
    if (p.levels.runs.empty()) itemize(text, begin, end, false, runs);
    for (const wb::detail::BidiRun& r : p.levels.runs)
        itemize(text, begin + r.begin, begin + r.end, (r.level & 1) != 0, runs);
    const FaceOrder faces(chain);
    const bool emoji = !faces.color.empty() && mayWantColor(paragraph);
    for (const Run& r : runs) {
        const auto g = RunShaper(chain, faces, emoji, text, r, px).shape();
        p.glyphs.insert(p.glyphs.end(), g.begin(), g.end());
    }
    const auto tabs = blankControls(chain, text, p.glyphs);
    applyTabStops(chain, px, p.glyphs, tabs);
    if (p.levels.runs.empty()) return p;

    // From the order of the text's runs to that of the line. A cluster's glyphs are contiguous.
    std::vector<ShapedParagraph::Cluster> clusters;
    for (std::size_t i = 0; i < p.glyphs.size(); ++i) {
        const std::uint32_t byte = p.glyphs[i].cluster - static_cast<std::uint32_t>(begin);
        if (clusters.empty() || clusters.back().byte != byte)
            clusters.push_back({byte, static_cast<std::uint32_t>(i), 0});
        ++clusters.back().glyphCount;
    }
    std::ranges::sort(clusters, {}, &ShapedParagraph::Cluster::byte);
    std::vector<ShapedGlyphPx> shown;
    shown.reserve(p.glyphs.size());
    p.clusters.reserve(clusters.size());
    eachInOrder(clusters, p.levels, paragraph, 0, paragraph.size(),
                [&](const ShapedParagraph::Cluster& c, bool rtl) {
                    p.clusters.push_back({c.byte, static_cast<std::uint32_t>(shown.size()), c.glyphCount});
                    for (std::uint32_t k = 0; k < c.glyphCount; ++k) {
                        shown.push_back(p.glyphs[c.firstGlyph + k]);
                        shown.back().rtl = rtl;
                    }
                });
    std::ranges::sort(p.clusters, {}, &ShapedParagraph::Cluster::byte);
    p.glyphs = std::move(shown);
    return p;
}

void lineOrder(const ShapedParagraph& p, std::string_view paragraph, std::size_t from, std::size_t to,
               std::vector<std::size_t>& out) {
    out.clear();
    eachInOrder(p.clusters, p.levels, paragraph, from, to, [&](const ShapedParagraph::Cluster& c, bool) {
        for (std::uint32_t k = 0; k < c.glyphCount; ++k) out.push_back(std::size_t{c.firstGlyph} + k);
    });
}

void spaceTabs(ShapedParagraph& p, std::string_view text, float spacing, float step) {
    if (spacing == 0 || text.find('\t') == std::string_view::npos) return;
    std::vector<std::size_t> order(p.glyphs.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::ranges::stable_sort(order, {}, [&](std::size_t i) { return p.glyphs[i].cluster; });
    // Summed as layoutText does, so that both find the same stop.
    std::vector<wb::detail::Cluster> line;
    std::vector<std::size_t> firstGlyph;
    for (const std::size_t i : order) {
        const ShapedGlyphPx& g = p.glyphs[i];
        if (line.empty() || line.back().byte != g.cluster) {
            line.push_back({g.cluster, 0, false, text[g.cluster] == '\t'});
            firstGlyph.push_back(i);
        }
        line.back().advance += g.advance;
    }
    std::vector<float> shaped(line.size());
    for (std::size_t c = 0; c < line.size(); ++c) {
        shaped[c] = line[c].advance;
        if (!line[c].tab && shaped[c] != 0) line[c].advance += spacing;
    }
    wb::detail::setTabAdvances(line, step);
    for (std::size_t c = 0; c < line.size(); ++c)
        if (line[c].tab) p.glyphs[firstGlyph[c]].advance += line[c].advance - shaped[c];
}

std::vector<float> spacedPens(const ShapedParagraph& p, std::string_view text, float spacing) {
    std::vector<float> pens;
    pens.reserve(p.glyphs.size());
    float pen = 0;
    std::uint32_t prev = UINT32_MAX;  // the last cluster with width
    for (std::size_t i = 0; i < p.glyphs.size();) {
        const std::uint32_t c = p.glyphs[i].cluster;
        std::size_t end = i;
        float own = 0;
        for (; end < p.glyphs.size() && p.glyphs[end].cluster == c; ++end) own += p.glyphs[end].advance;
        if (own != 0 || text[c] == '\t') {
            if (prev != UINT32_MAX && spacedApart(text[prev] == '\t', text[c] == '\t', p.rtl)) pen += spacing;
            prev = c;
        }
        for (; i < end; ++i) {
            pens.push_back(pen);
            pen += p.glyphs[i].advance;
        }
    }
    return pens;
}

float tabStepPx(std::span<Face* const> chain, float px) {
    std::size_t k = 0;
    hb_codepoint_t gid = 0;
    Face* const face = faceWithSpace(chain, k, gid);
    if (!face) return 0;
    face->setPx(px);
    return 4 * static_cast<float>(hb_font_get_glyph_h_advance(face->hb(), gid)) / 64.0f;
}

std::size_t primaryFace(std::span<Face* const> chain) {
    const auto it = std::ranges::find_if(chain, [](const Face* f) { return !f->isEmojiFont(); });
    return it == chain.end() ? 0 : static_cast<std::size_t>(it - chain.begin());
}

bool wantsColor(std::string_view character) {
    std::size_t i = 0;
    const char32_t first = wb::detail::decodeUtf8(character, i);
    if (!canBeEmoji(first)) return false;
    if (first < 0x80) {
        if (i == character.size()) return false;
        char32_t next = wb::detail::decodeUtf8(character, i);
        if (next == kAsPicture && i < character.size()) next = wb::detail::decodeUtf8(character, i);
        return next == kKeycap;
    }
    // A selector counts right after what can be an emoji. A joined sequence is in colour whatever its parts ask.
    bool color = wb::detail::emojiKind(first) == wb::detail::EmojiKind::Emoji, plain = false;
    for (char32_t before = first; i < character.size();) {
        const char32_t cp = wb::detail::decodeUtf8(character, i);
        const bool emoji = canBeEmoji(cp);
        if (emoji && before == kJoiner) return true;
        if (cp == kAsPicture && canBeEmoji(before) && !plain) return true;
        plain = plain || (cp == kAsPlain && canBeEmoji(before));
        color = color || emoji;  // a skin tone
        before = cp;
    }
    return color && !plain;
}

}  // namespace wb::text::detail
