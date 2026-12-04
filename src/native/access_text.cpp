#include "access_text.hpp"

#include <cstddef>

#include "utf8_decode.hpp"

namespace wb::native::detail {

namespace {

std::size_t clampByte(std::string_view s, int byte) {
    if (byte <= 0) return 0;
    return static_cast<std::size_t>(byte) < s.size() ? static_cast<std::size_t>(byte) : s.size();
}

// The start of the code point holding `byte`; size() when byte is at or past the end. A byte that
// is not 0x80-0xBF always starts a code point in the greedy decode (a sequence's tail bytes are all
// continuations), so decoding from the nearest such byte at or before `byte` agrees with decoding
// from 0.
std::size_t charStart(std::string_view s, std::size_t byte) {
    if (byte >= s.size()) return s.size();
    std::size_t i = byte;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    while (i < s.size()) {
        const std::size_t next = i + codePointAt(s, i).bytes;
        if (byte < next) return i;
        i = next;
    }
    return s.size();
}

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool isWordByte(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_' || u >= 0x80;
}
// 0 spaces, 1 word bytes, 2 other.
int byteClass(char c) { return isSpace(c) ? 0 : isWordByte(c) ? 1 : 2; }

// The end of the word starting at `start` (< size()): a run of its class, then the spaces after it.
std::size_t wordEnd(std::string_view s, std::size_t start) {
    const int cls = byteClass(s[start]);
    std::size_t i = start;
    while (i < s.size() && byteClass(s[i]) == cls) ++i;
    while (i < s.size() && isSpace(s[i])) ++i;
    return i;
}

// Whether a word starts at i: the text's start, or a non-space byte after a space or after a byte of
// another class (a space run only starts a word at 0: elsewhere it trails the word before it).
bool wordStartsAt(std::string_view s, std::size_t i) {
    if (i == 0) return true;
    const int cls = byteClass(s[i]);
    return cls != 0 && byteClass(s[i - 1]) != cls;
}

// The word holding `byte` (< size()): back to the nearest word start, then forward over the word.
// Costs the length of the word (with its trailing spaces), not of the text.
ByteRange wordAt(std::string_view s, std::size_t byte) {
    std::size_t start = byte;
    while (!wordStartsAt(s, start)) --start;
    return {static_cast<int>(start), static_cast<int>(wordEnd(s, start))};
}

ByteRange lineAt(std::string_view s, std::size_t byte) {
    std::size_t start = byte;
    while (start > 0 && s[start - 1] != '\n') --start;
    std::size_t end = byte;
    while (end < s.size() && s[end] != '\n') ++end;
    if (end < s.size()) ++end;
    return {static_cast<int>(start), static_cast<int>(end)};
}

}  // namespace

int codePointCount(std::string_view utf8) {
    int n = 0;
    for (std::size_t i = 0; i < utf8.size(); i += codePointAt(utf8, i).bytes) ++n;
    return n;
}

int codePointOffset(std::string_view utf8, int byteOffset) {
    if (byteOffset < 0) return -1;
    const std::size_t end = clampByte(utf8, byteOffset);
    int n = 0;
    for (std::size_t i = 0; i < end;) {
        const std::size_t len = codePointAt(utf8, i).bytes;
        if (i + len > end) break;  // inside this code point: count from its start
        ++n;
        i += len;
    }
    return n;
}

int byteOfCodePoint(std::string_view utf8, int cpOffset) {
    if (cpOffset < 0) return -1;
    std::size_t i = 0;
    for (int n = 0; n < cpOffset && i < utf8.size(); ++n) i += codePointAt(utf8, i).bytes;
    return static_cast<int>(i);
}

int nextCharByte(std::string_view utf8, int byte) {
    const std::size_t at = clampByte(utf8, byte);
    if (at >= utf8.size()) return static_cast<int>(utf8.size());
    const std::size_t start = charStart(utf8, at);
    return static_cast<int>(start + codePointAt(utf8, start).bytes);
}

int prevCharByte(std::string_view utf8, int byte) {
    const std::size_t at = clampByte(utf8, byte);
    const std::size_t start = charStart(utf8, at);
    if (start < at) return static_cast<int>(start);  // inside a sequence (or at size, never here)
    return at == 0 ? 0 : static_cast<int>(charStart(utf8, at - 1));
}

ByteRange unitAt(std::string_view utf8, int byte, TextUnit unit) {
    const int size = static_cast<int>(utf8.size());
    if (utf8.empty()) return {0, 0};
    if (unit == TextUnit::Document) return {0, size};
    // At the end: the last unit.
    std::size_t at = clampByte(utf8, byte);
    if (at >= utf8.size()) at = utf8.size() - 1;
    switch (unit) {
        case TextUnit::Character: {
            const std::size_t start = charStart(utf8, at);
            return {static_cast<int>(start), static_cast<int>(start + codePointAt(utf8, start).bytes)};
        }
        case TextUnit::Word: return wordAt(utf8, at);
        case TextUnit::Line:
        case TextUnit::Paragraph: return lineAt(utf8, at);
        case TextUnit::Document: break;
    }
    return {0, size};
}

int moveByUnits(std::string_view utf8, int& byte, TextUnit unit, int count) {
    const int size = static_cast<int>(utf8.size());
    int at = byte < 0 ? 0 : byte > size ? size : byte;
    int moved = 0;
    if (count > 0) {
        // The first step finds the unit holding `at`; after it `at` is a unit start, so a word's
        // end is read straight from it (a walk over a long text without newlines stays linear).
        bool aligned = false;
        while (moved < count && at < size) {
            at = aligned && unit == TextUnit::Word ? static_cast<int>(wordEnd(utf8, static_cast<std::size_t>(at)))
                                                   : unitAt(utf8, at, unit).end;
            aligned = true;
            ++moved;
        }
    } else {
        // count may be INT_MIN: count up to zero instead of negating.
        for (int left = count; left < 0 && at > 0; ++left) {
            const ByteRange u = unitAt(utf8, at, unit);
            at = u.start < at ? u.start : unitAt(utf8, at - 1, unit).start;
            ++moved;
        }
    }
    byte = at;
    return moved;
}

}  // namespace wb::native::detail
