// Word classes and the tailored UAX #14 subset (see text_segment.hpp).
#include "text_segment.hpp"

#include <algorithm>
#include <cstdint>

#include "widgetbox/detail/text_layout.hpp"

namespace wb::detail {

namespace {

bool isBlank(char32_t cp) { return cp == U' ' || cp == U'\t'; }

// Ideographs, kana, Hangul syllables and fullwidth forms: a break is allowed on either side.
bool isWide(char32_t cp) {
    return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x20000 && cp <= 0x3FFFF);
}

// Never at the start of a row.
bool isCloser(char32_t cp) {
    switch (cp) {
    case U')': case U']': case U'}': case U',': case U'.': case U';': case U':': case U'!': case U'?':
    case 0x3001: case 0x3002: case 0xFF0C: case 0xFF0E: case 0xFF09: case 0x300D: case 0x300F: case 0x3011:
        return true;
    default: return false;
    }
}

// Never at the end of a row.
bool isOpener(char32_t cp) {
    switch (cp) {
    case U'(': case U'[': case U'{': case 0xFF08: case 0x300C: case 0x300E: case 0x3010: return true;
    default: return false;
    }
}

bool isLetterOrDigit(char32_t cp) { return cp != U'_' && charClass(cp) == 1; }

}  // namespace

int charClass(char32_t cp) {
    if (cp == U' ' || cp == U'\t' || cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
        cp == 0x202F || cp == 0x205F || cp == 0x3000)
        return 0;
    if (cp < 0x80) {
        const bool alnum = (cp >= U'0' && cp <= U'9') || (cp >= U'a' && cp <= U'z') || (cp >= U'A' && cp <= U'Z');
        return alnum || cp == U'_' ? 1 : 2;
    }
    if ((cp >= 0xA1 && cp <= 0xBF && cp != 0xAA && cp != 0xB5 && cp != 0xBA) || cp == 0xD7 || cp == 0xF7 ||
        (cp >= 0x2010 && cp <= 0x205E) || (cp >= 0x3001 && cp <= 0x303F) || (cp >= 0xFF01 && cp <= 0xFF0F))
        return 2;
    return 1;
}

bool canBreakBetween(char32_t before, char32_t after) {
    if (isCloser(after) || isOpener(before)) return false;
    if (isBlank(before)) return !isBlank(after);
    if ((before == U'-' || before == 0x2010) && isLetterOrDigit(after)) return true;
    return isWide(before) || isWide(after);
}

bool isClusterExtender(char32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE20 && cp <= 0xFE2F) || cp == 0x200D ||
           (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xE0100 && cp <= 0xE01EF) || (cp >= 0x1F3FB && cp <= 0x1F3FF);
}

namespace {

std::size_t prevBoundary(std::string_view s, std::size_t i) {
    do --i;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80);
    return i;
}

// Whether a chunk may end at byte i (a code-point boundary inside s): the code point there does
// not extend the cluster before it, and the one before it is not a ZWJ.
bool clusterBoundary(std::string_view s, std::size_t i) {
    std::size_t at = i;
    if (isClusterExtender(decodeUtf8(s, at))) return false;
    at = prevBoundary(s, i);
    return decodeUtf8(s, at) != 0x200D;
}

}  // namespace

std::size_t chunkEnd(std::string_view s, std::size_t pos, std::size_t maxBytes) {
    constexpr std::size_t kWindow = 256;
    if (s[pos] == '\t') return pos + 1;
    const std::size_t limit = std::min(s.size(), pos + maxBytes);
    std::size_t end = s.find('\t', pos);
    if (end == std::string_view::npos || end > limit) end = limit;
    if (end != limit || limit == s.size() || s[limit] == '\t') return end;
    // Every byte read below lies in [limit - kWindow - 1, limit + 4): the hashed cut reads two
    // bytes before a candidate, and decoding the code point at limit up to three after it. So a
    // chunk's end depends only on s[pos, pos + maxBytes + 4), as TextEdit's chunk reuse assumes.
    const std::size_t low = limit - std::min(kWindow, limit - pos - 1);
    // After the last space in the final window (spaces end a row when wrapping).
    for (std::size_t i = limit; i > low; --i)
        if (s[i - 1] == ' ' && clusterBoundary(s, i)) return i;
    // Before a cluster chosen by the bytes around it rather than by its distance from pos: the
    // last cluster boundary in the window (before an ASCII byte, which no cluster continues into
    // since the document holds no CR, or a clusterBoundary) whose three bytes up to the cluster's
    // first hash to a multiple of kCutEvery. An insertion or deletion so moves the cuts after it
    // with the text (as spaces do), and the chunks after an edit keep their bytes (and their
    // measurements) even in a line without spaces (base64, minified code, CJK).
    constexpr std::uint32_t kCutEvery = 32;
    auto cutHere = [&](std::size_t i) {
        std::uint32_t h = static_cast<unsigned char>(s[i - 2]) * 0x9E3779B1u;
        h ^= static_cast<unsigned char>(s[i - 1]) * 0x85EBCA77u;
        h ^= static_cast<unsigned char>(s[i]) * 0xC2B2AE3Du;
        h ^= h >> 15;
        return h % kCutEvery == 0;
    };
    for (std::size_t i = limit; i > low; --i) {
        const auto b = static_cast<unsigned char>(s[i]);
        if ((b & 0xC0) == 0x80 || !cutHere(i)) continue;
        if (b < 0x80 || clusterBoundary(s, i)) return i;
    }
    // Else before the last ASCII byte.
    for (std::size_t i = limit; i > low; --i)
        if (static_cast<unsigned char>(s[i]) < 0x80) return i;
    // At a code-point boundary, backing off over combining marks, ZWJs, variation selectors and
    // emoji modifiers.
    std::size_t cut = limit;
    while (cut > pos + 1 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    const std::size_t codePointCut = cut;
    while (cut > low && !clusterBoundary(s, cut)) cut = prevBoundary(s, cut);
    return cut > low ? cut : codePointCut;
}

}  // namespace wb::detail
