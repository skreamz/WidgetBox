// UTF-8 code point offsets and text-unit boundaries (Layer 4f), shared by the desktop accessibility
// bridges (UIA TextPattern, NSAccessibility, AT-SPI Text). Byte offsets in, byte offsets out; a byte
// that does not start a valid sequence counts as one code point (U+FFFD), exactly as access_map's
// utf16Offset counts it. Pure: no OS call, no allocation; compiled and tested on every platform.
#pragma once

#include <cstdint>
#include <string_view>

namespace wb::native::detail {

// Code points: a byte that does not start a valid sequence counts as one (U+FFFD), as utf16Offset does.
int codePointCount(std::string_view utf8);
// The code point offset of a byte offset: <0 gives -1; clamped to the end; inside a sequence counts
// from its start.
int codePointOffset(std::string_view utf8, int byteOffset);
// The byte offset of a code point offset: <0 gives -1; past the end gives size().
int byteOfCodePoint(std::string_view utf8, int cpOffset);
// The byte offset of the next or previous code point boundary from `byte` (clamped to [0, size]).
int nextCharByte(std::string_view utf8, int byte);
int prevCharByte(std::string_view utf8, int byte);

enum class TextUnit : std::uint8_t { Character, Word, Line, Paragraph, Document };

struct ByteRange {
    int start = 0, end = 0;
    bool operator==(const ByteRange&) const = default;
};

// The [start, end) byte range of the unit holding `byte` (clamped to [0, size]).
//  - Character: one code point.
//  - Word: a run of word bytes (ASCII alnum, '_', or any byte >= 0x80) plus the spaces after it
//    (' ', '\t', '\n', '\r'); a run of other non-space bytes is its own word, and so is a run of
//    leading spaces.
//  - Line and Paragraph: up to and including the next '\n'.
//  - Document: everything.
// At size(), the last unit (empty text gives {0, 0}).
ByteRange unitAt(std::string_view utf8, int byte, TextUnit unit);

// Moves `byte` by `count` units (negative: backwards) to unit starts, clamped to [0, size]. Returns
// the number of units actually moved, always >= 0 (a magnitude: callers negate it for a
// backward move).
int moveByUnits(std::string_view utf8, int& byte, TextUnit unit, int count);

}  // namespace wb::native::detail
