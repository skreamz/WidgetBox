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
// from public headers only, as 2f will (test_support.hpp is included for FakePlatform alone, P13).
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

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

// ---- a toy C-like lexer: one state bit (inside a /* */ comment) ----------------------------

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

// Lexes one line starting inside a comment or not; returns whether its end is inside one.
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

// An incremental highlighter over a TextEdit's public hooks (the 2f "Highlighters" row):
// - per line, the lexer state it was lexed with and the state at its end, shifted through the
//   document's changed (before/after give the first line and the line delta);
// - lines [0, valid_) are lexed from the right state; a lexed line after them is still right when
//   the state it was lexed with equals the previous line's end state (no lexing needed);
// - changed re-lexes synchronously (P12) from the change's first line until a line's entering
//   state matches the one it was lexed with, or until the view's end; the rest goes to the idle
//   timer (a 0-delay Context timer, kIdleLines lexed per update);
// - visibleLinesChanged lexes up to the view's end first; the document's reset starts over.
class ToyHighlighter {
public:
    static constexpr std::size_t kIdleLines = 1000;

    explicit ToyHighlighter(wb::TextEdit& te, int priority = 0) : te_(te) {
        k_ = {te.spanClass("keyword"), te.spanClass("number"), te.spanClass("string"), te.spanClass("comment")};
        layer_ = te.spanLayer("lexer", priority);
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
    // Lines lexed so far (each lexLine call), for counted tests.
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
    // Makes [0, end) right.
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
        if (valid_ <= first) {  // outside what is lexed: the idle timer gets to it
            schedule();
            return;
        }
        // The lines that were right after the change stay right (shifted).
        const std::size_t wasValid =
            std::min(n, valid_ > first + removed ? valid_ - removed + added : first + added + 1);
        valid_ = first;
        const std::size_t viewEnd = te_.visibleLines().second;
        for (std::size_t line = first; line < n;) {
            lexOne(line);
            valid_ = ++line;
            if (line >= n || line <= first + added) continue;
            if (consistent(line)) {  // the state matches: the rest is as it was
                valid_ = std::max(line, wasValid);
                break;
            }
            if (line >= viewEnd) break;  // outside the view: later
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

    wb::TextEdit& te_;
    ToyClasses k_;
    wb::SpanLayerId layer_ = 0;
    std::vector<Line> lines_;
    std::size_t valid_ = 0;
    wb::TimerId timer_ = wb::TimerId::Invalid;
    std::string text_;
    std::vector<TextSpan> spans_;
    wb::ScopedConnection changed_, reset_, visible_;
};

// Whether the lexer layer's spans on [first, last) are those of a full lex from the top.
bool spansRight(const wb::TextEdit& te, const ToyHighlighter& h, std::size_t first, std::size_t last) {
    bool in = false;
    std::vector<TextSpan> want;
    for (std::size_t line = 0; line < last && line < te.document().lineCount(); ++line) {
        in = lexLine(te.document().lineText(line), in, h.classes(), want);
        if (line < first) continue;
        const auto got = te.lineSpans(h.layer(), line);
        if (!std::equal(got.begin(), got.end(), want.begin(), want.end())) return false;
    }
    return true;
}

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

// The identifier around p on its line ([start, end) columns; empty when none).
std::pair<std::size_t, std::size_t> wordAround(const wb::TextDocument& doc, TextPosition p) {
    const std::string s = doc.lineText(p.line);
    std::size_t b = std::min(p.column, s.size()), e = b;
    while (b > 0 && isIdent(s[b - 1])) --b;
    while (e < s.size() && isIdent(s[e])) ++e;
    return {b, e};
}

// ---- the completion list (P13): a ListView that never takes focus ---------------------------

class CompletionList final : public wb::ListView {
public:
    bool focusable() const override { return false; }
    bool focusOnPress() const override { return false; }
};

// A completion plug-in: typing an identifier opens the list at the word's start (openPopupAt),
// Up/Down/PageUp/PageDown move its highlight and Enter/Tab accept (keyDown routing while open),
// Escape closes it through the popup's dismissal, moving the caret off the word closes it.
// Positions inside a comment span of `commentLayer` offer nothing.
class Completion final : public wb::TextEditPlugin {
public:
    Completion(wb::Popup& popup, CompletionList& list, std::vector<std::string> words)
        : popup_(popup), list_(list), words_(std::move(words)) {
        list_.setModel(model_);
    }
    void skipComments(wb::SpanLayerId layer, std::uint16_t comment) {
        commentLayer_ = layer;
        comment_ = comment;
    }
    bool isOpen() const { return popup_.isOpen(); }
    TextPosition start() const { return start_; }
    std::vector<std::string> shown() const { return shown_; }

    bool keyDown(wb::TextEdit& te, const wb::KeyEvent& k) override {
        if (!popup_.isOpen() || k.mods.ctrl || k.mods.alt || k.mods.super) return false;
        switch (k.key) {
            case Key::Down: return highlight(1);
            case Key::Up: return highlight(-1);
            case Key::PageDown: return highlight(4);
            case Key::PageUp: return highlight(-4);
            case Key::Enter:
            case Key::Tab: accept(te); return true;
            default: return false;
        }
    }
    bool textInput(wb::TextEdit&, std::string_view) override {
        typed_ = true;
        return false;
    }
    void edited(wb::TextEdit& te) override {
        if (typed_ || popup_.isOpen()) refresh(te);
        typed_ = false;
    }
    void selectionChanged(wb::TextEdit& te) override {
        if (!popup_.isOpen()) return;
        const TextPosition c = te.caret();
        if (c.line != start_.line || c.column < start_.column ||
            wordAround(te.document(), c).first != start_.column)
            popup_.close();
    }

private:
    bool highlight(int by) {
        const auto n = static_cast<long>(shown_.size());
        if (n == 0) return false;
        const long cur = static_cast<long>(list_.currentIndex().value_or(0));
        const long to = std::clamp(cur + by, 0L, n - 1);
        select(static_cast<std::size_t>(to));
        return true;
    }
    void select(std::size_t row) {
        list_.setCurrent(row);
        wb::ItemSelection s;
        s.add(row, row);
        list_.setSelection(std::move(s));
        list_.scrollToIndex(row);
    }
    bool inComment(const wb::TextEdit& te, TextPosition p) const {
        if (!comment_ || p.column == 0) return false;
        for (const TextSpan& s : te.lineSpans(commentLayer_, p.line))
            if (s.cls == comment_ && s.begin < p.column && p.column <= s.end) return true;
        return false;
    }
    void refresh(wb::TextEdit& te) {
        const TextPosition c = te.caret();
        if (!te.selections()[te.primary()].empty() || inComment(te, c)) return close();
        const std::string line = te.document().lineText(c.line);
        std::size_t ws = c.column;
        while (ws > 0 && isIdent(line[ws - 1])) --ws;
        const std::string prefix = line.substr(ws, c.column - ws);
        if (prefix.empty() || !isIdentStart(prefix[0])) return close();
        std::vector<std::string> matches;
        for (const std::string& w : words_)
            if (w.size() > prefix.size() && w.starts_with(prefix)) matches.push_back(w);
        if (matches.empty()) return close();
        if (matches != shown_) {
            shown_ = matches;
            model_->setRows(matches);
            select(0);
        }
        const TextPosition at{c.line, ws};
        if (!popup_.isOpen() || at != start_) te.openPopupAt(popup_, at);
        start_ = at;
    }
    void close() {
        if (popup_.isOpen()) popup_.close();
    }
    void accept(wb::TextEdit& te) {
        const std::size_t row = list_.currentIndex().value_or(0);
        const std::string word = shown_.at(row);
        const TextPosition c = te.caret();
        const TextPosition end{start_.line, start_.column + word.size()};
        // Typing: the accept joins the typing run it completes (one undo step with it).
        te.applyEdits({{{start_, c}, word}}, {caretAt(end.line, end.column)}, wb::EditMerge::Typing);
        close();
    }

    wb::Popup& popup_;
    CompletionList& list_;
    std::vector<std::string> words_, shown_;
    std::shared_ptr<wb::StringListModel> model_ = std::make_shared<wb::StringListModel>();
    TextPosition start_;
    bool typed_ = false;
    wb::SpanLayerId commentLayer_ = 0;
    std::uint16_t comment_ = 0;
};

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

// Signature help: a '(' opens the hint card above the caret after it is inserted.
class SignatureHelp final : public wb::TextEditPlugin {
public:
    explicit SignatureHelp(wb::Popup& card) : card_(card) {}
    bool textInput(wb::TextEdit&, std::string_view text) override {
        pending_ = text == "(" || text == ",";
        return false;
    }
    void edited(wb::TextEdit& te) override {
        if (std::exchange(pending_, false)) te.openPopupAt(card_, te.caret(), wb::Placement::Above);
    }

private:
    wb::Popup& card_;
    bool pending_ = false;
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

TEST_CASE("a completion list opens at the word start and takes its keys") {
    std::string text;
    for (int i = 0; i < 60; ++i) text += "line " + std::to_string(i) + "\n";
    Fixture f(text);
    auto& popup = f.win.overlay().add<wb::Popup>();
    popup.setPassThrough(&f.te);
    auto& list = popup.add<CompletionList>();
    list.layout().preferred = wb::Size{160, 80};
    auto plugin = std::make_shared<Completion>(popup, list, std::vector<std::string>{"repeat", "result", "return"});
    f.te.addPlugin(plugin);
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
    // A press on the list neither takes the focus nor closes it.
    f.click({popup.bounds().x + 20, popup.bounds().y + 2});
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
    // A republish replaces them.
    f.te.setDecorations(layer, {});
    f.te.clearGutterMarkers("diagnostics");
    CHECK_FALSE(f.te.tooltipAt(f.at({1, 5})));
    CHECK(f.te.gutterMarker("diagnostics", 1) == nullptr);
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
    f.te.addPlugin(std::make_shared<SignatureHelp>(hint));
    f.caret({10, 4});
    f.type("(");
    REQUIRE(hint.isOpen());
    f.ctx.update(0);
    const wb::Rect caret = *f.te.caretRect();
    CHECK(caret.x == doctest::Approx(8 + 5 * kCell));
    CHECK(hint.bounds().x == doctest::Approx(caret.x));
    CHECK(hint.bounds().y + hint.bounds().h == doctest::Approx(caret.y - hint.gap()));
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
    f.caret({2, 0});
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
    f.te.undo();
    CHECK(f.te.text() == original);
    f.te.redo();
    CHECK(f.te.text() == "int a = 1;\nint b = 2;\nreturn a + b;");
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
