// The direction of text, by UAX #9. resolveBidi works on one paragraph in passes over arrays with a
// byte or two per code point; nothing in it recurses, and a paragraph of any depth costs linear time.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "unicode_tables.hpp"
#include "unicode_walk.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"

namespace wb::detail {

using unicode::BidiClass;

namespace {

constexpr std::uint8_t kMaxDepth = 125;       // BD2
constexpr std::size_t kMaxOpenBrackets = 63;  // BD16
constexpr std::uint32_t kNone = 0xFFFFFFFF;

bool isInitiator(BidiClass c) { return c == BidiClass::LRI || c == BidiClass::RLI || c == BidiClass::FSI; }
bool isIsolateControl(BidiClass c) { return isInitiator(c) || c == BidiClass::PDI; }
// What rule X9 removes.
bool isRemoved(BidiClass c) {
    return c == BidiClass::BN || c == BidiClass::LRE || c == BidiClass::RLE || c == BidiClass::LRO ||
           c == BidiClass::RLO || c == BidiClass::PDF;
}
bool isNeutral(BidiClass c) {
    return c == BidiClass::ON || c == BidiClass::WS || c == BidiClass::S || isIsolateControl(c);
}

// The direction a level or a resolved type stands for; numbers count as right to left (N0, N1).
BidiClass directionOf(std::uint8_t level) { return level & 1 ? BidiClass::R : BidiClass::L; }
bool isStrong(BidiClass c) {
    return c == BidiClass::L || c == BidiClass::R || c == BidiClass::EN || c == BidiClass::AN;
}
BidiClass strongOf(BidiClass c) { return c == BidiClass::L ? BidiClass::L : BidiClass::R; }

// A stretch of characters at one embedding level, not counting removed ones (BD7), and the next one of
// its isolating run sequence (BD13).
struct LevelRun {
    std::uint32_t begin, end;       // code points
    std::uint32_t next = kNone;
    std::uint8_t level = 0;
    std::uint8_t before = 0, after = 0;  // the levels of the characters on either side (X10)
    bool first = true;              // starts a sequence
    bool endsInInitiator = false;
};

class Resolver {
public:
    Resolver(std::string_view text, TextDirection base, bool obeyControls) : text_(text) {
        classes_.reserve(text.size());
        for (std::size_t i = 0; i < text.size();) {
            const char32_t cp = decodeUtf8(text, i);
            const std::uint8_t entry = unicode::bidiEntry(cp);
            classes_.push_back(!obeyControls && isBidiControl(cp) ? static_cast<std::uint8_t>(BidiClass::ON) : entry);
        }
        steps_.n += classes_.size();
        base_ = isolateDirections(base);
        levels_.resize(classes_.size());
        explicitLevels();
        for (const LevelRun& r : runs_)
            if (r.first) resolveSequence(r);
    }

    BidiParagraph result(bool obeyControls) {
        BidiParagraph p{base_, {}, obeyControls};
        std::uint8_t level = base_;
        std::size_t i = 0;
        for (std::size_t k = 0; k < classes_.size(); ++k) {
            const auto begin = static_cast<std::uint32_t>(i);
            decodeUtf8(text_, i);
            if (!isRemoved(classOf(k))) level = levels_[k];
            if (p.runs.empty() || p.runs.back().level != level) p.runs.push_back({begin, begin, level});
            p.runs.back().end = static_cast<std::uint32_t>(i);
        }
        steps_.n += classes_.size();
        return p;
    }

private:
    BidiClass classOf(std::size_t k) const { return unicode::bidiClass(classes_[k]); }
    void setClass(std::size_t k, BidiClass c) { classes_[k] = static_cast<std::uint8_t>(c); }

    // P2, P3 and X5c in one pass: a letter decides for the innermost open isolate, or outside all of
    // them for the paragraph. An FSI becomes an LRI or an RLI. Returns the paragraph's level.
    std::uint8_t isolateDirections(TextDirection wanted) {
        std::vector<std::uint32_t> open;
        std::uint8_t level = wanted == TextDirection::RightToLeft ? 1 : 0;
        bool decided = wanted != TextDirection::Auto;
        for (std::size_t k = 0; k < classes_.size(); ++k) {
            const BidiClass c = classOf(k);
            if (isInitiator(c)) {
                open.push_back(static_cast<std::uint32_t>(k));
            } else if (c == BidiClass::PDI) {
                if (!open.empty()) open.pop_back();
            } else if (c == BidiClass::B) {
                open.clear();
            } else if (c == BidiClass::L || c == BidiClass::R || c == BidiClass::AL) {
                const bool rightToLeft = c != BidiClass::L;
                if (!open.empty()) {
                    // The first letter decides: after it the FSI is one no more.
                    if (classOf(open.back()) == BidiClass::FSI)
                        setClass(open.back(), rightToLeft ? BidiClass::RLI : BidiClass::LRI);
                } else if (!decided) {
                    level = rightToLeft ? 1 : 0;
                    decided = true;
                }
            }
        }
        steps_.n += classes_.size();
        return level;  // an FSI without a letter stays one, and counts as an LRI
    }

    // X1 to X8, and the level runs of X10. An overridden character gets its new class.
    void explicitLevels() {
        struct Entry {
            std::uint8_t level;
            bool overrides, isolate;
            std::uint32_t run;  // of the initiator that opened the isolate
        };
        std::array<Entry, kMaxDepth + 2> stack{};
        std::size_t depth = 1, overflowIsolates = 0, overflowEmbeddings = 0, validIsolates = 0;
        stack[0] = {base_, false, false, kNone};
        std::uint8_t previous = base_;  // the level of the last character that was not removed
        bool open = false;              // the last run may go on
        for (std::size_t k = 0; k < classes_.size(); ++k) {
            const BidiClass c = classOf(k);
            const Entry& top = stack[depth - 1];
            if (c == BidiClass::B) {
                levels_[k] = previous = base_;
                depth = 1;
                overflowIsolates = overflowEmbeddings = validIsolates = 0;
                open = false;
                continue;
            }
            const bool rightToLeft = c == BidiClass::RLE || c == BidiClass::RLO || c == BidiClass::RLI;
            // The next odd or even level.
            const auto deeper = static_cast<std::uint8_t>(rightToLeft ? (top.level + 1) | 1 : (top.level + 2) & ~1);
            const bool fits = deeper <= kMaxDepth && overflowIsolates == 0 && overflowEmbeddings == 0;
            if (c == BidiClass::LRE || c == BidiClass::RLE || c == BidiClass::LRO || c == BidiClass::RLO) {
                if (fits)
                    stack[depth++] = {deeper, c == BidiClass::LRO || c == BidiClass::RLO, false, kNone};
                else if (overflowIsolates == 0)
                    ++overflowEmbeddings;
                continue;
            }
            if (c == BidiClass::PDF) {
                if (overflowIsolates > 0) continue;
                if (overflowEmbeddings > 0) --overflowEmbeddings;
                else if (!top.isolate && depth > 1) --depth;
                continue;
            }
            if (c == BidiClass::BN) continue;
            std::uint32_t opener = kNone;
            if (c == BidiClass::PDI) {
                if (overflowIsolates > 0) {
                    --overflowIsolates;
                } else if (validIsolates > 0) {
                    overflowEmbeddings = 0;
                    while (!stack[depth - 1].isolate) --depth;
                    opener = stack[--depth].run;
                    --validIsolates;
                }
            }
            const Entry now = stack[depth - 1];
            levels_[k] = now.level;
            if (!open || runs_.back().level != now.level) {
                if (open) runs_.back().after = now.level;
                LevelRun r{static_cast<std::uint32_t>(k), static_cast<std::uint32_t>(k)};
                r.level = now.level;
                r.before = previous;
                if (opener != kNone) {
                    runs_[opener].next = static_cast<std::uint32_t>(runs_.size());
                    r.first = false;
                }
                runs_.push_back(r);
                open = true;
            }
            LevelRun& run = runs_.back();
            run.end = static_cast<std::uint32_t>(k + 1);
            run.endsInInitiator = isInitiator(c);
            run.after = base_;  // until another run follows
            previous = now.level;
            if (now.overrides) setClass(k, directionOf(now.level));  // an override's level has its direction
            if (isInitiator(c)) {
                if (fits) {
                    ++validIsolates;
                    stack[depth++] = {deeper, false, true, static_cast<std::uint32_t>(runs_.size() - 1)};
                } else {
                    ++overflowIsolates;
                }
            }
        }
        steps_.n += classes_.size();
    }

    // W1 to W7, N0 to N2, I1 and I2 on one isolating run sequence.
    void resolveSequence(const LevelRun& start) {
        at_.clear();
        const LevelRun* last = &start;
        for (const LevelRun* r = &start;; r = &runs_[r->next]) {
            for (std::uint32_t k = r->begin; k < r->end; ++k)
                if (!isRemoved(classOf(k))) at_.push_back(k);
            steps_.n += r->end - r->begin;
            last = r;
            if (r->next == kNone) break;
        }
        const std::uint8_t level = start.level;
        const BidiClass sos = directionOf(std::max(level, start.before));
        const BidiClass eos = directionOf(std::max(level, last->endsInInitiator ? base_ : last->after));
        types_.resize(at_.size());
        for (std::size_t i = 0; i < at_.size(); ++i) types_[i] = classOf(at_[i]);
        weakTypes(sos);
        brackets(directionOf(level), sos);
        neutralTypes(directionOf(level), sos, eos);
        for (std::size_t i = 0; i < at_.size(); ++i) {
            const BidiClass t = types_[i];
            const int up = level & 1 ? (t == BidiClass::R ? 0 : 1) : (t == BidiClass::L ? 0 : t == BidiClass::R ? 1 : 2);
            levels_[at_[i]] = static_cast<std::uint8_t>(level + up);
        }
        steps_.n += at_.size() * 2;
    }

    void weakTypes(BidiClass sos) {
        using enum BidiClass;
        const std::size_t n = types_.size();
        BidiClass before = sos, strong = sos;
        for (BidiClass& t : types_) {  // W1, W2, W3
            if (t == NSM) t = isIsolateControl(before) ? ON : before;
            before = t;
            if (t == L || t == R || t == AL) strong = t;
            if (t == EN && strong == AL) t = AN;
        }
        for (BidiClass& t : types_)
            if (t == AL) t = R;
        for (std::size_t i = 1; i + 1 < n; ++i) {  // W4
            const BidiClass t = types_[i], left = types_[i - 1];
            if (left != types_[i + 1]) continue;
            if ((t == ES && left == EN) || (t == CS && (left == EN || left == AN))) types_[i] = left;
        }
        for (std::size_t i = 0; i < n;) {  // W5
            if (types_[i] != ET) {
                ++i;
                continue;
            }
            std::size_t end = i;
            while (end < n && types_[end] == ET) ++end;
            if ((i > 0 && types_[i - 1] == EN) || (end < n && types_[end] == EN))
                std::fill(types_.begin() + static_cast<std::ptrdiff_t>(i),
                          types_.begin() + static_cast<std::ptrdiff_t>(end), EN);
            i = end;
        }
        strong = sos;
        for (BidiClass& t : types_) {  // W6, W7
            if (t == ES || t == ET || t == CS) t = ON;
            if (t == L || t == R) strong = t;
            if (t == EN && strong == L) t = L;
        }
        steps_.n += n * 5;
    }

    struct Pair {
        std::uint32_t open, close;
        bool holdsL, holdsR;  // strong types between the two
    };

    // BD16. The pairs come in the order of their opening brackets.
    void findPairs() {
        struct Open {
            std::uint8_t number;
            std::uint32_t pair;
            bool holdsL, holdsR;
        };
        std::array<Open, kMaxOpenBrackets> stack{};
        std::size_t depth = 0;
        pairs_.clear();
        for (std::size_t i = 0; i < types_.size(); ++i) {
            const BidiClass t = types_[i];
            if (isStrong(t)) {
                if (depth > 0) (t == BidiClass::L ? stack[depth - 1].holdsL : stack[depth - 1].holdsR) = true;
                continue;
            }
            const std::uint8_t entry = classes_[at_[i]];
            if (t != BidiClass::ON || entry < unicode::kFirstBracket) continue;
            const auto number = static_cast<std::uint8_t>((entry - unicode::kFirstBracket) >> 1);
            if ((entry & 1) == 0) {
                if (depth == stack.size()) {
                    pairs_.clear();
                    return;
                }
                stack[depth++] = {number, static_cast<std::uint32_t>(pairs_.size()), false, false};
                pairs_.push_back({static_cast<std::uint32_t>(i), kNone, false, false});
                continue;
            }
            std::size_t match = depth;
            while (match > 0 && stack[match - 1].number != number) --match;
            steps_.n += depth - match;
            if (match == 0) continue;
            // What a bracket holds, those around it hold too.
            while (depth >= match) {
                const Open o = stack[--depth];
                if (depth + 1 == match) {
                    pairs_[o.pair].close = static_cast<std::uint32_t>(i);
                    pairs_[o.pair].holdsL = o.holdsL;
                    pairs_[o.pair].holdsR = o.holdsR;
                }
                if (depth > 0) {
                    stack[depth - 1].holdsL |= o.holdsL;
                    stack[depth - 1].holdsR |= o.holdsR;
                }
            }
        }
    }

    // N0. A pair's brackets take its direction before the characters after its opening one are looked
    // at, so one walk sees every type as the rule does.
    void brackets(BidiClass embedding, BidiClass sos) {
        findPairs();
        steps_.n += types_.size() * 2;
        if (pairs_.empty()) return;
        std::size_t pair = 0;
        BidiClass strong = sos;
        auto resolve = [&](std::uint32_t i, BidiClass to) {
            types_[i] = to;
            // Marks on the bracket go with it.
            for (std::size_t m = i + 1; m < types_.size() && classOf(at_[m]) == BidiClass::NSM; ++m, ++steps_.n)
                types_[m] = to;
        };
        for (std::size_t i = 0; i < types_.size(); ++i) {
            while (pair < pairs_.size() && pairs_[pair].open < i) ++pair;
            if (pair < pairs_.size() && pairs_[pair].open == i && pairs_[pair].close != kNone) {
                const Pair& p = pairs_[pair];
                const bool same = embedding == BidiClass::L ? p.holdsL : p.holdsR;
                if (p.holdsL || p.holdsR) {
                    const BidiClass to = same ? embedding : strong;
                    resolve(p.open, to);
                    resolve(p.close, to);
                }
            }
            if (isStrong(types_[i])) strong = strongOf(types_[i]);
        }
    }

    void neutralTypes(BidiClass embedding, BidiClass sos, BidiClass eos) {
        const std::size_t n = types_.size();
        for (std::size_t i = 0; i < n;) {
            if (!isNeutral(types_[i])) {
                ++i;
                continue;
            }
            std::size_t end = i;
            while (end < n && isNeutral(types_[end])) ++end;
            const BidiClass left = i > 0 ? strongOf(types_[i - 1]) : sos;
            const BidiClass right = end < n ? strongOf(types_[end]) : eos;
            std::fill(types_.begin() + static_cast<std::ptrdiff_t>(i), types_.begin() + static_cast<std::ptrdiff_t>(end),
                      left == right ? left : embedding);  // N1, N2
            i = end;
        }
        steps_.n += n;
    }

    std::string_view text_;
    StepCount steps_;
    std::uint8_t base_ = 0;
    std::vector<std::uint8_t> classes_;  // per code point: its bidiEntry, or the class it was given
    std::vector<std::uint8_t> levels_;
    std::vector<LevelRun> runs_;
    // The sequence at hand: its characters, their types and its bracket pairs.
    std::vector<std::uint32_t> at_;
    std::vector<BidiClass> types_;
    std::vector<Pair> pairs_;
};

}  // namespace

bool isBidiControl(char32_t cp) {
    return cp == 0x061C || cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2066 && cp <= 0x2069);
}

bool needsBidi(std::string_view text) {
    StepCount steps;
    for (std::size_t i = 0; i < text.size();) {
        ++steps.n;
        // The lead bytes of characters that may count: U+0580-07FF, 0800-0FFF, 2000-2FFF, F000-FFFF
        // and those of four bytes. Any other byte cannot start one.
        const auto b = static_cast<unsigned char>(text[i]);
        if (b < 0xD6 || b == 0xE1 || (b >= 0xE3 && b <= 0xEE)) {
            ++i;
            continue;
        }
        const char32_t cp = decodeUtf8(text, i);
        const BidiClass c = unicode::bidiClass(unicode::bidiEntry(cp));
        if (c == BidiClass::R || c == BidiClass::AL || c == BidiClass::AN || isBidiControl(cp)) return true;
    }
    return false;
}

BidiParagraph resolveBidi(std::string_view paragraph, TextDirection base, bool obeyControls) {
    if (base != TextDirection::RightToLeft && !needsBidi(paragraph)) {
        BidiParagraph p{0, {}, obeyControls};
        if (!paragraph.empty()) p.runs.push_back({0, static_cast<std::uint32_t>(paragraph.size()), 0});
        return p;
    }
    return Resolver(paragraph, base, obeyControls).result(obeyControls);
}

std::optional<bool> firstLetterRightToLeft(std::string_view text, std::size_t& open) {
    for (std::size_t i = 0; i < text.size();) {
        const BidiClass c = unicode::bidiClass(unicode::bidiEntry(decodeUtf8(text, i)));
        if (isInitiator(c)) ++open;
        else if (c == BidiClass::PDI) open -= open > 0 ? 1 : 0;
        else if (c == BidiClass::B) open = 0;
        else if (open == 0 && (c == BidiClass::L || c == BidiClass::R || c == BidiClass::AL)) return c != BidiClass::L;
    }
    return std::nullopt;
}

bool readsRightToLeft(std::string_view paragraph, TextDirection base) {
    if (base != TextDirection::Auto) return base == TextDirection::RightToLeft;
    std::size_t open = 0;
    return firstLetterRightToLeft(paragraph, open).value_or(false);
}

std::vector<BidiRun> visualRuns(const BidiParagraph& p, std::string_view paragraph, std::uint32_t begin,
                                std::uint32_t end) {
    std::vector<BidiRun> out;
    if (p.runs.empty()) return out;
    end = std::min({end, p.runs.back().end, static_cast<std::uint32_t>(paragraph.size())});
    if (begin >= end) return out;
    StepCount steps;
    auto run = std::upper_bound(p.runs.begin(), p.runs.end(), begin,
                                [](std::uint32_t at, const BidiRun& r) { return at < r.end; });
    if (run->end >= end && run->level == p.base) return {{begin, end, p.base}};
    auto add = [&](std::uint32_t from, std::uint32_t to, std::uint8_t level) {
        if (from >= to) return;
        if (!out.empty() && out.back().level == level) out.back().end = to;
        else out.push_back({from, to, level});
    };
    std::uint32_t done = begin;  // everything before it is in `out`
    auto addLevels = [&](std::uint32_t to) {
        while (done < to) {
            while (run->end <= done) ++run;
            const std::uint32_t stop = std::min(to, run->end);
            add(done, stop, run->level);
            done = stop;
        }
    };
    // L1: blanks at the end of the line, and separators with the blanks before them, are at the
    // paragraph's level.
    std::uint32_t blanks = begin;  // where the blanks before `i` start
    for (std::size_t i = begin; i < end;) {
        const char32_t cp = decodeUtf8(paragraph, i);
        ++steps.n;
        const BidiClass c = !p.obeyControls && isBidiControl(cp) ? BidiClass::ON
                                                                  : unicode::bidiClass(unicode::bidiEntry(cp));
        const auto next = static_cast<std::uint32_t>(std::min<std::size_t>(i, end));
        if (c == BidiClass::S || c == BidiClass::B) {
            addLevels(blanks);
            add(blanks, next, p.base);
            done = blanks = next;
        } else if (c != BidiClass::WS && !isIsolateControl(c) && !isRemoved(c)) {
            blanks = next;
        }
    }
    addLevels(blanks);
    add(blanks, end, p.base);

    // L2. Levels stop at kMaxDepth + 1, so this is linear in the runs.
    std::uint8_t highest = 0, lowestOdd = 0xFF;
    for (const BidiRun& r : out) {
        highest = std::max(highest, r.level);
        if (r.level & 1) lowestOdd = std::min(lowestOdd, r.level);
    }
    for (int level = highest; level >= lowestOdd; --level) {
        for (auto it = out.begin(); it != out.end();) {
            if (it->level < level) {
                ++it;
                continue;
            }
            auto stop = it;
            while (stop != out.end() && stop->level >= level) ++stop;
            std::reverse(it, stop);
            it = stop;
        }
        steps.n += out.size();
    }
    return out;
}

}  // namespace wb::detail

namespace wb {

namespace {

constexpr std::string_view kOpen = "\u2066", kClose = "\u2069";

// Where a line ends for the line breaker or, as a paragraph, for the direction rules: an isolate does not
// reach past the latter.
bool endsLine(char32_t cp) {
    using detail::unicode::LineClass;
    const LineClass c = detail::unicode::lineEntry(cp).cls;
    return c == LineClass::BK || c == LineClass::CR || c == LineClass::LF || c == LineClass::NL ||
           detail::unicode::bidiClass(detail::unicode::bidiEntry(cp)) == detail::BidiClass::B;
}

}  // namespace

std::string keepLeftToRight(std::string_view text) {
    detail::StepCount steps;  // code points, and the bytes that an insertion moves
    std::string out;
    out.reserve(text.size() + kOpen.size() + kClose.size());
    std::size_t start = 0;  // of the line, in `out`
    std::size_t open = 0;   // the line's isolates that are open
    bool whole = false;     // one that keeps left to right began with the line and is not closed yet
    std::size_t wholeEnd = 0;  // where it was closed
    const auto endLine = [&] {
        for (; open > 0; --open) out += kClose;
        if (out.size() > start && !whole && wholeEnd != out.size()) {
            steps.n += out.size() - start;
            out.insert(start, kOpen);
            out += kClose;
        }
        whole = false;
        wholeEnd = 0;
    };
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t at = i;
        const char32_t cp = detail::decodeUtf8(text, i);
        ++steps.n;
        if (endsLine(cp)) {
            endLine();
            out.append(text, at, i - at);
            start = out.size();
            continue;
        }
        if (cp >= 0x2066 && cp <= 0x2068) {
            whole = whole || (cp == 0x2066 && out.size() == start);
            ++open;
        } else if (cp == 0x2069) {
            if (open == 0) {
                // Without it, invalid bytes around it could make a mark: then it gets its opening instead.
                if (i == text.size() || !detail::isContinuation(text[i])) continue;
                out += kOpen;
                ++open;
            }
            if (--open == 0 && whole) {
                whole = false;
                wholeEnd = out.size() + kClose.size();
            }
        }
        out.append(text, at, i - at);
    }
    endLine();
    return out;
}

}  // namespace wb
