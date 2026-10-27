#pragma once
// Golden helpers for lexer tests: golden() renders a lexer's spans as text, checkSpans() checks
// the span invariants of Lexer::lexLine on every line.

#include <doctest/doctest.h>

#include <cstddef>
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
