#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "widgetbox/text_document.hpp"

namespace {

using wb::TextChange;
using wb::TextDocument;
using wb::TextPosition;
using wb::TextRange;
using wb::TextReplace;

std::size_t countLines(const std::string& s) {
    std::size_t n = 1;
    for (char c : s) n += c == '\n' ? 1 : 0;
    return n;
}

std::vector<std::string> splitLines(const std::string& s) {
    std::vector<std::string> out(1);
    for (char c : s) {
        if (c == '\n') out.emplace_back();
        else out.back().push_back(c);
    }
    return out;
}

} // namespace

TEST_CASE("an empty document has one empty line") {
    TextDocument doc;
    CHECK(doc.lineCount() == 1);
    CHECK(doc.lineText(0) == "");
    CHECK(doc.length() == 0);
    CHECK(doc.text() == "");
    CHECK(doc.endPosition() == TextPosition{0, 0});
    CHECK(doc.lineEnding() == wb::LineEnding::Lf);
    CHECK(doc.pieceCount() == 0);
    CHECK(doc.treeHeight() == 0);
}

TEST_CASE("setText normalises CR and CRLF and replaces invalid UTF-8") {
    TextDocument doc("a\r\nb\rc\xFF" "d");
    CHECK(doc.text() == "a\nb\nc\xEF\xBF\xBD" "d");
    CHECK(doc.lineCount() == 3);
    CHECK(doc.lineEnding() == wb::LineEnding::CrLf);
    CHECK(doc.textWithLineEndings() == "a\r\nb\r\nc\xEF\xBF\xBD" "d");

    // NUL and other controls are kept, a valid replacement character is kept as is, and a
    // truncated sequence becomes one U+FFFD per byte.
    doc.setText(std::string("x\0y\x01z\xEF\xBF\xBD\xE2\x82", 10));
    CHECK(doc.text() == std::string("x\0y\x01z\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD", 14));
    CHECK(doc.lineCount() == 1);
    CHECK(doc.lineEnding() == wb::LineEnding::Lf);

    // The first line break decides the line ending.
    doc.setText("a\nb\r\nc");
    CHECK(doc.lineEnding() == wb::LineEnding::Lf);
    CHECK(doc.textWithLineEndings() == "a\nb\nc");
    doc.setLineEnding(wb::LineEnding::CrLf);
    CHECK(doc.textWithLineEndings() == "a\r\nb\r\nc");

    // Inserted text is normalised too.
    doc.replace({{0, 1}, {0, 1}}, "\r\n\r\xC0");
    CHECK(doc.text() == "a\n\n\xEF\xBF\xBD\nb\nc");
}

TEST_CASE("offsets and positions convert both ways") {
    TextDocument doc("one\n\ntwo\xE2\x82\xAC");
    REQUIRE(doc.lineCount() == 3);
    CHECK(doc.length() == 11);
    const std::vector<TextPosition> expected{
        {0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 0}, {2, 0}, {2, 1}, {2, 2}, {2, 3}, {2, 4}, {2, 5},
        {2, 6}};
    for (std::size_t off = 0; off <= doc.length(); ++off) {
        CAPTURE(off);
        CHECK(doc.positionOf(off) == expected[off]);
        // Offsets 9 and 10 are inside the euro sign: offsetOf clamps them back to its start.
        CHECK(doc.offsetOf(doc.positionOf(off)) == (off == 9 || off == 10 ? 8 : off));
    }
    CHECK(doc.positionOf(doc.length()) == doc.endPosition());
    CHECK(doc.positionOf(1000) == doc.endPosition());
    CHECK(doc.lineLength(0) == 3);
    CHECK(doc.lineLength(1) == 0);
    CHECK(doc.lineLength(2) == 6);
    CHECK(doc.text({{0, 2}, {2, 1}}) == "e\n\nt");
    CHECK(doc.text({{2, 1}, {0, 2}}) == "e\n\nt");
    std::string out = "junk";
    doc.lineText(2, out);
    CHECK(out == "two\xE2\x82\xAC");
}

TEST_CASE("clamp keeps positions on code-point boundaries") {
    TextDocument doc("x\xE2\x82\xACy\nz");
    CHECK(doc.clamp({0, 2}) == TextPosition{0, 1});
    CHECK(doc.clamp({0, 3}) == TextPosition{0, 1});
    CHECK(doc.clamp({0, 4}) == TextPosition{0, 4});
    CHECK(doc.clamp({0, 99}) == TextPosition{0, 5});
    CHECK(doc.clamp({9, 0}) == TextPosition{1, 1});
    CHECK(doc.clamp({9, 0}) == doc.endPosition());
    CHECK(doc.offsetOf({0, 2}) == 1);
}

TEST_CASE("replace inserts, deletes and replaces across lines") {
    TextDocument doc("ab\ncd\nef");
    const TextRange r = doc.replace({{1, 1}, {1, 1}}, "x\ny");
    CHECK(doc.text() == "ab\ncx\nyd\nef");
    CHECK(doc.lineCount() == 4);
    CHECK(r == TextRange{{1, 1}, {2, 1}});

    doc.setText("ab\ncd\nef");
    const TextRange d = doc.replace({{0, 1}, {2, 1}}, "");
    CHECK(doc.text() == "af");
    CHECK(doc.lineCount() == 1);
    CHECK(d == TextRange{{0, 1}, {0, 1}});

    doc.setText("ab\ncd\nef");
    const TextRange rep = doc.replace({{2, 1}, {0, 1}}, "Z\n");
    CHECK(doc.text() == "aZ\nf");
    CHECK(rep == TextRange{{0, 1}, {1, 0}});
    CHECK(doc.lineText(1) == "f");
}

TEST_CASE("applyEdits applies from the last range and returns final ranges in the given order") {
    TextDocument doc("aaa\nbbb\nccc");
    std::vector<TextChange> seen;
    std::vector<bool> beforeValid;
    doc.onChanged([&](const TextChange& c) {
        seen.push_back(c);
        // At this emission the inserted text sits at `after`, starting at `before.start`.
        beforeValid.push_back(doc.text(c.after) == c.inserted && c.after.start == c.before.start);
    });
    const std::vector<TextReplace> edits{{{{0, 1}, {0, 1}}, "X\n"}, {{{2, 2}, {2, 2}}, "YY"}};
    const auto ranges = doc.applyEdits(edits);
    CHECK(doc.text() == "aX\naa\nbbb\nccYYc");
    REQUIRE(seen.size() == 2);
    CHECK(seen[0].before == TextRange{{2, 2}, {2, 2}});
    CHECK(seen[0].after == TextRange{{2, 2}, {2, 4}});
    CHECK(seen[1].before == TextRange{{0, 1}, {0, 1}});
    CHECK(seen[1].after == TextRange{{0, 1}, {1, 0}});
    CHECK(beforeValid == std::vector<bool>{true, true});
    REQUIRE(ranges.size() == 2);
    CHECK(ranges[0] == TextRange{{0, 1}, {1, 0}});
    CHECK(ranges[1] == TextRange{{3, 2}, {3, 4}});

    // Two inserts at one position land in the order given, and edits on one line shift each
    // other's final columns.
    doc.setText("abc");
    const std::vector<TextReplace> same{
        {{{0, 1}, {0, 1}}, "1"}, {{{0, 1}, {0, 1}}, "2"}, {{{0, 2}, {0, 3}}, "Q"}};
    const auto r2 = doc.applyEdits(same);
    CHECK(doc.text() == "a12bQ");
    REQUIRE(r2.size() == 3);
    CHECK(r2[0] == TextRange{{0, 1}, {0, 2}});
    CHECK(r2[1] == TextRange{{0, 2}, {0, 3}});
    CHECK(r2[2] == TextRange{{0, 4}, {0, 5}});
}

TEST_CASE("overlapping edits throw and change nothing") {
    TextDocument doc("abcdef");
    int emitted = 0;
    doc.onChanged([&](const TextChange&) { ++emitted; });
    const auto rev = doc.revision();
    const std::vector<TextReplace> overlap{{{{0, 0}, {0, 3}}, "X"}, {{{0, 2}, {0, 4}}, "Y"}};
    CHECK_THROWS_AS(doc.applyEdits(overlap), std::invalid_argument);
    const std::vector<TextReplace> inside{{{{0, 1}, {0, 5}}, "X"}, {{{0, 3}, {0, 3}}, "Y"}};
    CHECK_THROWS_AS(doc.applyEdits(inside), std::invalid_argument);
    CHECK(doc.text() == "abcdef");
    CHECK(doc.revision() == rev);
    CHECK(emitted == 0);

    // Touching ranges are allowed.
    const std::vector<TextReplace> touching{{{{0, 0}, {0, 2}}, "X"}, {{{0, 2}, {0, 4}}, "Y"}};
    doc.applyEdits(touching);
    CHECK(doc.text() == "XYef");
}

TEST_CASE("a no-op edit emits nothing and keeps the revision") {
    TextDocument doc("abc");
    int emitted = 0;
    doc.onChanged([&](const TextChange&) { ++emitted; });
    doc.adjusting.connect([&](const TextChange&) { ++emitted; });
    const auto rev = doc.revision();
    const TextRange r = doc.replace({{0, 2}, {0, 2}}, "");
    CHECK(r == TextRange{{0, 2}, {0, 2}});
    const std::vector<TextReplace> noops{{{{0, 1}, {0, 1}}, ""}, {{{0, 3}, {0, 3}}, ""}};
    CHECK(doc.applyEdits(noops).size() == 2);
    CHECK(doc.applyEdits({}).empty());
    CHECK(emitted == 0);
    CHECK(doc.revision() == rev);
    CHECK(doc.text() == "abc");
}

TEST_CASE("changed carries removed and inserted text and the revision") {
    TextDocument doc("hello\nworld");
    std::string removed, inserted;
    std::uint64_t rev = 0;
    TextRange before, after;
    doc.onChanged([&](const TextChange& c) {
        removed = std::string(c.removed);
        inserted = std::string(c.inserted);
        rev = c.revision;
        before = c.before;
        after = c.after;
    });
    const auto rev0 = doc.revision();
    doc.replace({{0, 3}, {1, 2}}, "p\r\nme");
    CHECK(removed == "lo\nwo");
    CHECK(inserted == "p\nme");
    CHECK(before == TextRange{{0, 3}, {1, 2}});
    CHECK(after == TextRange{{0, 3}, {1, 2}});
    CHECK(rev > rev0);
    CHECK(rev == doc.revision());
    CHECK(doc.text() == "help\nmerld");

    int resets = 0;
    doc.onReset([&] { ++resets; });
    const auto rev1 = doc.revision();
    doc.setText("new");
    CHECK(resets == 1);
    CHECK(doc.revision() > rev1);
}

TEST_CASE("adjusting fires before changed for each change") {
    TextDocument doc("a\nb");
    std::vector<std::string> order;
    doc.onChanged([&](const TextChange& c) { order.push_back("changed " + std::string(c.inserted)); });
    doc.onAdjusting(
        [&](const TextChange& c) { order.push_back("adjusting " + std::string(c.inserted)); });
    const std::vector<TextReplace> edits{{{{0, 0}, {0, 0}}, "1"}, {{{1, 0}, {1, 0}}, "2"}};
    doc.applyEdits(edits);
    CHECK(order == std::vector<std::string>{"adjusting 2", "changed 2", "adjusting 1", "changed 1"});
}

TEST_CASE("editing from a changed handler throws a logic error") {
    TextDocument doc("abc");
    int threw = 0;
    doc.onChanged([&](const TextChange&) {
        CHECK_THROWS_AS(doc.replace({{0, 0}, {0, 0}}, "nested"), std::logic_error);
        CHECK_THROWS_AS(doc.setText("nested"), std::logic_error);
        ++threw;
    });
    doc.adjusting.connect([&](const TextChange&) {
        CHECK_THROWS_AS(doc.replace({{0, 0}, {0, 0}}, "nested"), std::logic_error);
    });
    doc.onReset([&] {
        CHECK_THROWS_AS(doc.replace({{0, 0}, {0, 0}}, "nested"), std::logic_error);
    });
    doc.replace({{0, 3}, {0, 3}}, "d");
    CHECK(threw == 1);
    CHECK(doc.text() == "abcd");
    doc.setText("x");
    CHECK(doc.text() == "x");
}

TEST_CASE("a throwing changed handler still sees the whole edit applied and the exception propagates once") {
    TextDocument doc("a\nb");
    int adjusting = 0, calls = 0, later = 0;
    doc.onAdjusting([&](const TextChange&) { ++adjusting; });
    doc.onChanged([&](const TextChange&) {
        ++calls;
        throw std::runtime_error("handler " + std::to_string(calls));
    });
    doc.onChanged([&](const TextChange&) { ++later; });
    const std::vector<TextReplace> edits{{{{0, 1}, {0, 1}}, "X"}, {{{1, 1}, {1, 1}}, "Y"}};
    std::string what;
    int caught = 0;
    try {
        doc.applyEdits(edits);
    } catch (const std::runtime_error& e) {
        ++caught;
        what = e.what();
    }
    CHECK(caught == 1);
    CHECK(what == "handler 1");
    CHECK(doc.text() == "aX\nbY");
    CHECK(adjusting == 2);
    CHECK(calls == 2);
    // The throw skips the later handlers of that one emission only.
    CHECK(later == 0);
    // The document is usable afterwards.
    CHECK_THROWS_AS(doc.replace({{0, 0}, {0, 0}}, "Z"), std::runtime_error);
    CHECK(doc.text() == "ZaX\nbY");
}

TEST_CASE("utf16 columns count surrogate pairs") {
    TextDocument doc("a\xF0\x9F\x98\x80" "b\n\xC3\xA9z");
    CHECK(doc.utf16Column({0, 0}) == 0);
    CHECK(doc.utf16Column({0, 1}) == 1);
    CHECK(doc.utf16Column({0, 5}) == 3);
    CHECK(doc.utf16Column({0, 6}) == 4);
    CHECK(doc.utf16Column({1, 2}) == 1);
    CHECK(doc.utf16Column({1, 3}) == 2);
    CHECK(doc.fromUtf16(0, 0) == TextPosition{0, 0});
    CHECK(doc.fromUtf16(0, 1) == TextPosition{0, 1});
    CHECK(doc.fromUtf16(0, 2) == TextPosition{0, 1});
    CHECK(doc.fromUtf16(0, 3) == TextPosition{0, 5});
    CHECK(doc.fromUtf16(0, 99) == TextPosition{0, 6});
    CHECK(doc.fromUtf16(1, 1) == TextPosition{1, 2});
    CHECK(doc.fromUtf16(9, 1) == TextPosition{1, 2});
}

TEST_CASE("typing at the end of an append-buffer piece adds no piece") {
    TextDocument doc("hello world");
    TextRange r = doc.replace({{0, 5}, {0, 5}}, ",");
    const std::size_t pieces = doc.pieceCount();
    CHECK(pieces == 3);
    TextPosition caret = r.end;
    for (int i = 0; i < 1000; ++i) caret = doc.replace({caret, caret}, i % 50 == 49 ? "\n" : "x").end;
    CHECK(doc.pieceCount() == pieces);
    CHECK(doc.lineCount() == 21);
    CHECK(doc.length() == 1012);
    CHECK(caret == TextPosition{20, 0});
    CHECK(doc.lineText(20) == " world");
}

TEST_CASE("a million empty lines index in one pass") {
    TextDocument doc;
    doc.setText(std::string(1000000, '\n'));
    CHECK(doc.lineCount() == 1000001);
    CHECK(doc.lineText(500000) == "");
    CHECK(doc.offsetOf({500000, 0}) == 500000);
    CHECK(doc.positionOf(999999) == TextPosition{999999, 0});
    doc.replace({{999999, 0}, {999999, 0}}, "x\ny");
    CHECK(doc.lineCount() == 1000002);
    CHECK(doc.lineText(999999) == "x");
    CHECK(doc.lineText(1000000) == "y");
    CHECK(doc.lineText(1000001) == "");
}

TEST_CASE("ten thousand random edits match a std::string model") {
    std::mt19937 rng(0x2e1);
    auto pick = [&](std::size_t lo, std::size_t hi) {
        return std::uniform_int_distribution<std::size_t>(lo, hi)(rng);
    };
    static const char* const kAlphabet[] = {"a", "b", "c", " ", "\n", "\n", "\xC3\xA9", "\xE2\x82\xAC"};
    auto randomText = [&](std::size_t n) {
        std::string s;
        for (std::size_t i = 0; i < n; ++i) s += kAlphabet[pick(0, 7)];
        return s;
    };
    // Steps an offset in the mirror back onto a code-point boundary.
    auto boundary = [](const std::string& s, std::size_t off) {
        while (off > 0 && off < s.size() && (static_cast<unsigned char>(s[off]) & 0xC0) == 0x80) --off;
        return off;
    };

    std::string mirror = randomText(200);
    TextDocument doc(mirror);
    for (int step = 0; step < 10000; ++step) {
        CAPTURE(step);
        std::size_t a = boundary(mirror, pick(0, mirror.size()));
        std::size_t b = a;
        std::string ins;
        switch (pick(0, 2)) {
        case 0: ins = randomText(pick(1, 8)); break;                           // insert
        case 1: b = boundary(mirror, std::min(mirror.size(), a + pick(1, 12))); break;  // delete
        default:                                                               // replace
            b = boundary(mirror, std::min(mirror.size(), a + pick(1, 6)));
            ins = randomText(pick(1, 6));
            break;
        }
        const TextRange r = doc.replace({doc.positionOf(a), doc.positionOf(b)}, ins);
        mirror.replace(a, b - a, ins);
        REQUIRE(doc.text() == mirror);
        REQUIRE(doc.lineCount() == countLines(mirror));
        REQUIRE(doc.offsetOf(r.end) == a + ins.size());
        if (step % 97 == 0) {
            const auto lines = splitLines(mirror);
            for (std::size_t i = 0; i < lines.size(); ++i) REQUIRE(doc.lineText(i) == lines[i]);
        }
    }
    CAPTURE(doc.pieceCount());
    CAPTURE(doc.treeHeight());
    CHECK(doc.pieceCount() > 100);
    CHECK(static_cast<double>(doc.treeHeight()) <=
          4.0 * std::log2(static_cast<double>(doc.pieceCount()) + 1.0) + 4.0);
}

TEST_CASE("compact keeps the text and leaves one piece") {
    TextDocument doc("one\ntwo\nthree");
    doc.replace({{1, 0}, {1, 0}}, "X");
    doc.replace({{2, 2}, {2, 4}}, "\nY");
    const std::string before = doc.text();
    const auto rev = doc.revision();
    REQUIRE(doc.pieceCount() > 1);
    doc.compact();
    CHECK(doc.pieceCount() == 1);
    CHECK(doc.text() == before);
    CHECK(doc.lineCount() == 4);
    CHECK(doc.lineText(3) == "Ye");
    CHECK(doc.revision() == rev);
    doc.replace({doc.endPosition(), doc.endPosition()}, "!");
    CHECK(doc.text() == before + "!");
}
