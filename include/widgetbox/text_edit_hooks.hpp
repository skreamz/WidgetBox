#pragma once
/// @file
/// The data hosts push into a TextEdit through its extension hooks (styled ranges, decorations,
/// gutter markers and folding regions), and its input plug-ins (TextEditPlugin).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/text_document.hpp"

namespace wb {

/// @addtogroup text
/// @{

class TextEdit;

/// A styled range of one line: the byte columns [begin, end) and a span class from
/// TextEdit::spanClass (0 is "no class" and paints nothing).
struct TextSpan {
    std::uint32_t begin = 0, end = 0;
    std::uint16_t cls = 0;
    friend bool operator==(const TextSpan&, const TextSpan&) = default;
};

/// A span class's look set in code (TextEdit::setSpanStyle), overriding the theme's
/// TextSpan\.\<class\> rule field by field: a set field wins, an unset one leaves the theme's.
struct TextSpanStyle {
    std::optional<Color> foreground{}, background{};
    /// The span's font family; unset, the TextEdit's.
    std::optional<std::string> fontFamily{};
    /// The span's weight, 100 to 900 (clamped), picked within the family or synthesised, as
    /// Style::fontWeight; unset, the TextEdit's.
    std::optional<int> fontWeight{};
    /// Whether the span is italic (an italic face, else a synthesised slant); unset, the TextEdit's.
    std::optional<bool> fontItalic{};
};

/// A span layer (TextEdit::spanLayer). Opaque: real layers are never Invalid (the
/// value-initialised id), so a default id names no layer and the calls that take one do nothing.
enum class SpanLayerId : std::uint16_t { Invalid = 0 };

/// How a decoration is drawn (TextEdit "Decorations"): Highlight fills its class's background
/// behind the text; Underline (1 unit at the row's bottom), Squiggle (a zigzag along the row's
/// bottom) and Strike (1 unit at mid-height) use its foreground; Box strokes its border.
enum class DecorationKind : std::uint8_t { Highlight, Underline, Squiggle, Box, Strike };

/// A decorated document range (TextEdit::setDecorations), themed by the rule for the virtual type
/// "TextDecoration" with `cls` as its tag (TextDecoration.error). A non-empty tooltip answers
/// TextEdit::tooltipAt over the decorated text.
struct TextDecoration {
    TextRange range;
    std::string cls;
    DecorationKind kind = DecorationKind::Highlight;
    std::string tooltip;
    friend bool operator==(const TextDecoration&, const TextDecoration&) = default;
};

/// A decoration layer (TextEdit::decorationLayer). Opaque: real layers are never Invalid (the
/// value-initialised id), so a default id names no layer and the calls that take one do nothing.
enum class DecorationLayerId : std::uint16_t { Invalid = 0 };

/// A mark in one line's cell of a gutter column (TextEdit::setGutterMarker), themed by the rule
/// for the virtual type "GutterMarker" with `cls` as its tag (GutterMarker.error). Drawn centred
/// in the cell: the icon (a monochrome one tinted with the class's foreground), else the text in
/// that foreground, else a filled circle. A non-empty tooltip answers TextEdit::tooltipAt over
/// the cell.
struct GutterMarker {
    std::string cls;
    std::optional<Icon> icon{};
    std::string text;
    std::string tooltip;
    friend bool operator==(const GutterMarker&, const GutterMarker&) = default;
};

/// A folding region (TextEdit::setFoldRegions): the start line stays shown, and the lines
/// startLine + 1 through endLine hide while it is folded.
struct FoldRegion {
    std::size_t startLine = 0, endLine = 0;
    friend bool operator==(const FoldRegion&, const FoldRegion&) = default;
};

/// Folding regions by indentation, sorted by start line: a non-blank line followed by lines indented
/// deeper starts a region ending at the last of those deeper lines. Blank lines (empty, or only
/// spaces and tabs) between them belong to the region; blank lines after its last deeper line do
/// not. Indentation counts a space as 1 column and a tab as tabWidth columns (at least 1). Reads
/// a window of at most 64 bytes per line (more only while it is blank): O(lines).
std::vector<FoldRegion> indentFoldRegions(const TextDocument& doc, int tabWidth = 4);

/// An input plug-in (TextEdit::addPlugin): auto-indent, bracket and quote pairing, completion
/// keys. Its hooks are called from the TextEdit's input handlers and public edit calls only (never
/// from layout or paint), in descending priority (ties in the order added), over a snapshot of the
/// plug-ins: one added or removed during a hook takes effect for the next event, and a removed one
/// is not called again. The first keyDown, textInput or pointerDown hook returning true consumes the
/// event (the TextEdit then does nothing with it, and the later plug-ins are not asked).
///
/// - keyDown: every key-down (repeats included) while the TextEdit is focused and no IME
///   composition is in progress, before the TextEdit's own keys (Up/Down/Enter/Tab/Escape reach a
///   completion plug-in first; Escape reaches the focused TextEdit only when no dismissible popup
///   is open). Also in read-only mode.
/// - textInput: typed text (control characters dropped, as typing does), an IME commit and
///   TextEdit::typeText's text, before it is inserted at every selection; true means the plug-in
///   inserted, transformed or dropped it. Not called in read-only mode.
/// - pointerDown: a mouse or pen press (any button) on the text, with the position under it,
///   before the composition ends or the caret is placed (not for presses on the gutter, the
///   scrollbars or a fold box). The window has already focused the TextEdit (it focuses on press
///   before dispatch), so a consumed press still focuses it. A consumed secondary (right) press
///   opens no context menu for that click (a peek popup may take right clicks). Also in read-only
///   mode.
/// - edited: once at the end of each input event or public edit command that edited (the
///   plug-ins' own edits included), before the edited signal. It may edit (the edit joins the
///   event's undo step and edited is not called again); it should not edit after an undo or redo,
///   since there is no step to join then (the edit starts a step and clears the redo list). The
///   idiom to tell them apart: te.document().canRedo() is true after an undo or redo and false
///   after any recorded edit.
/// - selectionChanged: before each selectionChanged signal. Also in read-only mode.
/// - attached and detached: from addPlugin and removePlugin only. detached is not called when the
///   TextEdit is destroyed: a plug-in holding resources tied to it (a popup, connections, a
///   TextEdit&) connects to TextEdit::destroyed in attached and lets them go there. A plug-in the
///   TextEdit solely owns is destroyed during the TextEdit's teardown, so its destructor must not
///   touch the TextEdit.
///
/// Hooks may throw (the exception propagates out of the event, after the TextEdit's state is
/// consistent; the event's later hooks and signals are skipped, and an edited the event owes is
/// emitted at the end of the next event or edit command), edit through TextEdit::applyEdits and
/// insertText, change the selections (after an edit of the event, setSelections keeps the typing
/// run and updates the undo step's selections-after: see TextEdit "Input plug-ins"), add or remove
/// plug-ins, or remove the TextEdit.
class TextEditPlugin {
public:
    virtual ~TextEditPlugin() = default;
    virtual void attached(TextEdit&) {}
    virtual void detached(TextEdit&) {}
    virtual bool keyDown(TextEdit&, const KeyEvent&) { return false; }
    virtual bool textInput(TextEdit&, std::string_view /*text*/) { return false; }
    virtual bool pointerDown(TextEdit&, const PointerEvent&, TextPosition /*at*/) { return false; }
    virtual void edited(TextEdit&) {}
    virtual void selectionChanged(TextEdit&) {}
};

/// @}

}  // namespace wb
