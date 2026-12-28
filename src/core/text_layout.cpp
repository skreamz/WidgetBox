#include <widgetbox/detail/text_layout.hpp>

#include <algorithm>
#include <cmath>

namespace wb::detail {

char32_t decodeUtf8(std::string_view s, std::size_t& i) {
    constexpr char32_t kBad = 0xFFFD;
    if (i >= s.size()) { ++i; return kBad; }
    const auto b0 = static_cast<unsigned char>(s[i]);
    auto bad = [&]() { ++i; return kBad; };
    if (b0 < 0x80) { ++i; return b0; }
    int n = 0;
    char32_t cp = 0, min = 0;
    if (b0 >= 0xC2 && b0 <= 0xDF) { n = 1; cp = b0 & 0x1Fu; min = 0x80; }
    else if ((b0 & 0xF0) == 0xE0) { n = 2; cp = b0 & 0x0Fu; min = 0x800; }
    else if (b0 >= 0xF0 && b0 <= 0xF4) { n = 3; cp = b0 & 0x07u; min = 0x10000; }
    else return bad();
    if (i + static_cast<std::size_t>(n) >= s.size()) return bad();
    for (int k = 1; k <= n; ++k) {
        const auto b = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
        if ((b & 0xC0) != 0x80) return bad();
        cp = (cp << 6) | (b & 0x3Fu);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return bad();
    i += static_cast<std::size_t>(n) + 1;
    return cp;
}

std::vector<ByteRange> splitParagraphs(std::string_view s) {
    std::vector<ByteRange> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == '\n') {
            std::size_t end = i;
            if (i < s.size() && end > start && s[end - 1] == '\r') --end;
            out.push_back({start, end});
            start = i + 1;
        }
    }
    return out;
}

BidiParagraph readingOrder(std::string_view paragraph, TextDirection direction, bool singleRun) {
    const bool rtl = direction == TextDirection::RightToLeft;
    BidiParagraph p;
    if (!rtl && (singleRun || !needsBidi(paragraph))) return p;
    if (!singleRun) return resolveBidi(paragraph, direction);
    p.base = 1;
    if (!paragraph.empty()) p.runs.push_back({0, static_cast<std::uint32_t>(paragraph.size()), 1});
    return p;
}

float tabAdvance(float pen, float step) {
    if (!std::isfinite(step) || !(step > 0) || !std::isfinite(pen)) return 0;
    return (std::floor(pen / step) + 1) * step - pen;
}

void setTabAdvances(std::span<Cluster> line, float tabStep) {
    if (!std::isfinite(tabStep) || !(tabStep > 0)) return;
    float pen = 0;
    for (auto& c : line) {
        if (c.tab) c.advance = tabAdvance(pen, tabStep);
        pen += c.advance;
    }
}

bool fitsWidth(float w, float maxWidth) { return w <= maxWidth + std::fmin(1e-3f * std::fmax(1.0f, maxWidth), 1.0f / 64); }

namespace {
// The advance of `c` at pen x `pen` from the line start.
float advanceAt(const Cluster& c, float pen, float tabStep) {
    return c.tab && std::isfinite(tabStep) && tabStep > 0 ? tabAdvance(pen, tabStep) : c.advance;
}

float contentWidth(std::span<const Cluster> c, std::size_t first, std::size_t last, float tabStep) {
    float w = 0, content = 0;
    for (std::size_t i = first; i < last; ++i) {
        w += advanceAt(c[i], w, tabStep);
        if (!c[i].space) content = w;
    }
    return content;
}
} // namespace

std::vector<Line> breakLines(std::span<const Cluster> c, float maxWidth, bool wrap, float tabStep) {
    if (c.empty()) return {{0, 0, 0}};
    if (!wrap || std::isnan(maxWidth) || maxWidth == HUGE_VALF)
        return {{0, c.size(), contentWidth(c, 0, c.size(), tabStep)}};
    std::vector<Line> out;
    std::size_t s = 0;
    while (s < c.size()) {
        std::size_t end = s + 1;  // progress guaranteed
        if (!(maxWidth > 0)) {
            // No room: a line at every break opportunity, never inside a word, so the widest
            // line is the widest word (its min-content width).
            // Leading spaces stay with the first word.
            std::size_t i = s;
            while (i < c.size() && c[i].space) ++i;
            while (i < c.size() && !c[i].space) ++i;
            while (i < c.size() && c[i].space) ++i;
            end = std::max(i, s + 1);
        } else {
            float w = 0;
            std::size_t lastBreak = 0;  // index just after the latest space; 0 = none
            end = c.size();
            for (std::size_t i = s; i < c.size(); ++i) {
                const float a = advanceAt(c[i], w, tabStep);
                if (c[i].space) {
                    w += a;
                    lastBreak = i + 1;
                } else if (!fitsWidth(w + a, maxWidth)) {
                    if (lastBreak > s) end = lastBreak;
                    else end = i > s ? i : s + 1;
                    break;
                } else {
                    w += a;
                }
            }
        }
        out.push_back({s, end, contentWidth(c, s, end, tabStep)});
        s = end;
    }
    return out;
}

float trailingBlankRoom(std::string_view text, std::span<const CaretStop> stops, const TextOptions& opts) {
    // A blank can read right to left away from the left edge too: one with a mark, in an override.
    if (opts.singleRun || stops.empty() || stops.back().x != 0) return 0;
    const std::size_t end = stops.size() - 1;
    std::size_t first = end;
    while (first > 0) {
        const CaretStop& s = stops[first - 1];
        if (!s.rtl || (text[s.byte] != ' ' && text[s.byte] != '\t')) break;
        --first;
    }
    if (first == end) return 0;
    // The spacing after the text belongs to its last cluster, whose glyphs are what starts the quads.
    const float spacing = first > 0 && std::isfinite(opts.letterSpacing)
                              ? std::clamp(opts.letterSpacing, -kMaxLetterSpacing, kMaxLetterSpacing)
                              : 0.0f;
    return stops[first].x + spacing;
}

std::size_t elideKeep(std::span<const Cluster> line, float maxWidth, float ellipsisWidth) {
    std::size_t k = 0;
    float w = 0, content = 0;
    if (std::isnan(maxWidth) || maxWidth == HUGE_VALF) {
        k = line.size();
        while (k > 0 && line[k - 1].space) --k;
        return k;
    }
    if (!fitsWidth(ellipsisWidth, maxWidth)) return 0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        w += line[i].advance;
        if (!line[i].space) content = w;
        if (!fitsWidth(content + ellipsisWidth, maxWidth)) break;
        k = i + 1;
    }
    while (k > 0 && line[k - 1].space) --k;
    return k;
}

} // namespace wb::detail
