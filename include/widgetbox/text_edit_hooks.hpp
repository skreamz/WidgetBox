#pragma once
// The data hosts push into a TextEdit through its extension hooks (styled ranges, decorations,
// gutter markers and folding regions so far).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/text_document.hpp"

namespace wb {

// A styled range of one line: the byte columns [begin, end) and a span class from
// TextEdit::spanClass (0 is "no class" and paints nothing).
struct TextSpan {
    std::uint32_t begin = 0, end = 0;
    std::uint16_t cls = 0;
    friend bool operator==(const TextSpan&, const TextSpan&) = default;
};

// A span class's look set in code (TextEdit::setSpanStyle), overriding the theme's
// TextSpan.<class> rule field by field: a set field wins, an unset one leaves the theme's.
struct TextSpanStyle {
    std::optional<Color> foreground{}, background{};
    // Weights by family name, as everywhere ("Inter SemiBold").
    std::optional<std::string> fontFamily{};
};

// A span layer (TextEdit::spanLayer).
using SpanLayerId = std::uint16_t;

// How a decoration is drawn (TextEdit "Decorations"): Highlight fills its class's background
// behind the text; Underline (1 unit at the row's bottom), Squiggle (a zigzag along the row's
// bottom) and Strike (1 unit at mid-height) use its foreground; Box strokes its border.
enum class DecorationKind : std::uint8_t { Highlight, Underline, Squiggle, Box, Strike };

// A decorated document range (TextEdit::setDecorations), themed by the rule for the virtual type
// "TextDecoration" with `cls` as its tag (TextDecoration.error). A non-empty tooltip answers
// TextEdit::tooltipAt over the decorated text.
struct TextDecoration {
    TextRange range;
    std::string cls;
    DecorationKind kind = DecorationKind::Highlight;
    std::string tooltip;
    friend bool operator==(const TextDecoration&, const TextDecoration&) = default;
};

// A decoration layer (TextEdit::decorationLayer).
using DecorationLayerId = std::uint16_t;

// A mark in one line's cell of a gutter column (TextEdit::setGutterMarker), themed by the rule
// for the virtual type "GutterMarker" with `cls` as its tag (GutterMarker.error). Drawn centred
// in the cell: the icon (a monochrome one tinted with the class's foreground), else the text in
// that foreground, else a filled circle. A non-empty tooltip answers TextEdit::tooltipAt over
// the cell.
struct GutterMarker {
    std::string cls;
    std::optional<Icon> icon{};
    std::string text;
    std::string tooltip;
    friend bool operator==(const GutterMarker&, const GutterMarker&) = default;
};

// A folding region (TextEdit::setFoldRegions): the start line stays shown, and the lines
// startLine + 1 through endLine hide while it is folded.
struct FoldRegion {
    std::size_t startLine = 0, endLine = 0;
    friend bool operator==(const FoldRegion&, const FoldRegion&) = default;
};

// Folding regions by indentation, sorted by start line: a non-blank line followed by lines indented
// deeper starts a region ending at the last of those deeper lines. Blank lines (empty, or only
// spaces and tabs) between them belong to the region; blank lines after its last deeper line do
// not. Indentation counts a space as 1 column and a tab as tabWidth columns (at least 1). Reads
// a window of at most 64 bytes per line (more only while it is blank): O(lines).
std::vector<FoldRegion> indentFoldRegions(const TextDocument& doc, int tabWidth = 4);

}  // namespace wb
