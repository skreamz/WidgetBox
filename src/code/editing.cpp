#include "widgetbox/code/editing.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "lex_scan.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"

namespace wb::code {
namespace {

using detail::identEnd;
using detail::isBlank;
using detail::isIdentStart;

constexpr bool isPrimary(const Modifiers& m) { return m.primary && !m.alt; }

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
// edit keeps the typing run and updates the undo step's selections-after. Returns false (and does
// nothing more) when a handler destroyed the TextEdit or the edit was refused.
bool applyKeepingPrimary(TextEdit& te, std::vector<TextReplace> edits, std::vector<TextSelection> after, EditMerge merge) {
    const std::size_t primary = te.primary();
    bool alive = true;
    const ScopedConnection watch = te.destroyed.connect([&alive] { alive = false; });
    const std::vector<TextRange> ranges = te.applyEdits(std::move(edits), after, merge);
    if (!alive || ranges.empty()) return false;
    te.setSelections(std::move(after), primary);
    return true;
}

void sortEdits(std::vector<TextReplace>& edits) {
    std::ranges::stable_sort(edits, [](const TextReplace& a, const TextReplace& b) { return a.range.start < b.range.start; });
}

// Follows a TextEdit's document: setDocument emits nothing, so every hook calls follow().
struct DocFollower {
    std::uint64_t docId = 0;
    ScopedConnection changedConn, resetConn;

    // On a new document, connects `onChange` and `onReset` and calls onReset().
    template <class Change, class Reset>
    void follow(TextEdit& te, Change onChange, Reset onReset) {
        TextDocument& d = te.document();
        if (d.id() == docId) return;
        docId = d.id();
        changedConn = d.changed.connect(std::move(onChange));
        resetConn = d.reset.connect(onReset);
        onReset();
    }
    void stop() {
        changedConn.disconnect();
        resetConn.disconnect();
        docId = 0;
    }
};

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

// An indent of `cols` columns in the TextEdit's style: spaces, or tabs then spaces.
std::string makeIndent(std::size_t cols, const TextEdit& te) {
    if (te.indentUsingSpaces()) return std::string(cols, ' ');
    const auto tab = static_cast<std::size_t>(std::max(1, te.tabWidth()));
    return std::string(cols / tab, '\t') + std::string(cols % tab, ' ');
}

// `ws` plus one indent unit; rebuilt in the unit's style when it holds the other kind of blank,
// so tabs and spaces never mix.
std::string addUnit(const std::string& ws, const TextEdit& te) {
    const std::string unit = indentUnit(te);
    const bool mixed = ws.find(te.indentUsingSpaces() ? '\t' : ' ') != std::string::npos;
    if (!mixed) return ws + unit;
    return makeIndent(indentColumns(ws + unit, te.tabWidth()), te);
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

// Whether `text` (after its indent) starts with one of `words` as a whole word.
bool startsWithWord(std::string_view text, const std::vector<std::string>& words) {
    const std::size_t b = indentEnd(text);
    if (b >= text.size() || !isIdentStart(static_cast<unsigned char>(text[b]))) return false;
    const std::string_view word = text.substr(b, identEnd(text, b) - b);
    return std::ranges::find(words, word) != words.end();
}

// The text between the indent and `col` when it is exactly one word (a keyword typed at the
// line's start, with the caret right after it), else empty.
std::string_view leadingWordBefore(std::string_view line, std::size_t col) {
    const std::size_t b = indentEnd(line);
    if (col <= b || col > line.size() || !isIdentStart(static_cast<unsigned char>(line[b]))) return {};
    if (identEnd(line, b) != col) return {};
    return line.substr(b, col - b);
}

// ---- the state a line is entered with, and strings and comments -----------------------------

// The Highlighter's state for `line` and its context, when it lexes with `lexer` and has the
// line in its right prefix; else state 0 (exact for line 0) and `local`, cleared.
std::pair<LexState, LexContext*> enteringState(const Lexer& lexer, Highlighter* hl, LexContext& local, std::size_t line) {
    if (hl && hl->lexer().get() == &lexer && line > 0)
        if (const std::optional<LexState> st = hl->stateAt(line)) return {*st, &hl->context()};
    local.clear();
    return {0, &local};
}

// Which of the columns `cols` of `line` (text `text`) are inside a string or comment, so that
// text typed there would be. With the Highlighter (on the same lexer) the line is lexed from its
// entering state, or, before the line is lexed from the top, its shown spans are read; without
// one, from state 0 when `withoutHighlighter`, else nothing is inside. One lexLine of the text
// up to the last column with a probe byte inserted at every column: the probe is inside exactly
// when a typed character would be (an unterminated string ends where the line does, so a line's
// spans alone cannot tell). O(line + columns), however many columns.
std::vector<char> insideAt(TextEdit& te, const Lexer& lexer, Highlighter* hl, bool withoutHighlighter, LexContext& local,
                           std::vector<TextSpan>& spans, std::size_t line, std::string_view text,
                           std::span<const std::size_t> cols) {
    std::vector<char> out(cols.size(), 0);
    const bool hlOk = hl && hl->lexer().get() == &lexer;
    if (cols.empty() || (!hlOk && !withoutHighlighter)) return out;
    const detail::NonCodeClasses nc = detail::nonCodeClasses(lexer);
    if (!nc.any()) return out;
    std::optional<LexState> state;
    LexContext* ctx = &local;
    if (line == 0 || !hlOk) {
        state = 0;
        local.clear();
    } else if ((state = hl->stateAt(line))) {
        ctx = &hl->context();
    }
    if (!state) {
        const std::span<const TextSpan> shown = te.lineSpans(hl->layer(), line);
        for (std::size_t i = 0; i < cols.size(); ++i)
            for (const TextSpan& sp : shown) {
                const std::string_view name = te.spanClassName(sp.cls);
                if ((name == "string" || name == "escape" || name == "comment") && sp.begin < cols[i] && cols[i] < sp.end)
                    out[i] = 1;
            }
        return out;
    }
    std::vector<std::size_t> order(cols.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) { return cols[a] < cols[b]; });
    std::string probe;
    std::vector<std::size_t> at(cols.size());
    std::size_t pos = 0, lastProbe = 0;
    bool any = false;
    for (const std::size_t i : order) {
        const std::size_t c = std::min(cols[i], text.size());
        if (!any || c != pos) {
            probe.append(text.substr(pos, c - pos));
            pos = c;
            lastProbe = probe.size();
            probe += '\x01';
            any = true;
        }
        at[i] = lastProbe;
    }
    lexer.lexLine(probe, *state, *ctx, spans);
    for (std::size_t i = 0; i < cols.size(); ++i) {
        const std::size_t q = at[i];
        // The last span starting at or before the probe (spans are sorted and do not overlap).
        auto it = std::ranges::upper_bound(spans, q, {}, [](const TextSpan& sp) { return std::size_t{sp.begin}; });
        if (it == spans.begin()) continue;
        --it;
        out[i] = nc.contains(it->cls) && q < it->end;
    }
    return out;
}

// The most lines electric dedent looks up for the previous non-blank line.
constexpr std::size_t kMaxLookBack = 1000;

// Whether a dedenting line `line`, indented `ws`, is deeper than where it belongs (Task 6
// review): at the previous non-blank line's indent when that line opens a block (indentChange
// > 0, or it starts with one of config().compoundKeywords), else one unit left of it; at column
// 0 without one. A line at or left of that is never moved.
bool shouldDedent(const TextEdit& te, const Lexer& lexer, Highlighter* hl, LexContext& local, std::size_t line,
                  std::string_view ws) {
    const std::size_t cols = indentColumns(ws, te.tabWidth());
    if (cols == 0) return false;
    std::string text;
    for (std::size_t l = line, k = 0; l > 0 && k < kMaxLookBack; ++k) {
        te.document().lineText(--l, text);
        const std::size_t end = indentEnd(text);
        if (end == text.size()) continue;
        const std::size_t prevCols = indentColumns(std::string_view(text).substr(0, end), te.tabWidth());
        auto [state, ctx] = enteringState(lexer, hl, local, l);
        const bool opens =
            lexer.indentChange(text, state, *ctx) > 0 || startsWithWord(text, lexer.config().compoundKeywords);
        const std::size_t unit = unitColumns(te);
        const std::size_t expected = opens ? prevCols : prevCols > unit ? prevCols - unit : 0;
        return cols > expected;
    }
    return true;
}

// ---- touched lines and folds ---------------------------------------------------------------------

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

std::vector<Block> mergeBlocks(std::vector<Block> blocks) {
    std::ranges::sort(blocks, [](const Block& a, const Block& b) { return a.first < b.first; });
    std::vector<Block> merged;
    for (const Block& b : blocks) {
        if (!merged.empty() && b.first <= merged.back().last + 1) merged.back().last = std::max(merged.back().last, b.last);
        else merged.push_back(b);
    }
    return merged;
}

// The end line of the folded region starting on `line` (the outermost one there), if any.
std::optional<std::size_t> foldedEnd(const TextEdit& te, std::size_t line) {
    if (!te.isFolded(line)) return std::nullopt;
    const std::span<const FoldRegion> regions = te.foldRegions();
    const auto it = std::ranges::lower_bound(regions, line, {}, &FoldRegion::startLine);
    if (it == regions.end() || it->startLine != line) return std::nullopt;
    return it->endLine;
}

// The start line of the outermost folded region hiding `line`, if any.
std::optional<std::size_t> hidingStart(const TextEdit& te, std::size_t line) {
    if (!te.isLineHidden(line)) return std::nullopt;
    for (const FoldRegion& r : te.foldRegions()) {
        if (r.startLine >= line) break;
        if (line <= r.endLine && te.isFolded(r.startLine)) return r.startLine;  // sorted: the first is outermost
    }
    return std::nullopt;
}

// The touched lines' blocks, each grown to the end of a folded region starting in it (a folded
// region moves and copies as one unit).
std::vector<Block> touchedBlocks(const TextEdit& te) {
    std::vector<Block> blocks;
    for (const TextSelection& s : te.selections()) {
        const auto [first, last] = touchedLines(s);
        blocks.push_back({first, last});
    }
    blocks = mergeBlocks(std::move(blocks));
    if (te.foldRegions().empty()) return blocks;
    for (Block& b : blocks)
        for (std::size_t l = b.first; l <= b.last; ++l)
            if (const std::optional<std::size_t> e = foldedEnd(te, l)) {
                b.last = std::max(b.last, *e);
                l = *e;
            }
    return mergeBlocks(std::move(blocks));
}

// The fold regions and which are folded, to set again after a line command.
struct Folds {
    std::vector<FoldRegion> regions;
    std::vector<char> folded;
};

Folds saveFolds(const TextEdit& te) {
    Folds f;
    for (const FoldRegion& r : te.foldRegions()) {
        f.regions.push_back(r);
        f.folded.push_back(te.isFolded(r.startLine));
    }
    return f;
}

void restoreFolds(TextEdit& te, const Folds& f) {
    te.setFoldRegions(f.regions);
    for (std::size_t i = 0; i < f.regions.size(); ++i)
        if (f.folded[i]) te.fold(f.regions[i].startLine);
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

constexpr std::size_t shifted(std::size_t line, std::ptrdiff_t by) {
    return static_cast<std::size_t>(static_cast<std::ptrdiff_t>(line) + by);
}

}  // namespace

// ==== AutoIndentPlugin ===============================================================================

struct AutoIndentPlugin::Impl {
    std::shared_ptr<const Lexer> lexer;
    Highlighter* hl = nullptr;
    LexContext local;
    std::vector<TextSpan> spans;
    // Lines holding only the whitespace an Enter inserted, removed when no caret is left on them.
    std::vector<std::size_t> autoLines;
    DocFollower doc;
    ScopedConnection gone;

    void watch(TextEdit& te) {
        doc.follow(te, [this](const TextChange& c) { onChanged(c); }, [this] { autoLines.clear(); });
    }
    // Lines move with the lines changed above them; a change on one makes it not auto any more.
    void onChanged(const TextChange& c) {
        std::erase_if(autoLines, [&](std::size_t& l) {
            if (c.before.end.line < l) {
                l = l - c.before.end.line + c.after.end.line;
                return false;
            }
            return c.before.start.line <= l;
        });
    }
    std::vector<char> inside(TextEdit& te, std::size_t line, std::string_view text, std::span<const std::size_t> cols) {
        return insideAt(te, *lexer, hl, true, local, spans, line, text, cols);
    }
};

AutoIndentPlugin::AutoIndentPlugin(std::shared_ptr<const Lexer> lexer, Highlighter* highlighter)
    : impl_(std::make_unique<Impl>()) {
    impl_->lexer = std::move(lexer);
    impl_->hl = highlighter;
}

AutoIndentPlugin::~AutoIndentPlugin() = default;

void AutoIndentPlugin::attached(TextEdit& te) {
    Impl& p = *impl_;
    p.gone = te.destroyed.connect([&p] {
        p.hl = nullptr;
        p.doc.stop();
        p.autoLines.clear();
    });
    p.watch(te);
}

void AutoIndentPlugin::detached(TextEdit&) {
    Impl& p = *impl_;
    p.gone.disconnect();
    p.doc.stop();
    p.autoLines.clear();
}

bool AutoIndentPlugin::keyDown(TextEdit& te, const KeyEvent& k) {
    Impl& p = *impl_;
    if (k.key != Key::Enter || k.mods.ctrl || k.mods.alt || k.mods.super || te.readOnly() || !p.lexer) return false;
    if (te.enterSubmits() && !k.mods.shift) return false;  // it starts no line: the TextEdit submits
    p.watch(te);
    const Lexer& lexer = *p.lexer;
    const TextDocument& doc = te.document();
    const std::vector<TextSelection> sels = te.selections();
    // Whether each selection's start is inside a string or comment: one lex per line.
    std::vector<char> inside(sels.size(), 0);
    std::string line, endLine;
    for (std::size_t i = 0; i < sels.size();) {
        const std::size_t l = sels[i].range().start.line;
        std::size_t j = i;
        std::vector<std::size_t> cols;
        for (; j < sels.size() && sels[j].range().start.line == l; ++j) cols.push_back(sels[j].range().start.column);
        doc.lineText(l, line);
        const std::vector<char> in = p.inside(te, l, line, cols);
        std::copy(in.begin(), in.end(), inside.begin() + static_cast<std::ptrdiff_t>(i));
        i = j;
    }
    std::vector<TextReplace> edits;
    // Per selection: its newline edit's range start, where the caret goes in the inserted text,
    // and the inserted lines left holding only whitespace (offsets from the start line).
    struct Target {
        TextPosition start;
        std::size_t column;
        std::vector<std::size_t> blankLines;
    };
    std::vector<Target> targets;
    std::optional<std::size_t> lastLine;  // the last line a selection ended on
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const TextRange r = sels[i].range();
        doc.lineText(r.start.line, line);
        const std::size_t col = std::min(r.start.column, line.size());
        const std::size_t wsEnd = indentEnd(line);
        std::string indent = line.substr(0, std::min(wsEnd, col));
        const std::string_view before = std::string_view(line).substr(0, col);
        const bool firstOnLine = !lastLine || *lastLine < r.start.line;
        const bool onlyOnLine = firstOnLine && (i + 1 == sels.size() || sels[i + 1].range().start.line > r.end.line);
        // Electric dedent of a keyword right before the caret (P21), once per line.
        const std::string_view word = leadingWordBefore(line, col);
        if (firstOnLine && !inside[i] && !word.empty() && lexer.dedentsLine(word) &&
            shouldDedent(te, lexer, p.hl, p.local, r.start.line, indent)) {
            indent = removeUnit(indent, te);
            edits.push_back({{{r.start.line, 0}, {r.start.line, wsEnd}}, indent});
        }
        auto [state, ctx] = enteringState(lexer, p.hl, p.local, r.start.line);
        const int change = lexer.indentChange(before, state, *ctx);
        if (r.end.line == r.start.line) endLine = line;
        else doc.lineText(r.end.line, endLine);
        const std::size_t endCol = std::min(r.end.column, endLine.size());
        bool between = false;
        if (!inside[i] && col > 0 && endCol < endLine.size())
            for (const auto& [open, close] : lexer.config().brackets)
                if (line[col - 1] == open && endLine[endCol] == close) between = true;
        const bool restBlank = indentEnd(std::string_view(endLine).substr(endCol)) == endLine.size() - endCol;
        // A line left holding only whitespace keeps none (VS Code's trimAutoWhitespace).
        TextRange range = r;
        if (onlyOnLine && wsEnd == line.size() && r.start.line == r.end.line) range = wholeLines(doc, r.start.line, r.start.line);
        Target t{range.start, 0, {}};
        std::string text;
        if (between) {
            const std::string middle = addUnit(indent, te);
            text = "\n" + middle + "\n" + indent;
            t.column = middle.size();
            if (!middle.empty()) t.blankLines.push_back(1);
        } else {
            const std::string inner = change > 0 ? addUnit(indent, te) : change < 0 ? removeUnit(indent, te) : indent;
            t.column = inner.size();
            text = "\n" + inner;
            if (!inner.empty() && restBlank) t.blankLines.push_back(1);
        }
        edits.push_back({range, std::move(text)});
        targets.push_back(std::move(t));
        lastLine = r.end.line;
    }
    std::vector<TextSelection> after;
    std::vector<std::size_t> blank;
    after.reserve(targets.size());
    for (const Target& t : targets) {
        const TextPosition start = mapThrough(t.start, edits, Bias::Before);
        const TextPosition c{start.line + 1, t.column};
        after.push_back({c, c});
        for (const std::size_t off : t.blankLines) blank.push_back(start.line + off);
    }
    if (applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never))
        p.autoLines.insert(p.autoLines.end(), blank.begin(), blank.end());
    return true;
}

bool AutoIndentPlugin::textInput(TextEdit& te, std::string_view text) {
    Impl& p = *impl_;
    if (!p.lexer || text.size() != 1 || text[0] == '\n' || text[0] == '\t') return false;
    p.watch(te);
    const Lexer& lexer = *p.lexer;
    const auto typed = static_cast<unsigned char>(text[0]);
    const bool closerNow = lexer.dedentsLine(text);         // a closing bracket: at once
    const bool wordEnds = !detail::isIdentByte(typed);     // a keyword: by the next character (P21)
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
            if (closerNow && col == wsEnd) {
                dedent = true;
            } else if (wordEnds) {
                // Only the character typed right after the keyword (P21): `end -- x` dedents once.
                const std::string_view word = leadingWordBefore(line, col);
                dedent = !word.empty() && lexer.dedentsLine(word);
            }
            // Never inside a string or comment (one candidate per line: one lex per line).
            if (dedent) {
                const std::size_t at[] = {col};
                dedent = !p.inside(te, c.line, line, at)[0] &&
                         shouldDedent(te, lexer, p.hl, p.local, c.line, std::string_view(line).substr(0, wsEnd));
            }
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

void AutoIndentPlugin::selectionChanged(TextEdit& te) {
    Impl& p = *impl_;
    p.watch(te);
    if (p.autoLines.empty()) return;
    const TextDocument& doc = te.document();
    // Not after an undo or redo (no step to join), nor in read-only mode or while composing.
    if (te.readOnly() || te.composing() || doc.canRedo()) return;
    std::vector<std::size_t> caretLines;
    for (const TextSelection& s : te.selections()) {
        caretLines.push_back(s.caret.line);
        caretLines.push_back(s.anchor.line);
    }
    std::ranges::sort(caretLines);
    std::ranges::sort(p.autoLines);
    p.autoLines.erase(std::unique(p.autoLines.begin(), p.autoLines.end()), p.autoLines.end());
    std::vector<TextReplace> edits;
    std::erase_if(p.autoLines, [&](std::size_t l) {
        if (std::ranges::binary_search(caretLines, l)) return false;  // still the caret's line
        if (l < doc.lineCount()) {
            const std::size_t len = doc.lineLength(l);
            if (len > 0 && indentEnd(doc.lineText(l)) == len) edits.push_back({wholeLines(doc, l, l), {}});
        }
        return true;
    });
    // The caret left them: remove their whitespace, with the event's edit when it has one.
    if (!edits.empty()) te.applyEdits(std::move(edits), {}, EditMerge::Join);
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
    Highlighter* hl = nullptr;
    LexContext local;
    std::vector<TextSpan> spans;
    std::vector<Inserted> inserted;
    DocFollower doc;
    ScopedConnection gone;

    void watch(TextEdit& te) {
        doc.follow(te, [this](const TextChange& c) { onChanged(c); }, [this] { inserted.clear(); });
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
        for (std::size_t i = 0; i < sels.size();) {
            // The carets of one line (selections are sorted): text checks per caret, then one
            // string-or-comment lex for all of them.
            const std::size_t l = sels[i].caret.line;
            te.document().lineText(l, text);
            std::vector<std::size_t> cols;
            for (; i < sels.size() && sels[i].caret.line == l; ++i) {
                const std::size_t col = std::min(sels[i].caret.column, text.size());
                // Only before whitespace, the line's end or a closing punctuation (VS Code's
                // autoCloseBefore).
                if (col < text.size() && !isBlank(static_cast<unsigned char>(text[col])) &&
                    std::string_view(";:.,=}])>").find(text[col]) == std::string_view::npos)
                    return false;
                bool triple = false;
                if (quote) {
                    triple = cfg.tripleQuotes && col >= 2 && text[col - 1] == c && text[col - 2] == c &&
                             (col < 3 || text[col - 3] != c);
                    const char prev = col > 0 ? text[col - 1] : '\0';
                    if (!triple && prev == c) return false;
                    if (!triple && prev != '\0' && detail::isIdentByte(static_cast<unsigned char>(prev))) {
                        std::size_t w = col;
                        while (w > 0 && detail::isIdentByte(static_cast<unsigned char>(text[w - 1]))) --w;
                        const std::string_view word = std::string_view(text).substr(w, col - w);
                        if (std::ranges::find(cfg.stringPrefixes, word) == cfg.stringPrefixes.end()) return false;
                    }
                }
                cols.push_back(col);
                closers.push_back(triple ? std::string(3, c) : std::string(1, close));
            }
            const std::vector<char> in = insideAt(te, *lexer, hl, false, local, spans, l, text, cols);
            if (std::ranges::any_of(in, [](char v) { return v != 0; })) return false;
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
        p.doc.stop();
        p.inserted.clear();
    });
    p.watch(te);
}

void PairingPlugin::detached(TextEdit&) {
    Impl& p = *impl_;
    p.gone.disconnect();
    p.doc.stop();
    p.inserted.clear();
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
    // Each block swaps with its neighbouring unit: the line next to it, or the whole folded
    // region there.
    struct Move {
        Block block, unit;
    };
    std::vector<Move> moves;
    for (std::size_t k = 0; k < blocks.size(); ++k) {
        const Block& b = blocks[k];
        Block unit{};
        if (up) unit = {hidingStart(te, b.first - 1).value_or(b.first - 1), b.first - 1};
        else unit = {b.last + 1, foldedEnd(te, b.last + 1).value_or(b.last + 1)};
        // A unit reaching into the next block in the move's direction: nothing moves.
        if (up && k > 0 && unit.first <= blocks[k - 1].last) return false;
        if (!up && k + 1 < blocks.size() && unit.last >= blocks[k + 1].first) return false;
        moves.push_back({b, unit});
    }
    std::vector<TextReplace> edits;
    for (const Move& mv : moves) {
        const Block& b = mv.block;
        const Block& u = mv.unit;
        if (up)
            edits.push_back({wholeLines(doc, u.first, b.last), joinLines(doc, b.first, b.last) + "\n" + joinLines(doc, u.first, u.last)});
        else
            edits.push_back({wholeLines(doc, b.first, u.last), joinLines(doc, u.first, u.last) + "\n" + joinLines(doc, b.first, b.last)});
    }
    // The selections move with their block, by the size of the unit it swapped with.
    std::vector<TextSelection> after = te.selections();
    for (TextSelection& s : after) {
        const std::size_t first = touchedLines(s).first;
        const auto it = std::ranges::find_if(moves, [&](const Move& mv) { return mv.block.first <= first && first <= mv.block.last; });
        if (it == moves.end()) continue;
        const auto by = static_cast<std::ptrdiff_t>(it->unit.size()) * (up ? -1 : 1);
        s.anchor.line = shifted(s.anchor.line, by);
        s.caret.line = shifted(s.caret.line, by);
    }
    // The fold regions inside a block or a unit move with it; one crossing a moved range's edge
    // is dropped (TextEdit's own mapping drops or unfolds them all).
    Folds folds = saveFolds(te);
    Folds kept;
    for (std::size_t i = 0; i < folds.regions.size(); ++i) {
        FoldRegion r = folds.regions[i];
        bool keep = true;
        for (const Move& mv : moves) {
            const std::size_t lo = up ? mv.unit.first : mv.block.first, hi = up ? mv.block.last : mv.unit.last;
            if (r.endLine < lo || r.startLine > hi) continue;
            if (r.startLine < lo && r.endLine >= hi) continue;  // around the whole move
            const auto blockBy = static_cast<std::ptrdiff_t>(mv.unit.size()) * (up ? -1 : 1);
            const auto unitBy = static_cast<std::ptrdiff_t>(mv.block.size()) * (up ? 1 : -1);
            if (r.startLine >= mv.block.first && r.endLine <= mv.block.last) {
                r = {shifted(r.startLine, blockBy), shifted(r.endLine, blockBy)};
            } else if (r.startLine >= mv.unit.first && r.endLine <= mv.unit.last) {
                r = {shifted(r.startLine, unitBy), shifted(r.endLine, unitBy)};
            } else {
                keep = false;
            }
            break;
        }
        if (keep) {
            kept.regions.push_back(r);
            kept.folded.push_back(folds.folded[i]);
        }
    }
    // setFoldRegions sorts them; fold() finds each by its start line.
    if (applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never) && !folds.regions.empty())
        restoreFolds(te, kept);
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
    // The fold regions follow the inserted lines; one inside a block is copied with it, one
    // crossing a block's edge is dropped.
    const Folds folds = saveFolds(te);
    Folds kept;
    // Lines inserted above `line`: the blocks ending before it.
    const auto insertedBefore = [&](std::size_t line) {
        std::size_t n = 0;
        for (const Block& b : blocks)
            if (b.last < line) n += b.size();
        return n;
    };
    for (std::size_t i = 0; i < folds.regions.size(); ++i) {
        const FoldRegion r = folds.regions[i];
        std::optional<std::size_t> copyBy;
        bool keep = true;
        for (const Block& b : blocks) {
            if (r.endLine < b.first || r.startLine > b.last) continue;
            if (r.startLine < b.first && r.endLine >= b.last) continue;  // around the block
            if (r.startLine >= b.first && r.endLine <= b.last) copyBy = b.size();
            else keep = false;
        }
        if (!keep) continue;
        const FoldRegion moved{r.startLine + insertedBefore(r.startLine), r.endLine + insertedBefore(r.endLine)};
        kept.regions.push_back(moved);
        kept.folded.push_back(folds.folded[i]);
        if (copyBy) {
            kept.regions.push_back({moved.startLine + *copyBy, moved.endLine + *copyBy});
            kept.folded.push_back(folds.folded[i]);
        }
    }
    if (applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never) && !folds.regions.empty())
        restoreFolds(te, kept);
    return true;
}

bool toggleLineComment(TextEdit& te, const LanguageConfig& config) {
    const std::string& marker = config.lineComment;
    if (te.readOnly() || marker.empty()) return false;
    const TextDocument& doc = te.document();
    // A line starting with a block comment that starts like the line comment (Lua's --[[) is not
    // line-commented: uncommenting it would leave the long bracket as a string.
    const bool blockLooksLikeLine = !config.blockCommentStart.empty() && config.blockCommentStart.starts_with(marker);
    struct Line {
        std::size_t line, indent, columns;
        std::string text;
    };
    std::vector<Line> lines;  // the non-blank touched lines
    for (const Block& b : touchedBlocks(te))
        for (std::size_t l = b.first; l <= b.last; ++l) {
            std::string text = doc.lineText(l);
            const std::size_t indent = indentEnd(text);
            if (indent == text.size()) continue;
            const std::size_t cols = indentColumns(std::string_view(text).substr(0, indent), te.tabWidth());
            lines.push_back({l, indent, cols, std::move(text)});
        }
    if (lines.empty()) return false;
    const bool commented = std::ranges::all_of(lines, [&](const Line& l) {
        const std::string_view rest = std::string_view(l.text).substr(l.indent);
        return rest.starts_with(marker) && !(blockLooksLikeLine && rest.starts_with(config.blockCommentStart));
    });
    std::vector<TextReplace> edits;
    if (commented) {
        for (const Line& l : lines) {
            std::size_t end = l.indent + marker.size();
            if (end < l.text.size() && l.text[end] == ' ') ++end;
            edits.push_back({{{l.line, l.indent}, {l.line, end}}, {}});
        }
    } else {
        // At the smallest indent in display columns: in each line, after the longest run of its
        // indent that stays within those columns (so tabs and spaces line up).
        const std::size_t cols = std::ranges::min_element(lines, {}, &Line::columns)->columns;
        for (const Line& l : lines) {
            std::size_t at = 0;
            while (at < l.indent && indentColumns(std::string_view(l.text).substr(0, at + 1), te.tabWidth()) <= cols) ++at;
            edits.push_back({{{l.line, at}, {l.line, at}}, marker + " "});
        }
    }
    // A selection grows at its start over a marker inserted there (a full-line selection keeps
    // covering its lines); a caret goes after it.
    std::vector<TextSelection> after = te.selections();
    for (TextSelection& s : after) {
        if (s.empty()) {
            const TextPosition c = mapThrough(s.caret, edits, Bias::After);
            s = {c, c};
            continue;
        }
        const TextRange r = s.range();
        const TextPosition b = mapThrough(r.start, edits, Bias::Before), e = mapThrough(r.end, edits, Bias::After);
        s = s.anchor <= s.caret ? TextSelection{b, e} : TextSelection{e, b};
    }
    applyKeepingPrimary(te, std::move(edits), std::move(after), EditMerge::Never);
    return true;
}

bool toggleBlockComment(TextEdit& te, const LanguageConfig& config) {
    const std::string& open = config.blockCommentStart;
    const std::string& close = config.blockCommentEnd;
    if (te.readOnly() || open.empty() || close.empty()) return false;
    const TextDocument& doc = te.document();
    // The text of the n bytes from the byte offset `from` (shorter at the document's end).
    const auto textAt = [&](std::size_t from, std::size_t n) {
        return doc.text({doc.positionOf(from), doc.positionOf(from + n)});
    };
    // Wraps are `open + " "` and `" " + close`; unwrapping also takes them without the spaces.
    struct Target {
        TextRange range;
        std::size_t begin, end;          // byte offsets of the selection (or line text)
        std::size_t openBegin, openEnd;  // the delimiters to remove (when wrapped)
        std::size_t closeBegin, closeEnd;
        bool wrapped;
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
        Target t{r, doc.offsetOf(r.start), doc.offsetOf(r.end), 0, 0, 0, 0, false};
        const std::size_t len = t.end - t.begin;
        if (len >= open.size() + close.size() && textAt(t.begin, open.size()) == open &&
            textAt(t.end - close.size(), close.size()) == close) {
            // The selection holds the comment.
            t.openBegin = t.begin;
            t.openEnd = t.begin + open.size();
            t.closeBegin = t.end - close.size();
            t.closeEnd = t.end;
            if (t.closeBegin > t.openEnd && textAt(t.openEnd, 1) == " ") ++t.openEnd;
            if (t.closeBegin > t.openEnd && textAt(t.closeBegin - 1, 1) == " ") --t.closeBegin;
            t.wrapped = true;
        } else {
            // The delimiters (with or without the spaces) around the selection.
            const bool spacedOpen = t.begin >= open.size() + 1 && textAt(t.begin - open.size() - 1, open.size() + 1) == open + " ";
            const bool spacedClose = textAt(t.end, close.size() + 1) == " " + close;
            const std::size_t ob = t.begin - (spacedOpen ? open.size() + 1 : std::min(t.begin, open.size()));
            const std::size_t ce = t.end + (spacedClose ? close.size() + 1 : close.size());
            if ((spacedOpen || (t.begin >= open.size() && textAt(ob, open.size()) == open)) &&
                (spacedClose || textAt(t.end, close.size()) == close)) {
                t.openBegin = ob;
                t.openEnd = t.begin;
                t.closeBegin = t.end;
                t.closeEnd = ce;
                t.wrapped = true;
            }
        }
        targets.push_back(t);
    }
    // Two carets on one line, or a caret's line around a selection: keep the first of targets
    // whose extents (with the delimiters around them) overlap.
    std::ranges::sort(targets, [](const Target& a, const Target& b) { return a.begin < b.begin; });
    const auto extentBegin = [](const Target& t) { return t.wrapped ? std::min(t.openBegin, t.begin) : t.begin; };
    const auto extentEnd = [](const Target& t) { return t.wrapped ? std::max(t.closeEnd, t.end) : t.end; };
    std::vector<Target> kept;
    for (const Target& t : targets)
        if (kept.empty() || extentBegin(t) >= extentEnd(kept.back())) kept.push_back(t);
    if (kept.empty()) return false;
    const bool unwrap = std::ranges::all_of(kept, [](const Target& t) { return t.wrapped; });
    std::vector<TextReplace> edits;
    for (const Target& t : kept) {
        if (unwrap) {
            edits.push_back({{doc.positionOf(t.openBegin), doc.positionOf(t.openEnd)}, {}});
            edits.push_back({{doc.positionOf(t.closeBegin), doc.positionOf(t.closeEnd)}, {}});
        } else if (!t.wrapped) {
            edits.push_back({{t.range.start, t.range.start}, open + " "});
            edits.push_back({{t.range.end, t.range.end}, " " + close});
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
