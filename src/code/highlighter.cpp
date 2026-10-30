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
    static constexpr std::size_t kNoLine = SIZE_MAX;

    TextEdit* te;  // null once the TextEdit is destroyed (inert)
    std::shared_ptr<const Lexer> lexer;
    SpanLayerId layer = 0;
    // The document the states are of, by identity (TextDocument::id(): never reused, so a new
    // document at a freed one's address is not taken for it) and the revision last seen (a gap
    // means a change was missed).
    std::uint64_t docId = 0, knownRevision = 0;
    // A line whose spans in the layer are known to be non-empty (kNoLine: none known). TextEdit
    // drops every span on setDocument and on the document's reset; an empty canary is how a
    // replacement that leaves the same document (setDocument(B) then setDocument(A) in one
    // event) is seen. It moves with the lines and is re-picked when its line is re-lexed empty.
    std::size_t canary = kNoLine;
    std::vector<std::uint16_t> classMap;  // lexer class index - 1 -> TextEdit class
    std::vector<LineState> lines;       // one per document line; empty without a lexer
    std::size_t prefix = 0;             // the lines [0, prefix) are lexed and right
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

    bool canaryDropped() const {
        return canary != kNoLine && (canary >= lines.size() || te->lineSpans(layer, canary).empty());
    }
    // Whether the states and the layer are still those of the TextEdit's document.
    bool documentCurrent() const {
        const TextDocument& d = te->document();
        return d.id() == docId && d.revision() == knownRevision && !canaryDropped();
    }
    LexState entering(std::size_t line) const { return line > 0 ? lines[line - 1].out : 0; }
    bool consistent(std::size_t line) const { return lexStatesMatch(lines[line].in, entering(line)); }
    std::pair<std::size_t, std::size_t> view() const {
        const auto [first, last] = te->visibleLines();
        const std::size_t n = lines.size();
        return {std::min(first, n), std::min(last, n)};
    }
    bool hasSpans(std::size_t line) const { return !te->lineSpans(layer, line).empty(); }
    // Picks a canary when none is known: a shown line with spans, else one of the first
    // kSyncLines lines (bounded: a file with spans on neither keeps none until a lex finds one).
    void ensureCanary() {
        if (canary != kNoLine || !te) return;
        const auto [first, last] = view();
        for (std::size_t line = first; line < last; ++line)
            if (lines[line].in != kUnlexed && hasSpans(line)) return void(canary = line);
        for (std::size_t line = 0; line < std::min(lines.size(), kSyncLines); ++line)
            if (lines[line].in != kUnlexed && hasSpans(line)) return void(canary = line);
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
        if (canary == kNoLine ? hasSpans(line) : canary == line && !hasSpans(line))
            canary = canary == kNoLine ? line : kNoLine;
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
        canary = kNoLine;
        te->clearSpans(layer);
        if (!lexer) {
            cancelTimer();
            awaitingView = false;
            return;
        }
        awaitingView = true;
        const Run r = run();
        if (lexView && !showView()) return;
        if (!r.ok(*this)) return;
        ensureCanary();
        schedule();
    }

    void onChanged(const TextChange& c) {
        if (!te) return;
        if (te->document().id() != docId) return startOver(true);  // a change to a replaced one
        const bool gap = c.revision != knownRevision + 1;
        knownRevision = c.revision;
        if (!lexer) return;
        if (gap) return startOver(true);
        const std::size_t first = c.before.start.line;
        const std::size_t removed = c.before.end.line - first, added = c.after.end.line - first;
        if (first >= lines.size() || lines.size() - removed + added != te->document().lineCount())
            return startOver(true);
        // Shift the states (and the canary) by the line delta; the change's lines are not lexed.
        const auto at = lines.begin() + static_cast<std::ptrdiff_t>(first + 1);
        if (added > removed) lines.insert(at, added - removed, LineState{});
        else if (removed > added) lines.erase(at, at + static_cast<std::ptrdiff_t>(removed - added));
        std::fill_n(lines.begin() + static_cast<std::ptrdiff_t>(first), added + 1, LineState{});
        if (canary != kNoLine && canary >= first)
            canary = canary <= first + removed ? kNoLine : canary - removed + added;
        if (canaryDropped()) return startOver(true);  // the layer was dropped (setDocument A-B-A)
        const std::size_t n = lines.size();
        // When the change is inside the right prefix, the prefix's lines after it stay right
        // (shifted) and are what a matching state may resume.
        const bool inPrefix = prefix > first;
        std::size_t wasRight = 0;
        if (inPrefix) {
            wasRight = std::min(n, prefix > first + removed ? prefix - removed + added : first + added + 1);
            prefix = first;
        }
        // Re-lex at once from the change's first line until a line's entering state matches the
        // one it was lexed with, or the view's end; above the view at most kSyncLines lines.
        const auto [viewFirst, viewLast] = view();
        const Run r = run();
        const std::shared_ptr<const Lexer> lx = lexer;
        std::size_t line = first;
        for (std::size_t count = 1;; ++count) {
            if (!lexOne(r, *lx, line, entering(line))) return;
            ++line;
            if (inPrefix) prefix = line;
            if (line >= n) break;
            if (lexStatesMatch(lines[line].in, lines[line - 1].out)) {  // the rest is as it was
                if (inPrefix) prefix = std::max(line, wasRight);
                break;
            }
            if (line >= viewLast) break;                        // past the view: later
            if (line < viewFirst && count >= kSyncLines) break;  // far above it: later
        }
        ensureCanary();
        schedule();
    }

    void onVisible() {
        if (!te) return;
        if (!documentCurrent()) return startOver(true);  // lexes this view
        if (!lexer) return;
        awaitingView = false;
        const Run r = run();
        if (!showView() || !r.ok(*this)) return;
        ensureCanary();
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
        ensureCanary();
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
        canary = kNoLine;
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
