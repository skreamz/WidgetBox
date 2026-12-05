#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup text
/// @{

/// A position in a TextDocument: a line index and a byte offset (column) in that line's UTF-8.
struct TextPosition {
    std::size_t line = 0, column = 0;
    friend auto operator<=>(const TextPosition&, const TextPosition&) = default;
};

/// A range of positions. Document APIs accept either order and normalise to start <= end.
struct TextRange {
    TextPosition start, end;
    bool empty() const { return start == end; }
    friend bool operator==(const TextRange&, const TextRange&) = default;
};

/// A selection: the anchor stays put while the caret moves.
struct TextSelection {
    TextPosition anchor, caret;
    TextRange range() const {
        return anchor <= caret ? TextRange{anchor, caret} : TextRange{caret, anchor};
    }
    bool empty() const { return anchor == caret; }
    friend bool operator==(const TextSelection&, const TextSelection&) = default;
};

/// The line ending textWithLineEndings() writes; the document itself holds '\n' only.
enum class LineEnding { Lf, CrLf };

/// How a recorded edit groups with the previous one in the undo history. Join adds the edit to
/// the newest group when setUndoSelectionsAfter could change it (the latest edit was recorded into
/// it and nothing came after), keeping a typing run in it open; otherwise it starts a group as
/// Never does. It joins the edits of one input event: TextEdit records every edit of an event after
/// the event's first with it (a pairer's closer, an edited hook's edit). Join joins even across a
/// caret jump (breakUndoMerge) or a beginUndoGroup since that newest edit, so it is only for an
/// edit that follows its step at once: TextEdit::applyEdits(..., Join) as an event's first edit, or
/// outside an input event, records as Never (a step of its own). A plug-in whose edit completes a
/// typing run (a completion's accept, at every caret) uses Typing instead, which joins the run only
/// while it is unbroken (no caret move, click, focus change or undo since).
enum class EditMerge { Never, Typing, Deleting, Join };

/// One replacement for TextDocument::applyEdits.
struct TextReplace {
    TextRange range;
    std::string text;
};

/// One applied change, as emitted by TextDocument::adjusting and changed. `before` is the
/// replaced range in the document as it was just before this change; `after` is the inserted
/// text's range just after it (after.start == before.start). The views point into storage that
/// is valid during the emission only.
struct TextChange {
    TextRange before;
    TextRange after;
    std::string_view removed, inserted;
    std::uint64_t revision = 0;
    /// The changes still to come in the same applyEdits, undo or redo call after this one (0: the
    /// last), so a handler can batch work per call instead of per change.
    std::size_t remaining = 0;
};

/// Options for TextDocument::applyEdits, for the undo history. `merge` joins the call to the
/// previous group (see TextDocument). `recordUndo = false` records nothing: an edit made only of
/// insertions at endPosition() (an append) keeps the history; any other unrecorded edit clears
/// it. `selectionsBefore` is what undo returns, `selectionsAfter` what redo returns (it may be
/// left empty and set later with TextDocument::setUndoSelectionsAfter).
struct EditOptions {
    EditMerge merge = EditMerge::Never;
    bool recordUndo = true;
    std::vector<TextSelection> selectionsBefore, selectionsAfter;
};

/// A UTF-8 text document stored as a piece table: pieces over an original buffer (setText) and an
/// append-only add buffer, kept in a balanced tree whose nodes count their subtree's bytes and line
/// breaks, with a line-start index per buffer. Lookups and edits cost O(log pieces) plus the bytes
/// touched; text() is O(bytes).
///
/// Text is normalised on the way in (setText and every inserted text): `"\r\n"` and a lone `'\r'`
/// become `'\n'`, each byte that does not start a valid UTF-8 sequence becomes U+FFFD, and every
/// other byte (NUL and the other control characters included) is kept. The document therefore
/// always holds valid UTF-8 with '\n' line breaks; lineEnding() remembers how setText's text broke
/// its first line, and textWithLineEndings() writes that back.
///
/// Positions are clamped wherever they are accepted (see clamp). Edits, setText and compact()
/// called from inside an adjusting, changed or reset handler throw std::logic_error.
///
/// Undo history: each recorded applyEdits is a group holding its edits' inverses and its selections.
/// A call with merge Typing or Deleting joins the previous group when that has the same merge kind
/// and the same number of edits and nothing ended the run in between (breakUndoMerge, undo, redo,
/// setUnmodified, an append, an undo group's begin or end); a run undoes as one step. A call with
/// merge Join joins the newest group under setUndoSelectionsAfter's condition and keeps its run open
/// (see EditMerge). beginUndoGroup/endUndoGroup join every recorded call between them into one
/// group. A new recorded edit clears the redo list; setUndoLimit and setUndoByteLimit drop the
/// oldest groups. modified() is whether the history position differs from the one setUnmodified()
/// marked; a mark that can no longer be reached (dropped by a limit or with the redo list, or before
/// an unrecorded edit) counts as modified. modifiedChanged is emitted when modified() flips, last:
/// after the edit, undo, redo, setText or setUnmodified that flipped it has finished, so its
/// handlers may edit.
///
/// A handler may destroy the document (drop its last owner): the running call then stops
/// touching it, emits nothing more, returns an empty result and still rethrows a handler's
/// exception.
///
/// Not copyable or movable: views share a document through std::shared_ptr.
class TextDocument {
public:
    TextDocument();
    explicit TextDocument(std::string_view text);
    ~TextDocument();
    TextDocument(const TextDocument&) = delete;
    TextDocument& operator=(const TextDocument&) = delete;
    TextDocument(TextDocument&&) = delete;
    TextDocument& operator=(TextDocument&&) = delete;

    /// Groups kept by default (setUndoLimit).
    static constexpr std::size_t kUndoLimit = 1000;
    /// Bytes of removed and inserted text the history keeps by default (setUndoByteLimit).
    static constexpr std::size_t kUndoByteLimit = std::size_t{64} * 1024 * 1024;

    /// Replaces the whole text (normalised), clears the undo history, marks the document
    /// unmodified and emits reset (no changed).
    void setText(std::string_view text);
    std::string text() const;
    std::string text(TextRange r) const;
    /// The text with each '\n' written as lineEnding().
    std::string textWithLineEndings() const;
    LineEnding lineEnding() const;
    TextDocument& setLineEnding(LineEnding ending);

    /// At least 1: an empty document has one empty line.
    std::size_t lineCount() const;
    /// The text's length in bytes.
    std::size_t length() const;
    /// A line without its '\n'. Empty for a line past the end.
    std::string lineText(std::size_t line) const;
    void lineText(std::size_t line, std::string& out) const;
    /// A line's length in bytes without its '\n'. 0 for a line past the end.
    std::size_t lineLength(std::size_t line) const;

    /// The byte offset of the clamped position.
    std::size_t offsetOf(TextPosition p) const;
    /// The position of a byte offset (clamped to length(), and rounded down to the start of the
    /// code point it falls inside).
    TextPosition positionOf(std::size_t offset) const;
    /// A line past the last one clamps to endPosition(); otherwise the column is clamped to the
    /// line's length and then moved back to a code-point boundary.
    TextPosition clamp(TextPosition p) const;
    TextPosition endPosition() const;

    /// UTF-16 code units before the clamped position on its line (a code point above U+FFFF
    /// counts 2).
    std::size_t utf16Column(TextPosition p) const;
    /// The position `units` UTF-16 code units into the (clamped) line; a unit inside a surrogate
    /// pair rounds down, a count past the line's end gives its end. A line past the last one
    /// gives endPosition(), as clamp does.
    TextPosition fromUtf16(std::size_t line, std::size_t units) const;

    /// Replaces each (clamped) range with its (normalised) text. Ranges must not overlap
    /// (touching is allowed; an overlap throws std::invalid_argument before anything changes).
    /// Changes are applied and emitted from the last range to the first, so each
    /// TextChange::before is valid in the document as it is at that emission; inserts at one
    /// position land in the order given. Returns each inserted text's range in the final
    /// document, in the order given. An empty range with empty text is no change: a call made
    /// only of those changes nothing and emits nothing.
    ///
    /// If a handler throws, every change is still applied and emitted (the throw skips the later
    /// handlers of that one emission only); the first exception is rethrown at the end. If a
    /// handler destroys the document, the call returns an empty vector (or rethrows).
    std::vector<TextRange> applyEdits(std::span<const TextReplace> edits,
                                      const EditOptions& options = {});
    /// applyEdits with one range; returns the inserted text's final range.
    TextRange replace(TextRange r, std::string_view text, EditMerge merge = EditMerge::Never);

    // ---- undo history ----

    bool canUndo() const;
    bool canRedo() const;
    /// Applies the newest group's inverse (emitting adjusting and changed per edit, last to
    /// first) and returns its selectionsBefore; nullopt when there is nothing to undo (or a
    /// handler destroyed the document). Handler exceptions are handled as in applyEdits. Throws
    /// std::logic_error inside an undo group or from inside an adjusting, changed or reset
    /// handler.
    std::optional<std::vector<TextSelection>> undo();
    /// Reapplies the group undone last and returns its selectionsAfter; as undo otherwise.
    std::optional<std::vector<TextSelection>> redo();
    /// The next Typing or Deleting edit starts a new group (TextEdit calls it on caret moves,
    /// clicks, focus changes and the start of an IME composition).
    void breakUndoMerge();
    /// Drops every group (undo and redo); the text and modified() are unchanged.
    void clearHistory();
    /// At least 1 (0 means 1); drops the oldest groups beyond it.
    TextDocument& setUndoLimit(std::size_t n);
    std::size_t undoLimit() const;
    /// The bytes of removed and inserted text the undo and redo lists may hold. Past it the
    /// oldest groups are dropped, but never the newest one, even when it alone is larger.
    TextDocument& setUndoByteLimit(std::size_t bytes);
    std::size_t undoByteLimit() const;
    std::size_t undoCount() const;
    std::size_t redoCount() const;
    /// Nested pairs count as one: every recorded applyEdits up to the outermost endUndoGroup
    /// becomes one group (selectionsBefore from the first, selectionsAfter from the last). An
    /// empty group records nothing. endUndoGroup without a begin throws std::logic_error.
    void beginUndoGroup();
    void endUndoGroup();
    /// Replaces the newest group's selectionsAfter when the latest edit was recorded into it and
    /// nothing (an undo, redo, unrecorded edit, setText or clearHistory) came after it; otherwise
    /// does nothing.
    void setUndoSelectionsAfter(std::vector<TextSelection> selections);
    bool modified() const;
    /// Marks the current history position as unmodified (ends a typing run). From an adjusting,
    /// changed or reset handler it marks the position the running applyEdits, undo, redo or
    /// setText ends at.
    void setUnmodified();

    /// Incremented by every change (each TextChange carries its value) and by setText.
    std::uint64_t revision() const;
    /// Unique in the process and never reused (non-zero), so data saved for one document (a
    /// SearchState) is never taken for another one built later at the same address.
    std::uint64_t id() const;

    /// Rewrites the whole text into a single piece (never called implicitly; hosts may call it
    /// after a load-and-edit burst). Emits nothing and keeps the revision. Throws
    /// std::logic_error from inside an adjusting, changed or reset handler.
    void compact();

    /// Diagnostics for counted tests.
    std::size_t pieceCount() const;
    std::size_t treeHeight() const;
    /// Bytes reserved by the line-start indexes (8 per line break in setText's text, no slack;
    /// the add buffer's index grows as a vector does).
    std::size_t lineIndexBytes() const;
    /// Bytes copied or moved so far by merging edits into a Typing or Deleting run (grows with
    /// the bytes typed or deleted, not with the run's length).
    std::size_t undoMergeBytesCopied() const;

    /// For each change, just before changed: for views and their anchored data (selections,
    /// spans, markers) so every changed handler sees them consistent. Hosts use changed.
    Signal<const TextChange&> adjusting;
    /// For each change, after adjusting.
    Signal<const TextChange&> changed;
    /// After setText (no changed is emitted for it).
    Signal<> reset;
    /// When modified() flips; carries the new value.
    Signal<bool> modifiedChanged;

    /// For views and their anchored data; hosts use onChanged.
    TextDocument& onAdjusting(std::function<void(const TextChange&)> fn) {
        adjusting.connect(std::move(fn));
        return *this;
    }
    TextDocument& onChanged(std::function<void(const TextChange&)> fn) {
        changed.connect(std::move(fn));
        return *this;
    }
    TextDocument& onReset(std::function<void()> fn) {
        reset.connect(std::move(fn));
        return *this;
    }
    TextDocument& onModifiedChanged(std::function<void(bool)> fn) {
        modifiedChanged.connect(std::move(fn));
        return *this;
    }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// @}

} // namespace wb
