#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/signal.hpp"

namespace wb {

// A position in a TextDocument: a line index and a byte offset (column) in that line's UTF-8.
struct TextPosition {
    std::size_t line = 0, column = 0;
    friend auto operator<=>(const TextPosition&, const TextPosition&) = default;
};

// A range of positions. Document APIs accept either order and normalise to start <= end.
struct TextRange {
    TextPosition start, end;
    bool empty() const { return start == end; }
    friend bool operator==(const TextRange&, const TextRange&) = default;
};

// A selection: the anchor stays put while the caret moves.
struct TextSelection {
    TextPosition anchor, caret;
    TextRange range() const {
        return anchor <= caret ? TextRange{anchor, caret} : TextRange{caret, anchor};
    }
    bool empty() const { return anchor == caret; }
    friend bool operator==(const TextSelection&, const TextSelection&) = default;
};

// The line ending textWithLineEndings() writes; the document itself holds '\n' only.
enum class LineEnding { Lf, CrLf };

// How a recorded edit groups with the previous one in the undo history.
enum class EditMerge { Never, Typing, Deleting };

// One replacement for TextDocument::applyEdits.
struct TextReplace {
    TextRange range;
    std::string text;
};

// One applied change, as emitted by TextDocument::adjusting and changed. `before` is the
// replaced range in the document as it was just before this change; `after` is the inserted
// text's range just after it (after.start == before.start). The views point into storage that
// is valid during the emission only.
struct TextChange {
    TextRange before;
    TextRange after;
    std::string_view removed, inserted;
    std::uint64_t revision = 0;
};

// Options for TextDocument::applyEdits. `merge`, `recordUndo` and the selections are for the
// undo history.
struct EditOptions {
    EditMerge merge = EditMerge::Never;
    bool recordUndo = true;
    std::vector<TextSelection> selectionsBefore, selectionsAfter;
};

// A UTF-8 text document stored as a piece table: pieces over an original buffer (setText) and an
// append-only add buffer, kept in a balanced tree whose nodes count their subtree's bytes and line
// breaks, with a line-start index per buffer. Lookups and edits cost O(log pieces) plus the bytes
// touched; text() is O(bytes).
//
// Text is normalised on the way in (setText and every inserted text): "\r\n" and a lone '\r'
// become '\n', each byte that does not start a valid UTF-8 sequence becomes U+FFFD, and every
// other byte (NUL and the other control characters included) is kept. The document therefore
// always holds valid UTF-8 with '\n' line breaks; lineEnding() remembers how setText's text broke
// its first line, and textWithLineEndings() writes that back.
//
// Positions are clamped wherever they are accepted (see clamp). Edits, setText and compact()
// called from inside an adjusting, changed or reset handler throw std::logic_error.
//
// A handler may destroy the document (drop its last owner): the running call then stops
// touching it, emits nothing more, returns an empty result and still rethrows a handler's
// exception.
//
// Not copyable or movable: views share a document through std::shared_ptr.
class TextDocument {
public:
    TextDocument();
    explicit TextDocument(std::string_view text);
    ~TextDocument();
    TextDocument(const TextDocument&) = delete;
    TextDocument& operator=(const TextDocument&) = delete;
    TextDocument(TextDocument&&) = delete;
    TextDocument& operator=(TextDocument&&) = delete;

    // Replaces the whole text (normalised) and emits reset (no changed).
    void setText(std::string_view text);
    std::string text() const;
    std::string text(TextRange r) const;
    // The text with each '\n' written as lineEnding().
    std::string textWithLineEndings() const;
    LineEnding lineEnding() const;
    void setLineEnding(LineEnding ending);

    // At least 1: an empty document has one empty line.
    std::size_t lineCount() const;
    // The text's length in bytes.
    std::size_t length() const;
    // A line without its '\n'. Empty for a line past the end.
    std::string lineText(std::size_t line) const;
    void lineText(std::size_t line, std::string& out) const;
    // A line's length in bytes without its '\n'. 0 for a line past the end.
    std::size_t lineLength(std::size_t line) const;

    // The byte offset of the clamped position.
    std::size_t offsetOf(TextPosition p) const;
    // The position of a byte offset (clamped to length(), and rounded down to the start of the
    // code point it falls inside).
    TextPosition positionOf(std::size_t offset) const;
    // A line past the last one clamps to endPosition(); otherwise the column is clamped to the
    // line's length and then moved back to a code-point boundary.
    TextPosition clamp(TextPosition p) const;
    TextPosition endPosition() const;

    // UTF-16 code units before the clamped position on its line (a code point above U+FFFF
    // counts 2).
    std::size_t utf16Column(TextPosition p) const;
    // The position `units` UTF-16 code units into the (clamped) line; a unit inside a surrogate
    // pair rounds down, a count past the line's end gives its end. A line past the last one
    // gives endPosition(), as clamp does.
    TextPosition fromUtf16(std::size_t line, std::size_t units) const;

    // Replaces each (clamped) range with its (normalised) text. Ranges must not overlap
    // (touching is allowed; an overlap throws std::invalid_argument before anything changes).
    // Changes are applied and emitted from the last range to the first, so each
    // TextChange::before is valid in the document as it is at that emission; inserts at one
    // position land in the order given. Returns each inserted text's range in the final
    // document, in the order given. An empty range with empty text is no change: a call made
    // only of those changes nothing and emits nothing.
    //
    // If a handler throws, every change is still applied and emitted (the throw skips the later
    // handlers of that one emission only); the first exception is rethrown at the end. If a
    // handler destroys the document, the call returns an empty vector (or rethrows).
    std::vector<TextRange> applyEdits(std::span<const TextReplace> edits,
                                      const EditOptions& options = {});
    // applyEdits with one range; returns the inserted text's final range.
    TextRange replace(TextRange r, std::string_view text, EditMerge merge = EditMerge::Never);

    // Incremented by every change (each TextChange carries its value) and by setText.
    std::uint64_t revision() const;

    // Rewrites the whole text into a single piece (never called implicitly; hosts may call it
    // after a load-and-edit burst). Emits nothing and keeps the revision. Throws
    // std::logic_error from inside an adjusting, changed or reset handler.
    void compact();

    // Diagnostics for counted tests.
    std::size_t pieceCount() const;
    std::size_t treeHeight() const;
    // Bytes reserved by the line-start indexes (8 per line break in setText's text, no slack;
    // the add buffer's index grows as a vector does).
    std::size_t lineIndexBytes() const;

    // For each change, just before changed: for views and their anchored data (selections,
    // spans, markers) so every changed handler sees them consistent. Hosts use changed.
    Signal<const TextChange&> adjusting;
    // For each change, after adjusting.
    Signal<const TextChange&> changed;
    // After setText (no changed is emitted for it).
    Signal<> reset;
    // Reserved for the undo history: emitted when the document's modified state flips against
    // the history's clean mark. Nothing emits it until the history exists.
    Signal<bool> modifiedChanged;

    // For views and their anchored data; hosts use onChanged.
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

} // namespace wb
