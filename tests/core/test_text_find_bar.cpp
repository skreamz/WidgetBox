#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/text_search.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the text box starts at {8, 6}.

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::TextEdit;
using wb::TextPosition;
using wb::TextRange;
using wb::TextSelection;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kX = 8;
constexpr float kY = 6;

wb::Modifiers ctrl() { return {.ctrl = true}; }
wb::Modifiers shift() { return {.shift = true}; }
wb::Modifiers alt() { return {.alt = true}; }
wb::Modifiers ctrlAlt() { return {.ctrl = true, .alt = true}; }

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }
TextRange range(std::size_t line, std::size_t a, std::size_t b) { return {{line, a}, {line, b}}; }

// A TextEdit stretched over a 600 x 400 window, focused.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col = win.root().add<wb::Column>();
    TextEdit& te = col.add<TextEdit>();
    int edits = 0;
    int selectionChanges = 0;

    explicit Fixture(std::string_view text = {}) : win(ctx.createWindow({.size{600, 400}})) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.layout().stretch = 1;
        te.onEdited([this] { ++edits; });
        te.onSelectionChanged([this] { ++selectionChanges; });
        ctx.update(0);
        te.focus();
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void click(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0, 0, 1, {}});
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 0, 0, 1, {}});
        ctx.update(0);
    }
    // Lets the debounce pass and runs one search slice per update until the search is done.
    void settle() {
        ctx.update(TextEdit::kFindDebounceSeconds);
        for (int i = 0; i < 1000 && !te.searchComplete(); ++i) ctx.update(0);
    }
    wb::TextFindBar& bar() {
        REQUIRE(te.findBar());
        return *te.findBar();
    }
    std::string status() { return bar().status().text(); }
};

std::string lines(int n, const std::function<std::string(int)>& line) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += line(i);
    }
    return s;
}

// The descendants of w with typeName `type`, in tree order.
void collect(wb::Widget& w, std::string_view type, std::vector<wb::Widget*>& out) {
    for (const auto& c : w.children()) {
        if (c->typeName() == type) out.push_back(c.get());
        collect(*c, type, out);
    }
}

std::vector<wb::Widget*> toggles(Fixture& f) {
    std::vector<wb::Widget*> out;
    collect(f.bar(), "FindToggle", out);
    return out;
}

wb::Vec2 centre(const wb::Widget& w) {
    const wb::Rect b = w.bounds();
    return {b.x + b.w / 2, b.y + b.h / 2};
}

bool checked(const wb::Widget& w) { return w.state().has(wb::WidgetState::Checked); }

// Whether any of w shows (it and its ancestors visible, not clipped away).
bool shows(const wb::Widget& w) {
    const wb::Rect r = w.visibleBounds();
    return r.w > 0 && r.h > 0;
}

// Solid axis-aligned rects of colour c in the draw list (Painter::fillRect's two triangles), with
// the index of their first vertex in the list.
struct Fill {
    wb::Rect r;
    std::size_t at;
};
std::vector<Fill> fills(const wb::DrawList& dl, wb::Color col) {
    std::vector<Fill> out;
    const std::uint32_t packed = col.packABGR();
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 3) {
            const auto& a = dl.vertices[dl.indices[i]];
            const auto& b = dl.vertices[dl.indices[i + 1]];
            const auto& c = dl.vertices[dl.indices[i + 2]];
            if (a.color != packed || b.color != packed || c.color != packed) continue;
            if (a.pos.y != b.pos.y || b.pos.x != c.pos.x || !(b.pos.x > a.pos.x) || !(c.pos.y > b.pos.y))
                continue;
            out.push_back({{a.pos.x, a.pos.y, b.pos.x - a.pos.x, c.pos.y - b.pos.y}, i});
        }
    }
    return out;
}

wb::Color withAlpha(wb::Color c, std::uint8_t a) {
    c.a = a;
    return c;
}

}  // namespace

TEST_CASE("Primary+F opens the bar with the selected text and focuses the find field") {
    Fixture f("alpha beta\ngamma beta");
    CHECK(f.te.findBar() == nullptr);
    CHECK_FALSE(f.te.findOpen());
    f.te.setSelection({{0, 6}, {0, 10}});
    f.key(Key::F, ctrl());
    REQUIRE(f.te.findOpen());
    CHECK(f.bar().typeName() == "TextFindBar");
    CHECK(f.bar().parent() == &f.te);
    CHECK(f.bar().findField().text() == "beta");
    CHECK(f.bar().findField().hasFocus());
    CHECK(f.bar().findField().selectedText() == "beta");
    CHECK(f.bar().findField().placeholder() == "Find");
    CHECK(f.bar().replaceField().placeholder() == "Replace");
    CHECK_FALSE(f.bar().replaceShown());
    CHECK_FALSE(shows(f.bar().replaceField()));
    f.settle();
    CHECK(f.te.searchMatches() == std::vector<TextRange>{range(0, 6, 10), range(1, 6, 10)});
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{0});
    CHECK(f.status() == "1 of 2");
    CHECK(f.edits == 0);
    // A selection over two lines keeps the find text; Primary+H shows the replace row.
    f.te.focus();
    f.te.setSelection({{0, 1}, {1, 2}});
    f.key(Key::H, ctrl());
    CHECK(f.bar().findField().text() == "beta");
    CHECK(f.bar().replaceShown());
    CHECK(shows(f.bar().replaceField()));
    CHECK(f.bar().findField().hasFocus());
}

TEST_CASE("typing in the find field highlights every match and shows the count") {
    Fixture f("one two one\nthree one");
    const auto& p = f.te.theme().tokens().palette;
    const wb::Color match = withAlpha(p.primary, 0x33), current = withAlpha(p.warning, 0x66),
                    selection = withAlpha(p.primary, 0x66);
    f.te.setSelection(caretAt(0, 5));
    f.key(Key::F, ctrl());
    f.type("one");
    // Debounced: nothing is searched until the edits pause.
    CHECK(f.te.searchMatches().empty());
    CHECK(f.te.stats().linesSearched == 0);
    f.settle();
    CHECK(f.te.searchMatches().size() == 3);
    CHECK(f.status() == "3 results");
    auto dl = f.ctx.paintWindow(f.win);
    auto ms = fills(dl, match);
    REQUIRE(ms.size() == 3);
    CHECK(ms[0].r.x == doctest::Approx(kX));
    CHECK(ms[0].r.y == doctest::Approx(kY));
    CHECK(ms[0].r.w == doctest::Approx(3 * kCell));
    CHECK(ms[0].r.h == doctest::Approx(kLine));
    CHECK(ms[1].r.x == doctest::Approx(kX + 8 * kCell));
    CHECK(ms[2].r.x == doctest::Approx(kX + 6 * kCell));
    CHECK(ms[2].r.y == doctest::Approx(kY + kLine));
    CHECK(fills(dl, current).empty());
    // Enter selects the next match after the caret: the second of three.
    f.key(Key::Enter);
    CHECK(f.te.selections()[0] == TextSelection{{0, 8}, {0, 11}});
    CHECK(f.status() == "2 of 3");
    f.key(Key::Enter);
    CHECK(f.status() == "3 of 3");
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{2});
    CHECK(f.selectionChanges == 2);
    dl = f.ctx.paintWindow(f.win);
    CHECK(fills(dl, match).size() == 2);
    const auto cur = fills(dl, current);
    REQUIRE(cur.size() == 1);
    CHECK(cur[0].r.x == doctest::Approx(kX + 6 * kCell));
    CHECK(cur[0].r.y == doctest::Approx(kY + kLine));
    // The selection is painted over the current match (P11: matches, then the selection).
    const auto sel = fills(dl, selection);
    REQUIRE_FALSE(sel.empty());
    bool after = false;
    for (const Fill& s : sel)
        if (s.r.y == cur[0].r.y && s.r.x == cur[0].r.x) after = s.at > cur[0].at;
    CHECK(after);
}

TEST_CASE("Enter and Shift+Enter cycle through matches and wrap") {
    Fixture f("a b a\nb a");
    f.key(Key::F, ctrl());
    f.type("a");
    f.settle();
    REQUIRE(f.te.searchMatches().size() == 3);
    REQUIRE(f.bar().findField().hasFocus());
    f.key(Key::Enter);
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{0});
    f.key(Key::Enter);
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{1});
    f.key(Key::Enter);
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{2});
    f.key(Key::Enter);  // wraps to the first
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{0});
    CHECK(f.te.selections()[0] == TextSelection{{0, 0}, {0, 1}});
    f.key(Key::Enter, shift());  // wraps back to the last
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{2});
    CHECK(f.status() == "3 of 3");
    f.key(Key::Enter, shift());
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{1});
    // F3 and Shift+F3 from the field, and from the editor.
    f.key(Key::F3);
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{2});
    f.te.focus();
    f.key(Key::F3, shift());
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{1});
    f.key(Key::F3);
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{2});
    CHECK(f.edits == 0);

    // findNext from inside a match goes to the match after it (findAll's list), not to the
    // overlapping tail findNext on the document would give.
    f.te.setSearch("\\w+", {.regex = true});
    f.ctx.update(0);
    REQUIRE(f.te.searchMatches() == std::vector<TextRange>{range(0, 0, 1), range(0, 2, 3), range(0, 4, 5),
                                                         range(1, 0, 1), range(1, 2, 3)});
    f.te.setText("hello world");
    f.ctx.update(0);
    f.te.setSelection(caretAt(0, 2));
    CHECK(f.te.findNext());
    CHECK(f.te.selections()[0] == TextSelection{{0, 6}, {0, 11}});
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{1});
    f.te.setSelection(caretAt(0, 8));
    CHECK(f.te.findPrevious());
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{0});
    CHECK(f.te.findPrevious());  // wraps
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{1});
}

TEST_CASE("the toggles change the options and Alt+C toggles case") {
    Fixture f("Cat cat concat\ncat");
    f.key(Key::F, ctrl());
    f.type("cat");
    f.settle();
    CHECK(f.te.searchMatches().size() == 4);
    const auto ts = toggles(f);
    REQUIRE(ts.size() == 3);
    for (wb::Widget* t : ts) CHECK_FALSE(checked(*t));
    // "Aa": match case.
    f.click(centre(*ts[0]));
    CHECK(checked(*ts[0]));
    CHECK(f.te.searchOptions().caseSensitive);
    f.settle();
    CHECK(f.te.searchMatches().size() == 3);
    // Alt+C flips it back while the find field has focus.
    f.bar().findField().focus();
    f.key(Key::C, alt());
    CHECK_FALSE(checked(*ts[0]));
    CHECK_FALSE(f.te.searchOptions().caseSensitive);
    f.settle();
    CHECK(f.te.searchMatches().size() == 4);
    // "W": whole word ("concat" no longer matches); Alt+W flips it too.
    f.click(centre(*ts[1]));
    CHECK(f.te.searchOptions().wholeWord);
    f.settle();
    CHECK(f.te.searchMatches().size() == 3);
    f.bar().findField().focus();
    f.key(Key::W, alt());
    CHECK_FALSE(f.te.searchOptions().wholeWord);
    // ".*": regular expressions, by Alt+R.
    f.key(Key::R, alt());
    CHECK(checked(*ts[2]));
    CHECK(f.te.searchOptions().regex);
    f.bar().findField().setText("c.t$");
    f.settle();
    CHECK(f.te.searchMatches().size() == 4);  // the field's setText is not an edit: the old text
    f.bar().findField().selectAll();
    f.type("c.t$");
    f.settle();
    CHECK(f.te.searchMatches() == std::vector<TextRange>{range(0, 11, 14), range(1, 0, 3)});
    // setSearch shows its options on the toggles.
    f.te.setSearch("x", {.caseSensitive = true});
    CHECK(checked(*ts[0]));
    CHECK_FALSE(checked(*ts[2]));
    CHECK(f.bar().findField().text() == "x");
}

TEST_CASE("an invalid pattern shows its message and no matches") {
    Fixture f("(a) a");
    f.key(Key::F, ctrl());
    f.key(Key::R, alt());
    f.type("(a");
    f.settle();
    CHECK(f.te.searchMatches().empty());
    CHECK(f.status().starts_with("Unbalanced parenthesis"));
    CHECK(f.bar().status().tag() == "find-error");
    CHECK_FALSE(f.te.findNext());
    f.type(")");
    f.settle();
    CHECK(f.te.searchMatches().size() == 2);
    CHECK(f.bar().status().tag().empty());
    CHECK(f.status() == "2 results");
    // No results.
    f.type("z");
    f.settle();
    CHECK(f.status() == "No results");
    CHECK(f.bar().status().tag().empty());
}

TEST_CASE("Replace replaces the current match and moves on") {
    Fixture f("cat dog cat dog");
    f.key(Key::H, ctrl());
    REQUIRE(f.bar().replaceShown());
    f.type("cat");
    f.settle();
    f.key(Key::Enter);  // selects the first cat
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{0});
    f.bar().replaceField().focus();
    f.type("cow");
    f.key(Key::Enter);  // Replace
    CHECK(f.te.text() == "cow dog cat dog");
    CHECK(f.edits == 1);
    f.settle();
    // The next match is selected.
    CHECK(f.te.selections()[0] == TextSelection{{0, 8}, {0, 11}});
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{0});
    CHECK(f.status() == "1 of 1");
    // Without a current match Replace only selects the next one.
    f.te.setSelection(caretAt(0, 0));
    CHECK_FALSE(f.te.replaceCurrent("cow"));
    CHECK(f.te.text() == "cow dog cat dog");
    CHECK(f.te.currentMatch() == std::optional<std::size_t>{0});
    CHECK(f.te.replaceCurrent("cow"));
    CHECK(f.te.text() == "cow dog cow dog");
    CHECK(f.edits == 2);
    f.te.undo();
    CHECK(f.te.text() == "cow dog cat dog");
}

TEST_CASE("Replace All is one undo step") {
    const std::string text = lines(10000, [](int i) { return "item " + std::to_string(i) + " foo"; });
    Fixture f(text);
    f.te.setSelections({caretAt(3, 1), caretAt(7, 2)}, 1);
    const std::vector<TextSelection> before = f.te.selections();
    f.key(Key::H, ctrl());
    f.type("foo");
    f.bar().replaceField().focus();
    f.type("bar");
    f.key(Key::Enter, ctrlAlt());  // Replace All, from the replace field
    CHECK(f.edits == 1);
    CHECK(f.te.document().lineText(0) == "item 0 bar");
    CHECK(f.te.document().lineText(9999) == "item 9999 bar");
    CHECK(f.status() == "Replaced 10000");
    CHECK(f.te.document().undoCount() == 1);
    f.te.undo();
    CHECK(f.te.text() == text);
    CHECK(f.te.selections() == before);
    CHECK(f.te.primary() == 1);
    CHECK(f.edits == 2);
    // The public call, past the 20 000 the highlights stop at.
    f.te.redo();
    f.te.setSearch("bar", {});
    CHECK(f.te.replaceAll("x y") == 10000);
    f.te.setSearch("x", {});
    f.settle();
    CHECK(f.te.searchMatches().size() == 10000);
    std::string many;
    for (int i = 0; i < 300; ++i) many += std::string(100, 'q') + "\n";
    f.te.setText(many);
    f.te.setSearch("q", {});
    CHECK(f.te.replaceAll("r") == 30000);
    CHECK(f.te.document().lineText(299) == std::string(100, 'r'));
    // Read-only: nothing.
    f.te.setReadOnly(true);
    f.te.setSearch("r", {});
    CHECK(f.te.replaceAll("s") == 0);
    CHECK_FALSE(f.te.replaceCurrent("s"));
}

TEST_CASE("regex Replace All expands groups") {
    Fixture f("John Smith\nJane Doe costs $5");
    f.te.setSearch("(\\w+) (\\w+)", {.regex = true});
    CHECK(f.te.replaceAll("$2, $1") == 2);
    CHECK(f.te.text() == "Smith, John\nDoe, Jane costs $5");
    f.te.setSearch("\\$(\\d)", {.regex = true});
    CHECK(f.te.replaceAll("$$$1.00 ($&)") == 1);
    CHECK(f.te.text() == "Smith, John\nDoe, Jane costs $5.00 ($5)");
    // Literal replacements are inserted as they are.
    f.te.setSearch("John", {});
    CHECK(f.te.replaceAll("$1") == 1);
    CHECK(f.te.text() == "Smith, $1\nDoe, Jane costs $5.00 ($5)");
    CHECK(f.edits == 3);
}

TEST_CASE("an edit while the find bar is open re-searches only the changed lines") {
    const std::string text = lines(10000, [](int i) { return "line " + std::to_string(i) + " x"; });
    Fixture f(text);
    f.key(Key::F, ctrl());
    f.te.setSearch("x", {});
    f.settle();
    REQUIRE(f.te.searchComplete());
    REQUIRE(f.te.searchMatches().size() == 10000);
    f.te.focus();
    f.te.setSelection(caretAt(5000, 0));
    f.ctx.update(0);
    f.te.resetStats();
    f.type("x");
    f.ctx.update(0);
    CHECK(f.te.stats().linesSearched == 1);
    CHECK(f.te.searchMatches().size() == 10001);
    CHECK(f.te.searchMatches()[5000] == range(5000, 0, 1));
    CHECK(f.te.searchMatches()[5001] == range(5000, 11, 12));
    CHECK(f.te.searchMatches().back() == range(9999, 10, 11));
    // A line break: both halves searched again, the matches after them a line down.
    f.key(Key::Enter);
    f.ctx.update(0);
    CHECK(f.te.stats().linesSearched == 3);
    CHECK(f.te.searchMatches().size() == 10001);
    CHECK(f.te.searchMatches()[5001] == range(5001, 10, 11));
    CHECK(f.te.searchMatches().back() == range(10000, 10, 11));
    CHECK(f.te.searchComplete());
    // An edit by code (another line removed) shifts them back.
    f.te.document().replace({{0, 0}, {1, 0}}, "");
    f.ctx.update(0);
    CHECK(f.te.stats().linesSearched == 4);
    CHECK(f.te.searchMatches().size() == 10000);
    CHECK(f.te.searchMatches().back() == range(9999, 10, 11));
}

TEST_CASE("read-only hides the replace row and Primary+H opens find only") {
    Fixture f("abc abc");
    f.te.setReadOnly(true);
    f.key(Key::H, ctrl());
    REQUIRE(f.te.findOpen());
    CHECK_FALSE(f.bar().replaceShown());
    CHECK_FALSE(shows(f.bar().replaceField()));
    CHECK(f.bar().findField().hasFocus());
    f.type("abc");
    f.settle();
    CHECK(f.te.searchMatches().size() == 2);
    f.key(Key::Enter, ctrlAlt());  // Replace All is refused
    CHECK(f.te.text() == "abc abc");
    // Turning read-only on hides a shown replace row.
    f.te.setReadOnly(false);
    f.te.openFind(true);
    CHECK(f.bar().replaceShown());
    f.te.setReadOnly(true);
    CHECK_FALSE(f.bar().replaceShown());
    CHECK(f.edits == 0);
}

TEST_CASE("Escape closes the bar and returns focus to the TextEdit") {
    Fixture f("ab ab ab");
    const auto& p = f.te.theme().tokens().palette;
    const wb::Color match = withAlpha(p.primary, 0x33);
    f.key(Key::F, ctrl());
    f.type("ab");
    f.settle();
    CHECK(fills(f.ctx.paintWindow(f.win), match).size() == 3);
    f.key(Key::Escape);
    CHECK_FALSE(f.te.findOpen());
    CHECK(f.te.hasFocus());
    CHECK(f.te.searchMatches().empty());
    f.ctx.update(0);
    CHECK(fills(f.ctx.paintWindow(f.win), match).empty());
    // F3 still finds with the kept pattern.
    f.te.setSelection(caretAt(0, 1));
    f.key(Key::F3);
    CHECK(f.te.selections()[0] == TextSelection{{0, 3}, {0, 5}});
    // P18: the bar closes first, then the carets collapse, then Escape bubbles.
    f.te.openFind();
    f.te.focus();
    f.te.setSelections({caretAt(0, 0), caretAt(0, 3)}, 0);
    f.ctx.update(0);
    f.key(Key::Escape);
    CHECK_FALSE(f.te.findOpen());
    CHECK(f.te.selections().size() == 2);
    f.key(Key::Escape);
    CHECK(f.te.selections().size() == 1);
    CHECK_FALSE(f.te.handleEvent(wb::KeyEvent{Key::Escape, true, false, {}}));
    // The close button.
    f.te.openFind();
    f.ctx.update(0);
    std::vector<wb::Widget*> buttons;
    collect(f.bar(), "Button", buttons);
    wb::Widget* close = nullptr;
    for (wb::Widget* b : buttons)
        if (b->tooltip().starts_with("Close")) close = b;
    REQUIRE(close);
    f.click(centre(*close));
    CHECK_FALSE(f.te.findOpen());
    CHECK(f.te.hasFocus());
    // A host removing the bar: the next openFind builds another.
    f.bar().remove();
    f.ctx.update(0);
    CHECK(f.te.findBar() == nullptr);
    f.te.openFind();
    f.ctx.update(0);
    CHECK(f.te.findOpen());
    CHECK(f.bar().findField().hasFocus());
    // The new bar shows the kept pattern, and F3 still finds with it.
    CHECK(f.bar().findField().text() == "ab");
    f.settle();
    CHECK(f.te.searchMatches().size() == 3);
    f.te.closeFind();
    f.te.setSelection(caretAt(0, 0));
    f.key(Key::F3);
    CHECK(f.te.selections()[0] == TextSelection{{0, 0}, {0, 2}});
}

TEST_CASE("the bar stays at the viewport's top-right while scrolling") {
    Fixture f(lines(200, [](int i) { return "row " + std::to_string(i); }));
    f.te.openFind(true);
    f.ctx.update(0);
    const wb::Rect te = f.te.bounds();
    const wb::Rect b = f.bar().bounds();
    CHECK(b.w >= TextEdit::kFindBarWidth);
    CHECK(b.w <= te.w - 2 * TextEdit::kFindBarMargin);
    CHECK(b.x + b.w == doctest::Approx(te.x + te.w - TextEdit::kFindBarMargin));
    CHECK(b.y == doctest::Approx(te.y + TextEdit::kFindBarMargin));
    CHECK(b.h > 0);
    // The replace row lies inside the bar.
    const wb::Rect rf = f.bar().replaceField().bounds();
    CHECK(rf.y > f.bar().findField().bounds().y);
    CHECK(rf.y + rf.h <= b.y + b.h);
    f.te.setScrollOffset({0, 900});
    f.ctx.update(0);
    REQUIRE(f.te.scrollOffset().y > 0);
    CHECK(f.bar().bounds() == b);
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{300, 300}, {0, 2}});
    f.ctx.update(0);
    CHECK(f.bar().bounds() == b);
    // A press on the bar's background reaches no text.
    const TextSelection sel = f.te.selections()[0];
    f.click({b.x + 2, b.y + 2});
    CHECK(f.te.selections()[0] == sel);
    // A narrow editor: the bar takes the viewport's width minus the margins.
    f.win.resize({300, 400});
    f.ctx.update(0);
    CHECK(f.bar().bounds().w == doctest::Approx(f.te.bounds().w - 2 * TextEdit::kFindBarMargin));
}

TEST_CASE("results past the limit show a plus") {
    Fixture f(lines(25000, [](int) { return "a"; }));
    f.te.openFind();
    f.type("a");
    f.settle();
    CHECK(f.te.searchMatches().size() == wb::SearchPattern::kMaxMatches);
    CHECK_FALSE(f.te.searchComplete());
    CHECK(f.status() == "20000+ results");
    f.key(Key::Enter);
    CHECK(f.status() == "1 of 20000+");
}

TEST_CASE("one keystroke in the find field on a 100k-line document does a bounded amount of search work") {
    const std::string pad(60, '.');
    Fixture f(lines(100000, [&](int i) { return (i < 5 || i == 99999 ? "needle " : "hay ") + pad; }));
    f.te.setScrollOffset({0, 0});
    f.te.openFind();
    f.ctx.update(0);
    f.te.resetStats();
    f.type("needle");
    CHECK(f.te.stats().linesSearched == 0);  // debounced
    f.ctx.update(TextEdit::kFindDebounceSeconds);
    // One slice: the visible lines first, then lines in order up to the step budget.
    const std::uint64_t first = f.te.stats().linesSearched;
    CHECK(first > 0);
    CHECK(first <= TextEdit::kFindFrameSteps / 50);
    CHECK(f.te.searchMatches().size() == 5);
    CHECK_FALSE(f.te.searchComplete());
    CHECK(f.status() == "5+ results");
    f.ctx.update(0);
    CHECK(f.te.stats().linesSearched > first);
    CHECK(f.te.stats().linesSearched <= 2 * first + 1);
    f.settle();
    CHECK(f.te.searchComplete());
    CHECK(f.te.searchMatches().size() == 6);
    CHECK(f.te.stats().linesSearched == 100000);
    CHECK(f.status() == "6 results");
}

TEST_CASE("Replace All past the step budget replaces what it found and says it stopped") {
    // A regex whose every line costs many VM steps, so the whole document passes SearchPattern::kStepBudget.
    const std::string body(200, 'a');
    // About 29 steps per byte here: SearchPattern::kStepBudget runs out after about 3400 of the 5000 lines.
    Fixture f(lines(5000, [&](int) { return body + "!"; }));
    f.te.openFind(true);
    f.te.setSearch("(?:a|b|c|d)+!", {.regex = true});
    const std::size_t n = f.te.replaceAll("x");
    CHECK(n > 0);
    CHECK(n < 5000);
    CHECK(f.te.document().lineText(0) == "x");
    CHECK(f.te.document().lineText(4999) == body + "!");
    CHECK(f.status() == "Replaced " + std::to_string(n) + " (search stopped early)");
    CHECK(f.edits == 1);
}

// ---- fix round 1 ----------------------------------------------------------------------------------

namespace {

// One step's work past the budget (a VM step over every thread, a line's charge).
constexpr std::uint64_t kSlack = 4 * wb::SearchPattern::kMaxProgram + 16;

std::vector<TextRange> everyMatch(const TextEdit& te) {
    return wb::findAll(te.document(), wb::SearchPattern(te.searchPattern(), te.searchOptions()), 
                       {.limit = wb::SearchPattern::kMaxMatches, .budget = UINT64_MAX})
        .matches;
}

}  // namespace

TEST_CASE("a slice never passes the step budget inside megabyte lines") {
    Fixture f(lines(10, [](int) { return std::string(1000000, 'a') + "c"; }));
    f.te.setSearch("[ab]+c", {.regex = true});
    std::uint64_t before = f.te.stats().searchSteps;
    for (int frame = 0; frame < 4; ++frame) {
        f.ctx.update(0);
        const std::uint64_t spent = f.te.stats().searchSteps - before;
        CHECK(spent > 0);
        CHECK(spent <= TextEdit::kFindFrameSteps + kSlack);
        before = f.te.stats().searchSteps;
    }
    CHECK_FALSE(f.te.searchComplete());
}

TEST_CASE("a search continued across frames inside long lines finds what one findAll finds") {
    std::mt19937 rng(0x2e81);
    Fixture f(lines(4, [&](int) {
        std::string s;
        while (s.size() < 300000) s += rng() % 900 == 0 ? 'c' : "ab"[rng() % 2];
        return s;
    }));
    f.te.openFind();
    f.te.setSearch("[ab]+c", {.regex = true});
    f.ctx.update(0);
    CHECK_FALSE(f.te.searchComplete());  // more than one slice
    CHECK(f.status().ends_with("+ results"));
    // An edit on another line while the search runs.
    f.te.document().replace({{3, 0}, {3, 0}}, "abc");
    f.settle();
    CHECK(f.te.searchComplete());
    CHECK(f.te.searchMatches() == everyMatch(f.te));
    CHECK(f.status() == std::to_string(f.te.searchMatches().size()) + " results");
}

TEST_CASE("typing at the end of a megabyte line with a regex search open does bounded work per keystroke") {
    Fixture f(std::string(1000000, 'a') + "c\nabc");
    f.te.setSearch("[ab]+c", {.regex = true});
    f.settle();
    REQUIRE(f.te.searchMatches().size() == 2);
    f.te.focus();
    f.te.setSelection(caretAt(0, 1000001));
    f.ctx.update(0);
    for (const char* s : {"a", "b", "c"}) {
        const std::uint64_t before = f.te.stats().searchSteps;
        f.type(s);
        CHECK(f.te.stats().searchSteps - before <= TextEdit::kFindFrameSteps + kSlack);
    }
    f.settle();
    CHECK(f.te.searchMatches() == everyMatch(f.te));
    CHECK(f.te.searchMatches().size() == 3);
}

TEST_CASE("typing at thousands of carets moves the matches in one pass") {
    Fixture f(lines(9000, [](int) { return "ab ab"; }));
    f.te.setSearch("ab", {});
    f.settle();
    REQUIRE(f.te.searchMatches().size() == 18000);
    std::vector<TextSelection> carets;
    for (std::size_t l = 0; l < 9000; l += 2) carets.push_back(caretAt(l, 0));
    f.te.focus();
    f.te.setSelections(carets, 0);
    f.ctx.update(0);
    f.te.resetStats();
    f.type("z");
    // Linear in the matches plus the carets (each match and pending piece moved once).
    CHECK(f.te.stats().findItemsMapped <= 2 * (18000 + carets.size()));
    f.settle();
    CHECK(f.te.stats().linesSearched == carets.size());
    CHECK(f.te.searchMatches() == everyMatch(f.te));
    // And undo, which emits them all again.
    f.te.resetStats();
    f.te.undo();
    CHECK(f.te.stats().findItemsMapped <= 2 * (18000 + carets.size()));
    f.settle();
    CHECK(f.te.searchMatches() == everyMatch(f.te));
}

TEST_CASE("Next and Previous past the match limit select whole matches and say so") {
    Fixture f(lines(25000, [](int) { return "aab aab"; }));
    f.te.openFind(true);
    f.te.setSearch("a*?b", {.regex = true});
    f.settle();
    REQUIRE(f.te.searchMatches().size() == wb::SearchPattern::kMaxMatches);
    // Line 20000 is past the list: from inside its first match, the next whole match.
    f.te.setSelection(caretAt(20000, 1));
    CHECK(f.te.findNext());
    CHECK(f.te.selections()[0] == TextSelection{{20000, 4}, {20000, 7}});
    CHECK_FALSE(f.te.currentMatch());
    CHECK(f.status() == "? of 20000+");
    f.te.setSelection(caretAt(20000, 5));
    CHECK(f.te.findPrevious());
    CHECK(f.te.selections()[0] == TextSelection{{20000, 0}, {20000, 3}});
    CHECK(f.status() == "? of 20000+");
    CHECK(f.te.findNext());
    CHECK(f.te.selections()[0] == TextSelection{{20000, 4}, {20000, 7}});
    // Replace takes it.
    CHECK(f.te.replaceCurrent("X"));
    CHECK(f.te.document().lineText(20000) == "aab X");
}

TEST_CASE("every line visited costs a search step") {
    Fixture f(lines(1000000, [](int) { return "abc"; }));
    f.te.openFind();
    f.ctx.update(0);
    f.te.resetStats();
    f.type("abcd");
    f.ctx.update(TextEdit::kFindDebounceSeconds);
    // A line costs a step and its three bytes another three.
    CHECK(f.te.stats().linesSearched <= TextEdit::kFindFrameSteps / 4 + 1);
    CHECK(f.te.stats().linesSearched > 0);
    CHECK(f.status() == "0+ results");
    f.settle();
    CHECK(f.status() == "No results");
    CHECK(f.te.stats().linesSearched == 1000000);
}

TEST_CASE("the visible lines are searched first on a scrolled view") {
    const std::string pad(60, '.');
    Fixture f(lines(100000, [&](int i) { return (i % 1000 == 7 ? "needle " : "hay ") + pad; }));
    f.te.setScrollOffset({0, 50000 * kLine});
    f.te.openFind();
    f.ctx.update(0);
    REQUIRE(f.te.scrollOffset().y > 0);
    f.type("needle");
    f.ctx.update(TextEdit::kFindDebounceSeconds);
    CHECK_FALSE(f.te.searchComplete());
    bool visibleFound = false;
    for (const TextRange& m : f.te.searchMatches())
        if (m.start.line == 50007) visibleFound = true;
    CHECK(visibleFound);
    f.settle();
    CHECK(f.te.searchMatches().size() == 100);
}

TEST_CASE("match painting visits only the matches in view on a long row") {
    std::string line;
    while (line.size() < 1000000) line += "ab" + std::string(48, '.');
    Fixture f(line);
    f.te.setSearch("ab", {});
    f.settle();
    REQUIRE(f.te.searchMatches().size() == wb::SearchPattern::kMaxMatches);
    f.te.resetStats();
    f.ctx.paintWindow(f.win);
    CHECK(f.te.stats().matchesPainted > 0);
    CHECK(f.te.stats().matchesPainted <= 3);
    f.te.setScrollOffset({50000 * kCell, 0});
    f.ctx.update(0);
    f.te.resetStats();
    f.ctx.paintWindow(f.win);
    CHECK(f.te.stats().matchesPainted > 0);
    CHECK(f.te.stats().matchesPainted <= 3);
}

// ---- fix round 2 ----------------------------------------------------------------------------------

TEST_CASE("at the match limit an edited line is searched again") {
    Fixture f(lines(25000, [](int) { return "a"; }));
    f.te.openFind();
    f.te.setSearch("a", {});
    f.settle();
    REQUIRE(f.te.searchMatches().size() == wb::SearchPattern::kMaxMatches);
    REQUIRE(f.status() == "20000+ results");
    f.te.focus();
    f.te.setSelection(caretAt(0, 0));
    f.ctx.update(0);
    f.type("x");
    for (int i = 0; i < 5; ++i) f.ctx.update(0);
    CHECK(f.te.searchMatches().size() == wb::SearchPattern::kMaxMatches);
    CHECK(f.te.searchMatches().front() == range(0, 1, 2));
    CHECK(f.status() == "20000+ results");
    // Removing a matched line frees room: the next one past the list joins it.
    f.te.document().replace({{1, 0}, {2, 0}}, "");
    for (int i = 0; i < 5; ++i) f.ctx.update(0);
    CHECK(f.te.searchMatches().size() == wb::SearchPattern::kMaxMatches);
    CHECK(f.te.searchMatches().back() == range(19999, 0, 1));
}

namespace {

// The search steps a fixture spends until its search completes, with `between` run after every
// update.
std::uint64_t stepsToFinish(Fixture& f, const std::function<void(int)>& between, int* frames = nullptr) {
    const std::uint64_t before = f.te.stats().searchSteps;
    int n = 0;
    while (!f.te.searchComplete() && n < 1000) {
        f.ctx.update(0);
        between(n++);
    }
    if (frames) *frames = n;
    return f.te.stats().searchSteps - before;
}

std::string longRunDoc() {
    return std::string(600000, 'a') + "c\n" + lines(3000, [](int i) { return "row " + std::to_string(i) + " abc"; });
}

}  // namespace

TEST_CASE("a search elsewhere keeps a long line's saved state") {
    std::uint64_t plain = 0;
    {
        Fixture f(longRunDoc());
        f.te.setSearch("[ab]+c", {.regex = true});
        plain = stepsToFinish(f, [](int) {});
        CHECK(f.te.searchMatches() == everyMatch(f.te));
    }
    Fixture f(longRunDoc());
    f.te.setSearch("[ab]+c", {.regex = true});
    // After the first slice stops inside line 0, scroll to lines nobody searched yet (the visible
    // ones go first) and use Next: line 0's search goes on from its state.
    const std::uint64_t steps = stepsToFinish(f, [&](int frame) {
        if (frame == 0) {
            REQUIRE_FALSE(f.te.searchComplete());
            f.te.setScrollOffset({0, 2500 * kLine});
        }
        if (frame == 1) {
            f.te.setSelection(caretAt(2600, 0));
            f.te.findNext();
        }
    });
    CHECK(steps <= plain + plain / 10);
    CHECK(f.te.searchMatches() == everyMatch(f.te));
}

TEST_CASE("typing on another line every frame lets a long line's search finish") {
    Fixture f("top\n" + std::string(1000000, 'a') + "c");
    f.te.setSearch("[ab]+c", {.regex = true});
    f.te.focus();
    f.te.setSelection(caretAt(0, 3));
    f.ctx.update(0);
    // Searched without the typing: 9M steps in 5 frames.
    int frames = 0;
    // A character every frame, and every third frame a line break (the long line moves down).
    stepsToFinish(
        f, [&](int n) { n % 3 == 2 ? f.key(Key::Enter) : f.type("y"); }, &frames);
    // Each frame types once and updates twice; the long line keeps its progress throughout.
    CHECK(f.te.stats().searchSteps <= 9000000 + 9000000 / 10);
    CHECK(f.te.searchComplete());
    CHECK(frames <= 5);
    CHECK(f.te.searchMatches() == everyMatch(f.te));
    CHECK(f.te.searchMatches().size() == 1);
}
