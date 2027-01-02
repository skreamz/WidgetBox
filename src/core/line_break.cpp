// Where a line may start, by UAX #14 (rules LB1 to LB31). Everything the rules ask of the text before a
// byte is in LineBreakState; what they ask of the text after it is read ahead. South-East Asian text (class
// SA) is tailored, which the rules leave to a dictionary, and Korean on request.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "unicode_tables.hpp"
#include "unicode_walk.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"

namespace wb::detail {

using unicode::LineClass;
using unicode::LineEntry;
using enum unicode::LineClass;

namespace {

// LineBreakState::flags: the low byte holds the base's LineEntry flags, the rest what came before it.
enum : std::uint32_t {
    kSpaces = 1u << 8,          // one or more spaces followed the base
    kJoiner = 1u << 9,          // the last code point is a ZWJ (LB8a)
    kOpenQuote = 1u << 10,      // the base is an initial quote where one opens (LB15a), spaces or not
    kFreeQuote = 1u << 11,      // the base is a quote with no East Asian character before it (LB19a)
    kFirstHyphen = 1u << 12,    // the base is a hyphen that starts a word (LB20a)
    kHebrewHyphen = 1u << 13,   // the base is a hyphen after a Hebrew letter (LB21a)
    kNumber = 1u << 14,         // the base ends NU (SY | IS)* (LB25)
    kClosedNumber = 1u << 15,   // the base is the bracket after that (LB25)
    kStacked = 1u << 16,        // the base is a VI after an aksara (LB28a)
    kOddFlagLetter = 1u << 17,  // the base ends an odd number of regional indicators (LB30a)
};

bool isMark(LineClass c) { return c == CM || c == ZWJ; }
bool isLetter(LineClass c) { return c == AL || c == HL || c == SA; }
bool isHardBreak(LineClass c) { return c == BK || c == CR || c == LF || c == NL; }
bool isIdeographic(LineClass c) { return c == ID || c == EB || c == EM; }
bool isHangul(LineClass c) { return c == JL || c == JV || c == JT || c == H2 || c == H3; }
bool isAksara(LineEntry e) { return e.cls == AK || e.cls == AS || (e.flags & unicode::kDottedCircle) != 0; }

// The Korean letters that stand alone, whose class is that of the Chinese characters: the compatibility Jamo
// and the halfwidth ones.
bool isLoneJamo(char32_t cp) { return (cp >= 0x3131 && cp <= 0x318E) || (cp >= 0xFFA0 && cp <= 0xFFDC); }

// What the rules read for `cp`. With `Korean` a Korean letter is like a Latin one in all of them, the ones that
// ask for East Asian characters too: "\uD55C\u201D\uC740" then stays whole as "a\u201Db" does. It is a template's
// argument so that other text costs no more.
template <bool Korean>
LineEntry entryOf(char32_t cp) {
    const LineEntry e = unicode::lineEntry(cp);
    if constexpr (Korean) {
        if (isHangul(e.cls) || (e.cls == ID && isLoneJamo(cp))) return {AL, 0};
    }
    return e;
}

// The base of `state` (its last character that is no mark or space).
struct Base {
    bool lineStart;
    LineEntry entry;
};

Base baseOf(const LineBreakState& s) {
    if (s.base == 0) return {true, {SP, 0}};
    return {false, {static_cast<LineClass>(s.base - 1), static_cast<std::uint8_t>(s.flags)}};
}

// Reads the character after a base, over the marks that belong to the base.
template <bool Korean>
class Ahead {
public:
    Ahead(std::string_view text, std::size_t at, std::size_t limit, StepCount& steps)
        : text_(text), at_(at), limit_(std::min(limit, text.size())), steps_(steps) {}
    // False at the end of the text. Marks up to the limit read as a letter after them.
    bool next(LineEntry& e) {
        while (at_ < limit_) {
            // Cut, so that not even one byte past the limit decides anything.
            e = entryOf<Korean>(decodeUtf8(text_.substr(0, limit_), at_));
            ++steps_.n;
            if (!isMark(e.cls)) return true;
        }
        e = {AL, 0};
        return at_ < text_.size();
    }

private:
    std::string_view text_;
    std::size_t at_, limit_;
    StepCount& steps_;
};

// The run of SA text around the current byte and the breaks a WordBreaker gives it.
class Words {
public:
    Words(std::string_view text, const WordBreaker* words, StepCount& steps)
        : text_(text), words_(words && *words ? words : nullptr), steps_(steps) {}

    bool active() const { return words_ != nullptr; }
    std::size_t begin() const { return begin_; }
    std::size_t end() const { return end_; }

    void start(std::size_t at) {
        begin_ = at;
        end_ = runEnd();
        asked_ = false;
    }

    // Whether the breaker breaks at `at`, which only grows. Never at end(), so not between two parts.
    bool breaksAt(std::size_t at) {
        if (!asked_) ask();
        while (next_ < breaks_.size() && breaks_[next_] < at - begin_) ++next_;
        return next_ < breaks_.size() && breaks_[next_] == at - begin_;
    }

private:
    // Where the run ends, or its part: before the last letter that begins within kMaxWordBytes.
    std::size_t runEnd() {
        const std::size_t limit = std::min(text_.size(), begin_ + kMaxWordBytes);
        std::size_t letter = begin_;
        for (std::size_t i = begin_; i < text_.size();) {
            // No code point past the limit is read.
            if (limit < text_.size() && i + 4 > limit) return letter > begin_ ? letter : i;
            const std::size_t at = i;
            const LineClass c = unicode::lineEntry(decodeUtf8(text_, i)).cls;
            ++steps_.n;
            if (c == SA) letter = at;
            else if (!isMark(c)) return at;
        }
        return text_.size();
    }

    void ask() {
        asked_ = true;
        next_ = 0;
        breaks_.clear();
        const std::string_view run = text_.substr(begin_, end_ - begin_);
        (*words_)(run, breaks_);
        std::size_t kept = 0, character = 0;
        std::uint32_t last = 0;
        for (const std::uint32_t b : breaks_) {
            if (b <= last || b >= run.size()) continue;
            while (character < b) character = nextGrapheme(run, character);
            if (character != b) continue;
            breaks_[kept++] = last = b;
        }
        breaks_.resize(kept);
    }

    std::string_view text_;
    const WordBreaker* words_;
    StepCount& steps_;
    std::size_t begin_ = 0, end_ = 0, next_ = 0;
    bool asked_ = false;
    std::vector<std::uint32_t> breaks_;
};

// Whether a line may start at the character `next`, whose first byte is `at` and whose code point
// ends at `after`.
template <bool Korean>
bool mayBreak(const LineBreakState& state, LineEntry next, std::size_t at, std::size_t after, std::string_view text,
              Words& words, StepCount& steps) {
    const Base b = baseOf(state);
    const bool spaces = (state.flags & kSpaces) != 0;
    const LineClass base = b.entry.cls;            // before any spaces
    const LineClass prev = spaces ? SP : base;     // right before
    const std::uint8_t prevFlags = spaces ? std::uint8_t{0} : b.entry.flags;
    const LineClass n = next.cls;
    if (prev == AL && n == AL) return false;
    if (prev == ID && n == ID && !(state.flags & kJoiner)) return true;
    // One byte less than the reach: that byte tells the text's end from more of it.
    auto ahead = [&] { return Ahead<Korean>(text, after, at + kLineBreakReach - 1, steps); };
    LineEntry e{};

    if (prev == BK || prev == LF || prev == NL) return true;                      // LB4, LB5
    if (prev == CR) return n != LF;                                               // LB5
    if (isHardBreak(n) || n == SP || n == ZW) return false;                       // LB6, LB7
    if (base == ZW) return true;                                                  // LB8
    if (state.flags & kJoiner) return false;                                      // LB8a
    if (isMark(n) && !b.lineStart && prev != SP) return false;                    // LB9
    if (isMark(n)) next = {AL, 0};                                                // LB10
    const LineClass c = next.cls;
    if (c == WJ || prev == WJ || prev == GL) return false;                        // LB11, LB12
    if (c == GL && prev != SP && prev != BA && prev != HY && prev != HH) return false;  // LB12a
    if (c == CL || c == CP || c == EX || c == SY) return false;                   // LB13
    if (base == OP) return false;                                                 // LB14
    if (state.flags & kOpenQuote) return false;                                   // LB15a
    if (c == QU && (next.flags & unicode::kFinalQuote)) {                         // LB15b
        if (!ahead().next(e)) return false;
        const LineClass a = e.cls;
        if (a == SP || a == GL || a == WJ || a == CL || a == QU || a == CP || a == EX || a == IS || a == SY ||
            a == ZW || isHardBreak(a))
            return false;
    }
    if (c == IS) return prev == SP && ahead().next(e) && e.cls == NU;             // LB15c, LB15d
    if ((base == CL || base == CP) && c == NS) return false;                      // LB16
    if (base == B2 && c == B2) return false;                                      // LB17
    if (prev == SP) return true;                                                  // LB18
    if (c == QU) {                                                                // LB19, LB19a
        if (!(next.flags & unicode::kInitialQuote) || !(prevFlags & unicode::kEastAsian)) return false;
        if (!ahead().next(e) || !(e.flags & unicode::kEastAsian)) return false;
    }
    if (prev == QU && (!(prevFlags & unicode::kFinalQuote) || !(next.flags & unicode::kEastAsian) ||
                       (state.flags & kFreeQuote)))
        return false;
    if (c == CB || prev == CB) return true;                                       // LB20
    if ((state.flags & kFirstHyphen) && isLetter(c)) return false;                // LB20a
    if (c == BA || c == HH || c == HY || c == NS || prev == BB) return false;     // LB21
    if ((state.flags & kHebrewHyphen) && c != HL) return false;                   // LB21a
    if (prev == SY && c == HL) return false;                                      // LB21b
    if (c == IN) return false;                                                    // LB22
    if ((isLetter(prev) && c == NU) || (prev == NU && isLetter(c))) return false;            // LB23
    if ((prev == PR && isIdeographic(c)) || (isIdeographic(prev) && c == PO)) return false;  // LB23a
    if ((prev == PR || prev == PO) && isLetter(c)) return false;                  // LB24
    if (isLetter(prev) && (c == PR || c == PO)) return false;
    if ((c == PO || c == PR) && (state.flags & (kNumber | kClosedNumber))) return false;     // LB25
    if ((prev == PO || prev == PR) && c == OP) {
        Ahead<Korean> rest = ahead();
        if (rest.next(e) && (e.cls == NU || (e.cls == IS && rest.next(e) && e.cls == NU))) return false;
    }
    if (c == NU && (prev == PO || prev == PR || prev == HY || prev == IS || (state.flags & kNumber))) return false;
    if (prev == JL && (c == JL || c == JV || c == H2 || c == H3)) return false;   // LB26
    if ((prev == JV || prev == H2) && (c == JV || c == JT)) return false;
    if ((prev == JT || prev == H3) && c == JT) return false;
    if ((isHangul(prev) && c == PO) || (prev == PR && isHangul(c))) return false;            // LB27
    if (prev == SA && c == SA) {
        // Two letters of a run that needs a dictionary, which LB28 would join.
        if (words.active()) return words.breaksAt(at);
        return !(next.flags & unicode::kNeverStarts) && !(prevFlags & unicode::kNeverEnds);
    }
    if (isLetter(prev) && isLetter(c)) return false;                              // LB28
    const LineEntry before{prev, prevFlags};
    if (prev == AP && isAksara(next)) return false;                               // LB28a
    if (isAksara(before) && (c == VF || c == VI)) return false;
    if ((state.flags & kStacked) && (c == AK || (next.flags & unicode::kDottedCircle))) return false;
    if (isAksara(before) && isAksara(next) && ahead().next(e) && e.cls == VF) return false;
    if (prev == IS && isLetter(c)) return false;                                  // LB29
    if ((isLetter(prev) || prev == NU) && c == OP && !(next.flags & unicode::kEastAsian)) return false;  // LB30
    if (prev == CP && !(prevFlags & unicode::kEastAsian) && (isLetter(c) || c == NU)) return false;
    if (prev == RI && c == RI && (state.flags & kOddFlagLetter)) return false;    // LB30a
    if (c == EM && (prev == EB || (prevFlags & unicode::kFutureEmoji))) return false;        // LB30b
    return true;                                                                  // LB31
}

// Moves `state` over one code point.
void consume(LineBreakState& state, LineEntry next) {
    const Base b = baseOf(state);
    const bool spaces = (state.flags & kSpaces) != 0;
    const LineClass base = b.entry.cls;
    const std::uint32_t old = state.flags;
    const std::uint32_t joiner = next.cls == ZWJ ? std::uint32_t{kJoiner} : 0u;
    // LB8 comes before LB9: nothing attaches to a line start, a hard break, a space or a ZW.
    const bool fresh = b.lineStart || spaces || isHardBreak(base) || base == ZW;
    if (isMark(next.cls)) {
        if (!fresh) {
            state.flags = (old & ~std::uint32_t{kJoiner}) | joiner;
            if (base == SA && (next.flags & unicode::kNeverEnds)) state.flags |= unicode::kNeverEnds;
            return;
        }
        next = {AL, 0};
    }
    const LineClass c = next.cls;
    if (c == SP) {
        // Only these still matter across spaces.
        if (old & kOpenQuote) {
            state.flags = kOpenQuote | kSpaces;
            return;
        }
        if (!b.lineStart && (base == OP || base == CL || base == CP || base == B2 || base == ZW)) {
            state.flags = kSpaces;
            return;
        }
        state.base = static_cast<std::uint8_t>(SP) + 1;
        state.flags = kSpaces;
        return;
    }
    std::uint32_t flags = next.flags | joiner;
    if (c == QU) {
        if ((next.flags & unicode::kInitialQuote) && (fresh || base == OP || base == QU || base == GL))
            flags |= kOpenQuote;
        if (b.lineStart || spaces || !(b.entry.flags & unicode::kEastAsian)) flags |= kFreeQuote;
    } else if (c == HY || c == HH) {
        if (fresh || base == CB || base == GL) flags |= kFirstHyphen;
        if (!fresh && base == HL) flags |= kHebrewHyphen;
    } else if (c == NU || ((c == SY || c == IS) && (old & kNumber))) {
        flags |= kNumber;
    } else if ((c == CL || c == CP) && (old & kNumber)) {
        flags |= kClosedNumber;
    } else if (c == VI) {
        if (!fresh && isAksara(b.entry)) flags |= kStacked;
    } else if (c == RI) {
        if (fresh || base != RI || !(old & kOddFlagLetter)) flags |= kOddFlagLetter;
    }
    state.base = static_cast<std::uint8_t>(static_cast<std::uint8_t>(c) + 1);
    state.flags = flags;
}

bool inWord(const LineBreakState& state) { return state.base == static_cast<std::uint8_t>(SA) + 1; }

template <bool Korean>
void findBreaks(std::string_view text, std::size_t from, std::size_t to, LineBreakState& state,
                const WordBreaker* words, std::vector<std::uint32_t>& out) {
    constexpr std::uint32_t kHashStart = 0x811C9DC5u, kHashStep = 0x01000193u;  // FNV-1a
    StepCount steps;
    to = std::min(to, text.size());
    // A code point that `from` cuts was read whole by the call before.
    std::size_t at = nextCodePointStart(text, from);
    LineBreakState s = state;
    Words run(text, words, steps);
    if (run.active() && s.wordBytes > 0 && s.wordBytes <= at) run.start(at - s.wordBytes);
    else s.wordBytes = 0;
    // The word breaker is the app's: whatever it throws leaves the caller's values as they were.
    struct Undo {
        std::vector<std::uint32_t>& list;
        std::size_t size;
        bool armed = true;
        ~Undo() { if (armed) list.resize(size); }
    } undo{out, out.size()};
    // After a letter without anything before it that still matters, and after a space after that.
    constexpr LineBreakState kInLetters{static_cast<std::uint8_t>(AL) + 1, 0, 0, 0};
    constexpr LineBreakState kAfterSpace{static_cast<std::uint8_t>(SP) + 1, 0, kSpaces, 0};
    const auto isAsciiLetter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    while (at < text.size()) {
        // Plain words and spaces, which most text is made of: LB18 and LB28 alone.
        if (at < to && isAsciiLetter(text[at]) && (s == kInLetters || s == kAfterSpace)) {
            if (s == kAfterSpace && at > from) out.push_back(static_cast<std::uint32_t>(at));
            const std::size_t first = at;
            while (at < to && isAsciiLetter(text[at])) ++at;
            steps.n += at - first;
            s = kInLetters;
            if (at < to && text[at] == ' ') {  // LB7
                while (at < to && text[at] == ' ') ++at;
                s = kAfterSpace;
            }
            continue;
        }
        std::size_t end = at;
        const LineEntry next = entryOf<Korean>(decodeUtf8(text, end));
        ++steps.n;
        if (at > from && at <= to && mayBreak<Korean>(s, next, at, end, text, run, steps))
            out.push_back(static_cast<std::uint32_t>(at));
        if (at >= to) break;
        const bool wasInWord = inWord(s) && s.wordBytes > 0;
        consume(s, next);
        if (run.active() && inWord(s)) {
            if (!wasInWord || at == run.end()) {
                run.start(at);
                s.wordBytes = 0;
                s.wordHash = kHashStart;
            }
            for (std::size_t i = at; i < end; ++i)
                s.wordHash = (s.wordHash ^ static_cast<unsigned char>(text[i])) * kHashStep;
            s.wordBytes = static_cast<std::uint16_t>(end - run.begin());
        } else {
            s.wordBytes = 0;
            s.wordHash = 0;
        }
        at = end;
    }
    undo.armed = false;
    state = s;
}

}  // namespace

void lineBreaks(std::string_view text, std::size_t from, std::size_t to, LineBreakState& state,
                const WordBreaker* words, std::vector<std::uint32_t>& out, bool keepKoreanWords) {
    if (keepKoreanWords) findBreaks<true>(text, from, to, state, words, out);
    else findBreaks<false>(text, from, to, state, words, out);
}

}  // namespace wb::detail
