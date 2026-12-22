#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "text_code_toy.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// The code-module contract (design: "If widgetbox::code can't be built from the public hooks
// alone, the hooks are incomplete"): each test builds one row of the plan's "What 2f needs" table
// from public headers only, as 2f will (test_support.hpp is included for FakePlatform alone, and
// text_code_toy.hpp, the toy lexer, highlighter and completion shared with
// test_text_hooks_perf.cpp, includes public headers only: P13 as amended).
//
// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the text box is
// {8, 6, 584, 388} (without a gutter) and row r's top is at 6 + 16.8 r (unscrolled). Popups are
// unpadded here, so a popup is as large as its content.

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::TextChange;
using wb::TextPosition;
using wb::TextRange;
using wb::TextSelection;
using wb::TextSpan;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr wb::Color kKeyword{255, 0, 0, 255}, kNumber{0, 0, 255, 255}, kString{0, 160, 0, 255},
    kComment{128, 128, 0, 255}, kSemantic{0, 200, 200, 255}, kError{250, 10, 10, 255},
    kWarning{240, 200, 0, 255}, kMarkError{200, 0, 200, 255};

using toy::codeLines;
using toy::Completion;
using toy::CompletionList;
using toy::isIdent;
using toy::spansRight;
using toy::wordAround;
using ToyHighlighter = toy::Highlighter;

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

// ---- the window ----------------------------------------------------------------------------

std::shared_ptr<wb::Theme> contractTheme() {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Popup"}, {.padding = wb::Insets{}});
    t->rule({"TextSpan", "keyword"}, {.foreground = kKeyword});
    t->rule({"TextSpan", "number"}, {.foreground = kNumber});
    t->rule({"TextSpan", "string"}, {.foreground = kString});
    t->rule({"TextSpan", "comment"}, {.foreground = kComment});
    t->rule({"TextSpan", "sem-macro"}, {.foreground = kSemantic});
    t->rule({"TextDecoration", "error"}, {.foreground = kError});
    t->rule({"TextDecoration", "warning"}, {.foreground = kWarning});
    t->rule({"GutterMarker", "error"}, {.foreground = kMarkError});
    return t;
}

// A TextEdit filling a Column in a w x h window.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::TextEdit& te;

    explicit Fixture(std::string_view text = {}, wb::Size size = {600, 400})
        : win(ctx.createWindow({.size = size})), col(win.root().add<wb::Column>()), te(col.add<wb::TextEdit>()) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        ctx.setTheme(contractTheme());
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
    }
    // A popup in the overlay holding a w x h block (a hover card, a signature hint).
    wb::Popup& card(float w = 80, float h = 30) {
        auto& p = win.overlay().add<wb::Popup>();
        auto& b = p.add<wb::Widget>();
        b.layout().preferred = wb::Size{w, h};
        return p;
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, int button = 0, int clicks = 0, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, button, 0, clicks, m});
        ctx.update(0);
    }
    void move(wb::Vec2 p) { ptr(PointerAction::Move, p); }
    void click(wb::Vec2 p, wb::Modifiers m = {}) {
        ptr(PointerAction::Down, p, 0, 1, m);
        ptr(PointerAction::Up, p, 0, 0, m);
    }
    void rightClick(wb::Vec2 p) {
        ptr(PointerAction::Down, p, 2, 1);
        ptr(PointerAction::Up, p, 2);
    }
    // Focuses the editor with one caret at p, revealed.
    void caret(TextPosition p) {
        te.focus();
        te.setSelection({p, p});
        te.revealPosition(p);
        ctx.update(0);
    }
    wb::Vec2 at(TextPosition p) const {
        const auto r = te.rectAt(p);
        REQUIRE(r);
        return r->center();
    }
};

// Vertices of colour c, any effect, inside r.
std::size_t verticesIn(const wb::DrawList& dl, wb::Color c, wb::Rect r) {
    const std::uint32_t packed = c.packABGR();
    std::size_t n = 0;
    for (const auto& v : dl.vertices)
        if (v.color == packed && r.contains(v.pos)) ++n;
    return n;
}

// The colour of the glyph quad whose top-left is (x, y) (textured commands, 6 indices a quad).
std::optional<std::uint32_t> glyphColorAt(const wb::DrawList& dl, float x, float y) {
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 6) {
            wb::Vec2 tl{1e9f, 1e9f};
            for (std::uint32_t j = 0; j < 6; ++j) {
                const auto& v = dl.vertices[dl.indices[i + j]];
                tl.x = std::min(tl.x, v.pos.x);
                tl.y = std::min(tl.y, v.pos.y);
            }
            if (std::abs(tl.x - x) < 0.5f && std::abs(tl.y - y) < 0.5f) return dl.vertices[dl.indices[i]].color;
        }
    }
    return std::nullopt;
}

// ---- auto-indent and bracket pairing ----------------------------------------------------------

std::string leadingSpace(std::string_view s) {
    std::size_t n = 0;
    while (n < s.size() && (s[n] == ' ' || s[n] == '\t')) ++n;
    return std::string(s.substr(0, n));
}

// Enter keeps the line's indentation, one level deeper after a '{'.
class AutoIndent final : public wb::TextEditPlugin {
public:
    bool keyDown(wb::TextEdit& te, const wb::KeyEvent& k) override {
        if (k.key != Key::Enter || k.mods.ctrl || k.mods.alt || k.mods.super || te.readOnly()) return false;
        const TextPosition c = te.caret();
        const std::string line = te.document().lineText(c.line);
        std::string indent = leadingSpace(line);
        std::size_t b = std::min(c.column, line.size());
        while (b > 0 && line[b - 1] == ' ') --b;
        if (b > 0 && line[b - 1] == '{') indent += "    ";
        te.insertText("\n" + indent, wb::EditMerge::Never);
        return true;
    }
};

// '(' inserts "()" with the caret between; ')' before an auto-inserted ')' types over it.
class BracketPairs final : public wb::TextEditPlugin {
public:
    bool textInput(wb::TextEdit& te, std::string_view text) override {
        if (te.selections().size() != 1 || !te.selections().front().empty()) return false;
        const TextPosition c = te.caret();
        if (text == "(") {
            te.applyEdits({{{c, c}, "()"}}, {caretAt(c.line, c.column + 1)}, wb::EditMerge::Typing);
            return true;
        }
        if (text == ")" && te.document().lineText(c.line).substr(c.column, 1) == ")") {
            te.applyEdits({{{c, {c.line, c.column + 1}}, ")"}}, {caretAt(c.line, c.column + 1)}, wb::EditMerge::Typing);
            return true;
        }
        return false;
    }
};

// Signature help: '(' opens the hint card above the caret (after it is inserted), ',' moves to
// the next parameter and re-places it at the caret, ')' closes it.
class SignatureHelp final : public wb::TextEditPlugin {
public:
    explicit SignatureHelp(wb::Popup& card) : card_(card) {}
    std::size_t parameter = 0;
    bool textInput(wb::TextEdit&, std::string_view text) override {
        pending_ = text == "(" || text == "," || text == ")" ? text.front() : 0;
        return false;
    }
    void edited(wb::TextEdit& te) override {
        switch (std::exchange(pending_, char{0})) {
            case '(':
                parameter = 0;
                te.openPopupAt(card_, te.caret(), wb::Placement::Above);
                break;
            case ',':
                if (!card_.isOpen()) break;
                ++parameter;
                te.openPopupAt(card_, te.caret(), wb::Placement::Above);
                break;
            case ')':
                if (card_.isOpen()) card_.close();
                break;
            default: break;
        }
    }

private:
    wb::Popup& card_;
    char pending_ = 0;
};

// Go-to-definition by Primary-click and F12 (the context menu item is connected in the test).
class GoToDefinition final : public wb::TextEditPlugin {
public:
    explicit GoToDefinition(std::map<std::string, TextRange> defs) : defs_(std::move(defs)) {}
    bool goTo(wb::TextEdit& te, TextPosition p) {
        const auto [b, e] = wordAround(te.document(), p);
        const auto it = defs_.find(te.document().lineText(p.line).substr(b, e - b));
        if (it == defs_.end()) return false;
        te.setSelection({it->second.start, it->second.end});
        te.revealPosition(it->second.start);
        return true;
    }
    bool pointerDown(wb::TextEdit& te, const wb::PointerEvent& e, TextPosition at) override {
        return e.button == 0 && e.mods.ctrl && goTo(te, at);
    }
    bool keyDown(wb::TextEdit& te, const wb::KeyEvent& k) override { return k.key == Key::F12 && goTo(te, te.caret()); }
    bool has(const wb::TextEdit& te, TextPosition p) const {
        const auto [b, e] = wordAround(te.document(), p);
        return defs_.contains(te.document().lineText(p.line).substr(b, e - b));
    }

private:
    std::map<std::string, TextRange> defs_;
};

void collectItems(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
    for (auto& c : w.children()) {
        if (auto* it = dynamic_cast<wb::MenuItem*>(c.get())) out.push_back(it);
        collectItems(*c, out);
    }
}

wb::MenuItem* itemNamed(const wb::Menu& m, std::string_view name) {
    std::vector<wb::MenuItem*> items;
    collectItems(m, items);
    for (wb::MenuItem* it : items)
        if (it->text() == name) return it;
    return nullptr;
}

// ---- LSP-like helpers -------------------------------------------------------------------------

std::size_t utf16Units(std::string_view s) {
    std::size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++n;   // a code point's first byte
        if ((c & 0xF8) == 0xF0) ++n;   // four bytes: a surrogate pair
    }
    return n;
}

// An LSP position (line, UTF-16 character) and a didChange content change.
struct LspPos {
    std::size_t line = 0, character = 0;
    friend bool operator==(const LspPos&, const LspPos&) = default;
};
struct LspChange {
    LspPos start, end;
    std::string text;
    friend bool operator==(const LspChange&, const LspChange&) = default;
};

// The byte offset of an LSP position in a UTF-8 text (a server's mirror of the document).
std::size_t offsetIn(const std::string& text, LspPos p) {
    std::size_t at = 0;
    for (std::size_t l = 0; l < p.line; ++l) at = text.find('\n', at) + 1;
    for (std::size_t units = 0; units < p.character && at < text.size() && text[at] != '\n';) {
        const auto c = static_cast<unsigned char>(text[at]);
        const std::size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
        units += len == 4 ? 2 : 1;
        at += len;
    }
    return at;
}

}  // namespace

// ---- Highlighters ------------------------------------------------------------------------------

TEST_CASE("an incremental highlighter re-lexes from the changed line until the state matches") {
    Fixture f(codeLines(10000));
    ToyHighlighter h(f.te);
    // Lazily: only the shown lines first.
    const auto [first0, last0] = f.te.visibleLines();
    CHECK(first0 == 0);
    CHECK(last0 == 24);
    CHECK(h.linesLexed == last0);
    CHECK_FALSE(h.complete());
    CHECK(spansRight(f.te, h, 0, last0));
    CHECK(f.te.lineSpans(h.layer(), 9000).empty());
    // The idle timer lexes the rest, kIdleLines per update, each line once.
    for (int i = 0; i < 100 && !h.complete(); ++i) f.ctx.update(0);
    CHECK(h.complete());
    CHECK(h.linesLexed == 10000);
    CHECK(spansRight(f.te, h, 9000, 10000));

    SUBCASE("typing a letter on line 5000 re-lexes one line") {
        f.caret({5000, 3});
        h.linesLexed = 0;
        f.type("x");
        CHECK(f.te.document().lineText(5000) == "if x(n5000 > 0) {");
        CHECK(h.linesLexed == 1);
        const auto [a, b] = f.te.visibleLines();
        CHECK(spansRight(f.te, h, a, b));
        // Enter adds a line: the two lines are lexed, then the state matches.
        h.linesLexed = 0;
        f.key(Key::Enter);
        CHECK(h.linesLexed == 2);
        f.ctx.update(0);
        CHECK(h.complete());
        CHECK(spansRight(f.te, h, 0, 10001));
    }
    SUBCASE("opening a comment re-lexes to the end of the file, closing it until the state matches") {
        f.caret({10, 4});
        h.linesLexed = 0;
        f.type("/*");
        // At once: the changed line to the view's end, so the spans on screen are right.
        const auto [a, b] = f.te.visibleLines();
        CHECK(spansRight(f.te, h, a, b));
        CHECK(h.linesLexed >= b - 10);
        CHECK(h.linesLexed < 10000 - 10);
        for (int i = 0; i < 100 && !h.complete(); ++i) f.ctx.update(0);
        CHECK(h.linesLexed == 10000 - 10);
        CHECK(spansRight(f.te, h, 0, 10000));
        const auto last = f.te.lineSpans(h.layer(), 9999);
        REQUIRE(last.size() == 1);
        CHECK(last[0].cls == h.classes().comment);
        // Closing it changes every later line back: re-lexed until the state matches (the end).
        h.linesLexed = 0;
        f.type("*/");
        CHECK(f.te.document().lineText(10).starts_with("    /**/int"));
        for (int i = 0; i < 100 && !h.complete(); ++i) f.ctx.update(0);
        CHECK(h.linesLexed == 10000 - 10);
        CHECK(spansRight(f.te, h, 0, 10000));
        // Opened and closed before the idle timer ran: closing re-lexes only the lines the comment
        // reached, and stops where the state matches the lines lexed before it.
        h.linesLexed = 0;
        f.te.setSelection(caretAt(12, 4));
        f.te.typeText("/*");
        const std::uint64_t opened = h.linesLexed;
        CHECK(opened == f.te.visibleLines().second - 12);
        f.te.typeText("*/");
        CHECK(h.linesLexed == 2 * opened);
        for (int i = 0; i < 100 && !h.complete(); ++i) f.ctx.update(0);
        CHECK(h.linesLexed == 2 * opened);
        CHECK(spansRight(f.te, h, 0, 10000));
    }
    SUBCASE("a backtick string spans lines until it is closed") {
        f.caret({10, 4});
        h.linesLexed = 0;
        f.type("`");
        for (int i = 0; i < 100 && !h.complete(); ++i) f.ctx.update(0);
        CHECK(h.linesLexed == 10000 - 10);
        CHECK(spansRight(f.te, h, 0, 10000));
        const auto open = f.te.lineSpans(h.layer(), 9999);
        REQUIRE(open.size() == 1);
        CHECK(open[0].cls == h.classes().string);
        // Closed on line 12: the lines from there on are code again.
        f.caret({12, 4});
        h.linesLexed = 0;
        f.type("`");
        for (int i = 0; i < 100 && !h.complete(); ++i) f.ctx.update(0);
        CHECK(h.linesLexed == 10000 - 12);
        CHECK(spansRight(f.te, h, 0, 10000));
        const auto line11 = f.te.lineSpans(h.layer(), 11);
        REQUIRE(line11.size() == 1);
        CHECK(line11[0].cls == h.classes().string);
        CHECK(f.te.lineSpans(h.layer(), 13).front().cls == h.classes().keyword);
    }
    SUBCASE("multi-change edits re-lex each changed line") {
        f.caret({5000, 0});
        std::vector<TextSelection> carets;
        for (std::size_t line = 5001; line < 5019; ++line) carets.push_back(caretAt(line, 4));
        f.te.setSelections(carets, 0);
        h.linesLexed = 0;
        f.type("x");
        CHECK(h.linesLexed == carets.size());
        CHECK(spansRight(f.te, h, 5000, 5020));
    }
}

TEST_CASE("a jump far ahead of the lexed lines is highlighted within a per-update lex budget") {
    Fixture f(codeLines(10000));
    ToyHighlighter h(f.te);
    REQUIRE_FALSE(h.complete());
    // Jump to line 9000 at once: the view's lines are far past what is lexed, so they wait for
    // the idle lexing (kIdleLines an update) instead of lexing 9 000 lines in one frame.
    f.te.revealPosition({9000, 0});
    const std::uint64_t budget = ToyHighlighter::kIdleLines + ToyHighlighter::kSyncLines;
    std::uint64_t updates = 0;
    std::pair<std::size_t, std::size_t> shown;
    for (; updates < 100; ++updates) {
        const std::uint64_t before = h.linesLexed;
        f.ctx.update(0);
        CAPTURE(updates);
        CHECK(h.linesLexed - before <= budget);
        if (updates == 0) {
            shown = f.te.visibleLines();
            REQUIRE(shown.first <= 9000);
            REQUIRE(shown.second > 9000);
            // The first frame there shows the lines without spans yet.
            CHECK(f.te.lineSpans(h.layer(), 9000).empty());
        }
        if (spansRight(f.te, h, shown.first, shown.second) && !f.te.lineSpans(h.layer(), 9000).empty()) break;
    }
    // Highlighted a few frames later (about 9 000 / kIdleLines), and painted so.
    CHECK(updates >= 8);
    CHECK(updates <= 10);
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    const auto r = f.te.rectAt({9000, 0});
    REQUIRE(r);
    CHECK(glyphColorAt(dl, r->x, r->y) == kKeyword.packABGR());
    for (int i = 0; i < 10 && !h.complete(); ++i) f.ctx.update(0);
    CHECK(h.complete());
    CHECK(h.linesLexed == 10000);
}

TEST_CASE("a highlighter re-lexes after setText") {
    Fixture f(codeLines(200));
    ToyHighlighter h(f.te);
    for (int i = 0; i < 10 && !h.complete(); ++i) f.ctx.update(0);
    REQUIRE(h.complete());
    h.linesLexed = 0;
    f.te.setText("/* a\nb */ int c = 1;\nreturn \"s\";");
    CHECK(h.complete());
    CHECK(h.linesLexed == 3);
    CHECK(spansRight(f.te, h, 0, 3));
    f.ctx.update(0);  // visibleLinesChanged after the reset: nothing left to lex
    CHECK(h.linesLexed == 3);
    CHECK(f.te.lineSpans(h.layer(), 1).size() == 3);
}

// ---- Auto-indent and pairing --------------------------------------------------------------------

TEST_CASE("auto-indent and bracket pairing work as plug-ins") {
    Fixture f("    while (b) {");
    f.te.addPlugin(std::make_shared<AutoIndent>());
    f.te.addPlugin(std::make_shared<BracketPairs>());
    f.caret({0, 15});
    // Enter after '{' indents one more level; one undo step.
    f.key(Key::Enter);
    CHECK(f.te.text() == "    while (b) {\n        ");
    CHECK(f.te.caret() == TextPosition{1, 8});
    // Enter after a plain line keeps its indentation.
    f.type("x;");
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(2) == "        ");
    CHECK(f.te.caret() == TextPosition{2, 8});
    // '(' pairs; ')' types over the closer; the run stays one undo step with the typing.
    f.type("f");
    f.type("(");
    CHECK(f.te.document().lineText(2) == "        f()");
    CHECK(f.te.caret() == TextPosition{2, 10});
    f.type("x");
    f.type(")");
    f.type("y");
    CHECK(f.te.document().lineText(2) == "        f(x)y");
    CHECK(f.te.caret() == TextPosition{2, 13});
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.document().lineText(2) == "        ");
    f.key(Key::Z, {.ctrl = true});
    f.key(Key::Z, {.ctrl = true});
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.text() == "    while (b) {");
}

// ---- Completion lists ---------------------------------------------------------------------------

namespace {

// A completion plug-in over `words` with its list (160 x 80) in a dismissible popup that passes
// presses on the text through.
struct Completing {
    wb::Popup& popup;
    CompletionList& list;
    std::shared_ptr<Completion> plugin;
    Completing(Fixture& f, std::vector<std::string> words, int priority = 0)
        : popup(f.win.overlay().add<wb::Popup>()), list(popup.add<CompletionList>()) {
        popup.setPassThrough(&f.te);
        list.layout().preferred = wb::Size{160, 80};
        plugin = std::make_shared<Completion>(popup, list, std::move(words));
        f.te.addPlugin(plugin, priority);
    }
    // The middle of the list's row (rows start at the list's content top).
    wb::Vec2 row(std::size_t r) const {
        const wb::Rect b = list.bounds();
        return {b.x + 20, b.y + list.rowHeight() * (static_cast<float>(r) + 0.5f)};
    }
};

std::string numbered(int n) {
    std::string text;
    for (int i = 0; i < n; ++i) text += "line " + std::to_string(i) + "\n";
    return text;
}

}  // namespace

TEST_CASE("a completion list opens at the word start and takes its keys") {
    Fixture f(numbered(60));
    Completing c(f, {"repeat", "result", "return"});
    wb::Popup& popup = c.popup;
    CompletionList& list = c.list;
    const auto& plugin = c.plugin;
    f.caret({5, 7});
    f.type(" ");
    f.type("r");
    f.type("e");
    REQUIRE(plugin->isOpen());
    CHECK(plugin->start() == TextPosition{5, 7});
    CHECK(plugin->shown() == std::vector<std::string>{"repeat", "result", "return"});
    f.ctx.update(0);
    const wb::Rect word = *f.te.rectAt({5, 7});
    CHECK(popup.bounds().x == doctest::Approx(word.x));
    CHECK(popup.bounds().y == doctest::Approx(word.y + word.h + popup.gap()));
    // Down moves the highlight; the TextEdit keeps the focus.
    f.key(Key::Down);
    CHECK(list.currentIndex() == 1);
    CHECK(f.te.hasFocus());
    CHECK(f.te.caret() == TextPosition{5, 9});
    // A press on a row highlights it; it neither takes the focus nor closes the list.
    f.click(c.row(2));
    CHECK(list.currentIndex() == 2);
    CHECK(f.te.hasFocus());
    CHECK(popup.isOpen());
    // Typing filters; scrolling re-places it.
    f.type("s");
    CHECK(plugin->shown() == std::vector<std::string>{"result"});
    const float before = popup.bounds().y;
    f.te.setScrollOffset({0, f.te.scrollOffset().y + 2 * kLine});
    f.ctx.update(0);
    REQUIRE(popup.isOpen());
    CHECK(popup.bounds().y == doctest::Approx(before - 2 * kLine));
    // Enter accepts through applyEdits: the prefix replaced, one undo step with the typing.
    f.key(Key::Enter);
    CHECK_FALSE(popup.isOpen());
    CHECK(f.te.document().lineText(5) == "line 5 result");
    CHECK(f.te.caret() == TextPosition{5, 13});
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.document().lineText(5) == "line 5");
    // Escape closes it before it collapses the carets (the popup is dismissible); a click in the
    // text moves the caret while it is open (the list passes the press through).
    f.caret({5, 6});
    f.te.setSelections({caretAt(5, 6), caretAt(7, 6)}, 0);
    f.type(" ");
    f.type("r");
    REQUIRE(plugin->isOpen());
    f.key(Key::Escape);
    CHECK_FALSE(plugin->isOpen());
    CHECK(f.te.selections().size() == 2);
    CHECK(f.te.hasFocus());
    f.key(Key::Escape);
    CHECK(f.te.selections().size() == 1);
    f.type("e");
    REQUIRE(plugin->isOpen());
    f.click(f.at({2, 2}));
    CHECK(f.te.caret() == TextPosition{2, 2});
    CHECK_FALSE(plugin->isOpen());
}


TEST_CASE("the completion list takes Up, Down, PageUp, PageDown and Tab while open") {
    Fixture f(numbered(20));
    std::vector<std::string> words;
    for (char ch = 'a'; ch <= 'j'; ++ch) words.push_back(std::string("r") + ch);
    Completing c(f, words);
    f.caret({5, 6});
    f.type(" ");
    f.type("r");
    REQUIRE(c.plugin->isOpen());
    REQUIRE(c.plugin->shown().size() == 10);
    CHECK(c.list.currentIndex() == 0);
    f.key(Key::Down);
    f.key(Key::Down);
    CHECK(c.list.currentIndex() == 2);
    f.key(Key::Up);
    CHECK(c.list.currentIndex() == 1);
    f.key(Key::PageDown);
    CHECK(c.list.currentIndex() == 1 + Completion::kPage);
    f.key(Key::PageDown);
    f.key(Key::PageDown);
    CHECK(c.list.currentIndex() == 9);  // clamped
    f.key(Key::PageUp);
    CHECK(c.list.currentIndex() == 9 - Completion::kPage);
    // None of them moved the caret; Tab accepts (it neither indents nor moves the focus).
    CHECK(f.te.caret() == TextPosition{5, 8});
    f.key(Key::Tab);
    CHECK_FALSE(c.plugin->isOpen());
    CHECK(f.te.document().lineText(5) == "line 5 rf");
    CHECK(f.te.caret() == TextPosition{5, 9});
    CHECK(f.te.hasFocus());
    // Closed, the keys are the TextEdit's again.
    f.key(Key::Up);
    CHECK(f.te.caret() == TextPosition{4, 6});
}

TEST_CASE("a double click on a completion row accepts it as one undo step with the typing") {
    Fixture f(numbered(20));
    Completing c(f, {"repeat", "result", "return"});
    f.caret({5, 6});
    f.type(" ");
    f.type("r");
    f.type("e");
    REQUIRE(c.plugin->isOpen());
    f.ctx.update(0);
    // The press highlights the row; the double click is the list's activated, outside the
    // TextEdit's input events: the accept (EditMerge::Typing) joins the typing run all the same.
    f.click(c.row(1));
    CHECK(c.list.currentIndex() == 1);
    f.ptr(PointerAction::Down, c.row(1), 0, 2);
    f.ptr(PointerAction::Up, c.row(1));
    CHECK_FALSE(c.plugin->isOpen());
    CHECK(f.te.document().lineText(5) == "line 5 result");
    CHECK(f.te.caret() == TextPosition{5, 13});
    CHECK(f.te.hasFocus());
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.document().lineText(5) == "line 5");
}

TEST_CASE("the completion list closes when the TextEdit loses the focus") {
    Fixture f(numbered(20));
    auto& other = f.col.add<wb::Button>("other");
    Completing c(f, {"repeat", "result", "return"});
    f.caret({5, 6});
    f.type(" ");
    f.type("r");
    REQUIRE(c.plugin->isOpen());
    other.focus();
    f.ctx.update(0);
    CHECK_FALSE(c.plugin->isOpen());
    // Focus back and typing opens it again.
    f.te.focus();
    f.type("e");
    CHECK(c.plugin->isOpen());
}

namespace {
// Accepts "result" for the word before each caret (or only the primary's) on Enter, with `merge`.
struct AcceptOnEnter final : wb::TextEditPlugin {
    wb::EditMerge merge;
    bool everyCaret;
    AcceptOnEnter(wb::EditMerge m, bool every) : merge(m), everyCaret(every) {}
    bool keyDown(wb::TextEdit& te, const wb::KeyEvent& k) override {
        if (k.key != Key::Enter) return false;
        std::vector<wb::TextReplace> edits;
        for (std::size_t i = 0; i < te.selections().size(); ++i) {
            if (!everyCaret && i != te.primary()) continue;
            const TextPosition c = te.selections()[i].caret;
            edits.push_back({{{c.line, wordAround(te.document(), c).first}, c}, "result"});
        }
        te.applyEdits(std::move(edits), {}, merge);
        return true;
    }
};
}  // namespace

TEST_CASE("a completion accept joins the typing with Typing at every caret, and Join is a step of its own") {
    SUBCASE("Join as an event's first edit is a separate undo step") {
        Fixture f("x");
        f.te.addPlugin(std::make_shared<AcceptOnEnter>(wb::EditMerge::Join, true));
        f.caret({0, 1});
        f.type(" ");
        f.type("r");
        f.type("e");
        f.key(Key::Enter);
        CHECK(f.te.text() == "x result");
        f.te.undo();
        CHECK(f.te.text() == "x re");
        f.te.undo();
        CHECK(f.te.text() == "x");
    }
    SUBCASE("Typing joins the typing run") {
        Fixture f("x");
        f.te.addPlugin(std::make_shared<AcceptOnEnter>(wb::EditMerge::Typing, true));
        f.caret({0, 1});
        f.type(" ");
        f.type("r");
        f.type("e");
        f.key(Key::Enter);
        CHECK(f.te.text() == "x result");
        f.te.undo();
        CHECK(f.te.text() == "x");
    }
    SUBCASE("with several carets an accept at only the primary is a step of its own") {
        Fixture f("x\nx");
        f.te.addPlugin(std::make_shared<AcceptOnEnter>(wb::EditMerge::Typing, false));
        f.caret({0, 1});
        f.te.setSelections({caretAt(0, 1), caretAt(1, 1)}, 0);
        f.type(" ");
        f.type("r");
        f.key(Key::Enter);
        CHECK(f.te.text() == "x result\nx r");
        f.te.undo();
        CHECK(f.te.text() == "x r\nx r");
    }
    SUBCASE("the toy completion edits every caret, in the typing's step") {
        Fixture f("x\nx");
        Completing c(f, {"result"});
        f.caret({0, 1});
        f.te.setSelections({caretAt(0, 1), caretAt(1, 1)}, 0);
        f.type(" ");
        f.type("r");
        REQUIRE(c.plugin->isOpen());
        f.key(Key::Enter);
        CHECK(f.te.text() == "x result\nx result");
        CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 8), caretAt(1, 8)});
        f.te.undo();
        CHECK(f.te.text() == "x\nx");
        f.te.redo();
        CHECK(f.te.selections() == std::vector<TextSelection>{caretAt(0, 8), caretAt(1, 8)});
    }
}

TEST_CASE("a late completion source drops answers for an older revision") {
    // A host source (a language server, an engine's symbol table) answers in a later update; an
    // answer for an older document revision is dropped, as the text it completes has changed.
    Fixture f(numbered(20));
    auto& popup = f.win.overlay().add<wb::Popup>();
    popup.setPassThrough(&f.te);
    auto& list = popup.add<CompletionList>();
    list.layout().preferred = wb::Size{160, 80};
    struct Late final : wb::TextEditPlugin {
        wb::Context& ctx;
        wb::Popup& popup;
        std::shared_ptr<wb::StringListModel> model = std::make_shared<wb::StringListModel>();
        std::vector<std::string> rows;
        TextPosition start;
        int asked = 0, stale = 0, answered = 0;
        Late(wb::Context& c, wb::Popup& p, CompletionList& l) : ctx(c), popup(p) { l.setModel(model); }
        void edited(wb::TextEdit& te) override {
            const std::uint64_t revision = te.document().revision();
            const TextPosition c = te.caret();
            const std::size_t ws = wordAround(te.document(), c).first;
            const std::string prefix = te.document().lineText(c.line).substr(ws, c.column - ws);
            if (prefix.empty()) return;  // no word to complete: nothing asked
            ++asked;
            ctx.addTimer(0, [this, &te, revision, c, ws, prefix] {
                if (te.document().revision() != revision) {
                    ++stale;
                    return;
                }
                ++answered;
                rows.clear();
                for (std::string w : {"repeat", "result", "return"})
                    if (w.starts_with(prefix)) rows.push_back(w);
                model->setRows(rows);
                start = {c.line, ws};
                te.openPopupAt(popup, start);
            });
        }
        bool keyDown(wb::TextEdit& te, const wb::KeyEvent& k) override {
            if (!popup.isOpen() || k.key != Key::Enter || rows.empty()) return false;
            const std::string w = rows.front();
            te.applyEdits({{{start, te.caret()}, w}}, {caretAt(start.line, start.column + w.size())},
                          wb::EditMerge::Typing);
            popup.close();
            return true;
        }
    };
    auto late = std::make_shared<Late>(f.ctx, popup, list);
    f.te.addPlugin(late);
    f.caret({5, 6});
    f.type(" ");
    // Two keystrokes before the source answers: the first answer is stale.
    f.te.typeText("r");
    f.te.typeText("e");
    CHECK(late->asked == 2);
    CHECK_FALSE(popup.isOpen());
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(late->answered == 1);
    CHECK(late->stale == 1);
    REQUIRE(popup.isOpen());
    CHECK(late->start == TextPosition{5, 7});
    CHECK(late->rows == std::vector<std::string>{"repeat", "result", "return"});
    f.key(Key::Enter);
    CHECK(f.te.document().lineText(5) == "line 5 repeat");
    f.key(Key::Z, {.ctrl = true});
    CHECK(f.te.document().lineText(5) == "line 5");
}

TEST_CASE("competing plug-ins are ordered by priority") {
    SUBCASE("signature help above pairing sees '(' first") {
        for (const int priority : {0, 10}) {
            CAPTURE(priority);
            Fixture f("x");
            auto& hint = f.card();
            f.te.addPlugin(std::make_shared<BracketPairs>());
            f.te.addPlugin(std::make_shared<SignatureHelp>(hint), priority);
            f.caret({0, 1});
            f.type("(");
            CHECK(f.te.text() == "x()");
            // At the same priority the pairer, added first, consumes '(' and the hint never sees it.
            CHECK(hint.isOpen() == (priority > 0));
        }
    }
    SUBCASE("completion above auto-indent takes Enter while open") {
        for (const int priority : {10, -10}) {
            CAPTURE(priority);
            Fixture f("void f() {");
            f.te.addPlugin(std::make_shared<AutoIndent>());
            Completing c(f, {"result"}, priority);
            f.caret({0, 10});
            f.key(Key::Enter);
            f.type("r");
            REQUIRE(c.plugin->isOpen());
            f.key(Key::Enter);
            CHECK(f.te.document().lineText(1) == (priority > 0 ? "    result" : "    r"));
            // Closed, Enter is auto-indent's in both orders.
            if (c.plugin->isOpen()) c.popup.close();
            f.key(Key::Enter);
            CHECK(f.te.document().lineCount() == (priority > 0 ? 3u : 4u));
        }
    }
}

// ---- Diagnostics ---------------------------------------------------------------------------------

TEST_CASE("diagnostics draw squiggles, gutter markers and tooltips") {
    // An LSP-like publishDiagnostics: UTF-16 positions, zero-length ranges, severities.
    struct Diagnostic {
        LspPos start, end;
        std::string severity, message;
    };
    Fixture f("int a = 1;\nx\xF0\x9F\x98\x80 = b\nreturn");
    const std::vector<Diagnostic> diags{{{1, 3}, {1, 3}, "error", "expected ';'"},
                                        {{0, 4}, {0, 5}, "warning", "unused a"},
                                        {{2, 6}, {2, 6}, "error", "missing value"}};
    const auto layer = f.te.decorationLayer("diagnostics");
    f.te.addGutter("diagnostics", 16);
    const auto pos = [&](LspPos p) { return f.te.document().fromUtf16(p.line, p.character); };
    std::vector<wb::TextDecoration> decos;
    for (const auto& d : diags) {
        decos.push_back({{pos(d.start), pos(d.end)}, d.severity, wb::DecorationKind::Squiggle, d.message});
        f.te.setGutterMarker("diagnostics", d.start.line, wb::GutterMarker{d.severity, {}, {}, d.message});
    }
    f.te.setDecorations(layer, decos);
    f.ctx.update(0);
    const auto stored = f.te.decorations(layer);
    REQUIRE(stored.size() == 3);
    CHECK(stored[0].range == TextRange{{0, 4}, {0, 5}});
    CHECK(stored[1].range == TextRange{{1, 5}, {1, 5}});
    CHECK(stored[2].range == TextRange{{2, 6}, {2, 6}});
    // Tooltips over the decorated clusters (an empty range: the cluster at its position).
    const auto spot = f.te.tooltipAt(f.at({1, 5}));
    REQUIRE(spot);
    CHECK(spot->text == "expected ';'");
    const auto warn = f.te.tooltipAt(f.at({0, 4}));
    REQUIRE(warn);
    CHECK(warn->text == "unused a");
    // Squiggles along the rows' bottoms, in the classes' colours.
    const float textX = 8 + f.te.gutterWidth();
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    const auto row = [&](std::size_t r) { return wb::Rect{textX, 6 + kLine * r + kLine / 2, 560, kLine / 2 + 2}; };
    CHECK(verticesIn(dl, kError, row(1)) > 0);
    CHECK(verticesIn(dl, kError, row(2)) > 0);
    CHECK(verticesIn(dl, kWarning, row(0)) > 0);
    CHECK(verticesIn(dl, kWarning, row(1)) == 0);
    // Gutter markers on the lines, with the messages as their tooltips.
    const auto cell = [&](std::size_t r) { return wb::Rect{8, 6 + kLine * r, 16, kLine}; };
    CHECK(verticesIn(dl, kMarkError, cell(1)) > 0);
    CHECK(verticesIn(dl, kMarkError, cell(2)) > 0);
    CHECK(verticesIn(dl, kMarkError, cell(0)) == 0);  // a warning: another class
    const auto mark = f.te.tooltipAt(cell(1).center());
    REQUIRE(mark);
    CHECK(mark->text == "expected ';'");
    // An edit after publishing moves the squiggles, their tooltips and the markers with the text
    // (a line inserted above, then a letter typed before the squiggle on its line).
    f.caret({0, 0});
    f.key(Key::Enter);
    f.caret({2, 0});
    f.type("y");
    const auto moved = f.te.decorations(layer);
    REQUIRE(moved.size() == 3);
    CHECK(moved[0].range == TextRange{{1, 4}, {1, 5}});
    CHECK(moved[1].range == TextRange{{2, 6}, {2, 6}});
    CHECK(moved[2].range == TextRange{{3, 6}, {3, 6}});
    const auto movedTip = f.te.tooltipAt(f.at({2, 6}));
    REQUIRE(movedTip);
    CHECK(movedTip->text == "expected ';'");
    CHECK_FALSE(f.te.tooltipAt(f.at({1, 6})));  // where nothing is decorated now
    REQUIRE(f.te.gutterMarker("diagnostics", 2));
    CHECK(f.te.gutterMarker("diagnostics", 2)->tooltip == "expected ';'");
    // The server answers for the new revision: the republish replaces them all.
    f.te.setDecorations(layer, {{{f.te.document().fromUtf16(2, 4), f.te.document().fromUtf16(2, 4)}, "error",
                                 wb::DecorationKind::Squiggle, "expected ';'"}});
    CHECK(f.te.decorations(layer).size() == 1);
    CHECK(f.te.decorations(layer)[0].range.start == TextPosition{2, 6});
    // A republish with nothing clears them.
    f.te.setDecorations(layer, {});
    f.te.clearGutterMarkers("diagnostics");
    CHECK_FALSE(f.te.tooltipAt(f.at({2, 6})));
    CHECK(f.te.gutterMarker("diagnostics", 2) == nullptr);
}

// ---- Hover info and signature help ----------------------------------------------------------------

TEST_CASE("hover and signature help open anchored cards") {
    std::string text;
    for (int i = 0; i < 30; ++i) text += "call value " + std::to_string(i) + "\n";
    Fixture f(text);
    auto& hover = f.card();
    std::optional<wb::Rect> hovered;
    f.te.onHoverRested([&](TextPosition at, wb::Rect r) {
        hovered = r;
        f.te.openPopupAt(hover, at);
    });
    f.te.onHoverEnded([&] { hover.close(); });
    f.move(f.at({3, 6}));
    f.ctx.update(wb::TextEdit::kHoverSeconds + 0.1);
    REQUIRE(hovered);
    REQUIRE(hover.isOpen());
    f.ctx.update(0);
    CHECK(hover.bounds().x == doctest::Approx(hovered->x));
    CHECK(hover.bounds().y == doctest::Approx(hovered->y + hovered->h + hover.gap()));
    // Moving to another cluster ends the hover: the card closes.
    f.move(f.at({5, 1}));
    CHECK_FALSE(hover.isOpen());

    auto& hint = f.card();
    auto signature = std::make_shared<SignatureHelp>(hint);
    f.te.addPlugin(signature);
    f.caret({10, 4});
    f.type("(");
    REQUIRE(hint.isOpen());
    f.ctx.update(0);
    const wb::Rect caret = *f.te.caretRect();
    CHECK(caret.x == doctest::Approx(8 + 5 * kCell));
    CHECK(hint.bounds().x == doctest::Approx(caret.x));
    CHECK(hint.bounds().y + hint.bounds().h == doctest::Approx(caret.y - hint.gap()));
    // ',' moves to the next parameter and the card follows the caret; ')' closes it.
    f.type("a");
    f.type(",");
    REQUIRE(hint.isOpen());
    CHECK(signature->parameter == 1);
    f.ctx.update(0);
    CHECK(hint.bounds().x == doctest::Approx(8 + 7 * kCell));
    f.type("b");
    f.type(")");
    CHECK_FALSE(hint.isOpen());
}

// ---- Go-to-definition -----------------------------------------------------------------------------

TEST_CASE("go-to-definition by Primary-click, F12 and the context menu") {
    std::string text = "// defs\n\nint target = 1;\n";
    for (int i = 3; i < 200; ++i) text += "    call(target);\n";
    Fixture f(text);
    const TextRange def{{2, 4}, {2, 10}};
    auto plugin = std::make_shared<GoToDefinition>(std::map<std::string, TextRange>{{"target", def}});
    f.te.addPlugin(plugin);
    f.te.onContextMenuOpening([&](wb::Menu& menu, TextPosition at) {
        if (plugin->has(f.te, at)) menu.addAction("Go to Definition", [&, at] { plugin->goTo(f.te, at); });
    });
    const auto fromUse = [&] {
        f.caret({150, 0});
        REQUIRE_FALSE(f.te.rectAt(def.start));
    };
    const auto arrived = [&] {
        CHECK(f.te.selections() == std::vector<TextSelection>{{def.start, def.end}});
        f.ctx.update(0);
        CHECK(f.te.rectAt(def.start));
    };
    SUBCASE("Primary-click") {
        fromUse();
        f.click(f.at({150, 11}), {.ctrl = true});
        arrived();
    }
    SUBCASE("F12") {
        fromUse();
        f.te.setSelection(caretAt(150, 11));
        f.key(Key::F12);
        arrived();
    }
    SUBCASE("the context menu") {
        fromUse();
        f.rightClick(f.at({150, 11}));
        wb::Menu* menu = f.te.contextMenu();
        REQUIRE(menu);
        REQUIRE(menu->isOpen());
        wb::MenuItem* item = itemNamed(*menu, "Go to Definition");
        REQUIRE(item);
        f.click(item->bounds().center());
        arrived();
    }
}

// ---- LSP document sync -----------------------------------------------------------------------------

TEST_CASE("document sync sees ranges, inserted text and UTF-16 columns") {
    Fixture f("a\xF0\x9F\x98\x80" "b\xF0\x9F\x98\x80" "c\nnext");
    wb::TextDocument& doc = f.te.document();
    std::string mirror = doc.text();  // the server's copy
    std::vector<LspChange> sent;
    std::uint64_t lastRevision = doc.revision();
    bool ordered = true;
    doc.onChanged([&](const TextChange& c) {
        // `before` is valid in the document as it was just before this change: its start is
        // unchanged, and its end follows from the removed text.
        LspChange l;
        l.start = {c.before.start.line, doc.utf16Column(c.before.start)};
        const std::size_t nl = c.removed.rfind('\n');
        l.end = nl == std::string_view::npos
                    ? LspPos{l.start.line, l.start.character + utf16Units(c.removed)}
                    : LspPos{c.before.end.line, utf16Units(c.removed.substr(nl + 1))};
        l.text = std::string(c.inserted);
        ordered = ordered && c.revision == lastRevision + 1;
        lastRevision = c.revision;
        const std::size_t b = offsetIn(mirror, l.start), e = offsetIn(mirror, l.end);
        mirror.replace(b, e - b, l.text);
        sent.push_back(std::move(l));
    });
    // Two carets after the emoji: changes come last to first, each against the text before it.
    f.caret({0, 5});
    f.te.setSelections({caretAt(0, 5), caretAt(0, 10)}, 0);
    f.type("x");
    CHECK(sent == std::vector<LspChange>{{{0, 6}, {0, 6}, "x"}, {{0, 3}, {0, 3}, "x"}});
    CHECK(mirror == doc.text());
    // Backspace at both removes "x" each.
    sent.clear();
    f.key(Key::Backspace);
    CHECK(sent == std::vector<LspChange>{{{0, 7}, {0, 8}, ""}, {{0, 3}, {0, 4}, ""}});
    CHECK(mirror == doc.text());
    // A selection over an emoji, replaced.
    sent.clear();
    f.te.setSelection({{0, 5}, {0, 10}});
    f.type("Z");
    CHECK(sent == std::vector<LspChange>{{{0, 3}, {0, 6}, "Z"}});
    CHECK(mirror == doc.text());
    // A change across lines.
    sent.clear();
    f.te.applyEdits({{{{0, 1}, {1, 2}}, "Q"}});
    CHECK(sent == std::vector<LspChange>{{{0, 1}, {1, 2}, "Q"}});
    CHECK(mirror == doc.text());
    // Undo is changes too.
    f.te.undo();
    CHECK(mirror == doc.text());
    CHECK(ordered);
}

// ---- Formatting ---------------------------------------------------------------------------------

TEST_CASE("formatting edits apply as one undo step") {
    const std::string original = "int a=1;\nint  b =2;\nreturn a+b;";
    Fixture f(original);
    wb::TextDocument& doc = f.te.document();
    // The caret before the ';' of the last line, and a selection over "b" on the second.
    f.caret({2, 10});
    f.te.setSelections({{{1, 5}, {1, 6}}, caretAt(2, 10)}, 1);
    const std::size_t steps = doc.undoCount();
    // A server's format response: several edits in UTF-16 positions against the current text.
    struct LspEdit {
        LspPos start, end;
        std::string text;
    };
    const std::vector<LspEdit> response{{{0, 5}, {0, 6}, " = "}, {{1, 3}, {1, 5}, " "}, {{1, 8}, {1, 8}, " "},
                                        {{2, 8}, {2, 9}, " + "}};
    std::vector<wb::TextReplace> edits;
    for (const auto& e : response)
        edits.push_back({{doc.fromUtf16(e.start.line, e.start.character), doc.fromUtf16(e.end.line, e.end.character)},
                         e.text});
    f.te.applyEdits(std::move(edits));
    CHECK(f.te.text() == "int a = 1;\nint b = 2;\nreturn a + b;");
    CHECK(doc.undoCount() == steps + 1);
    // The selections moved with their text.
    const std::vector<TextSelection> formatted{{{1, 4}, {1, 5}}, caretAt(2, 12)};
    CHECK(f.te.selections() == formatted);
    CHECK(f.te.primary() == 1);
    f.te.undo();
    CHECK(f.te.text() == original);
    CHECK(f.te.selections() == std::vector<TextSelection>{{{1, 5}, {1, 6}}, caretAt(2, 10)});
    f.te.redo();
    CHECK(f.te.text() == "int a = 1;\nint b = 2;\nreturn a + b;");
    CHECK(f.te.selections() == formatted);
}

// ---- Semantic tokens -----------------------------------------------------------------------------

TEST_CASE("semantic tokens override lexer colours through a higher layer") {
    Fixture f("int x return 7");
    ToyHighlighter lexer(f.te);
    const auto semantic = f.te.spanLayer("semantic", 10);
    const std::uint16_t macro = f.te.spanClass("sem-macro");
    f.ctx.update(0);
    const auto colorAt = [&](const wb::DrawList& dl, std::size_t col) {
        return glyphColorAt(dl, 8 + kCell * static_cast<float>(col), 6);
    };
    const wb::DrawList& before = f.ctx.paintWindow(f.win);
    CHECK(colorAt(before, 0) == kKeyword.packABGR());
    CHECK(colorAt(before, 6) == kKeyword.packABGR());
    CHECK(colorAt(before, 13) == kNumber.packABGR());
    // The server says "return" is a macro here: its colour wins over the lexer's.
    const TextSpan token{6, 12, macro};
    f.te.setLineSpans(semantic, 0, std::span<const TextSpan>(&token, 1));
    f.ctx.update(0);
    const wb::DrawList& after = f.ctx.paintWindow(f.win);
    CHECK(colorAt(after, 0) == kKeyword.packABGR());
    CHECK(colorAt(after, 6) == kSemantic.packABGR());
    CHECK(colorAt(after, 11) == kSemantic.packABGR());
    CHECK(colorAt(after, 13) == kNumber.packABGR());
    // The lexer re-pushing its layer (after an edit) does not undo the override.
    f.caret({0, 14});
    f.type("8");
    const wb::DrawList& typed = f.ctx.paintWindow(f.win);
    CHECK(colorAt(typed, 6) == kSemantic.packABGR());
    CHECK(colorAt(typed, 14) == kNumber.packABGR());
}

// ---- Folding ranges by indentation ---------------------------------------------------------------

TEST_CASE("indentation folding regions refresh after edits") {
    Fixture f("void f() {\n    a();\n    b();\n}\nvoid g() {\n    c();\n}");
    // The host recomputes the regions once per update after changes (O(lines)).
    wb::TimerId pending = wb::TimerId::Invalid;
    const auto refresh = [&] { f.te.setFoldRegions(wb::indentFoldRegions(f.te.document())); };
    f.te.document().onChanged([&](const TextChange&) {
        if (pending == wb::TimerId::Invalid)
            pending = f.ctx.addTimer(0, [&] {
                pending = wb::TimerId::Invalid;
                refresh();
            });
    });
    refresh();
    using R = wb::FoldRegion;
    const auto regions = [&] {
        const auto r = f.te.foldRegions();
        return std::vector<R>(r.begin(), r.end());
    };
    CHECK(regions() == std::vector<R>{{0, 2}, {4, 5}});
    CHECK(f.te.fold(0));
    CHECK(f.te.isLineHidden(1));
    // A new nested block inside g.
    f.caret({5, 8});
    f.te.typeText("\n    if (x) {\n        e();\n    }");
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(regions() == std::vector<R>{{0, 2}, {4, 8}, {6, 7}});
    CHECK(f.te.isFolded(0));
    // A line inserted above by code: the regions move at once, and the refresh agrees.
    f.te.document().replace({{0, 0}, {0, 0}}, "// top\n");
    CHECK(regions() == std::vector<R>{{1, 3}, {5, 9}, {7, 8}});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(regions() == std::vector<R>{{1, 3}, {5, 9}, {7, 8}});
    CHECK(f.te.isFolded(1));
    CHECK(f.te.isLineHidden(2));
    // Removing a line's indentation moves the region to where the indentation now starts.
    f.te.document().replace({{6, 0}, {6, 4}}, "");
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(regions() == std::vector<R>{{1, 3}, {6, 9}, {7, 8}});
}

// ---- Bracket-match highlights ----------------------------------------------------------------------

TEST_CASE("bracket-match highlights follow the caret through selectionChanged") {
    // A plug-in boxes the bracket after the caret and its partner (one line, for the toy).
    class BracketMatch final : public wb::TextEditPlugin {
    public:
        explicit BracketMatch(wb::DecorationLayerId layer) : layer_(layer) {}
        void selectionChanged(wb::TextEdit& te) override {
            const TextPosition c = te.caret();
            const std::string s = te.document().lineText(c.line);
            std::vector<wb::TextDecoration> boxes;
            if (c.column < s.size() && (s[c.column] == '(' || s[c.column] == ')')) {
                const bool open = s[c.column] == '(';
                int depth = 0;
                for (std::size_t i = c.column; i < s.size(); open ? ++i : --i) {
                    depth += s[i] == '(' ? 1 : s[i] == ')' ? -1 : 0;
                    if (depth == 0) {
                        for (std::size_t at : {c.column, i})
                            boxes.push_back({{{c.line, at}, {c.line, at + 1}}, "bracket", wb::DecorationKind::Box, {}});
                        break;
                    }
                    if (i == 0) break;
                }
            }
            te.setDecorations(layer_, std::move(boxes));
        }

    private:
        wb::DecorationLayerId layer_;
    };
    Fixture f("f(a, (b), c)");
    const auto layer = f.te.decorationLayer("brackets");
    f.te.addPlugin(std::make_shared<BracketMatch>(layer));
    const auto boxed = [&] {
        std::vector<std::size_t> cols;
        for (const auto& d : f.te.decorations(layer)) cols.push_back(d.range.start.column);
        return cols;
    };
    f.caret({0, 0});
    f.key(Key::Right);
    CHECK(boxed() == std::vector<std::size_t>{1, 11});
    const wb::Rect open = *f.te.rectAt({0, 5});
    f.click({open.x + 1, open.y + open.h / 2});
    REQUIRE(f.te.caret() == TextPosition{0, 5});
    CHECK(boxed() == std::vector<std::size_t>{5, 7});
    f.key(Key::Right);
    f.key(Key::Right);
    CHECK(boxed() == std::vector<std::size_t>{5, 7});  // the caret before ')' at 7: its partner at 5
    f.key(Key::Left);
    CHECK(boxed().empty());
}
