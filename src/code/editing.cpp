#include "widgetbox/code/editing.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "lex_scan.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"

namespace wb::code {
namespace {

using detail::isBlank;
using detail::isIdentByte;
using detail::isIdentStart;

constexpr bool isPrimary(const Modifiers& m) { return (m.ctrl || m.super) && !m.alt; }

// ---- positions through one applyEdits ----------------------------------------------------------

// Which side of a text inserted exactly at a position the position goes to.
enum class Bias { Before, After };

// The end of `text` inserted at `start`.
TextPosition endOfInsert(TextPosition start, std::string_view text) {
    const std::size_t lastBreak = text.rfind('\n');
    if (lastBreak == std::string_view::npos) return {start.line, start.column + text.size()};
    const auto breaks = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n'));
    return {start.line + breaks, text.size() - lastBreak - 1};
}

// Where `p` lands after `edits` (sorted by start, not overlapping: one applyEdits) are applied:
// a position inside a replaced range goes to its start; one at an insertion point goes before
// the inserted text (Before) or after it (After). Edits are applied last to first, as
// TextDocument::applyEdits does, so each range is still valid when it is reached.
TextPosition mapThrough(TextPosition p, const std::vector<TextReplace>& edits, Bias bias) {
    for (auto it = edits.rbegin(); it != edits.rend(); ++it) {
        const TextRange& r = it->range;
        if (p < r.start) continue;
        if (p == r.start && (!r.empty() || bias == Bias::Before)) continue;
        if (p < r.end) {
            p = r.start;
            continue;
        }
        const TextPosition e = endOfInsert(r.start, it->text);
        if (p.line == r.end.line) p = {e.line, e.column + (p.column - r.end.column)};
        else p.line = p.line - r.end.line + e.line;
    }
    return p;
}

// One applyEdits of `edits` with the selections then set to `after` with the primary they had:
// applyEdits keeps the primary's index among the selections as its edit left them, and a
// whole-line replacement can merge the carets inside it first. setSelections after the event's
// edit keeps the typing run and updates the undo step's selections-after. Nothing more when a
// handler destroyed the TextEdit or the edit was refused.
void applyKeepingPrimary(TextEdit& te, std::vector<TextReplace> edits, std::vector<TextSelection> after, EditMerge merge) {
    const std::size_t primary = te.primary();
    bool alive = true;
    const ScopedConnection watch = te.destroyed.connect([&alive] { alive = false; });
    const std::vector<TextRange> ranges = te.applyEdits(std::move(edits), after, merge);
    if (alive && !ranges.empty()) te.setSelections(std::move(after), primary);
}

void sortEdits(std::vector<TextReplace>& edits) {
    std::ranges::stable_sort(edits, [](const TextReplace& a, const TextReplace& b) { return a.range.start < b.range.start; });
}

// ---- lines and indents -------------------------------------------------------------------------

std::size_t indentEnd(std::string_view line) { return detail::skipBlanks(line, 0); }

// Display columns of a run of spaces and tabs.
std::size_t indentColumns(std::string_view ws, int tabWidth) {
    const auto tab = static_cast<std::size_t>(std::max(1, tabWidth));
    std::size_t cols = 0;
    for (const char c : ws) cols = c == '\t' ? (cols / tab + 1) * tab : cols + 1;
    return cols;
}

std::string indentUnit(const TextEdit& te) {
    return te.indentUsingSpaces() ? std::string(static_cast<std::size_t>(te.indentWidth()), ' ') : std::string("\t");
}

std::size_t unitColumns(const TextEdit& te) {
    return static_cast<std::size_t>(te.indentUsingSpaces() ? te.indentWidth() : te.tabWidth());
}

// `ws` less one indent unit: a trailing tab, or up to indentWidth() trailing spaces.
std::string removeUnit(std::string ws, const TextEdit& te) {
    if (!ws.empty() && ws.back() == '\t') {
        ws.pop_back();
        return ws;
    }
    for (int k = 0; k < te.indentWidth() && !ws.empty() && ws.back() == ' '; ++k) ws.pop_back();
    return ws;
}

// The most lines electric dedent looks up for the previous non-blank line.
constexpr std::size_t kMaxLookBack = 1000;

// Whether a line indented `ws` should lose a unit: it is indented, and not already a unit (or
// more) left of the previous non-blank line.
bool shouldDedent(const TextEdit& te, std::size_t line, std::string_view ws) {
    const std::size_t cols = indentColumns(ws, te.tabWidth());
    if (cols == 0) return false;
    std::size_t prevCols = 0;
    std::string text;
    for (std::size_t l = line, k = 0; l > 0 && k < kMaxLookBack; ++k) {
        te.document().lineText(--l, text);
        const std::size_t end = indentEnd(text);
        if (end < text.size()) {
            prevCols = indentColumns(std::string_view(text).substr(0, end), te.tabWidth());
            break;
        }
    }
    return cols + unitColumns(te) > prevCols;
}

// The lines each selection touches ([first, last]; a selection ending at a line's start does
// not touch that line, as Tab's indent), merged into sorted blocks of adjacent lines.
struct Block {
    std::size_t first, last;
    std::size_t size() const { return last - first + 1; }
};

std::pair<std::size_t, std::size_t> touchedLines(const TextSelection& s) {
    const TextRange r = s.range();
    std::size_t last = r.end.line;
    if (last > r.start.line && r.end.column == 0) --last;
    return {r.start.line, last};
}

std::vector<Block> touchedBlocks(const TextEdit& te) {
    std::vector<Block> blocks;
    for (const TextSelection& s : te.selections()) {
        const auto [first, last] = touchedLines(s);
        blocks.push_back({first, last});
    }
    std::ranges::sort(blocks, [](const Block& a, const Block& b) { return a.first < b.first; });
    std::vector<Block> merged;
    for (const Block& b : blocks) {
        if (!merged.empty() && b.first <= merged.back().last + 1) merged.back().last = std::max(merged.back().last, b.last);
        else merged.push_back(b);
    }
    return merged;
}

std::string joinLines(const TextDocument& doc, std::size_t first, std::size_t last) {
    std::string out;
    for (std::size_t l = first; l <= last; ++l) {
        if (l > first) out += '\n';
        out += doc.lineText(l);
    }
    return out;
}

TextRange wholeLines(const TextDocument& doc, std::size_t first, std::size_t last) {
    return {{first, 0}, {last, doc.lineLength(last)}};
}

// ---- the state a line is entered with ------------------------------------------------------------

// The Highlighter's state for `line` and its context, when it lexes with `lexer` and has the
// line in its right prefix; else state 0 (exact for line 0) and `local`, cleared.
std::pair<LexState, LexContext*> enteringState(const Lexer& lexer, Highlighter* hl, LexContext& local, std::size_t line) {
    if (hl && hl->lexer().get() == &lexer && line > 0)
        if (const std::optional<LexState> st = hl->stateAt(line)) return {*st, &hl->context()};
    local.clear();
    return {0, &local};
}

}  // namespace

// ==== AutoIndentPlugin ===============================================================================

struct AutoIndentPlugin::Impl {
    std::shared_ptr<const Lexer> lexer;
    Highlighter* hl;
    LexContext local;
    ScopedConnection gone;
};

AutoIndentPlugin::AutoIndentPlugin(std::shared_ptr<const Lexer> lexer, Highlighter* highlighter)
    : impl_(std::make_unique<Impl>(Impl{std::move(lexer), highlighter, {}, {}})) {}

AutoIndentPlugin::~AutoIndentPlugin() = default;

void AutoIndentPlugin::attached(TextEdit& te) {
    Impl& p = *impl_;
    p.gone = te.destroyed.connect([&p] { p.hl = nullptr; });
}

bool AutoIndentPlugin::keyDown(TextEdit& te, const KeyEvent& k) {
    Impl& p = *impl_;
    if (k.key != Key::Enter || k.mods.ctrl || k.mods.alt || k.mods.super || te.readOnly() || !p.lexer) return false;
    const Lexer& lexer = *p.lexer;
    const TextDocument& doc = te.document();
    const std::string unit = indentUnit(te);
    const std::vector<TextSelection> sels = te.selections();
    std::vector<TextReplace> edits;
    // Per selection: its newline edit's range start and where the caret goes in the inserted text.
    struct Target {
        TextPosition start;
        std::size_t column;
    };
    std::vector<Target> targets;
    std::optional<std::size_t> lastLine;  // the last line a selection ended on
    std::string line, endLine;
    for (const TextSelection& s : sels) {
        const TextRange r = s.range();
        doc.lineText(r.start.line, line);
        const std::size_t col = std::min(r.start.column, line.size());
        const std::size_t wsEnd = indentEnd(line);
        std::string indent = line.substr(0, std::min(wsEnd, col));
        const std::string_view before = std::string_view(line).substr(0, col);
        // Electric dedent of a keyword line on Enter (P21), once per line.
        const bool firstOnLine = !lastLine || *lastLine < r.start.line;
        if (firstOnLine && col > wsEnd && isIdentStart(static_cast<unsigned char>(line[wsEnd])) &&
            lexer.dedentsLine(before.substr(wsEnd)) && shouldDedent(te, r.start.line, indent)) {
            indent = removeUnit(indent, te);
            edits.push_back({{{r.start.line, 0}, {r.start.line, wsEnd}}, indent});
        }
        auto [state, ctx] = enteringState(lexer, p.hl, p.local, r.start.line);
        const int change = lexer.indentChange(before, state, *ctx);
        if (r.end.line == r.start.line) endLine = line;
        else doc.lineText(r.end.line, endLine);
        bool between = false;
        if (col > 0 && r.end.column < endLine.size())
            for (const auto& [open, close] : lexer.config().brackets)
                if (line[col - 1] == open && endLine[r.end.column] == close) between = true;
        std::string text;
        std::size_t caretColumn = 0;
        if (between) {
            text = "\n" + indent + unit + "\n" + indent;
            caretColumn = indent.size() + unit.size();
        } else {
            std::string inner = change > 0 ? indent + unit : change < 0 ? removeUnit(indent, te) : indent;
            caretColumn = inner.size();
            text = "\n" + inner;
        }
        edits.push_back({r, std::move(text)});
        targets.push_back({r.start, caretColumn});
        lastLine = r.end.line;
    }
    std::vector<TextSelection> after;
    after.reserve(targets.size());
    for (const Target& t : targets) {
        const TextPosition start = mapThrough(t.start, edits, Bias::Before);
        const TextPosition c{start.line + 1, t.column};
        after.push_back({c, c});
    }
    applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never);
    return true;
}

bool AutoIndentPlugin::textInput(TextEdit& te, std::string_view text) {
    Impl& p = *impl_;
    if (!p.lexer || text.size() != 1 || text[0] == '\n' || text[0] == '\t') return false;
    const Lexer& lexer = *p.lexer;
    const auto typed = static_cast<unsigned char>(text[0]);
    const bool closerNow = lexer.dedentsLine(text);  // a closing bracket: at once
    const bool wordEnds = !isIdentByte(typed);       // a keyword: when its word has ended (P21)
    if (!closerNow && !wordEnds) return false;
    const std::vector<TextSelection> sels = te.selections();
    if (std::ranges::any_of(sels, [](const TextSelection& s) { return !s.empty(); })) return false;
    const TextDocument& doc = te.document();
    std::vector<TextReplace> edits;
    bool any = false;
    std::optional<std::size_t> lastLine;
    std::string line;
    for (const TextSelection& s : sels) {
        const TextPosition c = s.caret;
        doc.lineText(c.line, line);
        const std::size_t col = std::min(c.column, line.size());
        const std::size_t wsEnd = indentEnd(line);
        bool dedent = false;
        if (!lastLine || *lastLine < c.line) {
            if (closerNow && col == wsEnd) dedent = true;
            else if (wordEnds && col > wsEnd && isIdentStart(static_cast<unsigned char>(line[wsEnd])) &&
                     lexer.dedentsLine(std::string_view(line).substr(wsEnd, col - wsEnd)))
                dedent = true;
            if (dedent) dedent = shouldDedent(te, c.line, std::string_view(line).substr(0, wsEnd));
        }
        if (dedent) {
            edits.push_back({{{c.line, 0}, {c.line, wsEnd}}, removeUnit(line.substr(0, wsEnd), te)});
            any = true;
        }
        edits.push_back({{c, c}, std::string(text)});
        lastLine = c.line;
    }
    if (!any) return false;
    std::vector<TextSelection> after;
    after.reserve(sels.size());
    for (const TextSelection& s : sels) {
        const TextPosition c = mapThrough(s.caret, edits, Bias::After);
        after.push_back({c, c});
    }
    applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Typing);
    return true;
}

// ==== PairingPlugin ==================================================================================

struct PairingPlugin::Impl {
    // A closer this plug-in inserted: `closeLen` copies of `close` at closeCol on `line`, the
    // text between the pair is [openEnd, closeCol), and the opener `open` is at openEnd - 1.
    // `pair`: Backspace right between deletes both.
    struct Inserted {
        std::size_t line, openEnd, closeCol, closeLen;
        char open, close;
        bool pair;
    };
    // The most inserted closers remembered (the oldest are forgotten).
    static constexpr std::size_t kMaxInserted = 16384;

    std::shared_ptr<const Lexer> lexer;
    Highlighter* hl;
    LexContext local;
    std::vector<TextSpan> spans;
    std::vector<Inserted> inserted;
    std::uint64_t docId = 0;
    ScopedConnection gone, changedConn, resetConn;

    void forget() { inserted.clear(); }

    // Follows the TextEdit's document (setDocument emits nothing, so every hook checks).
    void watch(TextEdit& te) {
        TextDocument& d = te.document();
        if (d.id() == docId) return;
        docId = d.id();
        forget();
        changedConn = d.changed.connect([this](const TextChange& c) { onChanged(c); });
        resetConn = d.reset.connect([this] { forget(); });
    }

    void remember(Inserted e) {
        if (inserted.size() >= kMaxInserted) inserted.erase(inserted.begin());
        inserted.push_back(e);
    }

    // Maps the inserted closers through one change; drops those it touches otherwise than
    // between their opener and closer on their line.
    void onChanged(const TextChange& c) {
        if (inserted.empty()) return;
        const TextRange& b = c.before;
        const TextRange& a = c.after;
        const bool oneLine = b.start.line == b.end.line && a.start.line == a.end.line;
        std::erase_if(inserted, [&](Inserted& e) {
            const std::size_t openCol = e.openEnd - 1;
            if (b.end.line < e.line) {
                e.line = e.line - b.end.line + a.end.line;
                return false;
            }
            if (b.start.line > e.line) return false;
            if (b.start.line == e.line && b.start.column >= e.closeCol + e.closeLen) return false;  // after it
            if (!oneLine) {
                // A change ending on the line before the opener moves the pair with it.
                if (b.start.line < e.line && b.end.line == e.line && b.end.column <= openCol) {
                    const std::size_t shift = a.end.column, from = b.end.column;
                    e.line = a.end.line;
                    e.openEnd = e.openEnd - from + shift;
                    e.closeCol = e.closeCol - from + shift;
                    return false;
                }
                return true;
            }
            const std::size_t removed = b.end.column - b.start.column, added = a.end.column - a.start.column;
            if (b.end.column <= openCol) {  // before the opener: the pair moves
                e.openEnd = e.openEnd - removed + added;
                e.closeCol = e.closeCol - removed + added;
                return false;
            }
            if (b.start.column >= e.openEnd && b.end.column <= e.closeCol) {  // between
                e.closeCol = e.closeCol - removed + added;
                return false;
            }
            return true;
        });
    }

    // Whether `col` of `line` (text `text`) is inside a string or comment, by the Highlighter.
    bool insideStringOrComment(TextEdit& te, std::size_t line, std::string_view text, std::size_t col) {
        if (!hl || hl->lexer() != lexer) return false;
        const detail::NonCodeClasses nc = detail::nonCodeClasses(*lexer);
        if (!nc.any()) return false;
        std::optional<LexState> state;
        LexContext* ctx = &local;
        if (line == 0) {
            state = 0;
            local.clear();
        } else if ((state = hl->stateAt(line))) {
            ctx = &hl->context();
        }
        if (state) {
            // Lex the text before the caret and a probe byte: the probe is inside a string or
            // comment exactly when text typed at the caret would be (an unterminated string
            // ends where the line does, so the spans alone cannot tell).
            std::string probe(text.substr(0, col));
            probe += '\x01';
            lexer->lexLine(probe, *state, *ctx, spans);
            return std::ranges::any_of(spans, [&](const TextSpan& sp) {
                return nc.contains(sp.cls) && sp.begin <= col && col < sp.end;
            });
        }
        // Not lexed from the top yet: the spans shown, strictly around the caret.
        for (const TextSpan& sp : te.lineSpans(hl->layer(), line)) {
            const std::string_view name = te.spanClassName(sp.cls);
            if ((name == "string" || name == "escape" || name == "comment") && sp.begin < col && col < sp.end) return true;
        }
        return false;
    }

    // Typing `c` over the closer this plug-in inserted at every caret.
    bool typeOver(TextEdit& te, char c) {
        const std::vector<TextSelection> sels = te.selections();
        std::vector<std::size_t> hits;
        for (const TextSelection& s : sels) {
            const TextPosition p = s.caret;
            const auto it = std::ranges::find_if(inserted, [&](const Inserted& e) {
                return e.line == p.line && e.closeCol == p.column && e.close == c;
            });
            if (it == inserted.end() || te.document().text({p, {p.line, p.column + 1}}) != std::string_view(&c, 1))
                return false;
            hits.push_back(static_cast<std::size_t>(it - inserted.begin()));
        }
        // What stays of a triple closer after one quote is typed over (the edits replace one
        // byte with the same byte, so no column moves).
        std::vector<Inserted> rest;
        for (const std::size_t h : hits) {
            const Inserted& e = inserted[h];
            if (e.closeLen > 1) rest.push_back({e.line, e.closeCol + 1, e.closeCol + 1, e.closeLen - 1, e.open, e.close, false});
        }
        std::ranges::sort(hits);
        hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) inserted.erase(inserted.begin() + static_cast<std::ptrdiff_t>(*it));
        std::vector<TextReplace> edits;
        std::vector<TextSelection> after;
        for (const TextSelection& s : sels) {
            const TextPosition p = s.caret, q{p.line, p.column + 1};
            edits.push_back({{p, q}, std::string(1, c)});
            after.push_back({q, q});
        }
        // The skip-over idiom: retype the closer with Typing (one undo step with the typing) and
        // put the carets past it.
        applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Typing);
        for (const Inserted& e : rest) remember(e);
        return true;
    }

    // Inserting `c` and its closer at every caret, when every caret allows it.
    bool pair(TextEdit& te, char c, char close, bool quote) {
        const LanguageConfig& cfg = lexer->config();
        const std::vector<TextSelection> sels = te.selections();
        std::vector<std::string> closers;
        std::string text;
        std::optional<std::size_t> textLine;
        for (const TextSelection& s : sels) {
            const TextPosition p = s.caret;
            if (textLine != p.line) {
                te.document().lineText(p.line, text);
                textLine = p.line;
            }
            const std::size_t col = std::min(p.column, text.size());
            if (col < text.size() && isIdentByte(static_cast<unsigned char>(text[col]))) return false;
            bool triple = false;
            if (quote) {
                triple = cfg.tripleQuotes && col >= 2 && text[col - 1] == c && text[col - 2] == c &&
                         (col < 3 || text[col - 3] != c);
                const char prev = col > 0 ? text[col - 1] : '\0';
                if (!triple && prev == c) return false;
                if (!triple && prev != '\0' && isIdentByte(static_cast<unsigned char>(prev))) {
                    std::size_t w = col;
                    while (w > 0 && isIdentByte(static_cast<unsigned char>(text[w - 1]))) --w;
                    const std::string_view word = std::string_view(text).substr(w, col - w);
                    if (std::ranges::find(cfg.stringPrefixes, word) == cfg.stringPrefixes.end()) return false;
                }
            }
            if (insideStringOrComment(te, p.line, text, col)) return false;
            closers.push_back(triple ? std::string(3, c) : std::string(1, close));
        }
        std::vector<TextReplace> edits;
        for (std::size_t i = 0; i < sels.size(); ++i)
            edits.push_back({{sels[i].caret, sels[i].caret}, std::string(1, c) + closers[i]});
        std::vector<TextSelection> after;
        std::vector<Inserted> added;
        for (std::size_t i = 0; i < sels.size(); ++i) {
            const TextPosition start = mapThrough(sels[i].caret, edits, Bias::Before);
            const TextPosition q{start.line, start.column + 1};
            after.push_back({q, q});
            added.push_back({q.line, q.column, q.column, closers[i].size(), c, closers[i][0], true});
        }
        applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Typing);
        for (const Inserted& e : added) remember(e);
        return true;
    }

    // Wrapping every (non-empty) selection in `c` and `close`; the selections keep their text.
    void wrap(TextEdit& te, char c, char close) {
        const std::vector<TextSelection> sels = te.selections();
        std::vector<TextReplace> edits;
        for (const TextSelection& s : sels) {
            const TextRange r = s.range();
            edits.push_back({{r.start, r.start}, std::string(1, c)});
            edits.push_back({{r.end, r.end}, std::string(1, close)});
        }
        std::vector<TextSelection> after;
        std::vector<Inserted> added;
        for (const TextSelection& s : sels) {
            const TextRange r = s.range();
            const TextPosition b = mapThrough(r.start, edits, Bias::After), e = mapThrough(r.end, edits, Bias::Before);
            after.push_back(s.anchor <= s.caret ? TextSelection{b, e} : TextSelection{e, b});
            // A wrapped closer is typed over too (P12), when it is on the opener's line.
            if (b.line == e.line) added.push_back({b.line, b.column, e.column, 1, c, close, true});
        }
        applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Typing);
        for (const Inserted& e : added) remember(e);
    }

    // Backspace right between a pair this plug-in inserted, at every caret.
    bool deletePair(TextEdit& te) {
        const std::vector<TextSelection> sels = te.selections();
        std::vector<TextReplace> edits;
        std::vector<TextSelection> after;
        for (const TextSelection& s : sels) {
            if (!s.empty()) return false;
            const TextPosition p = s.caret;
            const auto it = std::ranges::find_if(inserted, [&](const Inserted& e) {
                return e.pair && e.line == p.line && e.openEnd == p.column && e.closeCol == p.column;
            });
            if (it == inserted.end() || p.column == 0) return false;
            const TextRange r{{p.line, p.column - 1}, {p.line, p.column + it->closeLen}};
            if (te.document().text(r) != std::string(1, it->open) + std::string(it->closeLen, it->close)) return false;
            edits.push_back({r, {}});
            after.push_back({r.start, r.start});
        }
        applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Deleting);
        return true;
    }
};

PairingPlugin::PairingPlugin(std::shared_ptr<const Lexer> lexer, Highlighter* highlighter)
    : impl_(std::make_unique<Impl>()) {
    impl_->lexer = std::move(lexer);
    impl_->hl = highlighter;
}

PairingPlugin::~PairingPlugin() = default;

void PairingPlugin::attached(TextEdit& te) {
    Impl& p = *impl_;
    p.gone = te.destroyed.connect([&p] {
        p.hl = nullptr;
        p.changedConn.disconnect();
        p.resetConn.disconnect();
        p.docId = 0;
        p.forget();
    });
    p.watch(te);
}

void PairingPlugin::detached(TextEdit&) {
    Impl& p = *impl_;
    p.gone.disconnect();
    p.changedConn.disconnect();
    p.resetConn.disconnect();
    p.docId = 0;
    p.forget();
}

bool PairingPlugin::keyDown(TextEdit& te, const KeyEvent& k) {
    Impl& p = *impl_;
    if (k.key != Key::Backspace || k.mods.ctrl || k.mods.alt || k.mods.super || te.readOnly() || !p.lexer) return false;
    p.watch(te);
    if (p.inserted.empty()) return false;
    return p.deletePair(te);
}

bool PairingPlugin::textInput(TextEdit& te, std::string_view text) {
    Impl& p = *impl_;
    // One typed character only: an IME commit or a pasted run is typed as given (P12).
    if (!p.lexer || text.size() != 1) return false;
    p.watch(te);
    const LanguageConfig& cfg = p.lexer->config();
    const char c = text[0];
    const bool quote = cfg.quotes.find(c) != std::string::npos;
    std::optional<char> close;
    bool closer = false;
    for (const auto& [o, cl] : cfg.brackets) {
        if (o == c) close = cl;
        if (cl == c) closer = true;
    }
    if (quote) close = c;
    if (!close && !closer) return false;
    const std::vector<TextSelection>& sels = te.selections();
    const bool allEmpty = std::ranges::all_of(sels, [](const TextSelection& s) { return s.empty(); });
    const bool noneEmpty = std::ranges::none_of(sels, [](const TextSelection& s) { return s.empty(); });
    if (noneEmpty) {
        if (!close) return false;
        p.wrap(te, c, *close);
        return true;
    }
    if (!allEmpty) return false;
    if ((closer || quote) && p.typeOver(te, c)) return true;
    if (close) return p.pair(te, c, *close, quote);
    return false;
}

void PairingPlugin::selectionChanged(TextEdit& te) {
    Impl& p = *impl_;
    p.watch(te);
    if (p.inserted.empty()) return;
    // Forget the closers on lines no caret is on.
    std::vector<std::size_t> lines;
    for (const TextSelection& s : te.selections()) lines.push_back(s.caret.line);
    std::ranges::sort(lines);
    std::erase_if(p.inserted, [&](const Impl::Inserted& e) { return !std::ranges::binary_search(lines, e.line); });
}

// ==== LineCommandsPlugin =============================================================================

struct LineCommandsPlugin::Impl {
    std::shared_ptr<const Lexer> lexer;
};

LineCommandsPlugin::LineCommandsPlugin(std::shared_ptr<const Lexer> lexer, Highlighter*)
    : impl_(std::make_unique<Impl>(Impl{std::move(lexer)})) {}

LineCommandsPlugin::~LineCommandsPlugin() = default;

bool LineCommandsPlugin::keyDown(TextEdit& te, const KeyEvent& k) {
    if (te.readOnly() || !impl_->lexer) return false;
    const Modifiers& m = k.mods;
    const bool altOnly = m.alt && !m.ctrl && !m.super;
    if ((k.key == Key::Up || k.key == Key::Down) && altOnly && !m.shift) {
        moveLines(te, k.key == Key::Up ? -1 : 1);
        return true;
    }
    if (k.key == Key::D && isPrimary(m) && m.shift) {
        duplicateLines(te);
        return true;
    }
    if (k.key == Key::Slash && isPrimary(m)) {
        const std::shared_ptr<const Lexer> lexer = impl_->lexer;  // the call may remove this plug-in
        if (m.shift) toggleBlockComment(te, lexer->config());
        else toggleLineComment(te, lexer->config());
        return true;
    }
    return false;
}

// ==== the line commands ==============================================================================

bool moveLines(TextEdit& te, int direction) {
    if (te.readOnly() || direction == 0) return false;
    const TextDocument& doc = te.document();
    const std::vector<Block> blocks = touchedBlocks(te);
    const bool up = direction < 0;
    if (up && blocks.front().first == 0) return false;
    if (!up && blocks.back().last + 1 >= doc.lineCount()) return false;
    std::vector<TextReplace> edits;
    for (const Block& b : blocks) {
        if (up)
            edits.push_back({wholeLines(doc, b.first - 1, b.last),
                             joinLines(doc, b.first, b.last) + "\n" + doc.lineText(b.first - 1)});
        else
            edits.push_back({wholeLines(doc, b.first, b.last + 1),
                             doc.lineText(b.last + 1) + "\n" + joinLines(doc, b.first, b.last)});
    }
    std::vector<TextSelection> after = te.selections();
    for (TextSelection& s : after) {
        s.anchor.line = up ? s.anchor.line - 1 : s.anchor.line + 1;
        s.caret.line = up ? s.caret.line - 1 : s.caret.line + 1;
    }
    applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never);
    return true;
}

bool duplicateLines(TextEdit& te) {
    if (te.readOnly()) return false;
    const TextDocument& doc = te.document();
    const std::vector<Block> blocks = touchedBlocks(te);
    std::vector<TextReplace> edits;
    std::vector<std::size_t> shiftAfter;  // lines added up to and including each block
    std::size_t total = 0;
    for (const Block& b : blocks) {
        const TextPosition end{b.last, doc.lineLength(b.last)};
        edits.push_back({{end, end}, "\n" + joinLines(doc, b.first, b.last)});
        total += b.size();
        shiftAfter.push_back(total);
    }
    std::vector<TextSelection> after = te.selections();
    for (TextSelection& s : after) {
        const std::size_t first = touchedLines(s).first;
        const auto it = std::ranges::upper_bound(blocks, first, {}, &Block::first);
        const std::size_t shift = shiftAfter[static_cast<std::size_t>(it - blocks.begin()) - 1];
        s.anchor.line += shift;
        s.caret.line += shift;
    }
    applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never);
    return true;
}

bool toggleLineComment(TextEdit& te, const LanguageConfig& config) {
    const std::string& marker = config.lineComment;
    if (te.readOnly() || marker.empty()) return false;
    const TextDocument& doc = te.document();
    struct Line {
        std::size_t line, indent;
        std::string text;
    };
    std::vector<Line> lines;  // the non-blank touched lines
    for (const Block& b : touchedBlocks(te))
        for (std::size_t l = b.first; l <= b.last; ++l) {
            std::string text = doc.lineText(l);
            const std::size_t indent = indentEnd(text);
            if (indent < text.size()) lines.push_back({l, indent, std::move(text)});
        }
    if (lines.empty()) return false;
    const bool commented = std::ranges::all_of(
        lines, [&](const Line& l) { return std::string_view(l.text).substr(l.indent).starts_with(marker); });
    std::vector<TextReplace> edits;
    if (commented) {
        for (const Line& l : lines) {
            std::size_t end = l.indent + marker.size();
            if (end < l.text.size() && l.text[end] == ' ') ++end;
            edits.push_back({{{l.line, l.indent}, {l.line, end}}, {}});
        }
    } else {
        const std::size_t at = std::ranges::min_element(lines, {}, &Line::indent)->indent;
        for (const Line& l : lines) edits.push_back({{{l.line, at}, {l.line, at}}, marker + " "});
    }
    std::vector<TextSelection> after = te.selections();
    for (TextSelection& s : after) s = {mapThrough(s.anchor, edits, Bias::After), mapThrough(s.caret, edits, Bias::After)};
    applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never);
    return true;
}

bool toggleBlockComment(TextEdit& te, const LanguageConfig& config) {
    const std::string& open = config.blockCommentStart;
    const std::string& close = config.blockCommentEnd;
    if (te.readOnly() || open.empty() || close.empty()) return false;
    const TextDocument& doc = te.document();
    // The text at [from, from + n) bytes, n bytes into the document from `p` (empty past it).
    const auto textAt = [&](std::size_t from, std::size_t n) {
        return doc.text({doc.positionOf(from), doc.positionOf(from + n)});
    };
    struct Target {
        TextRange range;
        std::size_t begin, end;  // byte offsets
        enum { Plain, Inner, Outer } wrapped;
    };
    std::vector<Target> targets;
    for (const TextSelection& s : te.selections()) {
        TextRange r = s.range();
        if (r.empty()) {
            const std::string line = doc.lineText(r.start.line);
            const std::size_t indent = indentEnd(line);
            if (indent == line.size()) continue;  // a blank line: nothing to wrap
            r = {{r.start.line, indent}, {r.start.line, line.size()}};
        }
        Target t{r, doc.offsetOf(r.start), doc.offsetOf(r.end), Target::Plain};
        if (t.end - t.begin >= open.size() + close.size() && textAt(t.begin, open.size()) == open &&
            textAt(t.end - close.size(), close.size()) == close)
            t.wrapped = Target::Inner;
        else if (t.begin >= open.size() && textAt(t.begin - open.size(), open.size()) == open &&
                 textAt(t.end, close.size()) == close)
            t.wrapped = Target::Outer;
        targets.push_back(t);
    }
    // Two carets on one line, or a caret's line around a selection: keep the first of targets
    // whose extents (with the delimiters around an Outer one) overlap.
    std::ranges::sort(targets, [](const Target& a, const Target& b) { return a.begin < b.begin; });
    const auto extentBegin = [&](const Target& t) { return t.begin - (t.wrapped == Target::Outer ? open.size() : 0); };
    const auto extentEnd = [&](const Target& t) { return t.end + (t.wrapped == Target::Outer ? close.size() : 0); };
    std::vector<Target> kept;
    for (const Target& t : targets)
        if (kept.empty() || extentBegin(t) >= extentEnd(kept.back())) kept.push_back(t);
    if (kept.empty()) return false;
    const bool unwrap = std::ranges::all_of(kept, [](const Target& t) { return t.wrapped != Target::Plain; });
    std::vector<TextReplace> edits;
    for (const Target& t : kept) {
        if (unwrap && t.wrapped == Target::Inner) {
            edits.push_back({{doc.positionOf(t.begin), doc.positionOf(t.begin + open.size())}, {}});
            edits.push_back({{doc.positionOf(t.end - close.size()), t.range.end}, {}});
        } else if (unwrap) {
            edits.push_back({{doc.positionOf(t.begin - open.size()), t.range.start}, {}});
            edits.push_back({{t.range.end, doc.positionOf(t.end + close.size())}, {}});
        } else if (t.wrapped == Target::Plain) {
            edits.push_back({{t.range.start, t.range.start}, open});
            edits.push_back({{t.range.end, t.range.end}, close});
        }
    }
    sortEdits(edits);
    std::vector<TextSelection> after = te.selections();
    for (TextSelection& s : after) {
        if (s.empty()) {
            const TextPosition c = mapThrough(s.caret, edits, Bias::Before);
            s = {c, c};
            continue;
        }
        // A selection keeps its text: inside the delimiters wrapped around it.
        const TextRange r = s.range();
        const TextPosition b = mapThrough(r.start, edits, Bias::After), e = mapThrough(r.end, edits, Bias::Before);
        s = s.anchor <= s.caret ? TextSelection{b, e} : TextSelection{e, b};
    }
    applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never);
    return true;
}

}  // namespace wb::code
