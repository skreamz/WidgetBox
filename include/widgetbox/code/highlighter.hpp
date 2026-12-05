#pragma once
/// @file
/// widgetbox::code highlighter: keeps a TextEdit's "syntax" span layer coloured by a Lexer,
/// incrementally (re-lexing from an edited line until the lexer state matches again) and lazily
/// (far jumps and the tail of a file are lexed by an idle timer within a per-update budget).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "widgetbox/code/lexer.hpp"
#include "widgetbox/text_edit.hpp"

namespace wb::code {

/// @addtogroup editor
/// @{

/// Colours a TextEdit with a Lexer. The host owns it; it uses only TextEdit's public hooks and
/// runs nothing in layout or paint.
///
/// - Classes and layer: the lexer's classes() are interned with TextEdit::spanClass (span class i
///   of the lexer becomes the TextEdit class of that name); the spans go to the layer
///   spanLayer("syntax", priority). One Highlighter per TextEdit.
/// - Per line it keeps the state the line was lexed with and the state at its end (16 bytes per
///   line), shifted through the document's changed by the line delta. The lines [0, prefix) (the
///   right prefix) are lexed from the top with matching states.
/// - Edits (the document's changed), once per edit call: each change of an applyEdits, undo or
///   redo shifts the states and marks its first line; at the call's last change
///   (TextChange::remaining 0) the marked lines are re-lexed at once, in order and each line once
///   (500 carets on one line lex it once), from each until a line's entering state matches the
///   one it was lexed with (lexStatesMatch: a lossy state never matches, so re-lexing goes on
///   past it) or the view's end (inserted lines are not exempt: a 10 000-line paste lexes at most
///   the view now); a run above the view re-lexes at most kSyncLines lines at once, and one below
///   it only its first line. The rest goes to the idle timer.
/// - Convergence: lines past the re-lexed ones keep their old spans until the right prefix
///   reaches them. So shown lines below a state change made off-screen (an edit above the view,
///   in another view of the document, or on the document directly) take on the change over
///   later idle updates, about (distance / kIdleLines) of them; they never show a state they
///   were not lexed with.
/// - View moves (TextEdit::visibleLinesChanged: a scroll, a jump, a paste or an undo that moved
///   the view): the view is lexed at once, as the right prefix when its end is at most kSyncLines
///   past it, else speculatively (its first kSyncLines lines), so no shown line is painted
///   unlexed in the frame that shows it. A frame that moves the view after an edit (a paste
///   whose caret is revealed far away) runs the idle slice the edit scheduled first (timers run
///   before layout), so it lexes at most kIdleLines + its view + kSyncLines lines; a jump in a
///   file just opened, whose first idle update is skipped, at most its view + kSyncLines.
/// - The idle timer, a 0-delay Context timer, lexes per update at most kIdleLines lines and stops
///   after the line that reaches kIdleBytes bytes. Visible lines first: when the view is past the
///   right prefix, the slice first lexes the shown lines speculatively (the first from the stored
///   end state of the line before it, or 0; a line already lexed from that state is left
///   alone); they are re-lexed when the prefix arrives only if their entering state turns out
///   different. Then the slice extends the prefix.
/// - Starting over (construction, the document's reset (setText), TextEdit::setDocument and
///   setLexer): the layer and the LexContext are cleared, the view is lexed (at once, or for a
///   reset in the next frame from the visibleLinesChanged TextEdit owes after it, because
///   TextEdit's own reset handler may run after the Highlighter's and drop the spans) and the
///   idle timer restarts, skipping its first update, so the frame that shows a newly opened file
///   lexes only what it shows.
/// - Replacement: setDocument emits nothing, so in every handler (the document's signals,
///   TextEdit::edited, visibleLinesChanged, the timer) the Highlighter checks the document's
///   identity (TextDocument::id()), its revision (a change it missed, say because an earlier
///   changed handler threw) and TextEdit::spanGeneration() (every span dropped: an A-B-A
///   setDocument keeps the document but drops the spans), and starts over when one differs.
/// - A null lexer clears the layer and lexes nothing.
/// - Host code: a Lexer is host code. An exception from lexLine propagates (from the edit, the
///   command or Context::update) with the Highlighter consistent: the line it was lexing counts
///   as not lexed, and the next edit or scroll resumes the lexing.
/// - Lifetime: the Highlighter's connections are scoped; its destructor cancels its timer and
///   clears its layer when the TextEdit is alive. After TextEdit::destroyed it is inert (its timer
///   cancelled, every call harmless).
class Highlighter {
public:
    /// Lines one idle update lexes at most.
    static constexpr std::size_t kIdleLines = 2000;
    /// Bytes one idle update lexes at most (it stops after the line that reaches it, so it lexes
    /// at least one line): long lines cannot make a slice large.
    static constexpr std::size_t kIdleBytes = 256 * 1024;
    /// How far past the right prefix a newly shown view may end and still be lexed at once as the
    /// prefix (farther, this many of its lines are lexed speculatively); also the most lines an
    /// edit above the view re-lexes at once.
    static constexpr std::size_t kSyncLines = 200;

    /// Starts highlighting `edit` with `lexer` (null: nothing). Lexes the view at once.
    Highlighter(TextEdit& edit, std::shared_ptr<const Lexer> lexer, int priority = 0);
    ~Highlighter();
    Highlighter(const Highlighter&) = delete;
    Highlighter& operator=(const Highlighter&) = delete;

    /// Switches the lexer and starts over (a command: it lexes the view at once). The same lexer
    /// again does nothing.
    Highlighter& setLexer(std::shared_ptr<const Lexer> lexer);
    const std::shared_ptr<const Lexer>& lexer() const;
    /// The span layer ("syntax") the spans go to.
    SpanLayerId layer() const;
    /// Whether every line is lexed and right (true with a null lexer or once inert; false while
    /// the TextEdit shows another document than the one lexed).
    bool complete() const;
    /// The state `line` is entered with, when the line is in the right prefix; nullopt otherwise
    /// (not lexed yet, lexed speculatively, past the document, or no lexer).
    std::optional<LexState> stateAt(std::size_t line) const;
    /// The context the lexer interns into; cleared on every start-over.
    LexContext& context();

    /// Counted work, for budgets: lines and bytes passed to lexLine, and idle slices run.
    struct Stats {
        std::uint64_t linesLexed = 0, bytesLexed = 0, idleSlices = 0;
    };
    const Stats& stats() const;
    void resetStats();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// @}

}  // namespace wb::code
