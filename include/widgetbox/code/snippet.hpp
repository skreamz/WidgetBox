#pragma once
/// @file
/// widgetbox::code snippets: LSP's snippet syntax (a subset), expanded to text and tab stops. A
/// CodeEditor expands completion items marked `snippet` with it and walks their stops with Tab
/// (see CodeEditor "Snippets").

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace wb::code {

/// @addtogroup editor
/// @{

/// Placeholders nest at most this deep; a deeper placeholder (or variable default) is literal text.
inline constexpr std::size_t kMaxSnippetDepth = 8;
/// A mirror ($n of a number with a placeholder) copies the placeholder's text while the copies
/// total at most this many bytes plus the source's size; later mirrors stay empty (still stops),
/// so the expansion of any snippet is linear in its source.
inline constexpr std::size_t kMaxSnippetMirrorBytes = 65536;
/// A snippet keeps at most this many stops (the first ones, in document order); the text of
/// further stops is inserted as plain text.
inline constexpr std::size_t kMaxSnippetStops = 1024;

/// One tab stop of an expanded snippet: its number (0 is the final caret) and its byte range in
/// Snippet::text (empty for a bare $n with nothing to mirror).
struct SnippetStop {
    std::size_t number = 0;
    std::size_t begin = 0, end = 0;
    friend bool operator==(const SnippetStop&, const SnippetStop&) = default;
};

/// An expanded snippet: its text and its stops, sorted by begin (a stop before the stops nested in
/// it; ties by number).
struct Snippet {
    std::string text;
    std::vector<SnippetStop> stops;
    friend bool operator==(const Snippet&, const Snippet&) = default;
};

/// Expands LSP snippet syntax:
/// - Tab stops $n and ${n}, placeholders ${n:text} (the text may hold any of these, nested at most
///   kMaxSnippetDepth deep) and choices ${n|a,b,c|} (the first choice is inserted). n is 0 to 999;
///   a larger number is literal text. A stop number that has a placeholder (or choice) somewhere
///   is a mirror at its other occurrences: a bare $n there gets the first such placeholder's text
///   (within kMaxSnippetMirrorBytes), and every occurrence is a stop of that number. A mirror of a
///   placeholder holding stops holds copies of them too (`${1:a${2:b}c} = $1;` has stop 2 in
///   both), so editing a nested stop edits every copy. A stop transform ${n/regex/format/opts} is a
///   plain mirror $n. Mirrors nest at most kMaxSnippetDepth deep (deeper ones are empty).
/// - Variables $name, ${name} and ${name:default} (name: a letter or '_', then letters, digits and
///   '_') expand to their default, else to nothing (TM_SELECTED_TEXT and every other variable are
///   empty). A variable with a transform (${name/.../.../}) is literal.
/// - Escapes: `\$`, `\}` and `\\` insert the character; inside a choice `\,` and `\|` too. A
///   backslash before anything else is literal. An unescaped '}' inside a choice ends the ${ there,
///   so the choice is malformed and literal (${1|a},b|} is the text "${1|a}" then ",b|}").
/// - Anything malformed is literal text: a '$' not starting one of the above, an unterminated
///   ${...}, or a ${...} that does not fit the grammar (inserted as written, up to its matching
///   '}').
/// - At most kMaxSnippetStops stops; later ones are plain text.
/// O(source size).
Snippet parseSnippet(std::string_view source);

/// @}

}  // namespace wb::code
