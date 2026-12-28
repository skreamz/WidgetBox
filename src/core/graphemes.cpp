// Characters by UAX #29 (extended grapheme clusters, rules GB1 to GB999) and emoji presentation.
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "unicode_tables.hpp"
#include "unicode_walk.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"

namespace wb::detail {

using unicode::ConjunctClass;
using unicode::GraphemeClass;

std::uint64_t& unicodeSteps() {
    thread_local std::uint64_t steps = 0;
    return steps;
}

namespace {

// GB3 to GB9b, which two neighbours decide: 1 joined, 0 apart, -1 for the other rules to say.
int joinedPair(GraphemeClass before, GraphemeClass after) {
    using enum GraphemeClass;
    if (before == CR && after == LF) return 1;
    if (before == CR || before == LF || before == Control) return 0;
    if (after == CR || after == LF || after == Control) return 0;
    if (before == L && (after == L || after == V || after == LV || after == LVT)) return 1;
    if ((before == LV || before == V) && (after == V || after == T)) return 1;
    if ((before == LVT || before == T) && after == T) return 1;
    if (after == Extend || after == ZWJ || after == SpacingMark || before == Prepend) return 1;
    return -1;
}

}  // namespace

std::size_t nextGrapheme(std::string_view text, std::size_t from) {
    if (from >= text.size()) return text.size();
    StepCount steps;
    std::size_t at = from;
    std::uint8_t entry = unicode::characterEntry(decodeUtf8(text, at));
    ++steps.n;
    bool oddFlagLetters = false;  // GB12, GB13: the cluster ends in an odd number of them
    bool pictograph = false;      // GB11: it ends in a pictograph and Extend*
    bool pictographJoiner = false;  // GB11: and a ZWJ after those
    bool consonant = false;       // GB9c: it ends in a consonant and [Extend Linker]*
    bool linked = false;          // GB9c: with a linker among those
    for (;;) {
        const GraphemeClass before = unicode::graphemeClass(entry);
        const ConjunctClass conjunct = unicode::conjunctClass(entry);
        oddFlagLetters = before == GraphemeClass::RegionalIndicator && !oddFlagLetters;
        pictographJoiner = before == GraphemeClass::ZWJ && pictograph;
        pictograph = before == GraphemeClass::ExtendedPictographic ||
                     (before == GraphemeClass::Extend && pictograph);
        linked = consonant && (linked || conjunct == ConjunctClass::Linker) && conjunct != ConjunctClass::None &&
                 conjunct != ConjunctClass::Consonant;
        consonant = conjunct == ConjunctClass::Consonant || (consonant && conjunct != ConjunctClass::None);
        if (at >= text.size()) return text.size();
        std::size_t next = at;
        entry = unicode::characterEntry(decodeUtf8(text, next));
        ++steps.n;
        const GraphemeClass after = unicode::graphemeClass(entry);
        const int pair = joinedPair(before, after);
        const bool joined = pair >= 0 ? pair == 1
                                      : (linked && unicode::conjunctClass(entry) == ConjunctClass::Consonant) ||
                                            (pictographJoiner && after == GraphemeClass::ExtendedPictographic) ||
                                            (oddFlagLetters && after == GraphemeClass::RegionalIndicator);
        if (!joined) return at;
        at = next;
    }
}

int boundaryByNeighbours(std::string_view text, std::size_t at) {
    StepCount steps;
    steps.n = 2;
    std::size_t i = previousCodePointStart(text, at);
    const GraphemeClass before = unicode::graphemeClass(unicode::characterEntry(decodeUtf8(text, i)));
    i = at;
    const std::uint8_t next = unicode::characterEntry(decodeUtf8(text, i));
    const GraphemeClass after = unicode::graphemeClass(next);
    if (const int pair = joinedPair(before, after); pair >= 0) return 1 - pair;
    if (after == GraphemeClass::RegionalIndicator || after == GraphemeClass::ExtendedPictographic ||
        unicode::conjunctClass(next) == ConjunctClass::Consonant)
        return -1;
    return 1;
}

bool graphemeBoundary(std::string_view text, std::size_t at) {
    if (at == 0 || at >= text.size()) return true;
    if (nextCodePointStart(text, at) != at) return false;
    StepCount steps;
    // The code point that ends at `end`, which moves to its start.
    auto back = [&](std::size_t& end) {
        end = previousCodePointStart(text, end);
        std::size_t i = end;
        ++steps.n;
        return unicode::characterEntry(decodeUtf8(text, i));
    };
    std::size_t i = at, start = at;
    const std::uint8_t next = unicode::characterEntry(decodeUtf8(text, i));
    std::uint8_t entry = back(start);
    const GraphemeClass before = unicode::graphemeClass(entry), after = unicode::graphemeClass(next);
    const int pair = joinedPair(before, after);
    if (pair >= 0) return pair == 0;
    if (after == GraphemeClass::RegionalIndicator && before == after) {
        bool odd = true;
        while (start > 0 && unicode::graphemeClass(back(start)) == after) odd = !odd;
        return !odd;
    }
    if (after == GraphemeClass::ExtendedPictographic && before == GraphemeClass::ZWJ) {
        while (start > 0) {
            const GraphemeClass c = unicode::graphemeClass(back(start));
            if (c != GraphemeClass::Extend) return c != GraphemeClass::ExtendedPictographic;
        }
        return true;
    }
    if (unicode::conjunctClass(next) == ConjunctClass::Consonant) {
        bool linker = false;
        for (;;) {
            const ConjunctClass c = unicode::conjunctClass(entry);
            if (c == ConjunctClass::Consonant) return !linker;
            if (c == ConjunctClass::None) return true;
            linker = linker || c == ConjunctClass::Linker;
            if (start == 0) return true;
            entry = back(start);
        }
    }
    return true;
}

EmojiKind emojiKind(char32_t cp) {
    return static_cast<EmojiKind>(unicode::emojiEntry(unicode::characterEntry(cp)));
}

}  // namespace wb::detail
