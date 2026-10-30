// Snippets: parseSnippet (LSP snippet syntax to text and tab stops), the indentation and prefix
// helpers the completion accept uses, and CodeEditor's tab-stop session (its plug-in, the stops
// mapped through edits, Tab and Shift+Tab, its layer).
#include "widgetbox/code/snippet.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_detail.hpp"

namespace wb::code {

// ---- parsing ------------------------------------------------------------------------------------

namespace {

constexpr std::size_t kNpos = static_cast<std::size_t>(-1);
constexpr std::size_t kMaxStopNumber = 999;

constexpr bool isDigitByte(char c) { return c >= '0' && c <= '9'; }
constexpr bool isNameStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
constexpr bool isNameByte(char c) { return isNameStart(c) || isDigitByte(c); }
// The characters a backslash escapes somewhere (\$ \} \\ everywhere, \, \| in choices).
constexpr bool escapable(char c) { return c == '$' || c == '}' || c == '\\' || c == ',' || c == '|'; }

// The parsed snippet: text runs, stops (bare, placeholders, choices) and variables, each node's
// children (a placeholder's or a variable default's body) listed after it (pre-order).
struct Node {
    enum class Kind : std::uint8_t { Text, Stop, Var };
    Kind kind = Kind::Text;
    std::size_t number = 0;
    bool defines = false;  // a placeholder or a choice: it gives its number's mirrors their text
    bool choice = false;
    std::string text;  // Text: the literal; a choice: its first option
    std::vector<std::string> options;  // a choice's
    std::vector<std::size_t> kids;
};

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s), match_(s.size(), kNpos) {
        // Every "${" and its matching '}' (escapes skipped), in one pass: a construct's extent is
        // known before it is parsed, so malformed input is literal without backtracking.
        std::vector<std::size_t> open;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            if (c == '\\' && i + 1 < s.size() && escapable(s[i + 1])) {
                ++i;
            } else if (c == '$' && i + 1 < s.size() && s[i + 1] == '{') {
                open.push_back(i);
                ++i;
            } else if (c == '}' && !open.empty()) {
                match_[open.back()] = i;
                open.pop_back();
            }
        }
    }

    std::vector<Node> nodes;
    std::vector<std::size_t> top;

    void run() { body(0, s_.size(), 0, top); }

private:
    std::string_view s_;
    std::vector<std::size_t> match_;

    std::size_t add(Node n) {
        nodes.push_back(std::move(n));
        return nodes.size() - 1;
    }

    static void flush(std::string& lit, std::vector<Node>& nodes, std::vector<std::size_t>& out) {
        if (lit.empty()) return;
        Node n;
        n.text = std::move(lit);
        nodes.push_back(std::move(n));
        out.push_back(nodes.size() - 1);
        lit.clear();
    }

    // A body (the whole source, or a placeholder's or a default's) in [i, end), `depth`
    // placeholders deep.
    void body(std::size_t i, std::size_t end, std::size_t depth, std::vector<std::size_t>& out) {
        std::string lit;
        while (i < end) {
            const char c = s_[i];
            if (c == '\\' && i + 1 < end && (s_[i + 1] == '$' || s_[i + 1] == '}' || s_[i + 1] == '\\')) {
                lit += s_[i + 1];
                i += 2;
                continue;
            }
            if (c == '$') {
                const std::size_t next = construct(i, end, depth, lit, out);
                if (next != kNpos) {
                    i = next;
                    continue;
                }
            }
            lit += c;
            ++i;
        }
        flush(lit, nodes, out);
    }

    // A number of at most 3 significant digits' value (999) from i; `j` past its digits. kNpos
    // when it is larger.
    std::size_t number(std::size_t i, std::size_t end, std::size_t& j) const {
        std::size_t v = 0;
        j = i;
        while (j < end && isDigitByte(s_[j])) {
            v = v * 10 + static_cast<std::size_t>(s_[j] - '0');
            if (v > kMaxStopNumber) v = kMaxStopNumber + 1;  // saturates: no overflow
            ++j;
        }
        return v > kMaxStopNumber ? kNpos : v;
    }

    // The construct starting with the '$' at i: its nodes added to `out` (the literal before it
    // flushed), or its source added to `lit` when it is malformed with a known extent. Returns
    // where parsing goes on, or kNpos to take the '$' as a literal character.
    std::size_t construct(std::size_t i, std::size_t end, std::size_t depth, std::string& lit,
                          std::vector<std::size_t>& out) {
        if (i + 1 >= end) return kNpos;
        const char c = s_[i + 1];
        if (isDigitByte(c)) {  // $n
            std::size_t j = 0;
            const std::size_t n = number(i + 1, end, j);
            if (n == kNpos) return kNpos;
            flush(lit, nodes, out);
            Node stop;
            stop.kind = Node::Kind::Stop;
            stop.number = n;
            out.push_back(add(std::move(stop)));
            return j;
        }
        if (isNameStart(c)) {  // $name: empty
            std::size_t j = i + 1;
            while (j < end && isNameByte(s_[j])) ++j;
            return j;
        }
        if (c != '{') return kNpos;
        const std::size_t m = match_[i];
        if (m == kNpos || m >= end) return kNpos;  // unterminated
        const auto raw = [&] {
            lit.append(s_.substr(i, m + 1 - i));
            return m + 1;
        };
        std::size_t k = i + 2;
        if (k < m && isDigitByte(s_[k])) {
            const std::size_t n = number(k, m, k);
            if (n == kNpos) return raw();
            Node stop;
            stop.kind = Node::Kind::Stop;
            stop.number = n;
            if (k == m) {  // ${n}
                flush(lit, nodes, out);
                out.push_back(add(std::move(stop)));
                return m + 1;
            }
            if (s_[k] == ':') {  // ${n:placeholder}
                if (depth >= kMaxSnippetDepth) return raw();
                flush(lit, nodes, out);
                stop.defines = true;
                const std::size_t at = add(std::move(stop));
                out.push_back(at);
                std::vector<std::size_t> kids;
                body(k + 1, m, depth + 1, kids);
                nodes[at].kids = std::move(kids);
                return m + 1;
            }
            if (s_[k] == '|') {  // ${n|a,b|}
                std::vector<std::string> options(1);
                std::size_t j = k + 1;
                bool closed = false;
                while (j < m) {
                    const char d = s_[j];
                    if (d == '\\' && j + 1 < m && escapable(s_[j + 1])) {
                        options.back() += s_[j + 1];
                        j += 2;
                        continue;
                    }
                    if (d == '|') {
                        closed = j + 1 == m;
                        break;
                    }
                    if (d == ',') options.emplace_back();
                    else options.back() += d;
                    ++j;
                }
                if (!closed) return raw();
                flush(lit, nodes, out);
                stop.defines = stop.choice = true;
                stop.text = options.front();
                stop.options = std::move(options);
                out.push_back(add(std::move(stop)));
                return m + 1;
            }
            if (s_[k] == '/') {  // ${n/regex/format/options}: a plain mirror
                flush(lit, nodes, out);
                out.push_back(add(std::move(stop)));
                return m + 1;
            }
            return raw();
        }
        if (k < m && isNameStart(s_[k])) {
            while (k < m && isNameByte(s_[k])) ++k;
            if (k == m) return m + 1;  // ${name}: empty
            if (s_[k] != ':' || depth >= kMaxSnippetDepth) return raw();  // a transform, or too deep
            flush(lit, nodes, out);
            Node var;
            var.kind = Node::Kind::Var;
            const std::size_t at = add(std::move(var));
            out.push_back(at);
            std::vector<std::size_t> kids;
            body(k + 1, m, depth + 1, kids);
            nodes[at].kids = std::move(kids);
            return m + 1;
        }
        return raw();
    }
};

// Expands the parsed nodes: stops recorded in pre-order (so by begin, a placeholder before the
// stops nested in it), at most kMaxSnippetStops of them; mirrors filled from their number's first
// defining placeholder (with copies of its nested stops while the budget allows).
class Expander {
public:
    Expander(const std::vector<Node>& nodes, std::size_t sourceSize)
        : nodes_(nodes), def_(kMaxStopNumber + 1, kNpos), memo_(kMaxStopNumber + 1), state_(kMaxStopNumber + 1, 0),
          busy_(kMaxStopNumber + 1, 0), size_(nodes.size(), 1), hasStops_(nodes.size(), 0),
          budget_(sourceSize + kMaxSnippetMirrorBytes) {
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].kind == Node::Kind::Stop && nodes[i].defines && def_[nodes[i].number] == kNpos)
                def_[nodes[i].number] = i;
        // Children come after their parent (pre-order): each subtree's size and whether it holds
        // a stop, from the last node back.
        for (std::size_t i = nodes.size(); i-- > 0;)
            for (const std::size_t k : nodes[i].kids) {
                size_[i] += size_[k];
                if (nodes[k].kind == Node::Kind::Stop || hasStops_[k]) hasStops_[i] = 1;
            }
    }

    Snippet out;
    std::vector<std::size_t> parents;

    void run(const std::vector<std::size_t>& top) { expand(top, out.text, true, kNpos); }

    // The options of each number whose first defining placeholder is a choice.
    std::vector<std::pair<std::size_t, std::vector<std::string>>> choices() const {
        std::vector<std::pair<std::size_t, std::vector<std::string>>> c;
        for (std::size_t n = 0; n <= kMaxStopNumber; ++n)
            if (def_[n] != kNpos && nodes_[def_[n]].choice) c.emplace_back(n, nodes_[def_[n]].options);
        return c;
    }

private:
    const std::vector<Node>& nodes_;
    std::vector<std::size_t> def_;
    std::vector<std::string> memo_;
    std::vector<std::uint8_t> state_;  // per number: 0 not computed, 1 computed
    std::vector<std::size_t> busy_;    // per number: placeholders of it being expanded
    std::vector<std::size_t> size_;    // per node: its subtree's nodes
    std::vector<std::uint8_t> hasStops_;
    std::size_t budget_;
    std::size_t mirrorDepth_ = 0;

    void expand(const std::vector<std::size_t>& kids, std::string& text, bool record, std::size_t parent) {
        for (const std::size_t k : kids) node(nodes_[k], text, record, parent);
    }

    void node(const Node& n, std::string& text, bool record, std::size_t parent) {
        if (n.kind == Node::Kind::Text) {
            text += n.text;
            return;
        }
        if (n.kind == Node::Kind::Var) {
            expand(n.kids, text, record, parent);
            return;
        }
        // A stop: its slot reserved first (pre-order), its end filled after its body. Past the
        // cap it is plain text.
        record = record && out.stops.size() < kMaxSnippetStops;
        const std::size_t slot = out.stops.size();
        if (record) {
            out.stops.push_back({n.number, text.size(), text.size()});
            parents.push_back(parent);
        }
        if (n.choice) {
            text += n.text;
        } else if (n.defines) {
            ++busy_[n.number];
            expand(n.kids, text, record, record ? slot : kNpos);
            --busy_[n.number];
        } else {
            const std::string& m = mirror(n.number);
            const std::size_t d = def_[n.number];
            const std::size_t cost = m.size() + (d != kNpos ? size_[d] : 0);
            if (record && d != kNpos && hasStops_[d] && busy_[n.number] == 0 && mirrorDepth_ < kMaxSnippetDepth &&
                cost <= budget_) {
                // The placeholder's body again, its nested stops recorded inside the mirror.
                budget_ -= cost;
                ++mirrorDepth_;
                ++busy_[n.number];
                expand(nodes_[d].kids, text, true, slot);
                --busy_[n.number];
                --mirrorDepth_;
            } else if (m.size() <= budget_) {
                budget_ -= m.size();
                text += m;
            }
        }
        if (record) out.stops[slot].end = text.size();
    }

    // The text of a bare $n: its number's first placeholder's (computed once), empty while that
    // placeholder is being expanded (a mirror inside itself) or past kMaxSnippetDepth mirrors deep.
    const std::string& mirror(std::size_t number) {
        static const std::string empty;
        const std::size_t d = def_[number];
        if (d == kNpos || busy_[number] != 0) return empty;
        if (state_[number] == 1) return memo_[number];
        if (mirrorDepth_ >= kMaxSnippetDepth) return empty;
        ++mirrorDepth_;
        ++busy_[number];
        std::string t;
        if (nodes_[d].choice) t = nodes_[d].text;
        else expand(nodes_[d].kids, t, false, kNpos);
        --busy_[number];
        --mirrorDepth_;
        memo_[number] = std::move(t);
        state_[number] = 1;
        return memo_[number];
    }
};

}  // namespace

namespace detail {

Snippet parseSnippet(std::string_view source, std::vector<std::size_t>* parents,
                     std::vector<std::pair<std::size_t, std::vector<std::string>>>* choices) {
    Parser p(source);
    p.run();
    Expander e(p.nodes, source.size());
    e.run(p.top);
    if (parents) *parents = std::move(e.parents);
    if (choices) *choices = e.choices();
    return std::move(e.out);
}

Snippet indentSnippet(const Snippet& s, std::string_view indent, std::string_view unit) {
    Snippet out;
    // Each offset moves by the bytes added before it: `indent` after every '\n', and unit's
    // extra bytes for each tab in the blanks that start a later line. `grows[i]` bytes are added
    // after source offset `at[i]` (offsets past it move).
    std::vector<std::size_t> at, grows;
    bool leading = false;  // in the blanks that start a line after the first
    for (std::size_t i = 0; i < s.text.size(); ++i) {
        const char c = s.text[i];
        if (leading && c == '\t' && unit != "\t") {
            out.text += unit;
            at.push_back(i);
            grows.push_back((grows.empty() ? 0 : grows.back()) + unit.size() - 1);
            continue;
        }
        out.text += c;
        if (c == '\n') {
            out.text += indent;
            at.push_back(i);
            grows.push_back((grows.empty() ? 0 : grows.back()) + indent.size());
            leading = true;
        } else if (c != ' ' && c != '\t') {
            leading = false;
        }
    }
    const auto moved = [&](std::size_t off) {
        const auto k = static_cast<std::size_t>(std::lower_bound(at.begin(), at.end(), off) - at.begin());
        return k == 0 ? off : off + grows[k - 1];
    };
    out.stops.reserve(s.stops.size());
    for (const SnippetStop& st : s.stops) out.stops.push_back({st.number, moved(st.begin), moved(st.end)});
    return out;
}

Snippet dropSnippetPrefix(const Snippet& s, std::size_t n) {
    Snippet out;
    out.text = s.text.substr(std::min(n, s.text.size()));
    out.stops.reserve(s.stops.size());
    for (const SnippetStop& st : s.stops)
        out.stops.push_back({st.number, std::max(st.begin, n) - n, std::max(st.end, n) - n});
    return out;
}

}  // namespace detail

Snippet parseSnippet(std::string_view source) { return detail::parseSnippet(source, nullptr, nullptr); }

// ---- the session ----------------------------------------------------------------------------------

namespace {

constexpr std::size_t kNoStop = static_cast<std::size_t>(-1);

}  // namespace

bool CodeEditor::Impl::SnippetPlugin::keyDown(TextEdit&, const KeyEvent& k) {
    return ed && ed->te && ed->snippetKey(k);
}

void CodeEditor::Impl::SnippetPlugin::edited(TextEdit&) {
    if (ed && ed->te) ed->snippetEdited();
}

void CodeEditor::Impl::SnippetPlugin::selectionChanged(TextEdit&) {
    if (ed && ed->te) ed->snippetSelectionChanged();
}

void CodeEditor::Impl::startSnippet(std::vector<SnippetRange> stops, std::size_t primaryCopy,
                                    std::vector<std::pair<std::size_t, std::vector<std::string>>> choices) {
    endSnippet();
    snip.stops = std::move(stops);
    snip.primaryCopy = primaryCopy;
    snip.choices = std::move(choices);
    std::size_t first = 0;
    for (const SnippetRange& r : snip.stops)
        if (r.number != 0 && (first == 0 || r.number < first)) first = r.number;
    if (first == 0) {  // nothing to walk: the carets go to $0
        indexSnippet();
        selectSnippetStop(0);
        snip = {};
        return;
    }
    snip.active = true;
    indexSnippet();
    selectSnippetStop(first);
    pushSnippet();
}

void CodeEditor::Impl::endSnippet() {
    const bool was = snip.active;
    snip = {};
    if (was && te) te->setDecorations(snippetLayer, {});
}

void CodeEditor::Impl::indexSnippet() {
    const std::size_t n = snip.stops.size();
    stats.snippetStopsVisited += n;
    std::vector<std::uint32_t>& order = snip.byStart;
    if (order.empty() && snip.rank.empty()) {  // first: the stops' own order (by start already)
        order.reserve(n);
        for (std::size_t i = 0; i < n; ++i) order.push_back(static_cast<std::uint32_t>(i));
    }
    std::erase_if(order, [this](std::uint32_t i) { return snip.stops[i].dropped; });
    std::stable_sort(order.begin(), order.end(), [this](std::uint32_t x, std::uint32_t y) {
        return snip.stops[x].range.start < snip.stops[y].range.start;
    });
    snip.rank.assign(n, static_cast<std::uint32_t>(-1));
    snip.maxEnd.resize(order.size());
    snip.actives.clear();
    for (std::size_t k = 0; k < order.size(); ++k) {
        const SnippetRange& r = snip.stops[order[k]];
        snip.rank[order[k]] = static_cast<std::uint32_t>(k);
        snip.maxEnd[k] = k == 0 || snip.maxEnd[k - 1] < r.range.end ? r.range.end : snip.maxEnd[k - 1];
        if (r.number == snip.current) snip.actives.push_back(order[k]);
    }
}

bool CodeEditor::Impl::selectSnippetStop(std::size_t number) {
    std::vector<TextSelection> sels;
    std::size_t primary = 0;
    bool primaryFound = false;
    stats.snippetStopsVisited += snip.byStart.size();
    for (const std::uint32_t i : snip.byStart) {
        const SnippetRange& r = snip.stops[i];
        if (r.number != number) continue;
        if (!primaryFound && r.copy == snip.primaryCopy) {
            primary = sels.size();
            primaryFound = true;
        }
        sels.push_back({r.range.start, r.range.end});
    }
    if (sels.empty()) return false;
    snip.current = number;
    // The active stop and the stops it is nested in grow with typing at their edges (each chain
    // walked until a stop already marked).
    for (SnippetRange& r : snip.stops) r.grows = false;
    for (SnippetRange& r : snip.stops) {
        if (r.dropped || r.number != number || r.grows) continue;
        r.grows = true;
        for (std::size_t p = r.parent; p != kNoStop && !snip.stops[p].grows; p = snip.stops[p].parent)
            snip.stops[p].grows = true;
    }
    indexSnippet();
    te->setSelections(std::move(sels), primary);
    if (number != 0)
        for (const auto& [n, options] : snip.choices)
            if (n == number) openChoiceList(options);
    return true;
}

bool CodeEditor::Impl::selectionsInSnippet() const {
    const auto& order = snip.byStart;
    for (const TextSelection& s : te->selections()) {
        const TextRange r = s.range();
        // The last stop starting at or before the selection; the largest end up to it.
        const auto it = std::upper_bound(order.begin(), order.end(), r.start, [this](TextPosition p, std::uint32_t i) {
            return p < snip.stops[i].range.start;
        });
        if (it == order.begin()) return false;
        if (snip.maxEnd[static_cast<std::size_t>(it - order.begin()) - 1] < r.end) return false;
    }
    return true;
}

bool CodeEditor::Impl::snippetKey(const KeyEvent& k) {
    if (!snip.active) return false;
    if (k.key != Key::Tab && k.key != Key::Escape) return false;
    if (k.mods.ctrl || k.mods.alt || k.mods.super) return false;
    Guard g(te);
    const auto a = alive;
    sync();  // a replacement ends the session
    if (!*a || !te || !snip.active) return false;
    stats.snippetStopsVisited += te->selections().size();
    // Read-only, or carets moved out of the stops by code since (no hook saw it): the key is the
    // TextEdit's.
    if (te->readOnly() || !selectionsInSnippet()) {
        endSnippet();
        return false;
    }
    if (k.key == Key::Escape) {
        endSnippet();
        return true;
    }
    std::vector<std::size_t> numbers;
    stats.snippetStopsVisited += snip.byStart.size();
    for (const std::uint32_t i : snip.byStart)
        if (snip.stops[i].number != 0) numbers.push_back(snip.stops[i].number);
    std::sort(numbers.begin(), numbers.end());
    numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
    if (k.mods.shift) {
        const auto it = std::lower_bound(numbers.begin(), numbers.end(), snip.current);
        if (it != numbers.begin()) selectSnippetStop(*std::prev(it));
        else if (!numbers.empty()) selectSnippetStop(numbers.front());  // the first: stays
        if (*a && te && snip.active) pushSnippet();
        if (*a) flushOrThrow();  // a choice list ended a completion session
        return true;
    }
    const auto it = std::upper_bound(numbers.begin(), numbers.end(), snip.current);
    if (it != numbers.end()) {
        selectSnippetStop(*it);
        if (*a && te && snip.active) pushSnippet();
        if (*a) flushOrThrow();
        return true;
    }
    selectSnippetStop(0);  // $0 (or each insertion's end): the session ends there
    endSnippet();
    return true;
}

void CodeEditor::Impl::snippetEdited() {
    if (!snip.active) return;
    if (te->document().canRedo()) endSnippet();  // an undo or redo
}

void CodeEditor::Impl::snippetSelectionChanged() {
    if (!snip.active) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te || !snip.active) return;
    stats.snippetStopsVisited += te->selections().size();
    if (!selectionsInSnippet()) endSnippet();
}

void CodeEditor::Impl::snippetChange(const TextChange& c) {
    // A call's changes come last to first; while each is before the previous one, every `before`
    // is a range of the document as it was before the first, so they map together.
    if (!snip.pending.empty()) {
        const TextRange& prev = snip.pending.back().first;
        if (!(c.before.end <= prev.start && c.before.start < prev.start)) mapSnippet();
    }
    snip.pending.push_back({c.before, c.after});
}

// The active stop (and the stops it is nested in) grow at their edges: an edit touching one
// (closed) keeps it around the new text. The other stops move as TextEdit moves decorations,
// except that one wholly inside a removed range is dropped, and an empty one at an insertion at
// an active stop stays on its side of that stop (before it when it comes first in the snippet,
// else after the typed text). Edits elsewhere only move the stops.
void CodeEditor::Impl::mapSnippet() {
    if (snip.pending.empty()) return;
    // The changes in document order, each with its inserted range in the final document and the
    // line delta of it and every change before it.
    struct Change {
        TextRange b, a;
        long lines = 0;
        std::size_t touch = kNoStop;  // the rank of an active stop holding an insertion's position
    };
    std::vector<Change> cs;
    cs.reserve(snip.pending.size());
    for (auto it = snip.pending.rbegin(); it != snip.pending.rend(); ++it) cs.push_back({it->first, it->second});
    snip.pending.clear();
    const auto shift = [](const Change& c, TextPosition q) -> TextPosition {
        if (q.line == c.b.end.line) return {c.a.end.line, c.a.end.column + (q.column - c.b.end.column)};
        return {static_cast<std::size_t>(static_cast<long>(q.line) + c.lines), q.column};
    };
    for (std::size_t j = 0; j < cs.size(); ++j) {
        Change& c = cs[j];
        const TextRange emitted = c.a;  // in the document right after this change
        const TextPosition start = j == 0 ? c.b.start : shift(cs[j - 1], c.b.start);
        const std::size_t breaks = emitted.end.line - emitted.start.line;
        const TextPosition end = breaks == 0 ? TextPosition{start.line, start.column + (emitted.end.column - emitted.start.column)}
                                             : TextPosition{start.line + breaks, emitted.end.column};
        c.a = {start, end};
        c.lines = (j == 0 ? 0 : cs[j - 1].lines) + static_cast<long>(breaks) - static_cast<long>(c.b.end.line - c.b.start.line);
        if (c.b.empty() && !snip.actives.empty()) {
            const TextPosition p = c.b.start;
            const auto at = std::upper_bound(snip.actives.begin(), snip.actives.end(), p, [this](TextPosition q, std::uint32_t i) {
                return q < snip.stops[i].range.start;
            });
            if (at != snip.actives.begin() && p <= snip.stops[*std::prev(at)].range.end) c.touch = snip.rank[*std::prev(at)];
        }
    }
    // The last change starting at or before q.
    const auto governing = [&cs](TextPosition q) -> const Change* {
        const auto it = std::upper_bound(cs.begin(), cs.end(), q, [](TextPosition p, const Change& c) { return p < c.b.start; });
        return it == cs.begin() ? nullptr : &*std::prev(it);
    };
    stats.snippetStopsVisited += snip.byStart.size() + cs.size();
    for (const std::uint32_t i : snip.byStart) {
        SnippetRange& s = snip.stops[i];
        const TextRange r = s.range;
        const Change* cs0 = governing(r.start);
        const Change* ce = governing(r.end);
        if (s.grows) {
            const TextPosition start = !cs0 ? r.start : r.start > cs0->b.end ? shift(*cs0, r.start) : cs0->a.start;
            const TextPosition end = !ce ? r.end : r.end > ce->b.end ? shift(*ce, r.end) : ce->a.end;
            s.range = {start, end};
            continue;
        }
        if (cs0 && cs0 == ce && !cs0->b.empty() && r.end <= cs0->b.end &&
            !(r.empty() && (r.start == cs0->b.start || r.start == cs0->b.end))) {
            s.dropped = true;
            continue;
        }
        TextPosition start = !cs0 ? r.start : r.start >= cs0->b.end ? shift(*cs0, r.start) : cs0->a.end;
        const TextPosition end = !ce                        ? r.end
                                 : r.end == ce->b.start     ? ce->a.start
                                 : r.end >= ce->b.end       ? shift(*ce, r.end)
                                                            : ce->a.start;
        if (end < start) start = end;  // an empty range at an insertion stays before the text
        s.range = {start, end};
        if (r.empty() && cs0 && cs0->b.empty() && r.start == cs0->b.start && cs0->touch != kNoStop &&
            snip.rank[i] > cs0->touch)
            s.range = {cs0->a.end, cs0->a.end};
    }
    indexSnippet();
}

void CodeEditor::Impl::pushSnippet() {
    std::vector<TextDecoration> ds;
    ds.reserve(snip.byStart.size());
    stats.snippetStopsVisited += snip.byStart.size();
    for (const std::uint32_t i : snip.byStart) {
        const SnippetRange& r = snip.stops[i];
        if (r.number != 0) ds.push_back({r.range, "snippet", DecorationKind::Box, {}});
    }
    te->setDecorations(snippetLayer, std::move(ds));
}

}  // namespace wb::code
