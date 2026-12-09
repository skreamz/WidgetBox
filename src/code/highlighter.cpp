#include "widgetbox/code/highlighter.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"

namespace wb::code {

namespace {

// The entering state of a line not lexed (or whose lex threw). It has the lossy bit, so it
// matches no state and such a line is always lexed again.
constexpr LexState kUnlexed = ~LexState{0};

// A line's states: the one it was lexed with and the one at its end (16 bytes).
struct LineState {
    LexState in = kUnlexed, out = 0;
};

}  // namespace

struct Highlighter::Impl {
    TextEdit* te;  // null once the TextEdit is destroyed (inert)
    std::shared_ptr<const Lexer> lexer;
    SpanLayerId layer = SpanLayerId::Invalid;
    // The document the states are of, by identity (TextDocument::id(): never reused, so a new
    // document at a freed one's address is not taken for it) and the revision last seen (a gap
    // means a change was missed).
    std::uint64_t docId = 0, knownRevision = 0;
    // TextEdit::spanGeneration() when the layer was last cleared here: it changes whenever
    // TextEdit drops every span (setDocument, also A-B-A in one event; the document's reset).
    std::uint64_t spanGen = 0;
    std::vector<std::uint16_t> classMap;  // lexer class index - 1 -> TextEdit class
    std::vector<LineState> lines;       // one per document line; empty without a lexer
    std::size_t prefix = 0;             // the lines [0, prefix) are lexed and right
    // The edit call in progress (TextChange::remaining > 0 until its last change): the first
    // lines of its changes, and the right prefix as it was before it, shifted through them.
    std::vector<std::size_t> dirty;
    std::size_t batchRight = 0;
    bool awaitingView = false;          // a start-over's first idle update is skipped
    LexContext lexCtx;
    Stats stats;
    Context* timerCtx = nullptr;
    TimerId timer = TimerId::Invalid;
    // Re-entrancy (a host lexer is host code): `alive` is cleared by the destructor and `epoch`
    // bumped by every start-over, so a loop stops when either happens under it.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    std::uint64_t epoch = 0;
    std::string text;
    std::vector<TextSpan> spans;
    ScopedConnection changedConn, resetConn, visibleConn, editedConn, goneConn;

    // A loop's view of the Highlighter: still alive and not started over since the loop began.
    struct Run {
        std::shared_ptr<bool> alive;
        std::uint64_t epoch;
        bool ok(const Impl& h) const { return *alive && h.epoch == epoch; }
    };
    Run run() const { return {alive, epoch}; }

    // A slice's budget: lines and bytes lexed so far against their caps.
    struct Budget {
        std::uint64_t maxLines, maxBytes, lines = 0, bytes = 0;
        bool left() const { return lines < maxLines && bytes < maxBytes; }
    };

    explicit Impl(TextEdit& edit) : te(&edit) {}

    // Whether the states and the layer are still those of the TextEdit's document.
    bool documentCurrent() const {
        const TextDocument& d = te->document();
        return d.id() == docId && d.revision() == knownRevision && te->spanGeneration() == spanGen;
    }
    LexState entering(std::size_t line) const { return line > 0 ? lines[line - 1].out : 0; }
    bool consistent(std::size_t line) const { return lexStatesMatch(lines[line].in, entering(line)); }
    std::pair<std::size_t, std::size_t> view() const {
        const auto [first, last] = te->visibleLines();
        const std::size_t n = lines.size();
        return {std::min(first, n), std::min(last, n)};
    }
    // Lexes `line` entered in `in` into the layer. False when the Highlighter was destroyed or
    // started over meanwhile (then nothing of it may be touched, or nothing more done).
    bool lexOne(const Run& r, const Lexer& lx, std::size_t line, LexState in, Budget* budget = nullptr) {
        lines[line].in = kUnlexed;  // a throwing lexLine leaves the line unlexed
        te->document().lineText(line, text);
        const LexState out = lx.lexLine(text, in, lexCtx, spans);
        if (!r.ok(*this)) return false;
        for (TextSpan& s : spans)  // class 0 (dropped by setLineSpans) for indices out of range
            s.cls = s.cls >= 1 && s.cls <= classMap.size() ? classMap[s.cls - 1] : std::uint16_t{0};
        te->setLineSpans(layer, line, spans);
        lines[line] = {in, out};
        ++stats.linesLexed;
        stats.bytesLexed += text.size();
        if (budget) {
            ++budget->lines;
            budget->bytes += text.size();
        }
        return true;
    }

    // Extends the right prefix to `end` within `budget`. False when cut short by a destruction or
    // a start-over.
    bool extendPrefix(std::size_t end, Budget& budget) {
        const Run r = run();
        const std::shared_ptr<const Lexer> lx = lexer;
        for (end = std::min(end, lines.size()); prefix < end && budget.left(); ++prefix) {
            if (consistent(prefix)) continue;
            if (!lexOne(r, *lx, prefix, entering(prefix), &budget)) return false;
        }
        return true;
    }

    // The shown lines past the prefix, speculatively: the first from the stored end state of the
    // line before it (0 when not lexed), each next one from its predecessor; a line already
    // lexed from that state is left alone. The prefix corrects them when it arrives.
    bool speculateView(Budget& budget) {
        const auto [first, last] = view();
        if (first <= prefix) return true;
        const Run r = run();
        const std::shared_ptr<const Lexer> lx = lexer;
        for (std::size_t line = first; line < last && budget.left(); ++line) {
            const LexState stored = lines[line].in, from = entering(line);
            if (stored != kUnlexed && (line == first || stored == from)) continue;
            if (!lexOne(r, *lx, line, from, &budget)) return false;
        }
        return true;
    }

    // A newly shown view: lexed at once as the prefix when it ends at most kSyncLines past it;
    // farther (a jump, a paste or an undo that scrolled), its first kSyncLines lines are lexed
    // speculatively, so no shown line waits for the idle timer.
    bool showView() {
        const std::size_t last = view().second;
        if (last <= prefix) return true;
        Budget unbounded{SIZE_MAX, SIZE_MAX};
        if (last <= prefix + kSyncLines) return extendPrefix(last, unbounded);
        Budget b{kSyncLines, SIZE_MAX};
        return speculateView(b);
    }

    void cancelTimer() {
        if (timer != TimerId::Invalid && timerCtx) timerCtx->cancelTimer(timer);
        timer = TimerId::Invalid;
    }

    void schedule() {
        if (!te || !lexer || timer != TimerId::Invalid) return;
        if (prefix >= lines.size() && documentCurrent()) {
            awaitingView = false;
            return;
        }
        Context* c = te->context();
        if (!c) return;  // not in a window: the first visibleLinesChanged schedules
        timerCtx = c;
        timer = c->addTimer(0, [this] { idle(); });
    }

    // Starts over on the TextEdit's current document: the layer, the states and the context are
    // cleared and the idle timer restarts, skipping its first update. With `lexView`, the view
    // is lexed at once (showView); from the document's reset it is not: TextEdit's own reset
    // handler may run after this one (it reconnects on setDocument) and drop the spans, and the
    // visibleLinesChanged it owes after a reset lexes the view in the same frame.
    void startOver(bool lexView) {
        ++epoch;
        TextDocument& d = te->document();
        if (d.id() != docId) {
            docId = d.id();
            changedConn = d.changed.connect([this](const TextChange& c) { onChanged(c); });
            resetConn = d.reset.connect([this] { startOver(false); });
        }
        knownRevision = d.revision();
        lexCtx.clear();
        lines.assign(lexer ? d.lineCount() : 0, LineState{});
        prefix = 0;
        dirty.clear();
        te->clearSpans(layer);
        spanGen = te->spanGeneration();
        if (!lexer) {
            cancelTimer();
            awaitingView = false;
            return;
        }
        awaitingView = true;
        const Run r = run();
        if (lexView && !showView()) return;
        if (!r.ok(*this)) return;
        schedule();
    }

    // Per edit call (TextChange::remaining): each change shifts the states and records its first
    // line as dirty; the last change re-lexes the dirty lines once each (flush), so typing at 500
    // carets on one line lexes it once, not 500 times.
    void onChanged(const TextChange& c) {
        if (!te) return;
        if (te->document().id() != docId) return startOver(true);  // a change to a replaced one
        const bool gap = c.revision != knownRevision + 1;
        knownRevision = c.revision;
        if (!lexer) return;
        // A missed change, or every span dropped (setDocument away and back) since the last.
        if (gap || te->spanGeneration() != spanGen) return startOver(true);
        const std::size_t first = c.before.start.line;
        const std::size_t removed = c.before.end.line - first, added = c.after.end.line - first;
        if (first >= lines.size() || lines.size() - removed + added != te->document().lineCount())
            return startOver(true);
        // Shift the states by the line delta; the change's lines are not lexed.
        const auto at = lines.begin() + static_cast<std::ptrdiff_t>(first + 1);
        if (added > removed) lines.insert(at, added - removed, LineState{});
        else if (removed > added) lines.erase(at, at + static_cast<std::ptrdiff_t>(removed - added));
        std::fill_n(lines.begin() + static_cast<std::ptrdiff_t>(first), added + 1, LineState{});
        const std::size_t n = lines.size();
        // The right prefix before the call, shifted: the lines below it that no change touched stay
        // right, and are what a matching state may resume.
        if (dirty.empty()) batchRight = prefix;
        if (batchRight > first + removed) batchRight = batchRight - removed + added;
        else if (batchRight > first) batchRight = std::min(n, first + added + 1);
        prefix = std::min(prefix, first);
        // The dirty lines move with the change; those it replaced become its first line.
        for (std::size_t& d : dirty)
            if (d > first + removed) d = d - removed + added;
            else if (d > first) d = first;
        dirty.push_back(first);
        if (c.remaining == 0) flush();
    }

    // Re-lexes from each dirty line (ascending, each line once) until a line's entering state
    // matches the one it was lexed with, or the view's end; above the view at most kSyncLines
    // lines a run.
    void flush() {
        std::vector<std::size_t> starts = std::move(dirty);
        dirty.clear();
        std::sort(starts.begin(), starts.end());
        starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
        const std::size_t n = lines.size();
        const auto [viewFirst, viewLast] = view();
        const Run r = run();
        const std::shared_ptr<const Lexer> lx = lexer;
        std::size_t lexedTo = 0;
        for (std::size_t i = 0; i < starts.size(); ++i) {
            const std::size_t start = starts[i];
            if (start >= n || start < lexedTo) continue;  // a run before re-lexed it already
            const bool extendsPrefix = prefix == start;
            std::size_t line = start;
            bool matched = false;
            for (std::size_t count = 1;; ++count) {
                if (!lexOne(r, *lx, line, entering(line))) return;
                ++line;
                if (extendsPrefix) prefix = line;
                if (line >= n) break;
                if (lexStatesMatch(lines[line].in, lines[line - 1].out)) {  // the rest is as it was
                    matched = true;
                    break;
                }
                if (line >= viewLast) break;                        // past the view: later
                if (line < viewFirst && count >= kSyncLines) break;  // far above it: later
            }
            lexedTo = line;
            if (extendsPrefix && matched) {
                // Right up to the next dirty line, within what was right before the call.
                const auto next = std::upper_bound(starts.begin(), starts.end(), line);
                prefix = std::max(line, std::min(next == starts.end() ? n : *next, batchRight));
            }
        }
        schedule();
    }

    void onVisible() {
        if (!te) return;
        if (!documentCurrent()) return startOver(true);  // lexes this view
        if (!lexer) return;
        awaitingView = false;
        const Run r = run();
        if (!showView() || !r.ok(*this)) return;
        schedule();
    }

    // One idle slice: at most kIdleLines lines and about kIdleBytes bytes, the shown lines first.
    void idle() {
        timer = TimerId::Invalid;
        if (!te || !lexer) return;
        if (!documentCurrent()) return startOver(true);
        if (awaitingView) {
            awaitingView = false;
            return schedule();
        }
        ++stats.idleSlices;
        const Run r = run();
        Budget budget{kIdleLines, kIdleBytes};
        if (!speculateView(budget) || !extendPrefix(lines.size(), budget)) return;
        if (!r.ok(*this)) return;
        schedule();
    }

    void onDestroyed() {
        cancelTimer();
        te = nullptr;
        ++epoch;
        changedConn.disconnect();
        resetConn.disconnect();
        visibleConn.disconnect();
        editedConn.disconnect();
        goneConn.disconnect();
        lines = {};
        prefix = 0;
    }

    void setLexer(std::shared_ptr<const Lexer> l) {
        lexer = std::move(l);
        classMap.clear();
        if (!te) return;
        if (lexer)
            for (std::string_view name : lexer->classes()) classMap.push_back(te->spanClass(name));
        startOver(true);
    }
};

Highlighter::Highlighter(TextEdit& edit, std::shared_ptr<const Lexer> lexer, int priority)
    : impl_(std::make_unique<Impl>(edit)) {
    Impl& h = *impl_;
    h.layer = edit.spanLayer("syntax", priority);
    h.visibleConn = edit.visibleLinesChanged.connect([&h](std::size_t, std::size_t) { h.onVisible(); });
    h.editedConn = edit.edited.connect([&h] {
        if (h.te && h.lexer && !h.documentCurrent()) h.startOver(true);
    });
    h.goneConn = edit.destroyed.connect([&h] { h.onDestroyed(); });
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = edit.context()) guard.emplace(*c);
    h.setLexer(std::move(lexer));
}

Highlighter::~Highlighter() {
    Impl& h = *impl_;
    *h.alive = false;
    if (!h.te) return;
    h.cancelTimer();
    h.te->clearSpans(h.layer);
}

Highlighter& Highlighter::setLexer(std::shared_ptr<const Lexer> lexer) {
    Impl& h = *impl_;
    if (lexer == h.lexer) return *this;
    std::optional<Context::DispatchGuard> guard;
    if (h.te)
        if (Context* c = h.te->context()) guard.emplace(*c);
    h.setLexer(std::move(lexer));
    return *this;
}

const std::shared_ptr<const Lexer>& Highlighter::lexer() const { return impl_->lexer; }

SpanLayerId Highlighter::layer() const { return impl_->layer; }

bool Highlighter::complete() const {
    const Impl& h = *impl_;
    if (!h.te || !h.lexer) return true;
    return h.documentCurrent() && h.prefix >= h.lines.size();
}

std::optional<LexState> Highlighter::stateAt(std::size_t line) const {
    const Impl& h = *impl_;
    if (!h.te || !h.lexer || !h.documentCurrent() || line >= h.prefix) return std::nullopt;
    return h.lines[line].in;
}

LexContext& Highlighter::context() { return impl_->lexCtx; }

const Highlighter::Stats& Highlighter::stats() const { return impl_->stats; }

void Highlighter::resetStats() { impl_->stats = {}; }

}  // namespace wb::code
