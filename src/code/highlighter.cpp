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
    SpanLayerId layer = 0;
    std::shared_ptr<TextDocument> doc;  // the document the states are of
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

    explicit Impl(TextEdit& edit) : te(&edit) {}

    bool documentCurrent() const { return te->sharedDocument() == doc; }
    LexState entering(std::size_t line) const { return line > 0 ? lines[line - 1].out : 0; }
    bool consistent(std::size_t line) const { return lexStatesMatch(lines[line].in, entering(line)); }
    std::pair<std::size_t, std::size_t> view() const {
        const auto [first, last] = te->visibleLines();
        const std::size_t n = lines.size();
        return {std::min(first, n), std::min(last, n)};
    }

    // Lexes `line` entered in `in` into the layer. False when the Highlighter was destroyed or
    // started over meanwhile (then nothing of it may be touched, or nothing more done).
    bool lexOne(const Run& r, const Lexer& lx, std::size_t line, LexState in) {
        lines[line].in = kUnlexed;  // a throwing lexLine leaves the line unlexed
        doc->lineText(line, text);
        const LexState out = lx.lexLine(text, in, lexCtx, spans);
        if (!r.ok(*this)) return false;
        for (TextSpan& s : spans)  // class 0 (dropped by setLineSpans) for indices out of range
            s.cls = s.cls >= 1 && s.cls <= classMap.size() ? classMap[s.cls - 1] : std::uint16_t{0};
        te->setLineSpans(layer, line, spans);
        lines[line] = {in, out};
        ++stats.linesLexed;
        stats.bytesLexed += text.size();
        return true;
    }

    // Extends the right prefix to `end`, lexing at most `budget` lines. Returns the lines lexed,
    // or nullopt when the loop was cut short by a destruction or a start-over.
    std::optional<std::uint64_t> extendPrefix(std::size_t end, std::uint64_t budget) {
        const Run r = run();
        const std::shared_ptr<const Lexer> lx = lexer;
        std::uint64_t lexed = 0;
        for (end = std::min(end, lines.size()); prefix < end && lexed < budget; ++prefix) {
            if (consistent(prefix)) continue;
            if (!lexOne(r, *lx, prefix, entering(prefix))) return std::nullopt;
            ++lexed;
        }
        return lexed;
    }

    // A newly shown view: lexed at once when it ends at most kSyncLines past the prefix.
    bool showView(std::size_t last) {
        if (last <= prefix || last > prefix + kSyncLines) return true;
        return extendPrefix(last, SIZE_MAX).has_value();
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
    // cleared, the view is lexed when it ends within kSyncLines of the top, and the idle timer
    // restarts, skipping its first update.
    void startOver() {
        ++epoch;
        if (doc != te->sharedDocument()) {
            doc = te->sharedDocument();
            changedConn = doc->changed.connect([this](const TextChange& c) { onChanged(c); });
            resetConn = doc->reset.connect([this] { startOver(); });
        }
        lexCtx.clear();
        lines.assign(lexer ? doc->lineCount() : 0, LineState{});
        prefix = 0;
        te->clearSpans(layer);
        if (!lexer) {
            cancelTimer();
            awaitingView = false;
            return;
        }
        awaitingView = true;
        const Run r = run();
        if (!showView(view().second)) return;
        if (r.ok(*this)) schedule();
    }

    void onChanged(const TextChange& c) {
        if (!te) return;
        if (!documentCurrent()) return startOver();
        if (!lexer) return;
        const std::size_t first = c.before.start.line;
        const std::size_t removed = c.before.end.line - first, added = c.after.end.line - first;
        if (first >= lines.size() || lines.size() - removed + added != doc->lineCount()) return startOver();
        // Shift the states by the line delta; the change's lines are not lexed.
        const auto at = lines.begin() + static_cast<std::ptrdiff_t>(first + 1);
        if (added > removed) lines.insert(at, added - removed, LineState{});
        else if (removed > added) lines.erase(at, at + static_cast<std::ptrdiff_t>(removed - added));
        std::fill_n(lines.begin() + static_cast<std::ptrdiff_t>(first), added + 1, LineState{});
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
        schedule();
    }

    void onVisible() {
        if (!te) return;
        if (!documentCurrent()) startOver();  // lexes this view already
        if (!lexer) return;
        awaitingView = false;
        const Run r = run();
        if (!showView(view().second) || !r.ok(*this)) return;
        schedule();
    }

    // One idle slice: at most kIdleLines lines, the shown lines first.
    void idle() {
        timer = TimerId::Invalid;
        if (!te || !lexer) return;
        if (!documentCurrent()) return startOver();
        if (awaitingView) {
            awaitingView = false;
            return schedule();
        }
        ++stats.idleSlices;
        const Run r = run();
        const std::shared_ptr<const Lexer> lx = lexer;
        std::uint64_t lexed = 0;
        const auto [viewFirst, viewLast] = view();
        if (viewFirst > prefix) {
            // Speculatively: the first shown line from the stored end state of the line before
            // it (0 when not lexed), each next one from its predecessor; a line already lexed
            // from that state is left alone. The prefix corrects them when it arrives.
            for (std::size_t line = viewFirst; line < viewLast && lexed < kIdleLines; ++line) {
                const LexState stored = lines[line].in, from = entering(line);
                if (stored != kUnlexed && (line == viewFirst || stored == from)) continue;
                if (!lexOne(r, *lx, line, from)) return;
                ++lexed;
            }
        }
        if (!extendPrefix(lines.size(), kIdleLines - lexed)) return;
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
        doc.reset();
    }

    void setLexer(std::shared_ptr<const Lexer> l) {
        lexer = std::move(l);
        classMap.clear();
        if (!te) return;
        if (lexer)
            for (std::string_view name : lexer->classes()) classMap.push_back(te->spanClass(name));
        startOver();
    }
};

Highlighter::Highlighter(TextEdit& edit, std::shared_ptr<const Lexer> lexer, int priority)
    : impl_(std::make_unique<Impl>(edit)) {
    Impl& h = *impl_;
    h.layer = edit.spanLayer("syntax", priority);
    h.visibleConn = edit.visibleLinesChanged.connect([&h](std::size_t, std::size_t) { h.onVisible(); });
    h.editedConn = edit.edited.connect([&h] {
        if (h.te && !h.documentCurrent()) h.startOver();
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
