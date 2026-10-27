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
// class in [1, classes().size()].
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
