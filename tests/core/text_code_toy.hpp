#pragma once
// The toy code module of the 2f contract (test_text_code_contract.cpp) and of the hooks-loaded
// budgets (test_text_hooks_perf.cpp): a C-like lexer, an incremental highlighter and a completion
// plug-in, built over TextEdit's public hooks only, as widgetbox::code will be (P13 as amended:
// public headers only; the contract's include check covers this file).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"

namespace toy {

// ---- the lexer ---------------------------------------------------------------------------------

struct Classes {
    std::uint16_t keyword = 0, number = 0, string = 0, comment = 0;
};

// The lexer's state at a line's start or end: outside anything, inside a /* */ comment, or inside
// a `backtick` string (which may span lines).
enum class State : std::uint8_t { Code, Comment, String };

inline bool isIdentStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline bool isIdent(char c) { return isIdentStart(c) || isDigit(c); }
inline bool isKeyword(std::string_view w) {
    for (std::string_view k : {"if", "else", "while", "for", "return", "int", "void", "struct"})
        if (w == k) return true;
    return false;
}

// Lexes one line from `state` into spans (keyword, number, "string", `string`, // and /* */
// comments); returns the state at its end.
inline State lexLine(std::string_view s, State state, const Classes& k, std::vector<wb::TextSpan>& out) {
    out.clear();
    const auto span = [&](std::size_t b, std::size_t e, std::uint16_t cls) {
        if (e > b) out.push_back({static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(e), cls});
    };
    // Continues a comment or a backtick string from `from`; returns where it ends (npos: the line's end).
    const auto closeAt = [&](std::size_t from, State st) {
        const std::size_t close = st == State::Comment ? s.find("*/", from) : s.find('`', from);
        return close == std::string_view::npos ? close : close + (st == State::Comment ? 2 : 1);
    };
    std::size_t i = 0;
    if (state != State::Code) {
        const std::size_t e = closeAt(0, state);
        span(0, e == std::string_view::npos ? s.size() : e, state == State::Comment ? k.comment : k.string);
        if (e == std::string_view::npos) return state;
        i = e;
    }
    while (i < s.size()) {
        const char c = s[i];
        const bool block = c == '/' && i + 1 < s.size() && s[i + 1] == '*';
        if (block || c == '`') {
            const State st = block ? State::Comment : State::String;
            const std::size_t e = closeAt(i + (block ? 2 : 1), st);
            span(i, e == std::string_view::npos ? s.size() : e, block ? k.comment : k.string);
            if (e == std::string_view::npos) return st;
            i = e;
        } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            span(i, s.size(), k.comment);
            return State::Code;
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
    return State::Code;
}

// 20-line blocks: "if (nI > 0) {", 18 indented statements, "}". No "/*", "*/" or backtick.
inline std::string codeLines(std::size_t n) {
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

// The identifier around p on its line ([start, end) columns; empty when none).
inline std::pair<std::size_t, std::size_t> wordAround(const wb::TextDocument& doc, wb::TextPosition p) {
    const std::string s = doc.lineText(p.line);
    std::size_t b = std::min(p.column, s.size()), e = b;
    while (b > 0 && isIdent(s[b - 1])) --b;
    while (e < s.size() && isIdent(s[e])) ++e;
    return {b, e};
}

// ---- the incremental highlighter (the 2f "Highlighters" row) ------------------------------------
//
// - Per line, the state it was lexed with and the state at its end, shifted through the
//   document's changed (before/after give the first line and the line delta).
// - Lines [0, valid_) are right; a lexed line after them is still right, without lexing, while the
//   state it was lexed with equals the previous line's end state.
// - changed re-lexes synchronously (P12) from the change's first line until a line's entering
//   state matches the one it was lexed with, or to the view's end; the rest is the idle timer's.
// - visibleLinesChanged lexes up to the view's end at once when that is at most kSyncLines away
//   (scrolling near what is lexed); farther (a jump) it leaves the lines to the idle timer, a
//   0-delay Context timer lexing kIdleLines per update, so without edits no update lexes more than
//   kIdleLines + kSyncLines lines and the shown lines get their spans in a later frame.
// - The document's reset starts over.
class Highlighter {
public:
    static constexpr std::size_t kIdleLines = 1000, kSyncLines = 200;

    explicit Highlighter(wb::TextEdit& te, int priority = 0) : te_(te) {
        k_ = {te.spanClass("keyword"), te.spanClass("number"), te.spanClass("string"), te.spanClass("comment")};
        layer_ = te.spanLayer("lexer", priority);
        changed_ = te.document().changed.connect([this](const wb::TextChange& c) { onChanged(c); });
        reset_ = te.document().reset.connect([this] { onReset(); });
        visible_ = te.visibleLinesChanged.connect([this](std::size_t, std::size_t last) { showLines(last); });
        onReset();
    }
    ~Highlighter() {
        if (timer_ != wb::TimerId::Invalid)
            if (wb::Context* c = te_.context()) c->cancelTimer(timer_);
    }
    Highlighter(const Highlighter&) = delete;
    Highlighter& operator=(const Highlighter&) = delete;

    const Classes& classes() const { return k_; }
    wb::SpanLayerId layer() const { return layer_; }
    bool complete() const { return valid_ >= lines_.size(); }
    // Lines lexed so far (each lexLine call), for counted tests.
    std::uint64_t linesLexed = 0;

private:
    struct Line {
        bool lexed = false;
        State in = State::Code, out = State::Code;
    };

    State entering(std::size_t line) const { return line > 0 ? lines_[line - 1].out : State::Code; }
    bool consistent(std::size_t line) const { return lines_[line].lexed && lines_[line].in == entering(line); }
    void lexOne(std::size_t line) {
        const State in = entering(line);
        te_.document().lineText(line, text_);
        const State out = lexLine(text_, in, k_, spans_);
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
    void showLines(std::size_t last) {
        if (last <= valid_ + kSyncLines) lexTo(last);
        schedule();
    }
    void onReset() {
        lines_.assign(te_.document().lineCount(), Line{});
        valid_ = 0;
        showLines(te_.visibleLines().second);
    }
    void onChanged(const wb::TextChange& c) {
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
    Classes k_;
    wb::SpanLayerId layer_ = wb::SpanLayerId::Invalid;
    std::vector<Line> lines_;
    std::size_t valid_ = 0;
    wb::TimerId timer_ = wb::TimerId::Invalid;
    std::string text_;
    std::vector<wb::TextSpan> spans_;
    wb::ScopedConnection changed_, reset_, visible_;
};

// Whether the highlighter's spans on [first, last) are those of a full lex from the top.
inline bool spansRight(const wb::TextEdit& te, const Highlighter& h, std::size_t first, std::size_t last) {
    State st = State::Code;
    std::vector<wb::TextSpan> want;
    for (std::size_t line = 0; line < last && line < te.document().lineCount(); ++line) {
        st = lexLine(te.document().lineText(line), st, h.classes(), want);
        if (line < first) continue;
        const auto got = te.lineSpans(h.layer(), line);
        if (!std::equal(got.begin(), got.end(), want.begin(), want.end())) return false;
    }
    return true;
}

// ---- the completion list (P13): a ListView that never takes focus --------------------------------

class CompletionList final : public wb::ListView {
public:
    bool focusable() const override { return false; }
    bool focusOnPress() const override { return false; }
};

// A completion plug-in over a fixed word list:
// - typing an identifier opens the list at the word's start (openPopupAt), filtered by the prefix;
// - while it is open, Up/Down/PageUp/PageDown move its highlight and Enter/Tab accept (keyDown
//   routing); Escape closes it through the popup's dismissal; a press on a row highlights it and a
//   double click (the list's activated) accepts it;
// - the accept replaces the prefix at every caret with EditMerge::Typing, so it is one undo step
//   with the typing it completes (also from activated, outside the TextEdit's input events);
// - moving the primary caret off the word, or the TextEdit losing the focus, closes it;
// - with skipComments, positions inside a comment span offer nothing.
// The popup and the TextEdit may be destroyed in either order (a window's teardown blurs the
// TextEdit after its overlay is gone): the plug-in forgets each on its destroyed.
class Completion final : public wb::TextEditPlugin {
public:
    Completion(wb::Popup& popup, CompletionList& list, std::vector<std::string> words)
        : popup_(&popup), list_(list), words_(std::move(words)) {
        list_.setModel(model_);
        activated_ = list_.activated.connect([this](wb::ItemKey key) {
            if (te_ && isOpen()) accept(*te_, static_cast<std::size_t>(key));
        });
        popupGone_ = popup.destroyed.connect([this] { popup_ = nullptr; });
    }
    void skipComments(wb::SpanLayerId layer, std::uint16_t comment) {
        commentLayer_ = layer;
        comment_ = comment;
    }
    bool isOpen() const { return popup_ && popup_->isOpen(); }
    wb::TextPosition start() const { return start_; }
    const std::vector<std::string>& shown() const { return shown_; }
    // refresh calls, for counted tests.
    std::uint64_t refreshes = 0;

    void attached(wb::TextEdit& te) override {
        te_ = &te;
        blurred_ = te.blurred.connect([this] { close(); });
        gone_ = te.destroyed.connect([this] {
            te_ = nullptr;
            blurred_.disconnect();
        });
    }
    void detached(wb::TextEdit&) override {
        te_ = nullptr;
        blurred_.disconnect();
        gone_.disconnect();
    }
    bool keyDown(wb::TextEdit& te, const wb::KeyEvent& k) override {
        if (!isOpen() || k.mods.ctrl || k.mods.alt || k.mods.super || k.mods.shift) return false;
        switch (k.key) {
            case wb::Key::Down: return highlight(1);
            case wb::Key::Up: return highlight(-1);
            case wb::Key::PageDown: return highlight(kPage);
            case wb::Key::PageUp: return highlight(-kPage);
            case wb::Key::Enter:
            case wb::Key::Tab: accept(te, list_.currentIndex().value_or(0)); return true;
            default: return false;
        }
    }
    bool textInput(wb::TextEdit&, std::string_view) override {
        typed_ = true;
        return false;
    }
    void edited(wb::TextEdit& te) override {
        if (typed_ || isOpen()) refresh(te);
        typed_ = false;
    }
    void selectionChanged(wb::TextEdit& te) override {
        if (!isOpen()) return;
        const wb::TextPosition c = te.caret();
        if (c.line != start_.line || c.column < start_.column || wordAround(te.document(), c).first != start_.column)
            close();
    }

    static constexpr long kPage = 4;

private:
    bool highlight(long by) {
        const auto n = static_cast<long>(shown_.size());
        if (n == 0) return false;
        const long cur = static_cast<long>(list_.currentIndex().value_or(0));
        select(static_cast<std::size_t>(std::clamp(cur + by, 0L, n - 1)));
        return true;
    }
    void select(std::size_t row) {
        list_.setCurrent(row);
        wb::ItemSelection s;
        s.add(row, row);
        list_.setSelection(std::move(s));
        list_.scrollToIndex(row);
    }
    bool inComment(const wb::TextEdit& te, wb::TextPosition p) const {
        if (!comment_ || p.column == 0) return false;
        for (const wb::TextSpan& s : te.lineSpans(commentLayer_, p.line))
            if (s.cls == comment_ && s.begin < p.column && p.column <= s.end) return true;
        return false;
    }
    void refresh(wb::TextEdit& te) {
        ++refreshes;
        const wb::TextPosition c = te.caret();
        if (!te.selections()[te.primary()].empty() || inComment(te, c)) return close();
        // The caret's line up to the caret only.
        const std::string line = te.document().text({{c.line, 0}, c});
        std::size_t ws = line.size();
        while (ws > 0 && isIdent(line[ws - 1])) --ws;
        const std::string prefix = line.substr(ws);
        if (prefix.empty() || !isIdentStart(prefix[0])) return close();
        std::vector<std::string> matches;
        for (const std::string& w : words_)
            if (w.size() > prefix.size() && w.starts_with(prefix)) matches.push_back(w);
        if (matches.empty() || !popup_) return close();
        if (matches != shown_) {
            shown_ = std::move(matches);
            model_->setRows(shown_);
            select(0);
        }
        const wb::TextPosition at{c.line, ws};
        if (!popup_->isOpen() || at != start_) te.openPopupAt(*popup_, at);
        start_ = at;
    }
    void close() {
        if (isOpen()) popup_->close();
    }
    // Replaces each caret's identifier prefix with the row's word, the carets after the words.
    void accept(wb::TextEdit& te, std::size_t row) {
        if (row >= shown_.size()) return;
        const std::string word = shown_[row];
        std::vector<wb::TextReplace> edits;
        std::vector<wb::TextSelection> after;
        std::size_t lastLine = SIZE_MAX;
        long shift = 0;  // what the earlier edits on the same line added
        for (const wb::TextSelection& s : te.selections()) {
            const wb::TextPosition c = s.caret;
            const std::size_t ws = wordAround(te.document(), c).first;
            if (c.line != lastLine) shift = 0;
            lastLine = c.line;
            edits.push_back({{{c.line, ws}, c}, word});
            const auto end = static_cast<std::size_t>(static_cast<long>(ws + word.size()) + shift);
            after.push_back({{c.line, end}, {c.line, end}});
            shift += static_cast<long>(word.size()) - static_cast<long>(c.column - ws);
        }
        close();
        te.applyEdits(std::move(edits), std::move(after), wb::EditMerge::Typing);
    }

    wb::Popup* popup_;
    CompletionList& list_;  // inside the popup: used only while popup_ is set
    std::vector<std::string> words_, shown_;
    std::shared_ptr<wb::StringListModel> model_ = std::make_shared<wb::StringListModel>();
    wb::TextPosition start_;
    bool typed_ = false;
    wb::SpanLayerId commentLayer_ = wb::SpanLayerId::Invalid;
    std::uint16_t comment_ = 0;
    wb::TextEdit* te_ = nullptr;
    wb::ScopedConnection activated_, popupGone_, blurred_, gone_;
};

}  // namespace toy
