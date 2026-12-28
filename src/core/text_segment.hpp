#pragma once
// Word classes shared by TextField and TextEdit, and where TextEdit cuts its long lines (not installed).
#include <cstddef>
#include <string_view>

namespace wb::detail {

// Word movement classes: 0 blank (spaces and tabs), 1 word (letters, digits, '_' and most
// non-ASCII), 2 punctuation and symbols.
int charClass(char32_t cp);

// The end of a TextEdit chunk starting at s[pos] (pos < s.size()): pos + 1 for a tab; else the
// next tab or the end of s when that comes within maxBytes; else the cut of a full chunk, which
// never splits a character (UAX #29): after the last space in the final 256 bytes; else before the last
// character there whose three bytes up to its first hash to one value in 32 (chosen by content, so
// an edit earlier in the line moves the cut with the text and the later chunks keep their bytes);
// else before the last ASCII character there; else before the last character that starts there; only when
// none does, at the last code-point boundary before the limit, and then `splits` (if given) is set
// to true, else to false. s[pos] is taken as a character's start.
std::size_t chunkEnd(std::string_view s, std::size_t pos, std::size_t maxBytes, bool* splits = nullptr);

}  // namespace wb::detail
