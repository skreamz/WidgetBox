// The pure UTF-8 offsets and text boundaries of the desktop accessibility bridges (access_text.cpp).
#include <doctest/doctest.h>

#include <string_view>

#include "access_text.hpp"

using namespace wb::native::detail;

TEST_CASE("code point offsets count invalid bytes as one") {
    const std::string_view s = "a\xC3\xA9\xF0\x9F\x98\x80" "b\xFF";
    CHECK(codePointCount(s) == 5);
    CHECK(codePointOffset(s, 3) == 2);
    CHECK(codePointOffset(s, 4) == 2);
    CHECK(byteOfCodePoint(s, 3) == 7);
    CHECK(byteOfCodePoint(s, 9) == 9);
    CHECK(codePointOffset(s, -1) == -1);
    CHECK(byteOfCodePoint(s, -1) == -1);
    CHECK(codePointOffset(s, 100) == 5);
}

TEST_CASE("character steps cross whole code points") {
    const std::string_view s = "a\xC3\xA9\xF0\x9F\x98\x80" "b\xFF";
    CHECK(nextCharByte(s, 1) == 3);
    CHECK(nextCharByte(s, 3) == 7);
    CHECK(prevCharByte(s, 7) == 3);
    CHECK(nextCharByte(s, 4) == 7);
    CHECK(prevCharByte(s, 5) == 3);
    CHECK(prevCharByte(s, 0) == 0);
    CHECK(nextCharByte(s, 100) == 9);
    CHECK(prevCharByte(s, 100) == 8);
}

TEST_CASE("word, line and document units") {
    const std::string_view s = "hello, wide world\nnext";
    CHECK(unitAt(s, 2, TextUnit::Word) == ByteRange{0, 5});
    CHECK(unitAt(s, 5, TextUnit::Word) == ByteRange{5, 7});
    CHECK(unitAt(s, 8, TextUnit::Word) == ByteRange{7, 12});
    CHECK(unitAt(s, 3, TextUnit::Line) == ByteRange{0, 18});
    CHECK(unitAt(s, 19, TextUnit::Line) == ByteRange{18, 22});
    CHECK(unitAt(s, 3, TextUnit::Paragraph) == ByteRange{0, 18});
    CHECK(unitAt(s, 3, TextUnit::Document) == ByteRange{0, 22});
    CHECK(unitAt(s, 22, TextUnit::Word) == ByteRange{18, 22});
    CHECK(unitAt(s, 1, TextUnit::Character) == ByteRange{1, 2});
    CHECK(unitAt("\xC3\xA9x", 1, TextUnit::Character) == ByteRange{0, 2});
}

TEST_CASE("moving by units clamps and reports the moved count") {
    const std::string_view s = "hello, wide world\nnext";
    int b = 0;
    CHECK(moveByUnits(s, b, TextUnit::Word, 2) == 2);
    CHECK(b == 7);
    CHECK(moveByUnits(s, b, TextUnit::Word, 10) == 3);
    CHECK(b == 22);
    CHECK(moveByUnits(s, b, TextUnit::Word, -1) == 1);
    CHECK(b == 18);
    b = 0;
    CHECK(moveByUnits(s, b, TextUnit::Character, -1) == 0);
    CHECK(b == 0);
}

TEST_CASE("empty text has one empty unit") {
    for (auto u : {TextUnit::Character, TextUnit::Word, TextUnit::Line, TextUnit::Paragraph, TextUnit::Document})
        CHECK(unitAt("", 0, u) == ByteRange{0, 0});
    CHECK(codePointCount("") == 0);
}
