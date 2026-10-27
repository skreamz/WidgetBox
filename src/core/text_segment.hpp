#pragma once
// Word classes and line-break opportunities shared by TextField and TextEdit (not installed).
#include <cstddef>
#include <string_view>

namespace wb::detail {

// Word movement classes: 0 blank (spaces and tabs), 1 word (letters, digits, '_' and most
// non-ASCII), 2 punctuation and symbols.
int charClass(char32_t cp);

// Whether a soft line break may come between two adjacent code points: a tailored subset of
// UAX #14. After a run of spaces or tabs; after '-' or U+2010 before a letter or digit; before
// and after an ideograph, kana, Hangul syllable or fullwidth form. Never before a closing bracket
// or punctuation mark (`)`, `]`, `}`, `,`, `.`, `;`, `:`, `!`, `?` and their CJK forms), nor after
// an opening bracket (`(`, `[`, `{` and their CJK forms).
bool canBreakBetween(char32_t before, char32_t after);

// Combining marks (U+0300-036F, 1AB0-1AFF, 1DC0-1DFF, 20D0-20FF, FE20-FE2F), ZWJ U+200D,
// variation selectors (FE00-FE0F, E0100-E01EF) and emoji modifiers (1F3FB-1F3FF): code points
// that continue the cluster before them.
bool isClusterExtender(char32_t cp);

// Whether a chunk may start or end at byte i, a code-point boundary of s: the code point there
// does not extend the cluster before it (isClusterExtender) and the one before it is not a ZWJ.
// The ends of s are boundaries.
bool clusterBoundary(std::string_view s, std::size_t i);

// The end of a TextEdit chunk starting at s[pos] (pos < s.size()): pos + 1 for a tab; else the
// next tab or the end of s when that comes within maxBytes; else the cut of a full chunk, which
// never splits a cluster: after the last space in the final 256 bytes; else before the last
// cluster there whose three bytes up to its first hash to one value in 32 (chosen by content, so
// an edit earlier in the line moves the cut with the text and the later chunks keep their bytes);
// else before the last ASCII byte there; else at the last code-point boundary before the limit
// backed off over cluster extenders (and never right after a ZWJ); only when all of those fail,
// at the code-point boundary itself.
std::size_t chunkEnd(std::string_view s, std::size_t pos, std::size_t maxBytes);

}  // namespace wb::detail
