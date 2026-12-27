#include "widgetbox/text_search.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

#include "own_text.hpp"
#include "text_segment.hpp"
#include "widgetbox/detail/text_layout.hpp"

// Search: literal text (KMP over ASCII-folded bytes) and regular expressions compiled to a Pike VM
// program. The parser is recursive descent over the pattern, bounded by kMaxNesting; the compiler
// recurses over the parsed tree, whose depth the same bound limits; matching never recurses (the
// epsilon closure uses an explicit stack) and is linear in line length times program size.

namespace wb {

namespace {

constexpr std::size_t kUnset = std::numeric_limits<std::size_t>::max();
constexpr std::size_t kGroups = 10;  // groups 0-9 have slots

char foldByte(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
char32_t foldCp(char32_t c) { return c >= U'A' && c <= U'Z' ? c - U'A' + U'a' : c; }
char32_t otherCase(char32_t c) {
    if (c >= U'A' && c <= U'Z') return c - U'A' + U'a';
    if (c >= U'a' && c <= U'z') return c - U'a' + U'A';
    return c;
}

bool isContinuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// The start of the code point that ends at `pos` (pos > 0).
std::size_t prevStart(std::string_view s, std::size_t pos) {
    std::size_t p = pos - 1;
    for (int k = 0; k < 3 && p > 0 && isContinuation(s[p]); ++k) --p;
    return p;
}

bool wordBefore(std::string_view s, std::size_t pos) {
    if (pos == 0) return false;
    std::size_t i = prevStart(s, pos);
    const char32_t cp = detail::decodeUtf8(s, i);
    // A truncated sequence decodes one byte at a time; only the last byte's code point counts.
    if (i != pos) return detail::charClass(0xFFFD) == 1;
    return detail::charClass(cp) == 1;
}

bool wordAfter(std::string_view s, std::size_t pos) {
    if (pos >= s.size()) return false;
    std::size_t i = pos;
    return detail::charClass(detail::decodeUtf8(s, i)) == 1;
}

bool wordBoundary(std::string_view s, std::size_t pos) { return wordBefore(s, pos) != wordAfter(s, pos); }

// Whole-word edge: a match edge may not lie inside a word (between two word characters).
bool wholeWordEdge(std::string_view s, std::size_t pos) { return !(wordBefore(s, pos) && wordAfter(s, pos)); }

// ---- regex tree ----

enum class NodeKind { Empty, Char, Any, Class, Bol, Eol, WordB, NotWordB, Group, Concat, Alt, Repeat };

struct ClassItem {
    char32_t lo = 0, hi = 0;
};

// Built-in sets usable in a class.
enum SetBits : unsigned {
    kSetDigit = 1, kSetNotDigit = 2, kSetWord = 4, kSetNotWord = 8, kSetSpace = 16, kSetNotSpace = 32
};

struct CharClass {
    std::vector<ClassItem> ranges;
    unsigned sets = 0;
    bool negated = false;
};

bool inSets(unsigned sets, char32_t cp) {
    if (sets == 0) return false;
    const bool digit = cp >= U'0' && cp <= U'9';
    const int cls = detail::charClass(cp);
    return ((sets & kSetDigit) && digit) || ((sets & kSetNotDigit) && !digit) ||
           ((sets & kSetWord) && cls == 1) || ((sets & kSetNotWord) && cls != 1) ||
           ((sets & kSetSpace) && cls == 0) || ((sets & kSetNotSpace) && cls != 0);
}

bool classMatches(const CharClass& c, char32_t cp, bool fold) {
    auto has = [&](char32_t x) {
        if (inSets(c.sets, x)) return true;
        for (const auto& r : c.ranges)
            if (x >= r.lo && x <= r.hi) return true;
        return false;
    };
    bool in = has(cp);
    if (!in && fold) {
        const char32_t o = otherCase(cp);
        if (o != cp) in = has(o);
    }
    return in != c.negated;
}

struct Node {
    NodeKind kind = NodeKind::Empty;
    char32_t cp = 0;               // Char
    std::size_t index = 0;         // Class: class index; Group: capture group (0 = none)
    std::size_t min = 0, max = 0;  // Repeat (max == kUnset: unbounded)
    bool lazy = false;
    std::vector<std::size_t> children;
    std::size_t size = 0;    // program size (saturating at kMaxProgram + 1)
    std::size_t nesting = 0; // groups and repeats nested in this node, itself included
};

// ---- program ----

enum class Op : std::uint8_t { Char, Any, Class, Split, Jmp, Save, Bol, Eol, WordB, NotWordB, Edge, Match };

struct Inst {
    Op op = Op::Match;
    char32_t cp = 0;
    std::uint32_t x = 0, y = 0;  // Split: x preferred, y; Jmp: x; Save: slot x; Class: index x
};

std::size_t satAdd(std::size_t a, std::size_t b) {
    const std::size_t cap = SearchPattern::kMaxProgram + 1;
    return std::min(cap, a + b);
}
std::size_t satMul(std::size_t a, std::size_t b) {
    const std::size_t cap = SearchPattern::kMaxProgram + 1;
    if (a == 0 || b == 0) return 0;
    if (a > cap / b) return cap;
    return std::min(cap, a * b);
}

} // namespace

struct SearchPattern::Compiled {
    // Literal mode.
    std::string needle;          // folded when case-insensitive
    std::vector<std::size_t> kmp;
    // Regex mode.
    bool regex = false;
    std::vector<Inst> program;
    std::vector<CharClass> classes;
    std::size_t slots = 2;  // capture slots in use (2 per group, groups 0..9)
    bool fold = false;
    bool wholeWord = false;
    // ASCII bytes that can start a non-empty match (a superset: assertions count as passing).
    // While no thread is alive the VM skips ASCII bytes not in it; ASCII bytes are always
    // code-point boundaries, and it stops at any other byte.
    std::array<bool, 128> firstAscii{};
};

struct SearchPattern::Resume {
    bool active = false;
    // Literal: the next byte to examine and the KMP state. Regex: the position the next step
    // reads, its threads (program counters and capture slots), and a match found so far.
    std::size_t i = 0, k = 0;
    std::size_t pos = 0;
    std::vector<std::uint32_t> pcs;
    std::vector<std::size_t> caps;
    bool matched = false;
    std::vector<std::size_t> best;
    // The earliest start a match not yet reported could have.
    std::size_t earliest = 0;
};

class SearchState {
public:
    std::uint64_t docId = 0, revision = 0;
    std::shared_ptr<const SearchPattern::Compiled> compiled;
    std::size_t line = 0, column = 0;
    // The line's text when the state was made, to recognise it after edits elsewhere.
    std::size_t lineLength = 0;
    std::uint64_t lineHash = 0;
    SearchPattern::Resume resume;
};

namespace {
// A line's FNV-1a hash, charged to `steps` (one step per kHashBytesPerStep bytes, and one).
constexpr std::size_t kHashBytesPerStep = 64;
std::uint64_t hashLine(std::string_view s, std::uint64_t& steps) {
    steps += s.size() / kHashBytesPerStep + 1;
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const char c : s) {
        h ^= static_cast<unsigned char>(c);
        h *= 0x100000001b3ull;
    }
    return h;
}
}  // namespace

struct SearchPattern::Scratch {
    struct List {
        std::vector<std::uint32_t> pcs;
        std::vector<std::size_t> caps;  // pcs.size() * slots
        std::vector<std::uint64_t> mark;
        std::uint64_t gen = 0;
        void clear(std::size_t programSize) {
            if (mark.size() != programSize) mark.assign(programSize, 0);
            ++gen;
            pcs.clear();
            caps.clear();
        }
    };
    struct Frame {
        std::uint32_t pc;
        bool restore;
        std::uint32_t slot;
        std::size_t value;
    };
    List a, b;
    std::vector<Frame> stack;
    std::vector<std::size_t> cur, best;
};

namespace {

// ---- parser ----

class Parser {
public:
    Parser(std::string_view p, bool fold) : p_(p), fold_(fold) {}

    std::vector<Node> nodes;
    std::vector<CharClass> classes;
    SearchError error = SearchError::NoError;
    std::size_t errorAt = 0;  // the byte the error is about
    std::size_t groups = 0;  // capture groups counted (all, including those past 9)

    bool failed() const { return error != SearchError::NoError; }

    // Returns the root node index; check failed().
    std::size_t parse() {
        const std::size_t root = parseAlt();
        if (failed()) return root;
        if (i_ < p_.size()) {  // only a ')' stops parseAlt early
            fail(SearchError::UnbalancedParenthesis, i_);
        }
        return root;
    }

private:
    std::string_view p_;
    bool fold_;
    std::size_t i_ = 0;
    std::size_t depth_ = 0;

    void fail(SearchError e, std::size_t pos) {
        if (failed()) return;
        error = e;
        errorAt = pos;
    }

    std::size_t add(Node n) {
        nodes.push_back(std::move(n));
        return nodes.size() - 1;
    }

    std::size_t leaf(NodeKind k, char32_t cp = 0, std::size_t index = 0) {
        Node n;
        n.kind = k;
        n.cp = cp;
        n.index = index;
        n.size = 1;
        return add(std::move(n));
    }

    std::size_t parseAlt() {
        std::vector<std::size_t> branches;
        branches.push_back(parseConcat());
        while (!failed() && i_ < p_.size() && p_[i_] == '|') {
            ++i_;
            branches.push_back(parseConcat());
        }
        if (failed() || branches.size() == 1) return branches.front();
        Node n;
        n.kind = NodeKind::Alt;
        n.size = 0;
        for (const auto b : branches) {
            n.size = satAdd(n.size, nodes[b].size);
            n.nesting = std::max(n.nesting, nodes[b].nesting);
        }
        n.size = satAdd(n.size, 2 * (branches.size() - 1));
        n.children = std::move(branches);
        return add(std::move(n));
    }

    std::size_t parseConcat() {
        Node n;
        n.kind = NodeKind::Concat;
        while (!failed() && i_ < p_.size() && p_[i_] != '|' && p_[i_] != ')') {
            const std::size_t c = parseRepeat();
            if (failed()) break;
            n.size = satAdd(n.size, nodes[c].size);
            n.nesting = std::max(n.nesting, nodes[c].nesting);
            n.children.push_back(c);
        }
        if (n.children.size() == 1) return n.children.front();
        return add(std::move(n));
    }

    // Parses {n}, {n,} or {n,m} at i_ (p_[i_] == '{'). False (i_ unchanged) when the text is not a
    // counted repeat, so the '{' is a literal.
    bool parseCount(std::size_t& lo, std::size_t& hi) {
        std::size_t j = i_ + 1;
        auto number = [&](std::size_t& out) {
            const std::size_t start = j;
            std::size_t v = 0;
            while (j < p_.size() && p_[j] >= '0' && p_[j] <= '9') {
                v = std::min<std::size_t>(v * 10 + static_cast<std::size_t>(p_[j] - '0'), kUnset / 20);
                ++j;
            }
            out = v;
            return j > start;
        };
        if (!number(lo)) return false;
        hi = lo;
        if (j < p_.size() && p_[j] == ',') {
            ++j;
            if (!number(hi)) hi = kUnset;
        }
        if (j >= p_.size() || p_[j] != '}') return false;
        i_ = j + 1;
        return true;
    }

    static bool isQuantifierStart(char c) { return c == '*' || c == '+' || c == '?' || c == '{'; }

    std::size_t parseRepeat() {
        if (isQuantifierStart(p_[i_])) {
            std::size_t lo = 0, hi = 0;
            const std::size_t save = i_;
            if (p_[i_] != '{' || parseCount(lo, hi)) {
                fail(SearchError::NothingToRepeat, save);
                return 0;
            }
        }
        std::size_t atom = parseAtom();
        while (!failed() && i_ < p_.size() && isQuantifierStart(p_[i_])) {
            const std::size_t qpos = i_;
            std::size_t lo = 0, hi = 0;
            const char q = p_[i_];
            if (q == '{') {
                if (!parseCount(lo, hi)) break;  // a literal '{', parsed by the next atom
                if (lo > SearchPattern::kMaxRepeat || (hi != kUnset && hi > SearchPattern::kMaxRepeat)) {
                    fail(SearchError::RepeatTooLarge, qpos);
                    return 0;
                }
                if (hi < lo) {
                    fail(SearchError::InvalidRepeatRange, qpos);
                    return 0;
                }
            } else {
                ++i_;
                lo = q == '+' ? 1 : 0;
                hi = q == '?' ? 1 : kUnset;
            }
            Node n;
            n.kind = NodeKind::Repeat;
            n.min = lo;
            n.max = hi;
            if (i_ < p_.size() && p_[i_] == '?') {
                n.lazy = true;
                ++i_;
            }
            const Node& c = nodes[atom];
            n.nesting = c.nesting + 1;
            if (n.nesting > SearchPattern::kMaxNesting) {
                fail(SearchError::NestedTooDeeply, qpos);
                return 0;
            }
            // Size: lo copies, then (hi - lo) optional copies (a split each) or one loop.
            const std::size_t s = c.size;
            n.size = satMul(lo, s);
            if (hi == kUnset) n.size = satAdd(n.size, satAdd(s, 2));
            else n.size = satAdd(n.size, satMul(hi - lo, satAdd(s, 1)));
            n.children.push_back(atom);
            atom = add(std::move(n));
        }
        return atom;
    }

    // Hex digits of \xHH (exactly two) or \u{H...} (1-6, a scalar value). i_ is past 'x' or 'u'.
    bool parseHex(char kind, char32_t& out) {
        auto hexVal = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        if (kind == 'x') {
            if (i_ + 2 > p_.size() || hexVal(p_[i_]) < 0 || hexVal(p_[i_ + 1]) < 0) return false;
            out = static_cast<char32_t>(hexVal(p_[i_]) * 16 + hexVal(p_[i_ + 1]));
            i_ += 2;
            return true;
        }
        if (i_ >= p_.size() || p_[i_] != '{') return false;
        std::size_t j = i_ + 1;
        char32_t v = 0;
        int digits = 0;
        while (j < p_.size() && hexVal(p_[j]) >= 0) {
            if (++digits > 6) return false;
            v = v * 16 + static_cast<char32_t>(hexVal(p_[j]));
            ++j;
        }
        if (digits == 0 || j >= p_.size() || p_[j] != '}') return false;
        if (v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return false;
        out = v;
        i_ = j + 1;
        return true;
    }

    static bool isAsciiPunct(char c) {
        return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~');
    }

    // An escape at i_ (p_[i_] == '\\'). Sets either `cp` (a single code point) or `set` (a
    // SetBits value), or `assertion` (outside classes only: \b, \B). False after fail().
    bool parseEscape(bool inClass, char32_t& cp, unsigned& set, NodeKind& assertion) {
        const std::size_t start = i_;
        ++i_;
        if (i_ >= p_.size()) {
            fail(SearchError::TrailingBackslash, start);
            return false;
        }
        const char c = p_[i_++];
        set = 0;
        assertion = NodeKind::Empty;
        switch (c) {
        case 'd': set = kSetDigit; return true;
        case 'D': set = kSetNotDigit; return true;
        case 'w': set = kSetWord; return true;
        case 'W': set = kSetNotWord; return true;
        case 's': set = kSetSpace; return true;
        case 'S': set = kSetNotSpace; return true;
        case 't': cp = U'\t'; return true;
        case 'b':
        case 'B':
            if (inClass) break;
            assertion = c == 'b' ? NodeKind::WordB : NodeKind::NotWordB;
            return true;
        case 'x':
        case 'u':
            if (parseHex(c, cp)) return true;
            break;
        default:
            if (isAsciiPunct(c)) {
                cp = static_cast<char32_t>(c);
                return true;
            }
            break;
        }
        fail(SearchError::InvalidEscape, start);
        return false;
    }

    char32_t decodeAt() { return detail::decodeUtf8(p_, i_); }

    std::size_t parseClass() {
        const std::size_t start = i_;
        ++i_;  // '['
        CharClass cls;
        if (i_ < p_.size() && p_[i_] == '^') {
            cls.negated = true;
            ++i_;
        }
        bool first = true;
        while (true) {
            if (i_ >= p_.size()) {
                fail(SearchError::UnterminatedClass, start);
                return 0;
            }
            if (p_[i_] == ']' && !first) {
                ++i_;
                break;
            }
            first = false;
            // One item: a code point (maybe a range start) or a set.
            const std::size_t itemPos = i_;
            char32_t lo = 0;
            unsigned set = 0;
            if (p_[i_] == '\\') {
                NodeKind unused{};
                if (!parseEscape(true, lo, set, unused)) return 0;
            } else {
                lo = decodeAt();
            }
            const bool rangeFollows = i_ + 1 < p_.size() && p_[i_] == '-' && p_[i_ + 1] != ']';
            if (!rangeFollows) {
                if (set) cls.sets |= set;
                else cls.ranges.push_back({lo, lo});
                continue;
            }
            ++i_;  // '-'
            char32_t hi = 0;
            unsigned hiSet = 0;
            if (p_[i_] == '\\') {
                NodeKind unused{};
                if (!parseEscape(true, hi, hiSet, unused)) return 0;
            } else {
                hi = decodeAt();
            }
            if (set || hiSet || hi < lo) {
                fail(SearchError::InvalidRange, itemPos);
                return 0;
            }
            cls.ranges.push_back({lo, hi});
        }
        classes.push_back(std::move(cls));
        return leaf(NodeKind::Class, 0, classes.size() - 1);
    }

    std::size_t parseAtom() {
        const char c = p_[i_];
        switch (c) {
        case '(': {
            const std::size_t open = i_;
            ++i_;
            std::size_t capture = 0;
            if (p_.substr(i_).starts_with("?:")) {
                i_ += 2;
            } else {
                ++groups;
                if (groups < kGroups) capture = groups;
            }
            if (++depth_ > SearchPattern::kMaxNesting) {
                fail(SearchError::NestedTooDeeply, open);
                return 0;
            }
            const std::size_t inner = parseAlt();
            --depth_;
            if (failed()) return 0;
            if (i_ >= p_.size() || p_[i_] != ')') {
                fail(SearchError::UnbalancedParenthesis, open);
                return 0;
            }
            ++i_;
            Node n;
            n.kind = NodeKind::Group;
            n.index = capture;
            n.children.push_back(inner);
            n.size = satAdd(nodes[inner].size, capture ? 2 : 0);
            n.nesting = nodes[inner].nesting + 1;
            if (n.nesting > SearchPattern::kMaxNesting) {
                fail(SearchError::NestedTooDeeply, open);
                return 0;
            }
            return add(std::move(n));
        }
        case '[': return parseClass();
        case '.': ++i_; return leaf(NodeKind::Any);
        case '^': ++i_; return leaf(NodeKind::Bol);
        case '$': ++i_; return leaf(NodeKind::Eol);
        case '\\': {
            char32_t cp = 0;
            unsigned set = 0;
            NodeKind assertion{};
            if (!parseEscape(false, cp, set, assertion)) return 0;
            if (assertion != NodeKind::Empty) return leaf(assertion);
            if (set) {
                CharClass cls;
                cls.sets = set;
                classes.push_back(std::move(cls));
                return leaf(NodeKind::Class, 0, classes.size() - 1);
            }
            return leaf(NodeKind::Char, fold_ ? foldCp(cp) : cp);
        }
        default: {
            const char32_t cp = decodeAt();
            return leaf(NodeKind::Char, fold_ ? foldCp(cp) : cp);
        }
        }
    }
};

// ---- compiler ----

class Compiler {
public:
    Compiler(const std::vector<Node>& nodes, std::vector<Inst>& out) : nodes_(nodes), out_(out) {}

    // Recursion depth is bounded by the tree's nesting (kMaxNesting) times a small constant.
    void emit(std::size_t index) {
        const Node& n = nodes_[index];
        switch (n.kind) {
        case NodeKind::Empty: break;
        case NodeKind::Char: push({Op::Char, n.cp}); break;
        case NodeKind::Any: push({Op::Any}); break;
        case NodeKind::Class: push({Op::Class, 0, static_cast<std::uint32_t>(n.index)}); break;
        case NodeKind::Bol: push({Op::Bol}); break;
        case NodeKind::Eol: push({Op::Eol}); break;
        case NodeKind::WordB: push({Op::WordB}); break;
        case NodeKind::NotWordB: push({Op::NotWordB}); break;
        case NodeKind::Group:
            if (n.index) push({Op::Save, 0, static_cast<std::uint32_t>(2 * n.index)});
            emit(n.children[0]);
            if (n.index) push({Op::Save, 0, static_cast<std::uint32_t>(2 * n.index + 1)});
            break;
        case NodeKind::Concat:
            for (const auto c : n.children) emit(c);
            break;
        case NodeKind::Alt: {
            std::vector<std::size_t> jumps;
            for (std::size_t k = 0; k < n.children.size(); ++k) {
                const bool last = k + 1 == n.children.size();
                std::size_t split = 0;
                if (!last) split = push({Op::Split});
                if (!last) out_[split].x = here();
                emit(n.children[k]);
                if (!last) {
                    jumps.push_back(push({Op::Jmp}));
                    out_[split].y = here();
                }
            }
            for (const auto j : jumps) out_[j].x = here();
            break;
        }
        case NodeKind::Repeat: emitRepeat(n); break;
        }
    }

private:
    const std::vector<Node>& nodes_;
    std::vector<Inst>& out_;

    std::uint32_t here() const { return static_cast<std::uint32_t>(out_.size()); }
    std::size_t push(Inst i) {
        out_.push_back(i);
        return out_.size() - 1;
    }
    // A split preferring `body` (greedy) or `skip` (lazy).
    void setSplit(std::size_t split, std::uint32_t body, std::uint32_t skip, bool lazy) {
        out_[split].x = lazy ? skip : body;
        out_[split].y = lazy ? body : skip;
    }

    void emitRepeat(const Node& n) {
        const std::size_t child = n.children[0];
        for (std::size_t k = 0; k < n.min; ++k) emit(child);
        if (n.max == kUnset) {
            // L: split body, end; body; jmp L; end:
            const std::size_t split = push({Op::Split});
            const std::uint32_t body = here();
            emit(child);
            push({Op::Jmp, 0, static_cast<std::uint32_t>(split)});
            setSplit(split, body, here(), n.lazy);
            return;
        }
        // (max - min) optional copies, each skipping to the end.
        std::vector<std::size_t> splits;
        for (std::size_t k = n.min; k < n.max; ++k) {
            splits.push_back(push({Op::Split}));
            out_[splits.back()].x = here();  // body, fixed below
            emit(child);
        }
        const std::uint32_t end = here();
        for (const auto s : splits) setSplit(s, static_cast<std::uint32_t>(s + 1), end, n.lazy);
    }
};

} // namespace

std::string detail::searchErrorText(const SearchPattern& p, const Strings& strings) {
    const auto text = [&](StringId id) {
        return strings.format(id, {{"position", std::to_string(p.errorPosition())}});
    };
    switch (p.errorCode()) {
    case SearchError::NoError: break;
    case SearchError::UnbalancedParenthesis: return text(StringId::FindErrorParenthesis);
    case SearchError::NothingToRepeat: return text(StringId::FindErrorNothingToRepeat);
    case SearchError::RepeatTooLarge: return text(StringId::FindErrorRepeatTooLarge);
    case SearchError::InvalidRepeatRange: return text(StringId::FindErrorRepeatRange);
    case SearchError::NestedTooDeeply: return text(StringId::FindErrorTooDeep);
    case SearchError::TrailingBackslash: return text(StringId::FindErrorBackslash);
    case SearchError::InvalidEscape: return text(StringId::FindErrorEscape);
    case SearchError::UnterminatedClass: return text(StringId::FindErrorClass);
    case SearchError::InvalidRange: return text(StringId::FindErrorRange);
    case SearchError::TooComplex: return strings.get(StringId::FindErrorTooComplex);
    }
    return {};
}

SearchPattern::SearchPattern(std::string_view pattern, SearchOptions options)
    : pattern_(pattern), options_(options) {
    if (pattern_.empty()) return;
    auto c = std::make_shared<Compiled>();
    c->fold = !options.caseSensitive;
    c->wholeWord = options.wholeWord;
    if (!options.regex) {
        // Bytes that are not UTF-8 become U+FFFD, as in TextDocument, so a match never starts or
        // ends inside a character.
        for (std::size_t i = 0; i < pattern_.size();) {
            const std::size_t start = i;
            const char32_t cp = detail::decodeUtf8(pattern_, i);
            if (cp == 0xFFFD && i == start + 1)
                c->needle += "\xEF\xBF\xBD";
            else
                c->needle.append(pattern_, start, i - start);
        }
        if (c->fold)
            for (auto& ch : c->needle) ch = foldByte(ch);
        // KMP failure function.
        c->kmp.assign(c->needle.size(), 0);
        for (std::size_t q = 1, k = 0; q < c->needle.size(); ++q) {
            while (k > 0 && c->needle[q] != c->needle[k]) k = c->kmp[k - 1];
            if (c->needle[q] == c->needle[k]) ++k;
            c->kmp[q] = k;
        }
        compiled_ = std::move(c);
        return;
    }
    c->regex = true;
    Parser parser(pattern_, c->fold);
    const std::size_t root = parser.parse();
    if (parser.failed()) {
        errorCode_ = parser.error;
        errorPosition_ = parser.errorAt;
        error_ = detail::searchErrorText(*this, detail::englishStrings());
        return;
    }
    // Save 0, [edge], body, [edge], Save 1, Match.
    const std::size_t overhead = 3 + (options.wholeWord ? 2 : 0);
    if (satAdd(parser.nodes[root].size, overhead) > kMaxProgram) {
        errorCode_ = SearchError::TooComplex;
        error_ = detail::searchErrorText(*this, detail::englishStrings());
        return;
    }
    c->classes = std::move(parser.classes);
    c->slots = 2 * std::min(kGroups, parser.groups + 1);
    auto& prog = c->program;
    prog.reserve(parser.nodes[root].size + overhead);
    prog.push_back({Op::Save, 0, 0});
    if (options.wholeWord) prog.push_back({Op::Edge});
    Compiler(parser.nodes, prog).emit(root);
    if (options.wholeWord) prog.push_back({Op::Edge});
    prog.push_back({Op::Save, 0, 1});
    prog.push_back({Op::Match});
    // Walk the closure of pc 0, treating every assertion as passing.
    std::vector<bool> seen(prog.size(), false);
    std::vector<std::uint32_t> todo{0};
    while (!todo.empty()) {
        const std::uint32_t pc = todo.back();
        todo.pop_back();
        if (seen[pc]) continue;
        seen[pc] = true;
        const Inst& in = prog[pc];
        switch (in.op) {
        case Op::Jmp: todo.push_back(in.x); break;
        case Op::Split: todo.push_back(in.x); todo.push_back(in.y); break;
        case Op::Match: break;
        case Op::Char:
            if (in.cp < 0x80) {
                c->firstAscii[in.cp] = true;
                if (c->fold) c->firstAscii[otherCase(in.cp)] = true;
            }
            break;
        case Op::Any: c->firstAscii.fill(true); break;
        case Op::Class:
            for (char32_t b = 0; b < 0x80; ++b)
                if (classMatches(c->classes[in.x], b, c->fold)) c->firstAscii[b] = true;
            break;
        default: todo.push_back(pc + 1); break;
        }
    }
    compiled_ = std::move(c);
}

SearchPattern::Scan SearchPattern::scan(std::string_view line, std::size_t from, std::uint64_t& steps,
                                        std::uint64_t budget, Scratch& scratch, LineMatch& out, Resume* rs) const {
    if (!valid() || !compiled_) return Scan::NotFound;
    const Compiled& c = *compiled_;
    const bool resuming = rs && rs->active;
    if (rs) rs->active = false;
    if (!resuming) {
        if (from > line.size()) return Scan::NotFound;
        while (from < line.size() && isContinuation(line[from])) ++from;
    }

    if (!c.regex) {
        const std::string& nd = c.needle;
        const std::size_t m = nd.size();
        std::size_t k = 0, start = from;
        if (resuming) {
            start = rs->i;
            k = rs->k;
        }
        if (start - k > line.size() || m > line.size() - (start - k)) {
            // Too short for the needle: its bytes still count.
            if (start < line.size()) steps += line.size() - start;
            return Scan::NotFound;
        }
        for (std::size_t i = start; i < line.size(); ++i) {
            ++steps;
            const char ch = c.fold ? foldByte(line[i]) : line[i];
            while (k > 0 && ch != nd[k]) k = c.kmp[k - 1];
            if (ch == nd[k]) ++k;
            if (k == m) {
                const std::size_t begin = i + 1 - m;
                const std::size_t end = i + 1;
                k = c.kmp[k - 1];
                if (isContinuation(line[begin])) continue;
                if (c.wholeWord && (!wholeWordEdge(line, begin) || !wholeWordEdge(line, end))) continue;
                out = LineMatch{};
                out.begin = begin;
                out.end = end;
                out.groups[0] = {begin, end};
                out.groupMask = 1;
                return Scan::Found;
            }
            if (steps > budget && i + 1 < line.size()) {
                if (rs) {
                    rs->active = true;
                    rs->i = i + 1;
                    rs->k = k;
                    rs->earliest = i + 1 - k;
                }
                return Scan::OutOfSteps;
            }
        }
        return Scan::NotFound;
    }

    // Pike VM.
    const auto& prog = c.program;
    const std::size_t slots = c.slots;
    const std::size_t n = line.size();
    auto* clist = &scratch.a;
    auto* nlist = &scratch.b;
    clist->clear(prog.size());
    nlist->clear(prog.size());
    auto& stack = scratch.stack;
    auto& cur = scratch.cur;

    // Adds the thread at `pc0` with captures `cur` to `list` at position `pos`, following
    // jumps, splits, saves and assertions (in priority order) with an explicit stack.
    auto addThread = [&](Scratch::List& list, std::uint32_t pc0, std::size_t pos) {
        stack.clear();
        stack.push_back({pc0, false, 0, 0});
        while (!stack.empty()) {
            const auto f = stack.back();
            stack.pop_back();
            if (f.restore) {
                cur[f.slot] = f.value;
                continue;
            }
            const std::uint32_t pc = f.pc;
            if (list.mark[pc] == list.gen) continue;
            list.mark[pc] = list.gen;
            ++steps;  // zero-width work is bounded by the budget as well
            const Inst& in = prog[pc];
            switch (in.op) {
            case Op::Jmp: stack.push_back({in.x, false, 0, 0}); break;
            case Op::Split:
                stack.push_back({in.y, false, 0, 0});
                stack.push_back({in.x, false, 0, 0});
                break;
            case Op::Save:
                if (in.x < slots) {
                    stack.push_back({0, true, in.x, cur[in.x]});
                    cur[in.x] = pos;
                }
                stack.push_back({pc + 1, false, 0, 0});
                break;
            case Op::Bol: if (pos == 0) stack.push_back({pc + 1, false, 0, 0}); break;
            case Op::Eol: if (pos == n) stack.push_back({pc + 1, false, 0, 0}); break;
            case Op::WordB: if (wordBoundary(line, pos)) stack.push_back({pc + 1, false, 0, 0}); break;
            case Op::NotWordB: if (!wordBoundary(line, pos)) stack.push_back({pc + 1, false, 0, 0}); break;
            case Op::Edge: if (wholeWordEdge(line, pos)) stack.push_back({pc + 1, false, 0, 0}); break;
            default:
                list.pcs.push_back(pc);
                list.caps.insert(list.caps.end(), cur.begin(), cur.begin() + static_cast<std::ptrdiff_t>(slots));
                break;
            }
        }
    };

    bool matched = false;
    std::vector<std::size_t>& best = scratch.best;
    std::size_t pos = from;
    // Saves the state at `pos` with the threads of `list` (to read pos next) and stops.
    auto stop = [&](const Scratch::List& list) {
        if (rs) {
            rs->active = true;
            rs->pos = pos;
            rs->pcs = list.pcs;
            rs->caps = list.caps;
            rs->matched = matched;
            rs->best = best;
            std::size_t e = matched ? best[0] : pos;
            for (std::size_t t = 0; t < list.pcs.size(); ++t) e = std::min(e, list.caps[t * slots]);
            rs->earliest = e;
        }
        return Scan::OutOfSteps;
    };
    if (resuming) {
        pos = rs->pos;
        matched = rs->matched;
        best = rs->best;
        for (std::size_t t = 0; t < rs->pcs.size(); ++t) {
            clist->mark[rs->pcs[t]] = clist->gen;
            clist->pcs.push_back(rs->pcs[t]);
        }
        clist->caps = rs->caps;
    }
    bool first = true;  // at least one position before stopping at the budget
    while (true) {
        if (!matched) {
            if (clist->pcs.empty()) {
                // No thread alive: skip to the next byte that can start a match (a step each).
                while (pos < n) {
                    const auto b = static_cast<unsigned char>(line[pos]);
                    if (b >= 0x80 || c.firstAscii[b]) break;
                    ++pos;
                    ++steps;
                    if (steps > budget && !first && pos < n) return stop(*clist);
                    first = false;
                }
            }
            cur.assign(slots, kUnset);
            addThread(*clist, 0, pos);
        }
        if (clist->pcs.empty() && (matched || pos >= n)) break;
        std::size_t next = pos;
        char32_t cp = 0;
        if (pos < n) cp = detail::decodeUtf8(line, next);
        const char32_t fcp = c.fold ? foldCp(cp) : cp;
        nlist->clear(prog.size());
        for (std::size_t t = 0; t < clist->pcs.size(); ++t) {
            ++steps;
            const std::uint32_t pc = clist->pcs[t];
            const Inst& in = prog[pc];
            const std::size_t* caps = clist->caps.data() + t * slots;
            bool advance = false;
            switch (in.op) {
            case Op::Match:
                if (caps[0] != pos) {
                    best.assign(caps, caps + slots);
                    matched = true;
                    t = clist->pcs.size();  // drop lower-priority threads
                }
                break;
            case Op::Char: advance = pos < n && fcp == in.cp; break;
            case Op::Any: advance = pos < n; break;
            case Op::Class: advance = pos < n && classMatches(c.classes[in.x], cp, c.fold); break;
            default: break;
            }
            if (advance) {
                cur.assign(caps, caps + slots);
                addThread(*nlist, pc + 1, next);
            }
        }
        if (pos >= n) break;  // threads at the end cannot advance
        std::swap(clist, nlist);
        pos = next;
        if (steps > budget) return stop(*clist);
        first = false;
    }
    if (!matched) return Scan::NotFound;
    out = LineMatch{};
    out.begin = best[0];
    out.end = best[1];
    for (std::size_t k = 0; k * 2 < slots; ++k) {
        if (best[2 * k] == kUnset || best[2 * k + 1] == kUnset) continue;
        out.groups[k] = {best[2 * k], best[2 * k + 1]};
        out.groupMask = static_cast<std::uint16_t>(out.groupMask | (1u << k));
    }
    return Scan::Found;
}

std::optional<LineMatch> SearchPattern::find(std::string_view line, std::size_t from,
                                             std::uint64_t* steps) const {
    thread_local Scratch scratch;  // working buffers reused across calls on this thread
    std::uint64_t local = 0;
    std::uint64_t& s = steps ? *steps : local;
    LineMatch m;
    if (scan(line, from, s, std::numeric_limits<std::uint64_t>::max(), scratch, m) == Scan::Found) return m;
    return std::nullopt;
}

std::string SearchPattern::expand(std::string_view replacement, std::string_view line, const LineMatch& m) const {
    if (!options_.regex) return std::string(replacement);
    std::string out;
    out.reserve(replacement.size());
    auto group = [&](std::size_t k) {
        if (!(m.groupMask & (1u << k))) return;
        const auto [b, e] = m.groups[k];
        if (b <= e && e <= line.size()) out.append(line.substr(b, e - b));
    };
    for (std::size_t i = 0; i < replacement.size(); ++i) {
        const char ch = replacement[i];
        if (ch != '$' || i + 1 >= replacement.size()) {
            out.push_back(ch);
            continue;
        }
        const char nx = replacement[i + 1];
        if (nx == '$') {
            out.push_back('$');
            ++i;
        } else if (nx == '&') {
            group(0);
            ++i;
        } else if (nx >= '0' && nx <= '9') {
            group(static_cast<std::size_t>(nx - '0'));
            ++i;
        } else {
            out.push_back('$');
        }
    }
    return out;
}

SearchResult findAll(const TextDocument& doc, const SearchPattern& p, const FindAllOptions& o) {
    SearchResult result;
    const std::size_t firstLine = o.firstLine, firstColumn = o.firstColumn, limit = o.limit;
    const std::uint64_t budget = o.budget;
    const std::size_t last = std::min(o.lastLine, doc.lineCount() - 1);
    result.nextLine = std::max(firstLine, last + 1);
    if (!p.valid() || p.empty()) return result;
    SearchPattern::Scratch scratch;
    std::string text;
    std::uint64_t& steps = result.steps;
    LineMatch m;
    SearchPattern::Resume rs;
    // A state for this document, pattern and position: used as is while nothing changed, or after
    // edits elsewhere when its line's text is the same (checked below, once the line is read).
    const SearchState* state = o.resume;
    if (state && (state->docId != doc.id() || state->compiled != p.compiled_ || state->column != firstColumn))
        state = nullptr;
    for (std::size_t line = firstLine; line <= last; ++line) {
        // A line visited is a step (short and empty lines too); between lines the budget stops.
        ++steps;
        if (line > firstLine && steps > budget) {
            result.complete = false;
            result.nextLine = line;
            result.nextColumn = 0;
            return result;
        }
        doc.lineText(line, text);
        std::size_t from = line == firstLine ? firstColumn : 0;
        // The line's hash once known (a state's, or computed to accept one), so a state saved
        // for the same line carries it instead of hashing the line again.
        std::optional<std::uint64_t> lineHash;
        if (line == firstLine && state) {
            const bool same = state->revision == doc.revision() && state->line == firstLine;
            if (same) {
                lineHash = state->lineHash;
            } else if (state->lineLength == text.size()) {
                lineHash = hashLine(text, steps);
            }
            if (same || (lineHash && *lineHash == state->lineHash)) {
                rs = state->resume;
                rs.active = true;
            }
        }
        // A state saved for this line hashes it unless its hash is known: the scan leaves room.
        const std::uint64_t hashCost = lineHash ? 0 : text.size() / kHashBytesPerStep + 1;
        const std::uint64_t scanBudget = budget > hashCost ? budget - hashCost : 0;
        while (true) {
            const auto r = p.scan(text, from, steps, scanBudget, scratch, m, &rs);
            if (r == SearchPattern::Scan::OutOfSteps) {
                result.complete = false;
                result.nextLine = line;
                result.nextColumn = rs.earliest;
                auto saved = std::make_shared<SearchState>();
                saved->docId = doc.id();
                saved->revision = doc.revision();
                saved->compiled = p.compiled_;
                saved->line = line;
                saved->column = rs.earliest;
                saved->lineLength = text.size();
                saved->lineHash = lineHash ? *lineHash : hashLine(text, steps);
                saved->resume = std::move(rs);
                result.state = std::move(saved);
                return result;
            }
            if (r == SearchPattern::Scan::NotFound) break;
            if (result.matches.size() >= limit) {
                result.complete = false;
                result.nextLine = line;
                result.nextColumn = m.begin;
                return result;
            }
            result.matches.push_back({{line, m.begin}, {line, m.end}});
            from = m.end;
        }
    }
    return result;
}

std::optional<TextRange> findNext(const TextDocument& doc, const SearchPattern& p, TextPosition from, bool forward,
                                  bool wrapAround, std::uint64_t budget) {
    if (!p.valid() || p.empty()) return std::nullopt;
    from = doc.clamp(from);
    const std::size_t lines = doc.lineCount();
    SearchPattern::Scratch scratch;
    std::string text;
    std::uint64_t steps = 0;
    LineMatch m;
    bool outOfSteps = false;

    // The first match on `line` starting at or after `col`.
    auto firstFrom = [&](std::size_t line, std::size_t col) -> std::optional<TextRange> {
        doc.lineText(line, text);
        const auto r = p.scan(text, col, steps, budget, scratch, m);
        if (r == SearchPattern::Scan::OutOfSteps) outOfSteps = true;
        if (r != SearchPattern::Scan::Found) return std::nullopt;
        return TextRange{{line, m.begin}, {line, m.end}};
    };
    // The last match on `line` (matches taken without overlaps from its start) whose start lies
    // in [lo, hi).
    auto lastIn = [&](std::size_t line, std::size_t lo, std::size_t hi) -> std::optional<TextRange> {
        doc.lineText(line, text);
        std::optional<TextRange> found;
        std::size_t col = 0;
        while (true) {
            const auto r = p.scan(text, col, steps, budget, scratch, m);
            if (r == SearchPattern::Scan::OutOfSteps) {
                outOfSteps = true;
                return std::nullopt;
            }
            if (r != SearchPattern::Scan::Found || m.begin >= hi) break;
            if (m.begin >= lo) found = TextRange{{line, m.begin}, {line, m.end}};
            col = m.end;
        }
        return found;
    };

    if (forward) {
        if (auto r = firstFrom(from.line, from.column)) return r;
        for (std::size_t line = from.line + 1; line < lines && !outOfSteps; ++line)
            if (auto r = firstFrom(line, 0)) return r;
        if (!wrapAround) return std::nullopt;
        for (std::size_t line = 0; line < from.line && !outOfSteps; ++line)
            if (auto r = firstFrom(line, 0)) return r;
        if (outOfSteps) return std::nullopt;
        // Back on the starting line: its first match, when that starts before `from`.
        const auto r = firstFrom(from.line, 0);
        if (r && r->start.column < from.column) return r;
        return std::nullopt;
    }

    if (auto r = lastIn(from.line, 0, from.column)) return r;
    for (std::size_t line = from.line; line-- > 0 && !outOfSteps;)
        if (auto r = lastIn(line, 0, SIZE_MAX)) return r;
    if (!wrapAround) return std::nullopt;
    for (std::size_t line = lines - 1; line > from.line && !outOfSteps; --line)
        if (auto r = lastIn(line, 0, SIZE_MAX)) return r;
    if (!outOfSteps) return lastIn(from.line, from.column, SIZE_MAX);
    return std::nullopt;
}

} // namespace wb
