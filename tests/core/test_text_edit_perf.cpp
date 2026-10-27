#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "text_segment.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_search.hpp"
#include "widgetbox/widgets.hpp"

// Counted budgets for TextEdit on large documents (design: "typing ... on a 10k-line file ...
// within a frame budget", made countable as 2a-1 ruled: counted, never timed). Every bound is a
// count of work (TextEditStats, provider calls, TextDocument diagnostics); none is a time.
//
// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high. The
// editor fills a 600 x 800 window; its padding is {8, 6, 8, 6}, so the text box is 584 x 788:
// 46.9 rows, at most 48 of them (partly) visible at any offset, and 69 cells wide.
//
// The sizes are the same in every build (the counts must not depend on the build). The largest
// inputs (100 000 lines, 10 MB, 1 000 000 lines, a 1 MB line) are built once per test and only
// laid out where visible, so the file stays within a few seconds under ASan and TSan.

namespace {

using wb::Key;
using wb::TextEdit;
using wb::TextPosition;
using wb::TextRange;
using wb::TextSelection;

constexpr float kLine = 16.8f;
constexpr std::uint64_t kVisibleRows = 48;
// One search step's work past a slice's budget (a VM step over every thread, a line's charge).
constexpr std::uint64_t kSlack = 4 * wb::SearchPattern::kMaxProgram + 16;

wb::Modifiers ctrl() { return {.ctrl = true}; }
wb::Modifiers alt() { return {.alt = true}; }

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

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

// Seeded lines of 40 to 80 ASCII characters (lowercase words and single spaces, no tabs), until
// `lines` lines or (when bytes > 0) at least `bytes` bytes.
std::string generated(std::size_t lines, std::size_t bytes = 0, std::uint32_t seed = 0x2e9) {
    std::mt19937 rng(seed);
    std::string s;
    if (bytes) s.reserve(bytes + 100);
    for (std::size_t i = 0; bytes ? s.size() < bytes : i < lines; ++i) {
        if (i) s += '\n';
        const std::size_t len = 40 + rng() % 41, start = s.size();
        while (s.size() - start < len) {
            if (s.size() > start && s.size() - start + 1 < len) {
                if (rng() % 6 == 0) {
                    s += ' ';
                    continue;
                }
            }
            s += static_cast<char>('a' + rng() % 26);
        }
    }
    return s;
}

// One line of exactly 1 048 576 bytes: 'a' with a space every 60 bytes (P8).
std::string megabyteLine() {
    std::string s(std::size_t{1} << 20, 'a');
    for (std::size_t i = 59; i < s.size(); i += 60) s[i] = ' ';
    return s;
}

// The chunks TextEdit cuts a line into.
std::size_t chunkCount(std::string_view s) {
    std::size_t n = 0;
    for (std::size_t pos = 0; pos < s.size(); ++n) pos = wb::detail::chunkEnd(s, pos, TextEdit::kChunkBytes);
    return n;
}

// A TextEdit filling a 600 x 800 window over a counting MonoTestFont.
struct Perf {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    CountingFont* font;
    wb::Window& win;
    wb::Column& col;
    TextEdit& te;

    explicit Perf(std::string_view text = {}, wb::WrapMode mode = wb::WrapMode::Off)
        : font(install(ctx)),
          win(ctx.createWindow({.size{600, 800}})),
          col(win.root().add<wb::Column>()),
          te(col.add<TextEdit>()) {
        ctx.setPlatform(&platform);
        te.setWrapMode(mode);
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
        ctx.paintWindow(win);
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
    // Updates until the wrapped rows are all measured (wrapLinesMeasured stops growing for two
    // updates, P20).
    void settleWrap() {
        std::uint64_t last = te.stats().wrapLinesMeasured;
        for (int same = 0, i = 0; same < 2 && i < 10000; ++i) {
            ctx.update(0);
            const std::uint64_t now = te.stats().wrapLinesMeasured;
            same = now == last ? same + 1 : 0;
            last = now;
        }
    }
    // Lets the find debounce pass, then one search slice per update until the search is done.
    void settleFind() {
        ctx.update(TextEdit::kFindDebounceSeconds);
        for (int i = 0; i < 100000 && !te.searchComplete(); ++i) ctx.update(0);
    }
};

// The work bound for an edit that adds or removes lines, in passes over the lines: the view keeps
// per-line tables (row counts, estimate flags and layout slots, and while wrapping line lengths),
// each a gap buffer whose gap an edit moves from where the last one left it up to the edit's last
// line and down to its first (at most twice the lines), which may be copied once to grow its gap,
// and the row map's prefix sums are rebuilt once: 3 passes per table plus one, however many
// carets the edit has. (Moving every later entry per change would be carets x lines.)
std::uint64_t passes(wb::WrapMode mode) {
    const std::uint64_t tables = mode == wb::WrapMode::Off ? 3 : 4;
    return 3 * tables + 1;
}

// What one keystroke cost.
struct KeyCost {
    std::uint64_t laidOut, chunks, shaped, built, mapped, searched, wrapped, calls;
    friend bool operator==(const KeyCost&, const KeyCost&) = default;
};

KeyCost costOf(const Perf& f) {
    const wb::TextEditStats& s = f.te.stats();
    return {s.linesLaidOut,  s.chunksMeasured, s.segmentsShaped,    s.segmentsBuilt,
            s.selectionsMapped, s.linesSearched, s.wrapLinesMeasured, f.font->calls()};
}

// 100 keystrokes in the middle of the middle line, one update and paint each.
std::vector<KeyCost> typeInTheMiddle(std::size_t lines) {
    Perf f(generated(lines));
    const TextPosition at{lines / 2, 20};
    f.focusAt(at);
    REQUIRE(f.te.scrollOffset().y > 0);
    std::vector<KeyCost> out;
    std::size_t pieces = 0;
    for (int k = 0; k < 100; ++k) {
        CAPTURE(k);
        f.reset();
        f.type(std::string(1, static_cast<char>('a' + k % 26)));
        const KeyCost c = costOf(f);
        CHECK(c.laidOut <= 1);
        // One TextCache miss (the typed line's segment) and its caret stops.
        CHECK(c.calls <= 2);
        CHECK(c.searched == 0);
        CHECK(f.te.stats().textBytesRead <= 2 * (f.te.document().lineLength(at.line) + 1));
        // The first keystroke splits the line's piece; the rest extend the piece it added.
        if (k == 0) pieces = f.te.document().pieceCount();
        CHECK(f.te.document().pieceCount() == pieces);
        out.push_back(c);
    }
    CHECK(f.te.document().lineLength(at.line) >= 100);
    CHECK(f.te.caret() == TextPosition{at.line, at.column + 100});
    return out;
}

}  // namespace

// ---- typing ------------------------------------------------------------------------------------

TEST_CASE("typing in a 10k-line file costs only the visible rows") {
    const std::vector<KeyCost> costs = typeInTheMiddle(10000);
    CHECK(costs.size() == 100);
}

TEST_CASE("the same typing costs the same at 100k lines") {
    const std::vector<KeyCost> small = typeInTheMiddle(10000);
    const std::vector<KeyCost> large = typeInTheMiddle(100000);
    REQUIRE(small.size() == large.size());
    for (std::size_t k = 0; k < small.size(); ++k) {
        CAPTURE(k);
        CHECK(small[k] == large[k]);
    }
}

TEST_CASE("Enter in a 10k-line wrapped file measures no line outside the view") {
    Perf f(generated(10000), wb::WrapMode::Viewport);
    f.settleWrap();
    f.focusAt({5000, 20});
    for (int k = 0; k < 20; ++k) {
        CAPTURE(k);
        f.reset();
        f.key(Key::Enter);
        // Two more updates: any refinement the Enter left runs now.
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.te.stats().wrapLinesMeasured <= kVisibleRows);
        CHECK(f.te.stats().linesLaidOut <= kVisibleRows);
        CHECK(f.te.stats().lineLengthsRead <= 2);
    }
    CHECK(f.te.caret() == TextPosition{5020, 0});
}

TEST_CASE("scrolling a 10k-line file lays out at most the newly visible rows") {
    for (const auto mode : {wb::WrapMode::Off, wb::WrapMode::Viewport}) {
        CAPTURE(static_cast<int>(mode));
        Perf f(generated(10000), mode);
        if (mode == wb::WrapMode::Viewport) f.settleWrap();
        float y = 0;
        // Five rows at a time: five or six new rows (a partly visible one at each edge).
        for (int k = 0; k < 20; ++k) {
            CAPTURE(k);
            y += 5 * kLine;
            f.reset();
            f.te.setScrollOffset({0, y});
            f.frame();
            REQUIRE(f.te.scrollOffset().y == doctest::Approx(y));
            CHECK(f.te.stats().linesLaidOut <= 6);
            CHECK(f.te.stats().segmentsShaped <= 6);
            CHECK(f.font->calls() <= 12);
        }
        // A jump far away: one screen.
        f.reset();
        f.te.setScrollOffset({0, 4000 * kLine});
        f.frame();
        CHECK(f.te.stats().linesLaidOut <= kVisibleRows);
        CHECK(f.te.stats().segmentsShaped <= kVisibleRows);
        CHECK(f.font->calls() <= 2 * kVisibleRows);
    }
}

// ---- a one-megabyte line (P8) ------------------------------------------------------------------

TEST_CASE("a one-megabyte line is laid out in segments and typing at its end re-lays one") {
    const std::string line = megabyteLine();
    REQUIRE(line.size() == 1048576);
    const std::size_t chunks = chunkCount(line);
    CHECK(chunks == 515);  // 514 of 2040 bytes (34 whole words of 60 each) and the last 16 bytes
    SUBCASE("wrapping off") {
        Perf f;
        f.reset();
        f.te.setText(line);
        const TextPosition end = f.te.document().endPosition();
        f.focusAt(end);
        // Every chunk is measured once (the end's x needs every width); only what is in view at
        // the end (69 cells of the last chunk, or of the last two) is shaped.
        CHECK(f.te.stats().linesLaidOut == 1);
        CHECK(f.te.stats().chunksMeasured == chunks);
        CHECK(f.te.stats().segmentsShaped <= 2);
        for (int k = 0; k < 10; ++k) {
            CAPTURE(k);
            f.reset();
            f.type("x");
            CHECK(f.te.stats().chunksMeasured <= 2);
            CHECK(f.te.stats().segmentsShaped <= 2);
            CHECK(f.te.stats().segmentsBuilt <= 4);
            CHECK(f.font->calls() <= 4);
        }
        CHECK(f.te.document().lineLength(0) == line.size() + 10);
    }
    SUBCASE("wrapping on") {
        Perf f({}, wb::WrapMode::Viewport);
        f.reset();
        f.te.setText(line);
        const TextPosition end = f.te.document().endPosition();
        f.focusAt(end);
        // One word (60 bytes) per row of 69 cells, and no row crosses a chunk (chunks end after
        // a space): a visible row is one segment.
        CHECK(f.te.stats().chunksMeasured == chunks);
        CHECK(f.te.stats().segmentsShaped <= kVisibleRows);
        for (int k = 0; k < 10; ++k) {
            CAPTURE(k);
            f.reset();
            f.type("x");
            // The last chunk changed: its rows (at most 2048 / 60 + 1) are built again and those
            // in view shaped again.
            CHECK(f.te.stats().chunksMeasured <= 2);
            CHECK(f.te.stats().segmentsShaped <= 2 + 2048 / 60 + 1);
            CHECK(f.te.stats().segmentsBuilt <= 2 * (2048 / 60 + 1));
        }
    }
}

TEST_CASE("an insert near the start of a long line without spaces re-measures a bounded number of chunks") {
    // Base64-like, and CJK (three bytes a code point): no space, no tab, so no chunk can end after
    // a space; the cuts are chosen by the bytes around them and move with the text.
    std::mt19937 rng(0x2e9b);
    constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string base64(std::size_t{1} << 20, 'A');
    for (char& c : base64) c = kAlphabet[rng() % kAlphabet.size()];
    std::string cjk;
    while (cjk.size() < (std::size_t{1} << 20)) {
        const char32_t cp = 0x4E00 + rng() % 0x5000;  // U+4E00-U+9DFF
        cjk += static_cast<char>(0xE0 | (cp >> 12));
        cjk += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        cjk += static_cast<char>(0x80 | (cp & 0x3F));
    }
    for (const std::string* line : {&base64, &cjk}) {
        CAPTURE(line == &cjk);
        Perf f(*line);
        f.focusAt({0, 30});
        for (const char* s : {"x", "y", "z"}) {
            f.reset();
            f.type(s);
            CHECK(f.te.stats().linesLaidOut == 1);
            CHECK(f.te.stats().chunksMeasured <= 3);
        }
        // Deleting there too.
        for (int k = 0; k < 3; ++k) {
            f.reset();
            f.key(Key::Backspace);
            CHECK(f.te.stats().chunksMeasured <= 3);
        }
        CHECK(f.te.document().lineText(0) == *line);
    }
}

// ---- opening and resizing ------------------------------------------------------------------------

TEST_CASE("opening a 10 MB document indexes it once and paints the first screen") {
    const std::string text = generated(0, std::size_t{10} << 20);
    REQUIRE(text.size() >= (std::size_t{10} << 20));
    std::size_t breaks = 0;
    for (char c : text) breaks += c == '\n';
    for (const auto mode : {wb::WrapMode::Off, wb::WrapMode::Viewport}) {
        CAPTURE(static_cast<int>(mode));
        Perf f({}, mode);
        int resets = 0;
        f.te.document().onReset([&] { ++resets; });
        f.reset();
        f.te.setText(text);
        f.frame();
        CHECK(resets == 1);
        // One index entry per line break, no slack: indexed in one pass.
        CHECK(f.te.document().lineIndexBytes() == 8 * breaks);
        CHECK(f.te.document().lineCount() == breaks + 1);
        CHECK(f.te.stats().linesLaidOut <= kVisibleRows);
        CHECK(f.te.stats().chunksMeasured <= kVisibleRows);
        CHECK(f.te.stats().segmentsShaped <= kVisibleRows);
        CHECK(f.te.stats().textBytesRead <= 2 * 81 * kVisibleRows);
        CHECK(f.font->calls() <= 2 * kVisibleRows + 1);
        // The per-line tables are built once.
        CHECK(f.te.stats().lineEntriesMoved <= 2 * (breaks + 1));
        if (mode == wb::WrapMode::Off) {
            CHECK(f.te.stats().lineLengthsRead == 0);
        } else {
            // Wrapped: every line's length is read once for its estimate; only the visible lines are
            // measured in the first frame.
            CHECK(f.te.stats().lineLengthsRead == breaks + 1);
            CHECK(f.te.stats().wrapLinesMeasured <= kVisibleRows);
        }
    }
}

TEST_CASE("a width change on a million-line wrapped document reads no line length") {
    std::string text;
    text.reserve(12 * 1000000);
    for (int i = 0; i < 1000000; ++i) text += i % 7 == 0 ? "lorem ipsum\n" : "dolor\n";
    Perf f(text, wb::WrapMode::Viewport);
    REQUIRE(f.te.document().lineCount() == 1000001);
    f.te.setScrollOffset({0, 500000 * kLine});
    f.frame();
    for (const float w : {300.f, 120.f, 600.f}) {
        CAPTURE(w);
        f.reset();
        f.win.resize({w, 800});
        f.frame();
        // Every estimate comes from the line lengths the view keeps: none is read from the
        // document; only the visible lines are measured.
        CHECK(f.te.stats().lineLengthsRead == 0);
        CHECK(f.te.stats().wrapLinesMeasured <= kVisibleRows + TextEdit::kWrapBatchLines);
        CHECK(f.te.stats().linesLaidOut <= kVisibleRows);
    }
}

// ---- many carets ---------------------------------------------------------------------------------

TEST_CASE("typing at thousands of carets on one line maps each caret once per keystroke") {
    Perf f(std::string(3000, 'a') + "\n" + generated(100));
    std::vector<TextSelection> carets;
    for (std::size_t c = 0; c < 3000; ++c) carets.push_back(caretAt(0, c));
    f.te.focus();
    f.te.setSelections(carets, 0);
    f.frame();
    for (const char* s : {"x", "y"}) {
        f.reset();
        f.type(s);
        CHECK(f.te.stats().selectionsMapped <= 3000);
        CHECK(f.te.selections().size() == 3000);
    }
    CHECK(f.te.selections()[2999] == caretAt(0, 2999 * 3 + 2));
    // Backspace at every caret, and undo and redo of it.
    f.reset();
    f.key(Key::Backspace);
    CHECK(f.te.stats().selectionsMapped <= 3000);
    CHECK(f.te.document().lineLength(0) == 6000);
    f.reset();
    f.key(Key::Z, ctrl());
    CHECK(f.te.stats().selectionsMapped <= 3000);
    CHECK(f.te.document().lineLength(0) == 9000);
    f.reset();
    f.key(Key::Y, ctrl());
    CHECK(f.te.stats().selectionsMapped <= 3000);
    CHECK(f.te.document().lineLength(0) == 6000);
    CHECK(f.te.selections()[2999] == caretAt(0, 2999 * 2 + 1));
}

TEST_CASE("Enter undo and redo at 3000 carets move each per-line entry a bounded number of times") {
    for (const auto mode : {wb::WrapMode::Off, wb::WrapMode::Viewport}) {
        CAPTURE(static_cast<int>(mode));
        Perf f(generated(10000), mode);
        if (mode == wb::WrapMode::Viewport) f.settleWrap();
        std::vector<TextSelection> carets;
        for (std::size_t l = 0; l < 9000; l += 3) carets.push_back(caretAt(l, 10));
        REQUIRE(carets.size() == 3000);
        f.te.focus();
        f.te.setSelections(carets, 0);
        f.frame();
        auto bound = [&](std::uint64_t lines) { return passes(mode) * lines; };
        f.reset();
        f.key(Key::Enter);
        CHECK(f.te.document().lineCount() == 13000);
        CHECK(f.te.stats().lineEntriesMoved <= bound(13000));
        CHECK(f.te.stats().selectionsMapped <= 3000);
        CHECK(f.te.selections()[2999] == caretAt(8997 + 3000, 0));
        f.reset();
        f.key(Key::Z, ctrl());
        CHECK(f.te.document().lineCount() == 10000);
        CHECK(f.te.stats().lineEntriesMoved <= bound(13000));
        CHECK(f.te.selections()[2999] == caretAt(8997, 10));
        f.reset();
        f.key(Key::Y, ctrl());
        CHECK(f.te.document().lineCount() == 13000);
        CHECK(f.te.stats().lineEntriesMoved <= bound(13000));
        CHECK(f.te.selections()[2999] == caretAt(8997 + 3000, 0));
        // Backspace joins the lines again.
        f.reset();
        f.key(Key::Backspace);
        CHECK(f.te.document().lineCount() == 10000);
        CHECK(f.te.stats().lineEntriesMoved <= bound(13000));
        CHECK(f.te.stats().selectionsMapped <= 3000);
    }
}

// ---- the find bar ----------------------------------------------------------------------------------

TEST_CASE("the find bar on a 10k-line file searches each line once per pattern change") {
    Perf f(generated(10000));
    f.te.openFind();
    f.frame();
    REQUIRE(f.te.findBar());
    auto change = [&](auto&& act) {
        f.reset();
        act();
        f.settleFind();
        CHECK(f.te.searchComplete());
        CHECK(f.te.stats().linesSearched == 10000);
    };
    // Typed into the find field (debounced: one search for the two keystrokes).
    change([&] {
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"q"});
        f.ctx.update(0);
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"u"});
        f.ctx.update(0);
    });
    const std::size_t qu = f.te.searchMatches().size();
    CHECK(qu > 0);
    change([&] { f.key(Key::R, alt()); });  // the regex toggle
    change([&] { f.key(Key::W, alt()); });  // whole word
    change([&] { f.te.setSearch("[aeiou]{3}", {.regex = true}); });
    CHECK_FALSE(f.te.searchMatches().empty());
}

TEST_CASE("a regex search on 100k lines spends at most a frame budget per update") {
    // The first frames only (the search goes on for about six at -O2; finishing it is the find
    // bar tests' business): each update searches at most kFindFrameSteps steps, the visible lines
    // first, and painting visits only the matches in view.
    Perf f(generated(100000));
    f.reset();
    f.te.setSearch("(?:th|qu)[a-z]+e", {.regex = true});
    for (int frame = 0; frame < 3; ++frame) {
        CAPTURE(frame);
        f.reset();
        f.frame();
        CHECK(f.te.stats().searchSteps > 0);
        CHECK(f.te.stats().searchSteps <= TextEdit::kFindFrameSteps + kSlack);
        CHECK(f.te.stats().linesSearched > 0);
        CHECK(f.te.stats().matchesPainted <= 20 * kVisibleRows);
    }
    CHECK_FALSE(f.te.searchComplete());
    // The visible lines (rows 0 to 46) were searched in the first slice: their matches are there.
    const auto visible = wb::findAll(f.te.document(), wb::SearchPattern("(?:th|qu)[a-z]+e", {.regex = true}),
                                     {.firstLine = 0, .lastLine = 40, .budget = UINT64_MAX});
    REQUIRE_FALSE(visible.matches.empty());
    for (const TextRange& m : visible.matches)
        CHECK(std::binary_search(f.te.searchMatches().begin(), f.te.searchMatches().end(), m,
                                 [](const TextRange& x, const TextRange& y) { return x.start < y.start; }));
}

TEST_CASE("a keystroke at the end of a megabyte line with a regex search open stays within a frame budget") {
    // The search of the megabyte line goes on across frames (resumed inside the line); every
    // keystroke at its end searches at most a frame's budget and lays out and shapes no more than
    // typing without the search.
    const std::string line = megabyteLine();
    Perf f(line + "\nshort a line");
    f.te.setSearch("a+ a", {.regex = true});
    f.frame();
    f.focusAt({0, line.size()});
    for (const char* s : {"a", " ", "a"}) {
        f.reset();
        const std::size_t found = f.te.searchMatches().size();
        f.type(s);
        CHECK(f.te.stats().searchSteps <= TextEdit::kFindFrameSteps + kSlack);
        CHECK(f.te.stats().chunksMeasured <= 2);
        CHECK(f.te.stats().segmentsShaped <= 2);
        // The changed line's matches are dropped (to be searched again) in one pass.
        CHECK(f.te.stats().findItemsMapped <= found + 4);
    }
}

TEST_CASE("typing at 20k carets with 20k matches does linear work") {
    std::string text;
    for (int i = 0; i < 20000; ++i) text += i ? "\nab cd" : "ab cd";
    Perf f(text);
    f.te.setSearch("ab", {});
    f.settleFind();
    REQUIRE(f.te.searchMatches().size() == wb::kMaxMatches);
    std::vector<TextSelection> carets;
    for (std::size_t l = 0; l < 20000; ++l) carets.push_back(caretAt(l, 3));
    f.te.focus();
    f.te.setSelections(carets, 0);
    f.frame();
    auto linear = [&] { return 2 * (std::uint64_t{wb::kMaxMatches} + carets.size()); };
    f.reset();
    f.type("z");
    CHECK(f.te.stats().selectionsMapped <= carets.size());
    CHECK(f.te.stats().findItemsMapped <= linear());
    CHECK(f.te.stats().linesLaidOut <= kVisibleRows);
    f.reset();
    f.key(Key::Enter);
    CHECK(f.te.document().lineCount() == 40000);
    CHECK(f.te.stats().selectionsMapped <= carets.size());
    CHECK(f.te.stats().findItemsMapped <= linear());
    CHECK(f.te.stats().lineEntriesMoved <= passes(wb::WrapMode::Off) * 40000);
    f.reset();
    f.key(Key::Z, ctrl());
    CHECK(f.te.document().lineCount() == 20000);
    CHECK(f.te.stats().selectionsMapped <= carets.size());
    CHECK(f.te.stats().findItemsMapped <= linear());
    CHECK(f.te.stats().lineEntriesMoved <= passes(wb::WrapMode::Off) * 40000);
    f.settleFind();
    CHECK(f.te.searchMatches() == wb::findAll(f.te.document(), wb::SearchPattern("ab", {}),
                                              {.limit = wb::kMaxMatches, .budget = UINT64_MAX})
                                      .matches);
}

// ---- the batched work matches the per-change work -------------------------------------------------

TEST_CASE("a full chunk without spaces is cut by its bytes so an insertion before it moves the cut") {
    using wb::detail::chunkEnd;
    std::mt19937 rng(0x2e9c);
    constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int moved = 0;
    for (int round = 0; round < 200; ++round) {
        std::string s(5000, 'A');
        for (char& c : s) c = kAlphabet[rng() % kAlphabet.size()];
        const std::size_t cut = chunkEnd(s, 0, TextEdit::kChunkBytes);
        CHECK(cut <= TextEdit::kChunkBytes);
        CHECK(cut > TextEdit::kChunkBytes - 256);
        // One byte inserted at the start: the same cut, one byte later, unless that cut sat
        // at the very limit (then an earlier one).
        const std::size_t after = chunkEnd("x" + s, 0, TextEdit::kChunkBytes);
        if (cut < TextEdit::kChunkBytes) {
            CHECK(after == cut + 1);
            ++moved;
        }
    }
    CHECK(moved > 180);
}

TEST_CASE("selections follow a batched edit as they follow each change") {
    // View a replaces (its own edit: its selections follow in one pass); view b shares the
    // document and follows change by change. A document handler reads both at every change.
    std::mt19937 rng(0x2e9d);
    std::size_t replaced = 0, reads = 0, multiLine = 0;
    for (int round = 0; round < 150; ++round) {
        CAPTURE(round);
        std::string text;
        const int lines = 3 + static_cast<int>(rng() % 12);
        for (int l = 0; l < lines; ++l) {
            if (l) text += '\n';
            const int len = static_cast<int>(rng() % 14);
            for (int i = 0; i < len; ++i) text += "ab c"[rng() % 4];
        }
        Perf f(text);
        TextEdit& b = f.col.add<TextEdit>();
        b.setDocument(f.te.sharedDocument());
        f.frame();
        // Random sorted, disjoint selections (carets and ranges, either direction).
        std::vector<TextSelection> sels;
        const wb::TextDocument& doc = f.te.document();
        std::size_t off = rng() % 4;
        while (off < doc.length()) {
            const TextPosition a = doc.positionOf(off);
            const std::size_t len = rng() % 3 == 0 ? 0 : rng() % 9;
            const TextPosition c = doc.positionOf(std::min(doc.length(), off + len));
            sels.push_back(rng() % 2 ? TextSelection{a, c} : TextSelection{c, a});
            off += len + 1 + rng() % 7;
        }
        if (sels.empty()) continue;
        f.te.setSelections(sels, rng() % sels.size());
        b.setSelections(sels, 0);
        REQUIRE(f.te.selections() == b.selections());
        int mismatches = 0;
        wb::ScopedConnection probe = f.te.document().changed.connect([&](const wb::TextChange&) {
            ++reads;
            if (f.te.selections() != b.selections()) ++mismatches;
        });
        constexpr const char* kPatterns[] = {"ab", "b c", "c", "a|c", " ", "c\\b"};
        constexpr const char* kReplacements[] = {"", "X", "X\nY", "\n", "XYZ\n\nQ", "ab"};
        f.te.setSearch(kPatterns[rng() % 6], {.regex = true});
        const std::size_t n = f.te.replaceAll(kReplacements[rng() % 6]);
        replaced += n;
        if (n > 1 && f.te.document().lineCount() != static_cast<std::size_t>(lines)) ++multiLine;
        CHECK(mismatches == 0);
        CHECK(f.te.selections() == b.selections());
        // Undo and redo are this view's own edits too (each restores its selections at the end:
        // only the reads in between compare).
        b.setSelections(f.te.selections(), 0);
        f.te.undo();
        b.setSelections(f.te.selections(), 0);
        f.te.redo();
        CHECK(mismatches == 0);
        // And with no handler reading in between: one pass at the end.
        probe = {};
        f.te.document().undo();
        f.te.setSelections(sels, 0);
        b.setSelections(sels, 0);
        f.te.replaceAll(kReplacements[rng() % 6]);
        CHECK(f.te.selections() == b.selections());
    }
    CHECK(replaced > 1000);
    CHECK(reads >= replaced);
    CHECK(multiLine > 20);
}

TEST_CASE("a document handler reading the selections while several carets type sees them moved so far") {
    // Changes come from the last caret to the first: when change j is emitted, carets j and after
    // are past the text typed at them (this view's own edit), the earlier ones not yet moved.
    Perf f(std::string(40, 'a') + "\n" + std::string(40, 'b'));
    std::vector<TextSelection> carets;
    for (std::size_t c = 0; c < 40; c += 4) carets.push_back(caretAt(0, c));
    carets.push_back(caretAt(1, 5));
    f.te.focus();
    f.te.setSelections(carets, 0);
    f.frame();
    const std::size_t n = carets.size();
    std::size_t emitted = 0;
    int wrong = 0;
    wb::ScopedConnection probe = f.te.document().changed.connect([&](const wb::TextChange&) {
        ++emitted;
        const std::vector<TextSelection>& s = f.te.selections();
        if (s.size() != n) {
            ++wrong;
            return;
        }
        for (std::size_t i = 0; i < n; ++i) {
            const bool moved = i >= n - emitted;
            TextSelection want = carets[i];
            if (moved && i + 1 < n) {
                // On line 0, past its own "xy" and those of the moved carets before it.
                const std::size_t typedBefore = i - (n - emitted);
                want = caretAt(0, carets[i].caret.column + 2 * (typedBefore + 1));
            } else if (moved) {
                want = caretAt(1, 7);
            }
            if (s[i] != want) ++wrong;
        }
    });
    f.type("xy");
    CHECK(emitted == n);
    CHECK(wrong == 0);
    CHECK(f.te.selections()[n - 2] == caretAt(0, 36 + 2 * (n - 1)));
}
