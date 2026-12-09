// The dock layout model: normalisation, the operations and the line-based text format.
//
// Text: locale-free like the theme parser. Bytes are classified with explicit ASCII ranges,
// numbers are read with detail::decimalToFloat and written with integer arithmetic only.
//
// Robustness: the parser is iterative over lines except for tree nesting, which stops at
// kMaxDockDepth; every operation works on a copy and commits it only when it succeeds, so a
// refused operation leaves the layout as it was. Operations are O(size of the layout).

#include "widgetbox/dock_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#include "number_detail.hpp"

namespace wb {

namespace {

using Kind = DockNode::Kind;

constexpr std::size_t kNpos = static_cast<std::size_t>(-1);
// Diagnostics kept per parse: errors and warnings are capped apart, so warnings never crowd out
// the error that refused a parse.
constexpr std::size_t kMaxErrors = 100;
constexpr std::size_t kMaxWarnings = 100;
// Written numbers are clamped so that they always read back (decimalToFloat takes 17 digits).
constexpr double kMaxWritten = 1e9;

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool isBareChar(char c) {
    return isAlpha(c) || isDigit(c) || c == '_' || c == '.' || c == ':' || c == '/' || c == '-';
}
bool isBare(std::string_view s) { return !s.empty() && std::all_of(s.begin(), s.end(), isBareChar); }
bool isSpace(char c) { return c == ' ' || c == '\t'; }

// ---- Writing.

void appendUnsigned(std::string& out, std::uint64_t u) {
    char buf[24];
    int n = 0;
    do {
        buf[n++] = static_cast<char>('0' + u % 10);
        u /= 10;
    } while (u != 0);
    while (n > 0) out += buf[--n];
}

// v rounded half away from zero, clamped to +-limit; 0 when not finite.
std::int64_t roundClamped(double v, double limit) {
    if (!std::isfinite(v)) return 0;
    return static_cast<std::int64_t>(std::llround(std::clamp(v, -limit, limit)));
}

void appendInt(std::string& out, double v) {
    const std::int64_t i = roundClamped(v, kMaxWritten);
    if (i < 0) out += '-';
    appendUnsigned(out, static_cast<std::uint64_t>(i < 0 ? -i : i));
}

// Four decimals: 0.33333 is "0.3333".
void appendWeight(std::string& out, float w) {
    std::int64_t s = roundClamped(static_cast<double>(w) * 10000.0, kMaxWritten * 10000.0);
    // A positive weight never reads back as 0 (which the parser would repair to the mean).
    if (s == 0 && std::isfinite(w) && w > 0) s = 1;
    const auto u = static_cast<std::uint64_t>(s < 0 ? -s : s);
    if (s < 0) out += '-';
    appendUnsigned(out, u / 10000);
    out += '.';
    const auto frac = u % 10000;
    for (std::uint64_t d = 1000; d > 0; d /= 10) out += static_cast<char>('0' + frac / d % 10);
}

void appendString(std::string& out, std::string_view s) {
    if (isBare(s)) {
        out += s;
        return;
    }
    out += '"';
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out += c;
        }
    }
    out += '"';
}

void appendState(std::string& out, const DockLayout& l, const std::string& id) {
    if (auto it = l.panelState.find(id); it != l.panelState.end()) {
        out += " state=";
        appendString(out, it->second);
    }
}

void writeNode(std::string& out, const DockLayout& l, const DockNode& n, int level) {
    const std::string indent(static_cast<std::size_t>(level) * 2, ' ');
    out += indent;
    if (n.kind == Kind::Tabs) {
        out += "tabs";
        if (!n.current.empty()) {
            out += " current=";
            appendString(out, n.current);
        }
        out += '\n';
        for (const auto& p : n.panels) {
            out += indent;
            out += "  panel ";
            appendString(out, p);
            appendState(out, l, p);
            out += '\n';
        }
        return;
    }
    out += n.orientation == Orientation::Vertical ? "split vertical" : "split horizontal";
    for (std::size_t i = 0; i < n.children.size(); ++i) {
        out += ' ';
        appendWeight(out, i < n.weights.size() ? n.weights[i] : 1.0f);
    }
    out += '\n';
    for (const auto& c : n.children) writeNode(out, l, c, level + 1);
}

// ---- Reading.

struct Tok {
    std::string key;    // with hasKey: the part before '='
    std::string value;  // the word, or the value after '=' (unescaped when quoted)
    bool hasKey = false;
    bool quoted = false;
};

struct Line {
    int no = 0;
    int level = 0;
    std::vector<Tok> toks;
};

// Reads a quoted string at s[i] == '"'. Returns an error message, or empty on success.
std::string readQuoted(std::string_view s, std::size_t& i, std::string& value) {
    ++i;
    while (true) {
        if (i >= s.size()) return "unterminated string";
        const char c = s[i];
        if (c == '"') {
            ++i;
            return {};
        }
        if (c == '\\') {
            if (i + 1 >= s.size()) return "unterminated string";
            const char e = s[i + 1];
            if (e == '"' || e == '\\')
                value += e;
            else if (e == 'n')
                value += '\n';
            else
                return "unknown escape in a string (only \\\", \\\\ and \\n are allowed)";
            i += 2;
            continue;
        }
        value += c;
        ++i;
    }
}

// Splits one line (indentation already removed) into tokens; a token starting with '#' starts a
// comment. Returns an error message, or empty on success.
std::string lexLine(std::string_view s, std::vector<Tok>& out) {
    std::size_t i = 0;
    while (true) {
        while (i < s.size() && isSpace(s[i])) ++i;
        if (i >= s.size() || s[i] == '#') return {};
        Tok t;
        if (s[i] == '"') {
            t.quoted = true;
            if (auto e = readQuoted(s, i, t.value); !e.empty()) return e;
        } else {
            const std::size_t b = i;
            while (i < s.size() && !isSpace(s[i]) && s[i] != '=' && s[i] != '"') ++i;
            std::string word(s.substr(b, i - b));
            if (i < s.size() && s[i] == '=') {
                ++i;
                t.hasKey = true;
                t.key = std::move(word);
                if (i < s.size() && s[i] == '"') {
                    t.quoted = true;
                    if (auto e = readQuoted(s, i, t.value); !e.empty()) return e;
                } else {
                    const std::size_t v = i;
                    while (i < s.size() && !isSpace(s[i]) && s[i] != '"') ++i;
                    t.value = std::string(s.substr(v, i - v));
                }
            } else {
                t.value = std::move(word);
            }
        }
        if (i < s.size() && !isSpace(s[i])) return "expected a space between words";
        out.push_back(std::move(t));
    }
}

// [-]digits[.digits], read locale-free.
std::optional<float> parseNumber(const Tok& t) {
    if (t.quoted) return std::nullopt;
    std::string_view s = t.value;
    const bool negative = !s.empty() && s.front() == '-';
    if (negative) s.remove_prefix(1);
    std::size_t i = 0;
    while (i < s.size() && isDigit(s[i])) ++i;
    if (i == 0) return std::nullopt;
    const std::string_view intDigits = s.substr(0, i);
    std::string_view fracDigits;
    if (i < s.size()) {
        if (s[i] != '.') return std::nullopt;
        fracDigits = s.substr(i + 1);
        if (fracDigits.empty() || !std::all_of(fracDigits.begin(), fracDigits.end(), isDigit)) return std::nullopt;
    }
    return detail::decimalToFloat(negative, intDigits, fracDigits, 0);
}

// Every node of a tree, depth first.
template <class Node, class F>
void forEachNode(Node& n, F&& f) {
    f(n);
    for (auto& c : n.children) forEachNode(c, f);
}

template <class Layout, class F>
void forEachTree(Layout& l, F&& f) {
    f(l.main, -1);
    for (std::size_t i = 0; i < l.floats.size(); ++i) f(l.floats[i].root, static_cast<int>(i));
}

class Parser {
public:
    explicit Parser(std::string_view text) { split(text); }

    std::optional<DockLayout> run(std::vector<DockParseError>* errors) {
        parseTop();
        // Lexing errors were recorded before the tree's: report in line order.
        std::stable_sort(errors_.begin(), errors_.end(),
                         [](const DockParseError& a, const DockParseError& b) { return a.line < b.line; });
        if (errors) errors->insert(errors->end(), errors_.begin(), errors_.end());
        if (failed_) return std::nullopt;
        DockLayout l;
        if (main_) l.main = std::move(*main_);
        l.floats = std::move(floats_);
        l.closed = std::move(closed_);
        l.maximized = std::move(maximized_);
        l.panelState = std::move(state_);
        forEachTree(l, [&](DockNode& root, int) { forEachNode(root, [&](DockNode& n) { n.id = l.nextId++; }); });
        normalizeDock(l);
        return l;
    }

private:
    std::vector<Line> lines_;
    std::size_t i_ = 0;
    std::vector<DockParseError> errors_;
    bool failed_ = false;
    std::size_t hardErrors_ = 0, warnings_ = 0;
    bool newer_ = false;  // a version above 1: unknown child kinds of a split are skipped with their weight
    bool sawMain_ = false;
    std::optional<DockNode> main_;
    std::vector<DockFloatState> floats_;
    std::vector<std::string> closed_;
    std::string maximized_;
    std::map<std::string, std::string> state_;

    void add(int line, std::string message, bool warning) {
        std::size_t& count = warning ? warnings_ : hardErrors_;
        if (count >= (warning ? kMaxWarnings : kMaxErrors)) return;
        ++count;
        errors_.push_back({line, std::move(message), warning});
    }
    void error(int line, std::string message) {
        failed_ = true;
        add(line, std::move(message), false);
    }
    void warn(int line, std::string message) { add(line, std::move(message), true); }

    void split(std::string_view text) {
        if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
            text.remove_prefix(3);
        int no = 0;
        while (!text.empty()) {
            const std::size_t nl = text.find('\n');
            std::string_view s = text.substr(0, nl);
            text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
            ++no;
            if (!s.empty() && s.back() == '\r') s.remove_suffix(1);
            std::size_t spaces = 0;
            while (spaces < s.size() && s[spaces] == ' ') ++spaces;
            std::size_t rest = spaces;
            while (rest < s.size() && isSpace(s[rest])) ++rest;
            if (rest == s.size() || s[rest] == '#') continue;  // blank or comment
            if (rest != spaces) {
                error(no, "bad indentation (a tab; indent with two spaces per level)");
                continue;
            }
            if (spaces % 2 != 0) {
                error(no, "bad indentation (two spaces per level)");
                continue;
            }
            Line line;
            line.no = no;
            line.level = static_cast<int>(std::min<std::size_t>(spaces / 2, 1u << 20));
            if (auto e = lexLine(s.substr(spaces), line.toks); !e.empty()) {
                error(no, std::move(e));
                continue;
            }
            if (!line.toks.empty()) lines_.push_back(std::move(line));
        }
    }

    // The line's keyword: its first word, unquoted and without '='.
    static std::string_view keyword(const Line& l) {
        const Tok& t = l.toks.front();
        return t.quoted || t.hasKey ? std::string_view{} : std::string_view{t.value};
    }

    // The positional (key-less) tokens after the keyword.
    static std::vector<const Tok*> args(const Line& l) {
        std::vector<const Tok*> out;
        for (std::size_t k = 1; k < l.toks.size(); ++k)
            if (!l.toks[k].hasKey) out.push_back(&l.toks[k]);
        return out;
    }

    static const Tok* key(const Line& l, std::string_view name) {
        const Tok* found = nullptr;
        for (std::size_t k = 1; k < l.toks.size(); ++k)
            if (l.toks[k].hasKey && l.toks[k].key == name) found = &l.toks[k];
        return found;
    }

    void warnExtra(const Line& l, const Tok& t) {
        warn(l.no, "unexpected '" + t.value.substr(0, 64) + "' ignored");
    }

    // An id: quoted (non-empty) or bare.
    bool readId(const Line& l, const Tok* t, std::string& out) {
        if (!t) {
            error(l.no, "missing id");
            return false;
        }
        if (t->quoted ? t->value.empty() : !isBare(t->value)) {
            error(l.no, t->value.empty() ? "empty id" : "bad id '" + t->value.substr(0, 64) + "' (quote it)");
            return false;
        }
        out = t->value;
        return true;
    }

    // Skips the lines indented below a consumed line at `level`.
    void skipBlock(int level) {
        while (i_ < lines_.size() && lines_[i_].level > level) ++i_;
    }

    // A line that takes no lines below it.
    void noBlock(int level) {
        if (i_ < lines_.size() && lines_[i_].level > level) {
            error(lines_[i_].no, "bad indentation (nothing goes below this line)");
            skipBlock(level);
        }
    }

    // Runs f on each line one level below `level` (consumed), reporting and skipping deeper ones.
    template <class F>
    void children(int level, F&& f) {
        while (i_ < lines_.size() && lines_[i_].level > level) {
            const Line& l = lines_[i_++];
            if (l.level != level + 1) {
                error(l.no, "bad indentation");
                skipBlock(l.level);
                continue;
            }
            f(l);
        }
    }

    void parseTop() {
        if (lines_.empty()) {
            if (!failed_) error(1, "no 'dock <version>' line");
            return;
        }
        bool first = true, sawDock = false;
        while (i_ < lines_.size()) {
            const Line& l = lines_[i_++];
            if (l.level != 0) {
                error(l.no, "bad indentation");
                skipBlock(l.level);
                continue;
            }
            const std::string_view kw = keyword(l);
            if (first && kw != "dock") error(l.no, "the first item must be 'dock <version>'");
            first = false;
            if (kw == "dock") {
                if (sawDock) error(l.no, "a second 'dock' line");
                sawDock = true;
                parseVersion(l);
                noBlock(0);
            } else if (kw == "main") {
                if (sawMain_) error(l.no, "a second 'main'");
                const bool firstMain = !sawMain_;
                sawMain_ = true;
                for (const Tok* t : args(l)) warnExtra(l, *t);
                auto root = parseArea(l);
                if (firstMain) main_ = std::move(root);
            } else if (kw == "float") {
                parseFloat(l);
            } else if (kw == "closed") {
                std::string id;
                const auto a = args(l);
                if (readId(l, a.empty() ? nullptr : a[0], id)) {
                    if (const Tok* s = key(l, "state")) state_.emplace(id, s->value);
                    closed_.push_back(std::move(id));
                }
                for (std::size_t k = 1; k < a.size(); ++k) warnExtra(l, *a[k]);
                noBlock(0);
            } else if (kw == "maximized") {
                const auto a = args(l);
                readId(l, a.empty() ? nullptr : a[0], maximized_);
                for (std::size_t k = 1; k < a.size(); ++k) warnExtra(l, *a[k]);
                noBlock(0);
            } else if (kw == "panel") {
                error(l.no, "a 'panel' outside 'tabs'");
                skipBlock(0);
            } else if (kw == "split" || kw == "tabs") {
                error(l.no, "a '" + std::string(kw) + "' outside 'main' or 'float'");
                skipBlock(0);
            } else {
                unknown(l);
            }
        }
    }

    void unknown(const Line& l) {
        const Tok& t = l.toks.front();
        warn(l.no, "unknown item '" + (t.hasKey ? t.key : t.value).substr(0, 64) + "' skipped");
        skipBlock(l.level);
    }

    void parseVersion(const Line& l) {
        const auto a = args(l);
        if (a.empty() || a[0]->quoted || a[0]->value.empty() ||
            !std::all_of(a[0]->value.begin(), a[0]->value.end(), isDigit)) {
            error(l.no, "expected 'dock <version>'");
            return;
        }
        std::string_view v = a[0]->value;
        while (!v.empty() && v.front() == '0') v.remove_prefix(1);
        if (v.empty()) {
            error(l.no, "bad version 0");
        } else if (v != "1") {
            newer_ = true;
            warn(l.no, "layout version " + std::string(v.substr(0, 20)) +
                           " is newer than 1: what this version does not know is skipped");
        }
        for (std::size_t k = 1; k < a.size(); ++k) warnExtra(l, *a[k]);
    }

    // The one node below `main` or a float.
    std::optional<DockNode> parseArea(const Line& head) {
        std::optional<DockNode> root;
        children(head.level, [&](const Line& l) {
            auto n = parseNode(l);
            if (!n) return;
            if (root)
                error(l.no, "a '" + head.toks.front().value + "' holds one node");
            else
                root = std::move(n);
        });
        return root;
    }

    void parseFloat(const Line& l) {
        DockFloatState f;
        float* fields[] = {&f.rect.x, &f.rect.y, &f.rect.w, &f.rect.h};
        const char* names[] = {"x", "y", "w", "h"};
        bool ok = true;
        for (int k = 0; k < 4; ++k) {
            const Tok* t = key(l, names[k]);
            auto v = t ? parseNumber(*t) : std::nullopt;
            if (!v) {
                ok = false;
                continue;
            }
            *fields[k] = *v;
        }
        if (!ok) error(l.no, "a float needs numbers x, y, w and h");
        for (const Tok* t : args(l)) {
            if (!t->quoted && t->value == "os")
                f.osWindow = true;
            else
                warnExtra(l, *t);
        }
        if (const Tok* d = key(l, "desktop")) {
            const std::size_t comma = d->value.find(',');
            std::optional<float> x, y;
            if (!d->quoted && comma != std::string::npos) {
                Tok a, b;
                a.value = d->value.substr(0, comma);
                b.value = d->value.substr(comma + 1);
                x = parseNumber(a);
                y = parseNumber(b);
            }
            if (x && y)
                f.desktopPos = Vec2{*x, *y};
            else
                error(l.no, "desktop needs two numbers: desktop=<x>,<y>");
        }
        auto root = parseArea(l);
        if (root) f.root = std::move(*root);
        floats_.push_back(std::move(f));
    }

    static bool isNodeKeyword(std::string_view kw) { return kw == "split" || kw == "tabs"; }
    static bool isTopKeyword(std::string_view kw) {
        return kw == "dock" || kw == "main" || kw == "float" || kw == "closed" || kw == "maximized";
    }

    // A node line (consumed) and its block. nullopt after an error or for an unknown keyword.
    std::optional<DockNode> parseNode(const Line& l) {
        const std::string_view kw = keyword(l);
        if (isNodeKeyword(kw) && l.level > kMaxDockDepth) {
            error(l.no, "nesting deeper than " + std::to_string(kMaxDockDepth) + " levels");
            skipBlock(l.level);
            return std::nullopt;
        }
        if (kw == "split") return parseSplit(l);
        if (kw == "tabs") return parseTabs(l);
        if (kw == "panel") {
            error(l.no, "a 'panel' outside 'tabs'");
            skipBlock(l.level);
            return std::nullopt;
        }
        if (isTopKeyword(kw)) {
            error(l.no, "'" + std::string(kw) + "' goes at the top level");
            skipBlock(l.level);
            return std::nullopt;
        }
        unknown(l);
        return std::nullopt;
    }

    std::optional<DockNode> parseSplit(const Line& l) {
        DockNode n;
        n.kind = Kind::Split;
        const auto a = args(l);
        bool headOk = true;
        if (a.empty() || a[0]->quoted || (a[0]->value != "horizontal" && a[0]->value != "vertical")) {
            error(l.no, "expected 'split horizontal' or 'split vertical'");
            headOk = false;
        } else {
            n.orientation = a[0]->value == "vertical" ? Orientation::Vertical : Orientation::Horizontal;
        }
        for (std::size_t k = 1; k < a.size(); ++k) {
            auto w = parseNumber(*a[k]);
            if (!w) {
                if (headOk) error(l.no, "expected a weight (a number), got '" + a[k]->value.substr(0, 64) + "'");
                headOk = false;
                continue;
            }
            n.weights.push_back(*w);
        }
        // One weight slot per child line: node lines, and under a newer version unknown keywords
        // too (a child kind this version does not know, skipped with its weight).
        std::size_t slots = 0;
        std::vector<std::size_t> kept;  // the slot of each child in n.children
        children(l.level, [&](const Line& c) {
            const std::string_view kw = keyword(c);
            const bool slot = isNodeKeyword(kw) || (newer_ && !kw.empty() && kw != "panel" && !isTopKeyword(kw));
            if (slot) ++slots;
            if (auto child = parseNode(c)) {
                n.children.push_back(std::move(*child));
                kept.push_back(slots - 1);
            }
        });
        const std::size_t given = a.empty() ? 0 : a.size() - 1;
        if (headOk && given != slots)
            error(l.no, std::to_string(given) + " weights for " + std::to_string(slots) + " children");
        if (!headOk || given != slots) return std::nullopt;
        std::vector<float> weights;
        weights.reserve(kept.size());
        for (std::size_t k : kept) weights.push_back(n.weights[k]);
        n.weights = std::move(weights);
        return n;
    }

    std::optional<DockNode> parseTabs(const Line& l) {
        DockNode n;
        n.kind = Kind::Tabs;
        for (const Tok* t : args(l)) warnExtra(l, *t);
        if (const Tok* c = key(l, "current"); c && !c->value.empty()) {
            if (c->quoted || isBare(c->value))
                n.current = c->value;
            else
                error(l.no, "bad id '" + c->value.substr(0, 64) + "' (quote it)");
        }
        children(l.level, [&](const Line& c) {
            const std::string_view kw = keyword(c);
            if (kw == "panel") {
                const auto a = args(c);
                std::string id;
                if (readId(c, a.empty() ? nullptr : a[0], id)) {
                    if (const Tok* s = key(c, "state")) state_.emplace(id, s->value);
                    n.panels.push_back(std::move(id));
                }
                for (std::size_t k = 1; k < a.size(); ++k) warnExtra(c, *a[k]);
                noBlock(c.level);
            } else if (isNodeKeyword(kw) || isTopKeyword(kw)) {
                error(c.no, "a '" + std::string(kw) + "' inside 'tabs'");
                skipBlock(c.level);
            } else {
                unknown(c);
            }
        });
        return n;
    }
};

// ---- Normalisation.

void dedupe(DockNode& n, std::unordered_set<std::string>& seen) {
    if (n.kind == Kind::Tabs) {
        std::size_t k = 0;
        for (std::size_t i = 0; i < n.panels.size(); ++i) {
            if (n.panels[i].empty() || !seen.insert(n.panels[i]).second) continue;
            if (k != i) n.panels[k] = std::move(n.panels[i]);
            ++k;
        }
        n.panels.resize(k);
        return;
    }
    for (auto& c : n.children) dedupe(c, seen);
}

bool validWeight(float w) { return std::isfinite(w) && w > 0; }

// count weights, the missing and invalid ones replaced by the mean of the valid ones (1 if none).
void repairWeights(std::vector<float>& w, std::size_t count) {
    w.resize(count, std::numeric_limits<float>::quiet_NaN());
    double sum = 0;
    std::size_t valid = 0;
    for (float x : w)
        if (validWeight(x)) {
            sum += x;
            ++valid;
        }
    const float mean = valid ? static_cast<float>(sum / static_cast<double>(valid)) : 1.0f;
    for (float& x : w)
        if (!validWeight(x)) x = mean;
}

// Normalises a subtree; false when it holds no panel and goes.
bool normNode(DockNode& n) {
    if (n.kind == Kind::Tabs) {
        n.children.clear();
        n.weights.clear();
        if (n.panels.empty()) {
            n.current.clear();
            return false;
        }
        if (std::find(n.panels.begin(), n.panels.end(), n.current) == n.panels.end()) n.current = n.panels.front();
        return true;
    }
    n.panels.clear();
    n.current.clear();
    repairWeights(n.weights, n.children.size());
    std::vector<DockNode> kids;
    std::vector<double> ws;
    kids.reserve(n.children.size());
    for (std::size_t i = 0; i < n.children.size(); ++i) {
        DockNode& c = n.children[i];
        if (!normNode(c)) continue;
        const double w = n.weights[i];
        if (c.kind == Kind::Split && c.orientation == n.orientation) {
            for (std::size_t j = 0; j < c.children.size(); ++j) {
                kids.push_back(std::move(c.children[j]));
                ws.push_back(w * c.weights[j]);
            }
        } else {
            kids.push_back(std::move(c));
            ws.push_back(w);
        }
    }
    if (kids.empty()) {
        n.children.clear();
        n.weights.clear();
        return false;
    }
    if (kids.size() == 1) {
        DockNode only = std::move(kids.front());
        n = std::move(only);
        return true;
    }
    double total = 0;
    for (double w : ws) total += w;
    n.weights.resize(ws.size());
    for (std::size_t i = 0; i < ws.size(); ++i) n.weights[i] = static_cast<float>(ws[i] / total);
    n.children = std::move(kids);
    return true;
}

void fixIds(DockLayout& l) {
    DockNodeId maxId = 0;
    forEachTree(l, [&](DockNode& root, int) { forEachNode(root, [&](DockNode& n) { maxId = std::max(maxId, n.id); }); });
    if (l.nextId <= maxId) l.nextId = maxId + 1;
    std::unordered_set<DockNodeId> seen;
    forEachTree(l, [&](DockNode& root, int) {
        forEachNode(root, [&](DockNode& n) {
            if (n.id == 0 || !seen.insert(n.id).second) {
                n.id = l.nextId++;
                seen.insert(n.id);
            }
        });
    });
}

int maxDepth(const DockNode& n) {
    int d = 0;
    for (const auto& c : n.children) d = std::max(d, maxDepth(c));
    return d + 1;
}

// ---- Operations.

// A node, its parent split and its index there; Node is DockNode or const DockNode.
template <class Node>
struct FoundIn {
    Node* node = nullptr;
    Node* parent = nullptr;
    std::size_t index = 0;
};
using Found = FoundIn<DockNode>;

template <class Node>
bool findIn(Node& n, DockNodeId id, Node* parent, std::size_t index, FoundIn<Node>& f) {
    if (n.id == id) {
        f = {&n, parent, index};
        return true;
    }
    for (std::size_t i = 0; i < n.children.size(); ++i)
        if (findIn(n.children[i], id, &n, i, f)) return true;
    return false;
}

template <class Layout, class Node = std::conditional_t<std::is_const_v<Layout>, const DockNode, DockNode>>
FoundIn<Node> locate(Layout& l, DockNodeId id) {
    FoundIn<Node> f;
    if (findIn<Node>(l.main, id, nullptr, 0, f)) return f;
    for (auto& fl : l.floats)
        if (findIn<Node>(fl.root, id, nullptr, 0, f)) return f;
    return {};
}

// Whether the subtree holds a panel and every one of its panels is in `ids`.
template <class Set>
bool onlyMoved(const DockNode& n, const Set& ids, bool& any) {
    if (n.kind == Kind::Tabs) {
        for (const auto& p : n.panels) {
            if (!ids.count(p)) return false;
            any = true;
        }
        return true;
    }
    for (const auto& c : n.children)
        if (!onlyMoved(c, ids, any)) return false;
    return true;
}

using IdSet = std::unordered_set<std::string_view>;

bool validIds(std::span<const std::string> ids, IdSet& set) {
    if (ids.empty()) return false;
    for (const auto& id : ids)
        if (id.empty() || !set.insert(id).second) return false;
    return true;
}

bool validSide(DockSide s) {
    return s == DockSide::Center || s == DockSide::Left || s == DockSide::Right || s == DockSide::Top ||
           s == DockSide::Bottom;
}

// Takes the panels in `ids` out of every stack (leaving emptied stacks for normalizeDock) and
// out of `closed`. For the stack `target` (0: none), *adjusted becomes the number of its kept
// panels before position tabIndex.
void takeOut(DockLayout& l, const IdSet& ids, DockNodeId target, std::size_t tabIndex, std::size_t& adjusted) {
    forEachTree(l, [&](DockNode& root, int) {
        forEachNode(root, [&](DockNode& n) {
            if (n.kind != Kind::Tabs) return;
            const bool isTarget = target != 0 && n.id == target;
            std::size_t k = 0;
            for (std::size_t i = 0; i < n.panels.size(); ++i) {
                if (isTarget && i == tabIndex) adjusted = k;
                if (ids.count(n.panels[i])) continue;
                if (k != i) n.panels[k] = std::move(n.panels[i]);
                ++k;
            }
            if (isTarget && tabIndex >= n.panels.size()) adjusted = k;
            n.panels.resize(k);
        });
    });
    std::erase_if(l.closed, [&](const std::string& c) { return ids.count(c) != 0; });
}

// Places n beside the target node per Decisions "Placement semantics".
void placeBeside(DockLayout& l, const Found& t, DockNode&& n, DockSide side, float fraction) {
    const float f = std::isnan(fraction) ? 0.5f : std::clamp(fraction, 0.05f, 0.95f);
    const Orientation o = side == DockSide::Left || side == DockSide::Right ? Orientation::Horizontal
                                                                            : Orientation::Vertical;
    const bool before = side == DockSide::Left || side == DockSide::Top;
    if (t.parent && t.parent->kind == Kind::Split && t.parent->orientation == o) {
        DockNode& p = *t.parent;
        repairWeights(p.weights, p.children.size());
        const float w = p.weights[t.index];
        const std::size_t at = before ? t.index : t.index + 1;
        p.weights[t.index] = w * (1 - f);
        p.children.insert(p.children.begin() + static_cast<std::ptrdiff_t>(at), std::move(n));
        p.weights.insert(p.weights.begin() + static_cast<std::ptrdiff_t>(at), w * f);
        return;
    }
    DockNode s;
    s.kind = Kind::Split;
    s.id = l.nextId++;
    s.orientation = o;
    DockNode old = std::move(*t.node);
    if (before) {
        s.children.push_back(std::move(n));
        s.children.push_back(std::move(old));
        s.weights = {f, 1 - f};
    } else {
        s.children.push_back(std::move(old));
        s.children.push_back(std::move(n));
        s.weights = {1 - f, f};
    }
    *t.node = std::move(s);
}

// Normalises the work copy and commits it unless the tree holding `panel` got too deep.
bool commit(DockLayout& layout, DockLayout& work, std::string_view panel) {
    normalizeDock(work);
    const auto loc = findDockPanel(work, panel);
    if (!loc) return false;
    const DockNode& root =
        loc->floatIndex ? work.floats[*loc->floatIndex].root : work.main;
    if (maxDepth(root) > kMaxDockDepth) return false;
    layout = std::move(work);
    return true;
}

DockNode newStack(DockLayout& l, std::span<const std::string> ids, const IdSet& set, std::string_view current) {
    DockNode s;
    s.kind = Kind::Tabs;
    s.id = l.nextId++;
    s.panels.assign(ids.begin(), ids.end());
    s.current = !current.empty() && set.count(current) ? std::string(current) : ids.front();
    return s;
}

}  // namespace

std::string serializeDockLayout(const DockLayout& l) {
    std::string out = "dock 1\nmain\n";
    writeNode(out, l, l.main, 1);
    for (const auto& f : l.floats) {
        out += "float x=";
        appendInt(out, f.rect.x);
        out += " y=";
        appendInt(out, f.rect.y);
        out += " w=";
        appendInt(out, f.rect.w);
        out += " h=";
        appendInt(out, f.rect.h);
        if (f.osWindow) out += " os";
        if (f.desktopPos) {
            out += " desktop=";
            appendInt(out, f.desktopPos->x);
            out += ',';
            appendInt(out, f.desktopPos->y);
        }
        out += '\n';
        writeNode(out, l, f.root, 1);
    }
    for (const auto& c : l.closed) {
        out += "closed ";
        appendString(out, c);
        appendState(out, l, c);
        out += '\n';
    }
    if (!l.maximized.empty()) {
        out += "maximized ";
        appendString(out, l.maximized);
        out += '\n';
    }
    return out;
}

std::optional<DockLayout> parseDockLayout(std::string_view text, std::vector<DockParseError>* errors) {
    return Parser(text).run(errors);
}

void normalizeDock(DockLayout& l) {
    std::unordered_set<std::string> seen;
    dedupe(l.main, seen);
    const bool maximizedInMain = !l.maximized.empty() && seen.count(l.maximized) != 0;
    for (auto& f : l.floats) dedupe(f.root, seen);
    std::erase_if(l.closed, [&](const std::string& c) { return c.empty() || !seen.insert(c).second; });
    if (!maximizedInMain) l.maximized.clear();
    if (!normNode(l.main)) {
        const DockNodeId keep = l.main.kind == Kind::Tabs ? l.main.id : 0;
        l.main = DockNode{};
        l.main.id = keep;
    }
    std::erase_if(l.floats, [](DockFloatState& f) { return !normNode(f.root); });
    fixIds(l);
}

const DockNode* findDockNode(const DockLayout& l, DockNodeId id) {
    return locate(l, id).node;
}

std::optional<DockLocation> findDockPanel(const DockLayout& l, std::string_view id) {
    std::optional<DockLocation> out;
    auto search = [&](const DockNode& root, int floatIndex) {
        if (out) return;
        forEachNode(root, [&](const DockNode& n) {
            if (out || n.kind != Kind::Tabs) return;
            for (std::size_t i = 0; i < n.panels.size(); ++i)
                if (n.panels[i] == id) {
                    std::optional<std::size_t> fi;
                    if (floatIndex >= 0) fi = static_cast<std::size_t>(floatIndex);
                    out = DockLocation{fi, n.id, i};
                    return;
                }
        });
    };
    forEachTree(l, search);
    return out;
}

bool removeDockPanel(DockLayout& l, std::string_view id) {
    if (id.empty()) return false;
    if (!findDockPanel(l, id) && std::find(l.closed.begin(), l.closed.end(), id) == l.closed.end()) return false;
    std::size_t unused = 0;
    takeOut(l, IdSet{id}, 0, kNpos, unused);
    normalizeDock(l);
    return true;
}

bool dockPanelsAt(DockLayout& layout, std::span<const std::string> ids, DockNodeId target, DockSide side,
                  std::size_t tabIndex, float fraction, std::string_view current) {
    IdSet set;
    if (!validIds(ids, set) || !validSide(side) || target == 0) return false;
    {
        Found t = locate(layout, target);
        if (!t.node) return false;
        if (side == DockSide::Center && t.node->kind != Kind::Tabs) return false;
        // Its own stack, or a split all of whose panels move: every panel of the target is being
        // moved, so the target would vanish.
        bool any = false;
        if (onlyMoved(*t.node, set, any) && any) return false;
    }
    DockLayout work = layout;
    std::size_t adjusted = kNpos;
    takeOut(work, set, target, tabIndex, adjusted);
    Found t = locate(work, target);
    DockNode stack = newStack(work, ids, set, current);
    if (side == DockSide::Center) {
        auto& p = t.node->panels;
        const std::size_t at = std::min(adjusted, p.size());
        p.insert(p.begin() + static_cast<std::ptrdiff_t>(at), ids.begin(), ids.end());
        t.node->current = std::move(stack.current);
    } else {
        placeBeside(work, t, std::move(stack), side, fraction);
    }
    return commit(layout, work, ids.front());
}

bool dockPanelAt(DockLayout& layout, std::string_view id, DockNodeId target, DockSide side, std::size_t tabIndex,
                 float fraction) {
    const std::string one(id);
    return dockPanelsAt(layout, std::span<const std::string>(&one, 1), target, side, tabIndex, fraction);
}

bool floatDockPanels(DockLayout& layout, std::span<const std::string> ids, Rect rect, bool osWindow,
                     std::string_view current) {
    IdSet set;
    if (!validIds(ids, set)) return false;
    DockLayout work = layout;
    std::size_t unused = 0;
    takeOut(work, set, 0, kNpos, unused);
    DockFloatState f;
    f.root = newStack(work, ids, set, current);
    f.rect = rect;
    f.osWindow = osWindow;
    work.floats.push_back(std::move(f));
    return commit(layout, work, ids.front());
}

bool floatDockPanel(DockLayout& layout, std::string_view id, Rect rect, bool osWindow) {
    const std::string one(id);
    return floatDockPanels(layout, std::span<const std::string>(&one, 1), rect, osWindow);
}

bool dockFloatAt(DockLayout& layout, std::size_t floatIndex, DockNodeId target, DockSide side, float fraction) {
    if (floatIndex >= layout.floats.size() || !validSide(side) || target == 0) return false;
    {
        Found inside;
        if (findIn<DockNode>(layout.floats[floatIndex].root, target, nullptr, 0, inside)) return false;
    }
    DockLayout work = layout;
    DockNode tree = std::move(work.floats[floatIndex].root);
    work.floats.erase(work.floats.begin() + static_cast<std::ptrdiff_t>(floatIndex));
    Found t = locate(work, target);
    if (!t.node) return false;
    if (side == DockSide::Center && t.node->kind != Kind::Tabs) return false;
    std::vector<std::string> panels;
    std::string current;
    forEachNode(tree, [&](const DockNode& n) {
        if (n.kind != Kind::Tabs) return;
        if (current.empty() && !n.panels.empty()) current = n.current.empty() ? n.panels.front() : n.current;
        panels.insert(panels.end(), n.panels.begin(), n.panels.end());
    });
    if (panels.empty()) return false;
    if (side == DockSide::Center) {
        auto& p = t.node->panels;
        p.insert(p.end(), panels.begin(), panels.end());
        t.node->current = current;
    } else {
        placeBeside(work, t, std::move(tree), side, fraction);
    }
    return commit(layout, work, panels.front());
}

}  // namespace wb
