#pragma once
// Word classes and line-break opportunities shared by TextField and TextEdit (not installed).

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

}  // namespace wb::detail
