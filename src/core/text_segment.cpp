// Word classes and the tailored UAX #14 subset (see text_segment.hpp).
#include "text_segment.hpp"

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

}  // namespace wb::detail
