#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "text_code_toy.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/widgets.hpp"

// Counted budgets for TextEdit with every extension hook loaded (design §4: "Typing in TextEdit
// (with the code module's highlighting on) lags on a 10k-line file"), counted as 2e-1's
// test_text_edit_perf.cpp: every bound is a count of work (TextEditStats, provider calls, lines
// lexed), never a time.
//
// The load: 10 000 lines in 20-line blocks, spans on every line from an incremental highlighter
// (text_code_toy.hpp, shared with test_text_code_contract.cpp), a semantic span layer above it
// (one identifier a line), 2 000 squiggles (one every 5 lines), 1 000 gutter markers (one every 10
// lines), the line numbers, 500 indentation folds of which 100 are folded, and a completion
// plug-in attached (130 words, so the list narrows key by key while it is open).
//
// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high. The
// editor fills a 600 x 800 window: at most 48 rows are (partly) visible at any offset.

namespace {

using wb::Key;
using wb::TextChange;
using wb::TextEdit;
using wb::TextPosition;
using wb::TextSelection;
using wb::TextSpan;

constexpr float kLine = 16.8f;
constexpr std::uint64_t kVisibleRows = 48;

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

using toy::codeLines;
using toy::Completion;
using toy::CompletionList;
using ToyHighlighter = toy::Highlighter;

// ---- the load ---------------------------------------------------------------------------------

// MonoTestFont counting the calls that do work: shape (a TextCache miss), measure and caretStops.
struct CountingFont : wb::MonoTestFont {
    std::uint64_t shapes = 0, measures = 0, stops = 0;
    wb::Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                     const wb::TextOptions& opts) override {
        ++measures;
        return MonoTestFont::measure(utf8, family, size, scale, opts);
    }
    wb::GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                       const wb::TextOptions& opts) override {
        ++shapes;
        return MonoTestFont::shape(utf8, family, size, scale, opts);
    }
    std::vector<wb::CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                          float scale) override {
        ++stops;
        return MonoTestFont::caretStops(utf8, family, size, scale);
    }
    std::uint64_t calls() const { return shapes + measures + stops; }
};

constexpr std::size_t kLines = 10000;
// Block b (lines 20 b .. 20 b + 18) is a folding region; those with b % 5 == 1 are folded (100).
bool foldedBlock(std::size_t b) { return b % 5 == 1; }

// A TextEdit with every hook loaded, filling a 600 x 800 window over a counting MonoTestFont.
struct Loaded {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    CountingFont* font;
    wb::Window& win;
    wb::Column& col;
    TextEdit& te;
    std::unique_ptr<ToyHighlighter> lexer;
    wb::DecorationLayerId diagnostics = wb::DecorationLayerId::Invalid;
    wb::SpanLayerId semantic = wb::SpanLayerId::Invalid;
    wb::Popup* popup = nullptr;
    CompletionList* list = nullptr;
    std::shared_ptr<Completion> completion;

    Loaded()
        : font(install(ctx)),
          win(ctx.createWindow({.size{600, 800}})),
          col(win.root().add<wb::Column>()),
          te(col.add<TextEdit>()) {
        ctx.setPlatform(&platform);
        te.setText(codeLines(kLines));
        te.layout().stretch = 1;
        te.setLineNumbers(true);
        ctx.update(0);
        lexer = std::make_unique<ToyHighlighter>(te);
        for (int i = 0; i < 100 && !lexer->complete(); ++i) ctx.update(0);
        REQUIRE(lexer->complete());
        diagnostics = te.decorationLayer("diagnostics");
        std::vector<wb::TextDecoration> decos;
        for (std::size_t line = 0; line < kLines; line += 5)
            decos.push_back({{{line, 4}, {line, 7}}, "error", wb::DecorationKind::Squiggle, "message"});
        te.setDecorations(diagnostics, std::move(decos));
        te.addGutter("diagnostics", 16);
        for (std::size_t line = 0; line < kLines; line += 10)
            te.setGutterMarker("diagnostics", line, wb::GutterMarker{"error", {}, {}, "message"});
        te.setFoldRegions(wb::indentFoldRegions(te.document()));
        for (std::size_t b = 0; b < kLines / 20; ++b)
            if (foldedBlock(b)) te.fold(20 * b);
        // Semantic tokens: the identifier after "int " (statements) or "(" (block starts).
        semantic = te.spanLayer("semantic", 10);
        const std::uint16_t var = te.spanClass("sem-var");
        for (std::size_t line = 0; line < kLines; ++line) {
            const std::string s = te.document().lineText(line);
            const std::size_t b = s.starts_with("if (") ? 4 : s.starts_with("    int ") ? 8 : s.size();
            std::size_t e = b;
            while (e < s.size() && toy::isIdent(s[e])) ++e;
            if (e > b) {
                const wb::TextSpan span{static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(e), var};
                te.setLineSpans(semantic, line, std::span<const wb::TextSpan>(&span, 1));
            }
        }
        // 130 words: "qz", "qqz", ... (130 q's then z), so each typed q narrows the list by one.
        std::vector<std::string> words{"note", "notes", "number"};
        for (std::size_t n = 1; n <= 130; ++n) words.push_back(std::string(n, 'q') + "z");
        popup = &win.overlay().add<wb::Popup>();
        popup->setPassThrough(&te);
        list = &popup->add<CompletionList>();
        list->layout().preferred = wb::Size{160, 80};
        completion = std::make_shared<Completion>(*popup, *list, std::move(words));
        completion->skipComments(lexer->layer(), lexer->classes().comment);
        te.addPlugin(completion);
        frame();
        REQUIRE(te.decorations(diagnostics).size() == 2000);
        REQUIRE(te.foldRegions().size() == 500);
    }
    static CountingFont* install(wb::Context& c) {
        auto f = std::make_unique<CountingFont>();
        CountingFont* raw = f.get();
        c.setFontProvider(std::move(f));
        return raw;
    }
    void reset() {
        te.resetStats();
        font->shapes = font->measures = font->stops = 0;
        lexer->linesLexed = 0;
    }
    void frame() {
        ctx.update(0);
        ctx.paintWindow(win);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        frame();
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        frame();
    }
    void focusAt(TextPosition p) {
        te.focus();
        te.setSelection({p, p});
        te.revealPosition(p);
        frame();
    }
    // The decorations meeting the lines with a row in view: what one frame may paint.
    std::size_t decorationsInView() const {
        const auto [first, last] = te.visibleLines();
        std::size_t n = 0;
        for (const auto& d : te.decorations(diagnostics))
            if (d.range.end.line >= first && d.range.start.line < last && !te.isLineHidden(d.range.start.line)) ++n;
        return n;
    }
    std::size_t decorationsOn(std::size_t line) const {
        std::size_t n = 0;
        for (const auto& d : te.decorations(diagnostics))
            if (d.range.start.line <= line && line <= d.range.end.line) ++n;
        return n;
    }
};

}  // namespace

TEST_CASE("typing with every hook loaded costs the visible rows and one re-lexed line") {
    Loaded f;
    // Line 5000 ends in a comment, where completion offers nothing (a list painted on each
    // keystroke would shape its rows through the same font provider).
    const std::size_t line = 5000;
    f.te.document().replace({{line, 0}, {line, f.te.document().lineLength(line)}}, "if (n5000 > 0) { // middle");
    // The server re-sends the line's semantic token (the replacement dropped it).
    const wb::TextSpan token{4, 9, f.te.spanClass("sem-var")};
    f.te.setLineSpans(f.semantic, line, std::span<const wb::TextSpan>(&token, 1));
    const TextPosition at{line, f.te.document().lineLength(line)};
    f.focusAt(at);
    // The typed line at the top of the text box.
    const auto top = f.te.rectAt({line, 0});
    REQUIRE(top);
    f.te.setScrollOffset({0, f.te.scrollOffset().y + top->y - 6});
    f.frame();
    REQUIRE_FALSE(f.te.isLineHidden(line));
    const std::size_t spans =
        f.te.lineSpans(f.lexer->layer(), line).size() + f.te.lineSpans(f.semantic, line).size();
    REQUIRE(spans == 4);  // "if", "0" and the comment; the semantic "n5000"
    const std::size_t decorations = f.decorationsOn(line);
    REQUIRE(decorations == 1);
    for (int k = 0; k < 100; ++k) {
        CAPTURE(k);
        f.reset();
        f.type(std::string(1, static_cast<char>('a' + k % 26)));
        const wb::TextEditStats& s = f.te.stats();
        CHECK(s.linesLaidOut <= 1);
        // The typed line's segment shaped again and its caret stops (as 2e-1, wrapping off).
        CHECK(f.font->calls() <= 2);
        CHECK(f.lexer->linesLexed == 1);
        CHECK(s.spansMapped <= spans);
        CHECK(s.decorationsMapped <= decorations);
        CHECK(s.markersMapped <= 1);
        CHECK(s.foldsMapped <= 1);
        CHECK(s.lineEntriesMoved == 0);
        CHECK(s.linesSearched == 0);
        CHECK(s.decorationsPainted <= f.decorationsInView());
        CHECK_FALSE(f.completion->isOpen());
    }
    CHECK(f.completion->refreshes == 100);
    CHECK(f.te.caret() == TextPosition{line, at.column + 100});
    CHECK(f.te.lineSpans(f.lexer->layer(), line).back().end == at.column + 100);
}

TEST_CASE("typing with the completion list open and narrowing stays bounded") {
    Loaded f;
    // Line 5000 ends in code: each typed q narrows the 130 q-words by one, so the list is open on
    // every key and its rows change each time.
    const std::size_t line = 5000;
    f.te.document().replace({{line, 0}, {line, f.te.document().lineLength(line)}}, "if (n5000 > 0) { x = ");
    const TextPosition at{line, f.te.document().lineLength(line)};
    f.focusAt(at);
    const auto top = f.te.rectAt({line, 0});
    REQUIRE(top);
    f.te.setScrollOffset({0, f.te.scrollOffset().y + top->y - 6});
    f.frame();
    // The list's rows in view: its height over its row height, plus a partly shown one.
    const auto listRows = static_cast<std::uint64_t>(std::ceil(80 / f.list->rowHeight())) + 1;
    std::size_t lastShown = SIZE_MAX;
    for (int k = 0; k < 100; ++k) {
        CAPTURE(k);
        f.reset();
        f.type("q");
        REQUIRE(f.completion->isOpen());
        const std::size_t shown = f.completion->shown().size();
        CHECK(shown == 130 - static_cast<std::size_t>(k));
        CHECK(shown < lastShown);
        lastShown = shown;
        const wb::TextEditStats& s = f.te.stats();
        CHECK(s.linesLaidOut <= 1);
        CHECK(f.lexer->linesLexed == 1);
        // The typed line (its segment and caret stops) and the list's rows in view.
        CHECK(f.font->calls() <= 2 + listRows);
        CHECK(s.decorationsPainted <= f.decorationsInView());
    }
    CHECK(f.completion->start() == TextPosition{line, at.column});
}

TEST_CASE("typing at 100 carets re-lexes at most 100 lines") {
    Loaded f;
    f.te.unfold(5020);
    f.focusAt({5000, 0});
    std::vector<TextSelection> carets;
    for (std::size_t line = 5000; line < 5100; ++line) carets.push_back(caretAt(line, 0));
    f.te.setSelections(carets, 0);
    f.frame();
    for (const char* s : {"x", "y"}) {
        f.reset();
        f.type(s);
        // One re-lexed line per change: the state at each line's end is unchanged.
        CHECK(f.lexer->linesLexed == 100);
        CHECK(f.te.stats().decorationsMapped <= 20);
        CHECK(f.te.stats().markersMapped <= 10);
    }
    CHECK(f.te.document().lineText(5000) == "xyif (n5000 > 0) {");
}

TEST_CASE("decoration mapping touches only decorations after the edit") {
    Loaded f;
    // A keystroke (no line added or removed) maps only its line's decorations, markers and folds.
    f.focusAt({10, 7});
    REQUIRE(f.decorationsOn(10) == 1);
    f.reset();
    f.type("q");
    CHECK(f.te.stats().decorationsMapped <= 1);
    CHECK(f.te.stats().markersMapped <= 1);
    CHECK(f.te.stats().foldsMapped <= 1);
    CHECK(f.lexer->linesLexed == 1);
    // An Enter near the end (a line added) maps only what starts on its line or after it: 2
    // decorations (lines 9990 and 9995), 1 marker, 1 region.
    f.focusAt({9990, 7});
    std::size_t decorationsFrom = 0;
    for (const auto& d : f.te.decorations(f.diagnostics)) decorationsFrom += d.range.start.line >= 9990;
    REQUIRE(decorationsFrom == 2);
    f.reset();
    f.key(Key::Enter);
    CHECK(f.te.stats().decorationsMapped <= decorationsFrom);
    CHECK(f.te.stats().decorationsMapped < 30);
    CHECK(f.te.stats().markersMapped <= 1);
    CHECK(f.te.stats().foldsMapped <= 1);
    CHECK(f.lexer->linesLexed == 2);
    CHECK(f.te.decorations(f.diagnostics).back().range.start.line == 9996);
}

TEST_CASE("scrolling with every hook loaded lays out only newly visible rows") {
    Loaded f;
    float y = 0;
    // Five rows at a time: five or six new rows (a partly visible one at each edge); each new
    // row's line number is shaped too.
    for (int k = 0; k < 40; ++k) {
        CAPTURE(k);
        y += 5 * kLine;
        f.reset();
        f.te.setScrollOffset({0, y});
        f.frame();
        REQUIRE(f.te.scrollOffset().y == doctest::Approx(y));
        CHECK(f.te.stats().linesLaidOut <= 6);
        CHECK(f.te.stats().segmentsShaped <= 6);
        CHECK(f.font->calls() <= 12 + 6);
        CHECK(f.lexer->linesLexed == 0);
        CHECK(f.te.stats().decorationsPainted <= f.decorationsInView());
    }
    // A jump far away: one screen.
    f.reset();
    f.te.setScrollOffset({0, 4000 * kLine});
    f.frame();
    CHECK(f.te.stats().linesLaidOut <= kVisibleRows);
    CHECK(f.te.stats().segmentsShaped <= kVisibleRows);
    CHECK(f.font->calls() <= 3 * kVisibleRows);
    CHECK(f.lexer->linesLexed == 0);
}

// ---- span storage -----------------------------------------------------------------------------

namespace {

// A bare TextEdit over `lines` copies of `line`, for the span storage budgets.
struct Bare {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    wb::Column& col = win.root().add<wb::Column>();
    TextEdit& te = col.add<TextEdit>();
    std::uint16_t cls = 0;
    wb::SpanLayerId layer = wb::SpanLayerId::Invalid;

    Bare(std::size_t lines, const std::string& line) {
        ctx.setPlatform(&platform);
        std::string text;
        text.reserve(lines * (line.size() + 1));
        for (std::size_t i = 0; i < lines; ++i) {
            if (i > 0) text += '\n';
            text += line;
        }
        te.setText(text);
        cls = te.spanClass("keyword");
        layer = te.spanLayer("syntax");
    }
    // Spans at begin, begin + 2, ... (one byte each).
    std::vector<TextSpan> spaced(std::size_t count, std::uint32_t begin = 0) const {
        std::vector<TextSpan> out;
        for (std::size_t i = 0; i < count; ++i)
            out.push_back({begin + static_cast<std::uint32_t>(2 * i), begin + static_cast<std::uint32_t>(2 * i + 1), cls});
        return out;
    }
    bool lineIs(std::size_t line, const std::vector<TextSpan>& want) const {
        const auto s = te.lineSpans(layer, line);
        return std::vector<TextSpan>(s.begin(), s.end()) == want;
    }
};

}  // namespace

TEST_CASE("span storage costs at most 90 bytes a line at five spans and 26 at one") {
    {
        Bare f(kLines, "abcdefghij");
        const auto five = f.spaced(5);
        for (std::size_t line = 0; line < kLines; ++line) f.te.setLineSpans(f.layer, line, five);
        CHECK(f.lineIs(kLines - 1, five));
        CHECK(f.te.spanMemoryBytes() >= kLines * 5 * sizeof(TextSpan));  // the spans are counted
        CHECK(f.te.spanMemoryBytes() <= 90 * kLines);
    }
    {
        Bare f(kLines, "abcdefghij");
        const auto one = f.spaced(1);
        for (std::size_t line = 0; line < kLines; ++line) f.te.setLineSpans(f.layer, line, one);
        CHECK(f.lineIs(kLines - 1, one));
        CHECK(f.te.spanMemoryBytes() >= kLines * sizeof(TextSpan));
        CHECK(f.te.spanMemoryBytes() <= 26 * kLines);
    }
}

TEST_CASE("re-pushing a line's spans of the same count allocates nothing new") {
    Bare f(1000, "abcdefghijkl");
    const auto five = f.spaced(5), other = f.spaced(5, 1);
    for (std::size_t line = 0; line < 1000; ++line) f.te.setLineSpans(f.layer, line, five);
    const std::size_t bytes = f.te.spanMemoryBytes();
    for (std::size_t line = 0; line < 1000; ++line) f.te.setLineSpans(f.layer, line, other);
    CHECK(f.te.spanMemoryBytes() == bytes);
    CHECK(f.lineIs(0, other));
    CHECK(f.lineIs(999, other));
}

TEST_CASE("clearing most spans compacts the pool") {
    Bare f(kLines, "abcdefghij");
    const auto five = f.spaced(5);
    for (std::size_t line = 0; line < kLines; ++line) f.te.setLineSpans(f.layer, line, five);
    f.te.clearSpans(f.layer, 0, 9000);
    CHECK(f.te.spanMemoryBytes() <= 90 * 1000 + 8 * kLines);
    CHECK(f.te.lineSpans(f.layer, 8999).empty());
    for (std::size_t line = 9000; line < kLines; ++line) REQUIRE(f.lineIs(line, five));
    // Clearing the rest leaves only the per-line slots.
    f.te.clearSpans(f.layer);
    CHECK(f.te.spanMemoryBytes() <= 8 * kLines);
}

TEST_CASE("a line with more than kMaxSpansPerLine spans keeps the first ones") {
    static_assert(TextEdit::kMaxSpansPerLine == 65535);
    Bare f(1, std::string(70000, 'x'));
    // One-byte spans given last to first: the cut comes after sorting.
    std::vector<TextSpan> spans;
    for (std::uint32_t b = 70000; b-- > 0;) spans.push_back({b, b + 1, f.cls});
    f.te.setLineSpans(f.layer, 0, spans);
    const auto kept = f.te.lineSpans(f.layer, 0);
    REQUIRE(kept.size() == 65535);
    CHECK(kept.front() == TextSpan{0, 1, f.cls});
    CHECK(kept.back() == TextSpan{65534, 65535, f.cls});
}

TEST_CASE("a span compaction cannot fire again straight after one") {
    Bare f(1000, "abcdefghijklmnopqrstuvwxyz");
    const auto five = f.spaced(5);
    for (std::size_t line = 0; line < 1000; ++line) f.te.setLineSpans(f.layer, line, five);
    f.te.resetStats();
    f.te.clearSpans(f.layer, 0, 600);
    REQUIRE(f.te.stats().spanCompactions == 1);
    // Right after it: a line cleared, a line regrown into a larger class, and a line edit.
    f.te.clearSpans(f.layer, 600, 601);
    f.te.setLineSpans(f.layer, 700, f.spaced(9));
    f.te.document().replace({{800, 0}, {800, 0}}, "x");
    CHECK(f.te.stats().spanCompactions == 1);
    // Freeing again needs more than half the rebuilt pool before the next one.
    f.te.clearSpans(f.layer, 601, 700);
    CHECK(f.te.stats().spanCompactions == 1);
    f.te.clearSpans(f.layer, 701, 1000);
    CHECK(f.te.stats().spanCompactions == 2);
}

TEST_CASE("churning a few lines of a sparse layer never compacts") {
    // 10 lines with spans out of 100 000: their freed blocks are less than a span per 8 lines, so
    // no pass over the 100 000 slots runs, however long the churn.
    Bare f(100000, std::string(80, 'x'));
    const auto one = f.spaced(1), many = f.spaced(30);
    f.te.resetStats();
    for (int round = 0; round < 500; ++round)
        for (std::size_t line = 0; line < 100000; line += 10000)
            f.te.setLineSpans(f.layer, line, round % 2 == 0 ? many : one);
    CHECK(f.te.stats().spanCompactions == 0);
    CHECK(f.lineIs(0, one));
    CHECK(f.te.spanMemoryBytes() <= 8 * 100000 + 64 * 1024);
}
