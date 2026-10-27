#pragma once
// Golden helpers for lexer tests: golden() renders a lexer's spans as text, checkSpans() checks
// the span invariants of Lexer::lexLine on every line, checkIncrementalLexing() checks that
// re-lexing after an edit until the states match gives what a full lex gives.

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/code/lexer.hpp"

namespace wb::code::test {

// The lines of `text`, split at '\n' (a trailing '\n' gives a last, empty line).
inline std::vector<std::string_view> splitLines(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    for (;;) {
        const std::size_t nl = text.find('\n', start);
        if (nl == std::string_view::npos) {
            lines.push_back(text.substr(start));
            return lines;
        }
        lines.push_back(text.substr(start, nl - start));
        start = nl + 1;
    }
}

}  // namespace wb::code::test

// Lexes `text` line by line from state 0 with one LexContext and renders each line's spans as
// "class:text" separated by single spaces, the lines joined by '\n' (a line with no spans renders
// empty). A span whose class is outside classes() renders as "?:text".
inline std::string golden(const wb::code::Lexer& lexer, std::string_view text) {
    wb::code::LexContext ctx;
    wb::code::LexState state = 0;
    std::vector<wb::TextSpan> spans;
    const auto classes = lexer.classes();
    std::string out;
    bool firstLine = true;
    for (const std::string_view line : wb::code::test::splitLines(text)) {
        if (!firstLine) out += '\n';
        firstLine = false;
        state = lexer.lexLine(line, state, ctx, spans);
        bool firstSpan = true;
        for (const wb::TextSpan& s : spans) {
            if (!firstSpan) out += ' ';
            firstSpan = false;
            if (s.cls >= 1 && s.cls <= classes.size())
                out += classes[s.cls - 1];
            else
                out += '?';
            out += ':';
            if (s.begin <= s.end && s.end <= line.size()) out += line.substr(s.begin, s.end - s.begin);
        }
    }
    return out;
}

// REQUIREs that every span of every line of `text` (lexed as golden() does) satisfies
// begin < end <= line.size(), is sorted by begin, does not overlap the previous span and has a
// class in [1, classes().size()]. The REQUIREs run only for an offending span (the first one), so
// megabyte lines with hundreds of thousands of spans stay cheap.
inline void checkSpans(const wb::code::Lexer& lexer, std::string_view text) {
    wb::code::LexContext ctx;
    wb::code::LexState state = 0;
    std::vector<wb::TextSpan> spans;
    const std::size_t classCount = lexer.classes().size();
    std::size_t lineNo = 0;
    for (const std::string_view line : wb::code::test::splitLines(text)) {
        state = lexer.lexLine(line, state, ctx, spans);
        std::size_t prevEnd = 0;
        for (std::size_t i = 0; i < spans.size(); ++i) {
            const wb::TextSpan& s = spans[i];
            if (s.begin < s.end && s.end <= line.size() && s.begin >= prevEnd && s.cls >= 1 && s.cls <= classCount) {
                prevEnd = s.end;
                continue;
            }
            CAPTURE(lineNo);
            CAPTURE(i);
            CAPTURE(s.begin);
            CAPTURE(s.end);
            CAPTURE(s.cls);
            REQUIRE(s.begin < s.end);
            REQUIRE(s.end <= line.size());
            REQUIRE(s.begin >= prevEnd);
            REQUIRE(s.cls >= 1);
            REQUIRE(s.cls <= classCount);
            prevEnd = s.end;
        }
        ++lineNo;
    }
}

// CHECKs the edge rules of every span of every line of `text` (lexed as golden() does): no span
// starts or ends with a space or tab, and no span boundary falls between two bytes >= 0x80 (so no
// UTF-8 code point is split). Counts violations instead of asserting per span, so it stays cheap
// on megabyte lines; `first*` capture the first offender.
inline void checkSpanEdges(const wb::code::Lexer& lexer, std::string_view text) {
    wb::code::LexContext ctx;
    wb::code::LexState state = 0;
    std::vector<wb::TextSpan> spans;
    std::size_t blankEdges = 0, splitCodePoints = 0, lineNo = 0;
    std::size_t firstLine = 0, firstBegin = 0, firstEnd = 0;
    const auto blank = [](char c) { return c == ' ' || c == '\t'; };
    const auto high = [](char c) { return static_cast<unsigned char>(c) >= 0x80; };
    for (const std::string_view line : wb::code::test::splitLines(text)) {
        state = lexer.lexLine(line, state, ctx, spans);
        for (const wb::TextSpan& s : spans) {
            if (s.begin >= s.end || s.end > line.size()) continue;  // checkSpans' business
            const bool badBlank = blank(line[s.begin]) || blank(line[s.end - 1]);
            const auto splits = [&](std::size_t b) { return b > 0 && b < line.size() && high(line[b - 1]) && high(line[b]); };
            const bool badSplit = splits(s.begin) || splits(s.end);
            if ((badBlank || badSplit) && blankEdges + splitCodePoints == 0) {
                firstLine = lineNo;
                firstBegin = s.begin;
                firstEnd = s.end;
            }
            blankEdges += badBlank ? 1 : 0;
            splitCodePoints += badSplit ? 1 : 0;
        }
        ++lineNo;
    }
    CAPTURE(firstLine);
    CAPTURE(firstBegin);
    CAPTURE(firstEnd);
    CHECK(blankEdges == 0);
    CHECK(splitCodePoints == 0);
}

// The differential test of incremental lexing. Builds `docs` documents of random `fragments`
// (std::mt19937 from `seed`, reduced with %, so the sequence is the same on every standard
// library) and applies `edits` random edits to each (inserting one to three fragments, or
// deleting up to 40 bytes, at a random byte offset). After each edit it re-lexes as a highlighter
// does, with one LexContext for the document's life: from the first edited line, with the
// entering state kept for it, until a line past the edit is entered in a state that
// lexStatesMatch() the one it was entered with before; the lines after that keep their spans and
// states. It CHECKs that every line's spans equal those of a full lex from state 0 with a fresh
// context, and that the early stop happened (so the comparison covers it).
inline void checkIncrementalLexing(const wb::code::Lexer& lexer, std::span<const std::string_view> fragments,
                                   std::uint32_t seed, int docs, int edits) {
    using wb::code::LexState;
    std::mt19937 rng(seed);
    const auto pick = [&](std::size_t n) { return n == 0 ? std::size_t{0} : static_cast<std::size_t>(rng() % n); };
    const auto randomText = [&](std::size_t count) {
        std::string text;
        for (std::size_t k = 0; k < count; ++k) text += fragments[pick(fragments.size())];
        return text;
    };
    std::size_t mismatches = 0, earlyStops = 0, linesRelexed = 0, linesTotal = 0;
    int firstDoc = -1, firstEdit = -1;
    std::size_t firstLine = 0;
    std::string firstText;
    std::vector<wb::TextSpan> spans;
    for (int d = 0; d < docs; ++d) {
        std::string text = randomText(1 + pick(60));
        wb::code::LexContext ctx;
        // in[i] is line i's entering state; in.back() is the state after the last line.
        std::vector<LexState> in{0};
        std::vector<std::vector<wb::TextSpan>> lineSpans;
        for (const std::string_view line : wb::code::test::splitLines(text)) {
            in.push_back(lexer.lexLine(line, in.back(), ctx, spans));
            lineSpans.push_back(spans);
        }
        for (int e = 0; e < edits; ++e) {
            const std::size_t off = pick(text.size() + 1);
            std::size_t del = 0;
            std::string ins;
            if (pick(5) < 3 || text.empty())
                ins = randomText(1 + pick(3));
            else
                del = std::min<std::size_t>(text.size() - off, 1 + pick(40));
            const auto newlinesBefore = [&](std::size_t end) {
                return static_cast<std::size_t>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(end), '\n'));
            };
            const std::size_t first = newlinesBefore(off);
            const std::size_t lastOld = newlinesBefore(off + del);
            const std::size_t oldCount = lineSpans.size();
            text.replace(off, del, ins);
            const std::vector<std::string_view> lines = wb::code::test::splitLines(text);
            const auto delta = static_cast<std::ptrdiff_t>(lines.size()) - static_cast<std::ptrdiff_t>(oldCount);
            const auto lastNew = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(lastOld) + delta);
            // The new line i past the edit is the old line i - delta.
            std::vector<LexState> newIn(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(first) + 1);
            std::vector<std::vector<wb::TextSpan>> newSpans(lineSpans.begin(),
                                                            lineSpans.begin() + static_cast<std::ptrdiff_t>(first));
            for (std::size_t i = first; i < lines.size(); ++i) {
                newIn.push_back(lexer.lexLine(lines[i], newIn.back(), ctx, spans));
                newSpans.push_back(spans);
                ++linesRelexed;
                const std::size_t next = i + 1;
                if (next > lastNew && next < lines.size() &&
                    wb::code::lexStatesMatch(newIn.back(), in[static_cast<std::size_t>(static_cast<std::ptrdiff_t>(next) - delta)])) {
                    for (std::size_t j = next; j < lines.size(); ++j) {
                        const auto old = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(j) - delta);
                        newSpans.push_back(lineSpans[old]);
                        newIn.push_back(in[old + 1]);
                    }
                    ++earlyStops;
                    break;
                }
            }
            in = std::move(newIn);
            lineSpans = std::move(newSpans);
            // The full lex with a fresh context.
            wb::code::LexContext fresh;
            LexState state = 0;
            for (std::size_t i = 0; i < lines.size(); ++i) {
                state = lexer.lexLine(lines[i], state, fresh, spans);
                ++linesTotal;
                if (spans != lineSpans[i]) {
                    if (mismatches == 0) {
                        firstDoc = d;
                        firstEdit = e;
                        firstLine = i;
                        firstText = text;
                    }
                    ++mismatches;
                }
            }
        }
    }
    CAPTURE(firstDoc);
    CAPTURE(firstEdit);
    CAPTURE(firstLine);
    CAPTURE(firstText);
    CAPTURE(linesRelexed);
    CAPTURE(linesTotal);
    CHECK(mismatches == 0);
    CHECK(earlyStops > 0);
}

// checkSpans and checkSpanEdges in one lex of `text` (hostile megabyte inputs are lexed once).
inline void checkHostile(const wb::code::Lexer& lexer, std::string_view text) {
    wb::code::LexContext ctx;
    wb::code::LexState state = 0;
    std::vector<wb::TextSpan> spans;
    const std::size_t classCount = lexer.classes().size();
    std::size_t badEdges = 0, lineNo = 0, firstLine = 0, firstBegin = 0, firstEnd = 0;
    const auto blank = [](char c) { return c == ' ' || c == '\t'; };
    const auto high = [](char c) { return static_cast<unsigned char>(c) >= 0x80; };
    for (const std::string_view line : wb::code::test::splitLines(text)) {
        state = lexer.lexLine(line, state, ctx, spans);
        std::size_t prevEnd = 0;
        for (std::size_t i = 0; i < spans.size(); ++i) {
            const wb::TextSpan& s = spans[i];
            if (!(s.begin < s.end && s.end <= line.size() && s.begin >= prevEnd && s.cls >= 1 && s.cls <= classCount)) {
                CAPTURE(lineNo);
                CAPTURE(i);
                CAPTURE(s.begin);
                CAPTURE(s.end);
                CAPTURE(s.cls);
                REQUIRE(s.begin < s.end);
                REQUIRE(s.end <= line.size());
                REQUIRE(s.begin >= prevEnd);
                REQUIRE(s.cls >= 1);
                REQUIRE(s.cls <= classCount);
            }
            prevEnd = s.end;
            const auto splits = [&](std::size_t b) { return b > 0 && b < line.size() && high(line[b - 1]) && high(line[b]); };
            if (blank(line[s.begin]) || blank(line[s.end - 1]) || splits(s.begin) || splits(s.end)) {
                if (badEdges == 0) {
                    firstLine = lineNo;
                    firstBegin = s.begin;
                    firstEnd = s.end;
                }
                ++badEdges;
            }
        }
        ++lineNo;
    }
    CAPTURE(firstLine);
    CAPTURE(firstBegin);
    CAPTURE(firstEnd);
    CHECK(badEdges == 0);
}

// `unit` repeated until the text is at least `size` bytes (built by doubling, so megabyte
// hostile lines are cheap to make in unoptimised sanitizer builds).
inline std::string repeated(std::string_view unit, std::size_t size) {
    std::string text(unit);
    if (text.empty()) return text;
    while (text.size() < size) text += text;
    return text;
}
