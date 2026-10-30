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
                std::string first;
                bool firstDone = false;
                std::size_t j = k + 1;
                bool closed = false;
                while (j < m) {
                    const char d = s_[j];
                    if (d == '\\' && j + 1 < m && escapable(s_[j + 1])) {
                        if (!firstDone) first += s_[j + 1];
                        j += 2;
                        continue;
                    }
                    if (d == '|') {
                        closed = j + 1 == m;
                        break;
                    }
                    if (d == ',') firstDone = true;
                    else if (!firstDone) first += d;
                    ++j;
                }
                if (!closed) return raw();
                flush(lit, nodes, out);
                stop.defines = stop.choice = true;
                stop.text = std::move(first);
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
// stops nested in it), mirrors filled from their number's first defining placeholder.
class Expander {
public:
    Expander(const std::vector<Node>& nodes, std::size_t sourceSize)
        : nodes_(nodes), def_(kMaxStopNumber + 1, kNpos), memo_(kMaxStopNumber + 1), state_(kMaxStopNumber + 1, 0),
          busy_(kMaxStopNumber + 1, 0), budget_(sourceSize + kMaxSnippetMirrorBytes) {
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].kind == Node::Kind::Stop && nodes[i].defines && def_[nodes[i].number] == kNpos)
                def_[nodes[i].number] = i;
    }

    Snippet out;
    std::vector<std::size_t> parents;

    void run(const std::vector<std::size_t>& top) { expand(top, out.text, true, kNpos); }

private:
    const std::vector<Node>& nodes_;
    std::vector<std::size_t> def_;
    std::vector<std::string> memo_;
    std::vector<std::uint8_t> state_;  // per number: 0 not computed, 1 computed
    std::vector<std::size_t> busy_;    // per number: placeholders of it being expanded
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
        // A stop: its slot reserved first (pre-order), its end filled after its body.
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
            if (m.size() <= budget_) {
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

Snippet parseSnippet(std::string_view source, std::vector<std::size_t>* parents) {
    Parser p(source);
    p.run();
    Expander e(p.nodes, source.size());
    e.run(p.top);
    if (parents) *parents = std::move(e.parents);
    return std::move(e.out);
}

Snippet indentSnippet(const Snippet& s, std::string_view indent) {
    if (indent.empty()) return s;
    Snippet out;
    // Each offset moves by the indents inserted before it: after every '\n' before it.
    std::vector<std::size_t> breaks;
    for (std::size_t i = 0; i < s.text.size(); ++i) {
        out.text += s.text[i];
        if (s.text[i] == '\n') {
            breaks.push_back(i);
            out.text += indent;
        }
    }
    const auto moved = [&](std::size_t off) {
        const auto before = static_cast<std::size_t>(std::lower_bound(breaks.begin(), breaks.end(), off) - breaks.begin());
        return off + before * indent.size();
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

Snippet parseSnippet(std::string_view source) { return detail::parseSnippet(source, nullptr); }

// ---- the session ----------------------------------------------------------------------------------

bool CodeEditor::Impl::SnippetPlugin::keyDown(TextEdit&, const KeyEvent& k) {
    return ed && ed->te && ed->snippetKey(k);
}

void CodeEditor::Impl::SnippetPlugin::edited(TextEdit&) {
    if (ed && ed->te) ed->snippetEdited();
}

void CodeEditor::Impl::SnippetPlugin::selectionChanged(TextEdit&) {
    if (ed && ed->te) ed->snippetSelectionChanged();
}

void CodeEditor::Impl::startSnippet(std::vector<SnippetRange> stops, std::size_t primaryCopy) {
    endSnippet();
    snip.stops = std::move(stops);
    snip.primaryCopy = primaryCopy;
    std::size_t first = 0;
    for (const SnippetRange& r : snip.stops)
        if (r.number != 0 && (first == 0 || r.number < first)) first = r.number;
    if (first == 0) {  // nothing to walk: the carets go to $0
        selectSnippetStop(0);
        snip = {};
        return;
    }
    snip.active = true;
    selectSnippetStop(first);
    pushSnippet();
}

void CodeEditor::Impl::endSnippet() {
    const bool was = snip.active;
    snip = {};
    if (was && te) te->setDecorations(snippetLayer, {});
}

bool CodeEditor::Impl::selectSnippetStop(std::size_t number) {
    std::vector<TextSelection> sels;
    std::size_t primary = 0;
    bool primaryFound = false;
    for (const SnippetRange& r : snip.stops) {
        if (r.dropped || r.number != number) continue;
        if (!primaryFound && r.copy == snip.primaryCopy) {
            primary = sels.size();
            primaryFound = true;
        }
        sels.push_back({r.range.start, r.range.end});
    }
    if (sels.empty()) return false;
    snip.current = number;
    // The active stop and the stops it is nested in grow with typing at their edges.
    for (SnippetRange& r : snip.stops) r.grows = false;
    for (SnippetRange& r : snip.stops) {
        if (r.dropped || r.number != number) continue;
        r.grows = true;
        for (std::size_t p = r.parent; p != static_cast<std::size_t>(-1); p = snip.stops[p].parent)
            snip.stops[p].grows = true;
    }
    te->setSelections(std::move(sels), primary);
    return true;
}

bool CodeEditor::Impl::selectionsInSnippet() const {
    for (const TextSelection& s : te->selections()) {
        const TextRange r = s.range();
        bool inside = false;
        for (const SnippetRange& st : snip.stops)
            if (!st.dropped && st.range.start <= r.start && r.end <= st.range.end) {
                inside = true;
                break;
            }
        if (!inside) return false;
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
    for (const SnippetRange& r : snip.stops)
        if (!r.dropped && r.number != 0) numbers.push_back(r.number);
    std::sort(numbers.begin(), numbers.end());
    numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
    if (k.mods.shift) {
        const auto it = std::lower_bound(numbers.begin(), numbers.end(), snip.current);
        if (it != numbers.begin()) selectSnippetStop(*std::prev(it));
        else if (!numbers.empty()) selectSnippetStop(numbers.front());  // the first: stays
        pushSnippet();
        return true;
    }
    const auto it = std::upper_bound(numbers.begin(), numbers.end(), snip.current);
    if (it != numbers.end()) {
        selectSnippetStop(*it);
        pushSnippet();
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
    if (!selectionsInSnippet()) endSnippet();
}

// The active stop (and the stops it is nested in) grow at their edges: an edit touching one
// (closed) keeps it around the new text. The other stops move as TextEdit moves decorations,
// except that one wholly inside a removed range is dropped, and an empty one at an insertion at
// an active stop's edge stays on its side of that stop (before it when it comes first in the
// snippet, else after the typed text).
void CodeEditor::Impl::mapSnippet(const TextChange& c) {
    const TextRange& b = c.before;
    const TextRange& af = c.after;
    std::size_t touched = static_cast<std::size_t>(-1);  // an active stop at an insertion
    bool touches = false;
    for (std::size_t i = 0; i < snip.stops.size(); ++i) {
        const SnippetRange& s = snip.stops[i];
        if (s.dropped || b.start > s.range.end || s.range.start > b.end) continue;
        touches = true;
        if (b.empty() && s.number == snip.current && touched == static_cast<std::size_t>(-1)) touched = i;
    }
    if (!touches) return endSnippet();
    const auto shift = [&](TextPosition p) -> TextPosition {
        if (p.line == b.end.line) return {af.end.line, af.end.column + (p.column - b.end.column)};
        return {p.line - b.end.line + af.end.line, p.column};
    };
    for (std::size_t i = 0; i < snip.stops.size(); ++i) {
        SnippetRange& s = snip.stops[i];
        if (s.dropped) continue;
        TextRange& r = s.range;
        if (s.grows) {
            const TextPosition start = r.start < b.start ? r.start : r.start > b.end ? shift(r.start) : af.start;
            const TextPosition end = r.end < b.start ? r.end : r.end > b.end ? shift(r.end) : af.end;
            r = {start, end};
            continue;
        }
        if (!b.empty() && b.start <= r.start && r.end <= b.end && !(r.empty() && (r.start == b.start || r.start == b.end))) {
            s.dropped = true;
            continue;
        }
        const bool emptyAtInsertion = r.empty() && b.empty() && r.start == b.start;
        mapRange(r, b, af);
        if (emptyAtInsertion && touched != static_cast<std::size_t>(-1) && i > touched) r = {af.end, af.end};
    }
}

void CodeEditor::Impl::pushSnippet() {
    std::vector<TextDecoration> ds;
    for (const SnippetRange& r : snip.stops)
        if (!r.dropped && r.number != 0) ds.push_back({r.range, "snippet", DecorationKind::Box, {}});
    te->setDecorations(snippetLayer, std::move(ds));
}

}  // namespace wb::code
