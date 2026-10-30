#pragma once
// widgetbox::code highlighter: keeps a TextEdit's "syntax" span layer coloured by a Lexer,
// incrementally (re-lexing from an edited line until the lexer state matches again) and lazily
// (far jumps and the tail of a file are lexed by an idle timer within a per-update budget).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "widgetbox/code/lexer.hpp"
#include "widgetbox/text_edit.hpp"

namespace wb::code {

// Colours a TextEdit with a Lexer. The host owns it; it uses only TextEdit's public hooks and
// runs nothing in layout or paint.
//
// - Classes and layer: the lexer's classes() are interned with TextEdit::spanClass (span class i
//   of the lexer becomes the TextEdit class of that name); the spans go to the layer
//   spanLayer("syntax", priority). One Highlighter per TextEdit.
// - Per line it keeps the state the line was lexed with and the state at its end (16 bytes per
//   line), shifted through the document's changed by the line delta. The lines [0, prefix) are
//   right: lexed from the top with matching states.
// - Edits (the document's changed): re-lexed at once from the change's first line until a line's
//   entering state matches the one it was lexed with (lexStatesMatch: a lossy state never
//   matches, so re-lexing goes on past it) or the view's end (inserted lines are not exempt: a
//   10 000-line paste lexes at most the view now); above the view at most kSyncLines lines.
//   The rest goes to the idle timer.
// - Scrolling (TextEdit::visibleLinesChanged): the view is lexed at once when its end is at most
//   kSyncLines past the right prefix; farther (a jump), it is left to the idle timer.
// - The idle timer, a 0-delay Context timer, lexes at most kIdleLines lines per update. Visible
//   lines first: when the view is past the right prefix, the slice first lexes the shown lines
//   speculatively (the first from the stored state of the line before it, or 0), so they are
//   coloured long before the prefix reaches them; those lines are counted, and are re-lexed when
//   the prefix arrives only if their entering state turns out different. Then the slice extends
//   the prefix.
// - Starting over (construction, the document's reset (setText), TextEdit::setDocument and
//   setLexer): the layer and the LexContext are cleared, the view is lexed at once (when it
//   ends within kSyncLines of the top) and the idle timer restarts, skipping its first update,
//   so the frame that shows a newly opened file lexes only what it shows. setDocument emits
//   nothing, so the Highlighter compares TextEdit::sharedDocument() with the document it lexes
//   in every handler (the document's signals, TextEdit::edited, visibleLinesChanged, the timer)
//   and starts over on a mismatch.
// - A null lexer clears the layer and lexes nothing.
// - Host code: a Lexer is host code. An exception from lexLine propagates (from the edit, the
//   command or Context::update) with the Highlighter consistent: the line it was lexing counts
//   as not lexed, and the next edit or scroll resumes the lexing.
// - Lifetime: the Highlighter's connections are scoped; its destructor cancels its timer and
//   clears its layer when the TextEdit is alive. After TextEdit::destroyed it is inert (its timer
//   cancelled, every call harmless).
class Highlighter {
public:
    // Lines one idle update lexes at most.
    static constexpr std::size_t kIdleLines = 2000;
    // How far past the right prefix a newly shown view may end and still be lexed at once; also
    // the most lines an edit above the view re-lexes at once.
    static constexpr std::size_t kSyncLines = 200;

    // Starts highlighting `edit` with `lexer` (null: nothing). Lexes the view at once when it ends
    // within kSyncLines of the top.
    Highlighter(TextEdit& edit, std::shared_ptr<const Lexer> lexer, int priority = 0);
    ~Highlighter();
    Highlighter(const Highlighter&) = delete;
    Highlighter& operator=(const Highlighter&) = delete;

    // Switches the lexer and starts over (a command: it lexes the view at once). The same lexer
    // again does nothing.
    Highlighter& setLexer(std::shared_ptr<const Lexer> lexer);
    const std::shared_ptr<const Lexer>& lexer() const;
    // The span layer ("syntax") the spans go to.
    SpanLayerId layer() const;
    // Whether every line is lexed and right (true with a null lexer or once inert; false while
    // the TextEdit shows another document than the one lexed).
    bool complete() const;
    // The state `line` is entered with, when the line is in the right prefix; nullopt otherwise
    // (not lexed yet, lexed speculatively, past the document, or no lexer).
    std::optional<LexState> stateAt(std::size_t line) const;
    // The context the lexer interns into; cleared on every start-over.
    LexContext& context();

    // Counted work, for budgets: lines and bytes passed to lexLine, and idle slices run.
    struct Stats {
        std::uint64_t linesLexed = 0, bytesLexed = 0, idleSlices = 0;
    };
    const Stats& stats() const;
    void resetStats();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace wb::code
