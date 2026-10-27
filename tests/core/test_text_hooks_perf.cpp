#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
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
// (the toy of test_text_code_contract.cpp, over the same public hooks), 2 000 squiggles (one every
// 5 lines), 1 000 gutter markers (one every 10 lines), the line numbers, 500 indentation folds of
// which 100 are folded, and a completion plug-in attached.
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

// ---- the toy lexer and highlighter (as in test_text_code_contract.cpp) ------------------------

struct ToyClasses {
    std::uint16_t keyword = 0, number = 0, string = 0, comment = 0;
};

bool isIdentStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isIdent(char c) { return isIdentStart(c) || isDigit(c); }
bool isKeyword(std::string_view w) {
    for (std::string_view k : {"if", "else", "while", "for", "return", "int", "void", "struct"})
        if (w == k) return true;
    return false;
}

bool lexLine(std::string_view s, bool inComment, const ToyClasses& k, std::vector<TextSpan>& out) {
    out.clear();
    const auto span = [&](std::size_t b, std::size_t e, std::uint16_t cls) {
        out.push_back({static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(e), cls});
    };
    std::size_t i = 0;
    if (inComment) {
        const std::size_t close = s.find("*/");
        if (close == std::string_view::npos) {
            if (!s.empty()) span(0, s.size(), k.comment);
            return true;
        }
        span(0, close + 2, k.comment);
        i = close + 2;
    }
    while (i < s.size()) {
        const char c = s[i];
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const std::size_t close = s.find("*/", i + 2);
            if (close == std::string_view::npos) {
                span(i, s.size(), k.comment);
                return true;
            }
            span(i, close + 2, k.comment);
            i = close + 2;
        } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            span(i, s.size(), k.comment);
            return false;
        } else if (c == '"') {
            const std::size_t close = s.find('"', i + 1);
            const std::size_t e = close == std::string_view::npos ? s.size() : close + 1;
            span(i, e, k.string);
            i = e;
        } else if (isDigit(c)) {
            std::size_t j = i;
            while (j < s.size() && isIdent(s[j])) ++j;
            span(i, j, k.number);
            i = j;
        } else if (isIdentStart(c)) {
            std::size_t j = i;
            while (j < s.size() && isIdent(s[j])) ++j;
            if (isKeyword(s.substr(i, j - i))) span(i, j, k.keyword);
            i = j;
        } else {
            ++i;
        }
    }
    return false;
}

class ToyHighlighter {
public:
    static constexpr std::size_t kIdleLines = 1000;

    explicit ToyHighlighter(TextEdit& te) : te_(te) {
        k_ = {te.spanClass("keyword"), te.spanClass("number"), te.spanClass("string"), te.spanClass("comment")};
        layer_ = te.spanLayer("lexer");
        changed_ = te.document().changed.connect([this](const TextChange& c) { onChanged(c); });
        reset_ = te.document().reset.connect([this] { onReset(); });
        visible_ = te.visibleLinesChanged.connect([this](std::size_t, std::size_t last) {
            lexTo(last);
            schedule();
        });
        onReset();
    }
    ~ToyHighlighter() {
        if (timer_ != wb::TimerId::Invalid)
            if (wb::Context* c = te_.context()) c->cancelTimer(timer_);
    }
    ToyHighlighter(const ToyHighlighter&) = delete;
    ToyHighlighter& operator=(const ToyHighlighter&) = delete;

    const ToyClasses& classes() const { return k_; }
    wb::SpanLayerId layer() const { return layer_; }
    bool complete() const { return valid_ >= lines_.size(); }
    std::uint64_t linesLexed = 0;

private:
    struct Line {
        bool lexed = false, in = false, out = false;
    };

    bool entering(std::size_t line) const { return line > 0 && lines_[line - 1].out; }
    bool consistent(std::size_t line) const { return lines_[line].lexed && lines_[line].in == entering(line); }
    void lexOne(std::size_t line) {
        const bool in = entering(line);
        te_.document().lineText(line, text_);
        const bool out = lexLine(text_, in, k_, spans_);
        te_.setLineSpans(layer_, line, spans_);
        lines_[line] = {true, in, out};
        ++linesLexed;
    }
    void lexTo(std::size_t end) {
        end = std::min(end, lines_.size());
        for (; valid_ < end; ++valid_)
            if (!consistent(valid_)) lexOne(valid_);
    }
    void onReset() {
        lines_.assign(te_.document().lineCount(), Line{});
        valid_ = 0;
        lexTo(te_.visibleLines().second);
        schedule();
    }
    void onChanged(const TextChange& c) {
        const std::size_t first = c.before.start.line;
        const std::size_t removed = c.before.end.line - first, added = c.after.end.line - first;
        const auto at = lines_.begin() + static_cast<std::ptrdiff_t>(first + 1);
        lines_.erase(at, at + static_cast<std::ptrdiff_t>(removed));
        lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(first + 1), added, Line{});
        lines_[first].lexed = false;
        const std::size_t n = lines_.size();
        if (valid_ <= first) {
            schedule();
            return;
        }
        const std::size_t wasValid =
            std::min(n, valid_ > first + removed ? valid_ - removed + added : first + added + 1);
        valid_ = first;
        const std::size_t viewEnd = te_.visibleLines().second;
        for (std::size_t line = first; line < n;) {
            lexOne(line);
            valid_ = ++line;
            if (line >= n || line <= first + added) continue;
            if (consistent(line)) {
                valid_ = std::max(line, wasValid);
                break;
            }
            if (line >= viewEnd) break;
        }
        schedule();
    }
    void schedule() {
        if (complete() || timer_ != wb::TimerId::Invalid) return;
        wb::Context* ctx = te_.context();
        if (!ctx) return;
        timer_ = ctx->addTimer(0, [this] {
            timer_ = wb::TimerId::Invalid;
            const std::uint64_t until = linesLexed + kIdleLines;
            for (; valid_ < lines_.size() && linesLexed < until; ++valid_)
                if (!consistent(valid_)) lexOne(valid_);
            schedule();
        });
    }

    TextEdit& te_;
    ToyClasses k_;
    wb::SpanLayerId layer_ = 0;
    std::vector<Line> lines_;
    std::size_t valid_ = 0;
    wb::TimerId timer_ = wb::TimerId::Invalid;
    std::string text_;
    std::vector<TextSpan> spans_;
    wb::ScopedConnection changed_, reset_, visible_;
};

// ---- the completion plug-in (as in test_text_code_contract.cpp, keys and refresh only) ------

class CompletionList final : public wb::ListView {
public:
    bool focusable() const override { return false; }
    bool focusOnPress() const override { return false; }
};

class Completion final : public wb::TextEditPlugin {
public:
    Completion(wb::Popup& popup, CompletionList& list, std::vector<std::string> words, wb::SpanLayerId layer,
               std::uint16_t comment)
        : popup_(popup), list_(list), words_(std::move(words)), layer_(layer), comment_(comment) {
        list_.setModel(model_);
    }
    std::uint64_t refreshes = 0;
    bool isOpen() const { return popup_.isOpen(); }

    bool keyDown(TextEdit&, const wb::KeyEvent& k) override {
        if (!popup_.isOpen()) return false;
        if (k.key == Key::Down || k.key == Key::Up) {
            const std::size_t cur = list_.currentIndex().value_or(0);
            const std::size_t to = k.key == Key::Down ? std::min(cur + 1, shown_.size() - 1) : cur - (cur > 0);
            list_.setCurrent(to);
            return true;
        }
        return false;
    }
    bool textInput(TextEdit&, std::string_view) override {
        typed_ = true;
        return false;
    }
    void edited(TextEdit& te) override {
        if (typed_ || popup_.isOpen()) refresh(te);
        typed_ = false;
    }

private:
    bool inComment(const TextEdit& te, TextPosition p) const {
        if (p.column == 0) return false;
        for (const TextSpan& s : te.lineSpans(layer_, p.line))
            if (s.cls == comment_ && s.begin < p.column && p.column <= s.end) return true;
        return false;
    }
    void close() {
        if (popup_.isOpen()) popup_.close();
    }
    void refresh(TextEdit& te) {
        ++refreshes;
        const TextPosition c = te.caret();
        if (!te.selections()[te.primary()].empty() || inComment(te, c)) return close();
        // Reads the caret's line up to the caret only.
        const std::string line = te.document().text({{c.line, 0}, c});
        std::size_t ws = line.size();
        while (ws > 0 && isIdent(line[ws - 1])) --ws;
        const std::string prefix = line.substr(ws);
        if (prefix.empty() || !isIdentStart(prefix[0])) return close();
        std::vector<std::string> matches;
        for (const std::string& w : words_)
            if (w.size() > prefix.size() && w.starts_with(prefix)) matches.push_back(w);
        if (matches.empty()) return close();
        if (matches != shown_) {
            shown_ = matches;
            model_->setRows(matches);
            list_.setCurrent(0);
        }
        te.openPopupAt(popup_, {c.line, ws});
    }

    wb::Popup& popup_;
    CompletionList& list_;
    std::vector<std::string> words_, shown_;
    std::shared_ptr<wb::StringListModel> model_ = std::make_shared<wb::StringListModel>();
    wb::SpanLayerId layer_;
    std::uint16_t comment_;
    bool typed_ = false;
};

// ---- the load ---------------------------------------------------------------------------------

// 20-line blocks: "if (nI > 0) {", 18 indented statements, "}". No "/*" or "*/" anywhere.
std::string codeLines(std::size_t n) {
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        if (i) s += '\n';
        const std::string num = std::to_string(i);
        if (i % 20 == 0) s += "if (n" + num + " > 0) {";
        else if (i % 20 == 19) s += "}";
        else s += "    int v" + num + " = " + num + " + \"s\"; // note";
    }
    return s;
}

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
    wb::DecorationLayerId diagnostics = 0;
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
        auto& popup = win.overlay().add<wb::Popup>();
        popup.setPassThrough(&te);
        auto& list = popup.add<CompletionList>();
        list.layout().preferred = wb::Size{160, 80};
        completion = std::make_shared<Completion>(popup, list, std::vector<std::string>{"note", "notes", "number"},
                                                  lexer->layer(), lexer->classes().comment);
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
    const TextPosition at{line, f.te.document().lineLength(line)};
    f.focusAt(at);
    // The typed line at the top of the text box.
    const auto top = f.te.rectAt({line, 0});
    REQUIRE(top);
    f.te.setScrollOffset({0, f.te.scrollOffset().y + top->y - 6});
    f.frame();
    REQUIRE_FALSE(f.te.isLineHidden(line));
    const std::size_t spans = f.te.lineSpans(f.lexer->layer(), line).size();
    REQUIRE(spans == 3);  // "if", "0" and the comment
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
        CHECK_FALSE(f.completion->isOpen());
    }
    CHECK(f.completion->refreshes == 100);
    CHECK(f.te.caret() == TextPosition{line, at.column + 100});
    CHECK(f.te.lineSpans(f.lexer->layer(), line).back().end == at.column + 100);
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
