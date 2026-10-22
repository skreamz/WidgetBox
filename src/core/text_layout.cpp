#include <widgetbox/detail/text_layout.hpp>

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

bool fitsWidth(float w, float maxWidth) { return w <= maxWidth + std::fmin(1e-3f * std::fmax(1.0f, maxWidth), 1.0f / 64); }

namespace {
float contentWidth(std::span<const Cluster> c, std::size_t first, std::size_t last) {
    float w = 0, content = 0;
    for (std::size_t i = first; i < last; ++i) {
        w += c[i].advance;
        if (!c[i].space) content = w;
    }
    return content;
}
} // namespace

std::vector<Line> breakLines(std::span<const Cluster> c, float maxWidth, bool wrap) {
    if (c.empty()) return {{0, 0, 0}};
    if (!wrap || std::isnan(maxWidth) || maxWidth == HUGE_VALF)
        return {{0, c.size(), contentWidth(c, 0, c.size())}};
    std::vector<Line> out;
    std::size_t s = 0;
    while (s < c.size()) {
        std::size_t end = s + 1;  // progress guaranteed
        if (maxWidth > 0) {
            float w = 0;
            std::size_t lastBreak = 0;  // index just after the latest space; 0 = none
            end = c.size();
            for (std::size_t i = s; i < c.size(); ++i) {
                if (c[i].space) {
                    w += c[i].advance;
                    lastBreak = i + 1;
                } else if (!fitsWidth(w + c[i].advance, maxWidth)) {
                    if (lastBreak > s) end = lastBreak;
                    else end = i > s ? i : s + 1;
                    break;
                } else {
                    w += c[i].advance;
                }
            }
        }
        out.push_back({s, end, contentWidth(c, s, end)});
        s = end;
    }
    return out;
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
