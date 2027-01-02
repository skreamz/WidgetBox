#include <widgetbox/detail/text_layout.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include <widgetbox/detail/unicode_text.hpp>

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

namespace {
bool isAscii(char c) { return static_cast<unsigned char>(c) < 0x80; }

// Characters that never show, wherever they stand.
bool isInvisible(char32_t cp) {
    return isControl(cp) || isBidiControl(cp) || cp == 0xAD || cp == 0x34F || (cp >= 0x180B && cp <= 0x180F) ||
           (cp >= 0x200B && cp <= 0x200D) || (cp >= 0x2060 && cp <= 0x206F) || (cp >= 0xFE00 && cp <= 0xFE0F) ||
           cp == 0xFEFF || (cp >= 0xE0000 && cp <= 0xE0FFF);
}
}  // namespace

bool isBlank(std::string_view cluster) {
    if (cluster.empty() || (cluster[0] != ' ' && cluster[0] != '\t')) return false;
    for (std::size_t i = 1; i < cluster.size();) {
        const char32_t cp = decodeUtf8(cluster, i);
        if (cp != U' ' && !isInvisible(cp)) return false;
    }
    return true;
}

bool CharacterStarts::at(std::size_t byte) {
    if (byte == 0 || byte >= text_.size()) return true;
    // Between two ASCII characters there is always a boundary, but for CR LF.
    if (isAscii(text_[byte]) && isAscii(text_[byte - 1]) && (text_[byte] != '\n' || text_[byte - 1] != '\r')) {
        start_ = byte;
        return true;
    }
    while (start_ < byte) start_ = nextGrapheme(text_, start_);
    return start_ == byte;
}

void markBreaks(std::span<Cluster> c, std::string_view paragraph, std::uint32_t begin, const WordBreaker* words,
                bool keepKoreanWords) {
    std::vector<std::uint32_t> breaks;
    breaks.reserve(paragraph.size() / 4 + 1);  // about one a word
    LineBreakState state;
    lineBreaks(paragraph, 0, paragraph.size(), state, words, breaks, keepKoreanWords);
    CharacterStarts starts(paragraph);
    std::size_t b = 0;
    for (Cluster& cluster : c) {
        const std::uint32_t at = cluster.byte - begin;
        cluster.joined = !starts.at(at);
        while (b < breaks.size() && breaks[b] < at) ++b;
        cluster.breakBefore = !cluster.joined && b < breaks.size() && breaks[b] == at;
    }
}

void setTabAdvances(std::span<Cluster> line, float tabStep) {
    if (!std::isfinite(tabStep) || !(tabStep > 0)) return;
    float pen = 0;
    for (auto& c : line) {
        if (c.tab) c.advance = tabAdvance(pen, tabStep);
        pen += c.advance;
    }
}

namespace {
// The widest that still fits `maxWidth`: loops over a paragraph work it out once.
float widthLimit(float maxWidth) { return maxWidth + std::fmin(1e-3f * std::fmax(1.0f, maxWidth), 1.0f / 64); }
}  // namespace

bool fitsWidth(float w, float maxWidth) { return w <= widthLimit(maxWidth); }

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
    const float limit = widthLimit(maxWidth);
    std::vector<Line> out;
    std::size_t s = 0;
    while (s < c.size()) {
        std::size_t end = c.size();
        if (!(maxWidth > 0)) {
            // No room: a line at every opportunity but before a blank, which would show nothing.
            bool visible = false;
            for (std::size_t i = s; i < c.size(); ++i) {
                if (visible && c[i].breakBefore && !c[i].space) {
                    end = i;
                    break;
                }
                visible = visible || !c[i].space;
            }
        } else {
            float w = 0;
            std::size_t lastBreak = s, lastCharacter = s;  // the latest place to end the line, `s` for none
            for (std::size_t i = s; i < c.size(); ++i) {
                if (i > s && c[i].breakBefore) lastBreak = i;
                if (i > s && !c[i].joined) lastCharacter = i;
                const float a = advanceAt(c[i], w, tabStep);
                w += a;
                // What has no width makes nothing too wide: it stays with what it follows.
                if (w <= limit || c[i].space || a == 0 || lastCharacter == s) continue;
                end = lastBreak > s ? lastBreak : lastCharacter;
                break;
            }
        }
        out.push_back({s, end, contentWidth(c, s, end, tabStep)});
        s = end;
    }
    return out;
}

std::vector<Line> breakLines(std::span<Cluster> c, std::string_view paragraph, std::uint32_t begin,
                             const WordBreaker* words, float maxWidth, bool wrap, float tabStep, bool keepKoreanWords) {
    if (wrap && !std::isnan(maxWidth) && maxWidth != HUGE_VALF) {
        const float limit = widthLimit(maxWidth);
        bool fits = maxWidth > 0;
        float w = 0;
        for (std::size_t i = 0; i < c.size() && fits; ++i) {
            w += advanceAt(c[i], w, tabStep);
            fits = c[i].space || w <= limit;
        }
        if (!fits) markBreaks(c, paragraph, begin, words, keepKoreanWords);
    }
    return breakLines(std::span<const Cluster>(c), maxWidth, wrap, tabStep);
}

float trailingBlankRoom(std::string_view text, std::span<const CaretStop> stops, const TextOptions& opts) {
    // A blank can read right to left away from the left edge too, in an override.
    if (opts.singleRun || stops.empty() || stops.back().x != 0) return 0;
    const std::size_t end = stops.size() - 1;
    std::size_t first = end;
    while (first > 0) {
        const CaretStop& s = stops[first - 1];
        if (!s.rtl || !isBlank(text.substr(s.byte, stops[first].byte - s.byte))) break;
        --first;
    }
    if (first == end) return 0;
    // The spacing after the text belongs to its last cluster with width, whose glyphs are what starts the
    // quads.
    bool any = false;
    for (std::size_t i = first; i > 0 && !any; --i) any = stops[i - 1].x != stops[i].before;
    const float spacing = any && std::isfinite(opts.letterSpacing)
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
    while (k > 0 && k < line.size() && line[k].joined) --k;
    while (k > 0 && line[k - 1].space) --k;
    return k;
}

std::size_t elideKeep(std::span<Cluster> line, std::string_view paragraph, std::uint32_t begin, float maxWidth,
                      float ellipsisWidth) {
    if (!line.empty()) {
        CharacterStarts starts(paragraph, line.front().byte - begin);
        for (Cluster& c : line) c.joined = !starts.at(c.byte - begin);
    }
    return elideKeep(std::span<const Cluster>(line), maxWidth, ellipsisWidth);
}

} // namespace wb::detail
