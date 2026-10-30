#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the text box is
// {8, 6, 584, 388} and row r's top is at 6 + 16.8 r (unscrolled). Popups are unpadded here, so a
// popup is exactly as large as its content block; the default gap between a rect and its popup
// is Popup::gap() (4).

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::TextPosition;
using wb::TextSelection;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kX = 8, kY = 6;

float rowTop(std::size_t row) { return kY + static_cast<float>(row) * kLine; }
float rowMid(std::size_t row) { return rowTop(row) + kLine / 2; }
// The middle of the cluster at column `col` of (unscrolled, unwrapped) row `row`.
wb::Vec2 cellMid(std::size_t row, std::size_t col) {
    return {kX + (static_cast<float>(col) + 0.5f) * kCell, rowMid(row)};
}

TextSelection caretAt(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

std::shared_ptr<wb::Theme> unpaddedPopups() {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Popup"}, {.padding = wb::Insets{}});
    return t;
}

// A TextEdit filling a Column in a w x h window (wrapping when asked).
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::TextEdit& te;

    explicit Fixture(std::string_view text = {}, wb::Size size = {600, 400}, wb::WrapMode mode = wb::WrapMode::Off)
        : win(ctx.createWindow({.size = size})), col(win.root().add<wb::Column>()), te(col.add<wb::TextEdit>()) {
        ctx.setPlatform(&platform);
        ctx.setTheme(unpaddedPopups());
        te.setText(text);
        te.setWrapMode(mode);
        te.layout().stretch = 1;
        ctx.update(0);
    }
    // A popup in the overlay holding a w x h block.
    wb::Popup& popup(float w = 60, float h = 40) {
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
    void ptr(PointerAction a, wb::Vec2 p, int button = 0, int clicks = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, button, 0, clicks, {}});
        ctx.update(0);
    }
    void move(wb::Vec2 p) { ptr(PointerAction::Move, p); }
    void click(wb::Vec2 p) {
        ptr(PointerAction::Down, p, 0, 1);
        ptr(PointerAction::Up, p);
    }
    void rightClick(wb::Vec2 p) {
        ptr(PointerAction::Down, p, 2, 1);
        ptr(PointerAction::Up, p, 2);
    }
    void focus() {
        te.focus();
        ctx.update(0);
    }
};

void collectItems(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
    for (auto& c : w.children()) {
        if (auto* it = dynamic_cast<wb::MenuItem*>(c.get())) out.push_back(it);
        collectItems(*c, out);
    }
}

std::vector<std::string> itemTexts(const wb::Menu& m) {
    std::vector<wb::MenuItem*> items;
    collectItems(m, items);
    std::vector<std::string> out;
    for (wb::MenuItem* it : items) out.push_back(it->text());
    return out;
}

wb::MenuItem* itemNamed(const wb::Menu& m, std::string_view name) {
    std::vector<wb::MenuItem*> items;
    collectItems(m, items);
    for (wb::MenuItem* it : items)
        if (it->text() == name) return it;
    return nullptr;
}

}  // namespace

TEST_CASE("rectAt honours a caret's row affinity at a wrapped row's break") {
    // Ten cells a row: "abcdefghij" then "klmnop"; byte 10 is the break.
    Fixture f("abcdefghijklmnop", {100, 400}, wb::WrapMode::Viewport);
    const auto lead = f.te.rectAt({0, 10});
    REQUIRE(lead.has_value());
    CHECK(lead->x == doctest::Approx(kX));
    CHECK(lead->y == doctest::Approx(rowTop(1)));
    CHECK(lead->w == doctest::Approx(kCell));
    CHECK(f.te.rectAt({0, 10}, false) == lead);
    // Trailing: the end of the earlier row, a caret-wide box.
    const auto trail = f.te.rectAt({0, 10}, true);
    REQUIRE(trail.has_value());
    CHECK(trail->x == doctest::Approx(kX + 10 * kCell));
    CHECK(trail->y == doctest::Approx(rowTop(0)));
    CHECK(trail->w == doctest::Approx(wb::TextEdit::kCaretWidth));
    CHECK(trail->h == doctest::Approx(kLine));
    // Away from a break the affinity changes nothing.
    CHECK(f.te.rectAt({0, 3}, true) == f.te.rectAt({0, 3}));
    CHECK(f.te.rectAt({0, 16}, true) == f.te.rectAt({0, 16}));

    // caretRect follows the primary caret's affinity: End on the first row stops at the break,
    // drawn on that row.
    f.focus();
    f.te.setSelection(caretAt(0, 3));
    f.key(Key::End);
    REQUIRE(f.te.caret() == TextPosition{0, 10});
    const auto caret = f.te.caretRect();
    REQUIRE(caret.has_value());
    CHECK(caret->y == doctest::Approx(rowTop(0)));
    CHECK(caret->x == doctest::Approx(kX + 10 * kCell));
    // A popup opened at the caret sits under the drawn caret.
    wb::Popup& p = f.popup();
    REQUIRE(f.te.openPopupAt(p, f.te.caret()) == &p);
    f.ctx.update(0);
    CHECK(p.bounds().y == doctest::Approx(rowTop(1) + p.gap()));
    // The same byte placed by code has no affinity: the next row's start.
    f.te.setSelection(caretAt(0, 10));
    const auto placed = f.te.caretRect();
    REQUIRE(placed.has_value());
    CHECK(placed->y == doctest::Approx(rowTop(1)));
    CHECK(placed->x == doctest::Approx(kX));
}

TEST_CASE("openPopupAt places the popup below the position's rect") {
    Fixture f(numberedLines(50));
    wb::Popup& p = f.popup();
    const auto r = f.te.rectAt({1, 4});
    REQUIRE(r.has_value());
    CHECK(f.te.openPopupAt(p, {1, 4}) == &p);
    f.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(p.anchor() == &f.te);
    // Below the row with the popup's gap; x at the cluster's left.
    CHECK(p.bounds().y == doctest::Approx(rowTop(1) + kLine + p.gap()));
    CHECK(p.bounds().x == doctest::Approx(kX + 4 * kCell));
    CHECK(p.bounds().w == doctest::Approx(60));
    CHECK(p.bounds().h == doctest::Approx(40));
    // Above, when asked.
    wb::Popup& q = f.popup();
    CHECK(f.te.openPopupAt(q, {5, 2}, wb::Placement::Above) == &q);
    f.ctx.update(0);
    CHECK(q.bounds().y == doctest::Approx(rowTop(5) - q.gap() - 40));
    CHECK(q.bounds().x == doctest::Approx(kX + 2 * kCell));
    // The TextEdit never focuses it.
    CHECK_FALSE(p.hasFocus());
    CHECK_FALSE(q.hasFocus());
}

TEST_CASE("a popup at the last visible row flips above") {
    Fixture f(numberedLines(50));
    wb::Popup& p = f.popup();
    // Row 22 is the last whole row: 3.6 units below it, 40 needed.
    REQUIRE(f.te.openPopupAt(p, {22, 0}) == &p);
    f.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(p.bounds().y == doctest::Approx(rowTop(22) - p.gap() - 40));
    CHECK(p.bounds().x == doctest::Approx(kX));
}

TEST_CASE("openPopupAt answers null for a position outside the view") {
    Fixture f(numberedLines(50));
    wb::Popup& p = f.popup();
    int closed = 0;
    p.onClosed([&] { ++closed; });
    CHECK(f.te.openPopupAt(p, {40, 0}) == nullptr);
    f.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    // A line a fold hides has no rect either.
    f.te.setFoldRegions({{0, 5}});
    f.te.fold(0);
    f.ctx.update(0);
    CHECK_FALSE(f.te.rectAt({3, 0}).has_value());
    CHECK(f.te.openPopupAt(p, {3, 0}) == nullptr);
    f.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 0);
    // A position past the document is clamped to its end.
    f.te.setText("ab");
    f.ctx.update(0);
    CHECK(f.te.openPopupAt(p, {9, 9}) == &p);
    f.ctx.update(0);
    CHECK(p.bounds().x == doctest::Approx(kX + 2 * kCell));
}

TEST_CASE("a popup follows its position through scrolling and edits") {
    Fixture f(numberedLines(50));
    wb::Popup& p = f.popup();
    REQUIRE(f.te.openPopupAt(p, {5, 4}) == &p);
    f.ctx.update(0);
    const wb::Rect at = p.bounds();
    CHECK(at.y == doctest::Approx(rowTop(5) + kLine + p.gap()));
    // Scrolled by two rows: the popup moves up two rows.
    f.te.setScrollOffset({0, 2 * kLine});
    f.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(p.bounds().y == doctest::Approx(at.y - 2 * kLine));
    CHECK(p.bounds().x == doctest::Approx(at.x));
    // Typing before the position on its line moves it right one cell.
    f.focus();
    f.te.setSelection(caretAt(5, 0));
    f.type("X");
    CHECK(f.te.text().find("Xline 5") != std::string::npos);
    CHECK(p.isOpen());
    CHECK(p.bounds().x == doctest::Approx(at.x + kCell));
    CHECK(p.bounds().y == doctest::Approx(at.y - 2 * kLine));
    // A line inserted above moves it down a row.
    f.te.setSelection(caretAt(4, 0));
    f.key(Key::Enter);
    CHECK(p.bounds().y == doctest::Approx(at.y - kLine));
    // Another view's edit of the shared document moves it too (at the top of the view, so the
    // scroll anchoring keeps the first row and the lines below move down).
    wb::TextEdit& other = f.col.add<wb::TextEdit>();
    other.setDocument(f.te.sharedDocument());
    f.te.setScrollOffset({0, 0});
    f.ctx.update(0);
    const float y = p.bounds().y;
    f.te.document().replace({{0, 0}, {0, 0}}, "a\nb\n");
    f.ctx.update(0);
    CHECK(p.bounds().y == doctest::Approx(y + 2 * kLine));
}

TEST_CASE("a popup closes when its position leaves the view") {
    Fixture f(numberedLines(50));
    wb::Popup& p = f.popup();
    int closed = 0;
    p.onClosed([&] { ++closed; });
    REQUIRE(f.te.openPopupAt(p, {5, 0}) == &p);
    f.ctx.update(0);
    f.te.setScrollOffset({0, 10 * kLine});
    f.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 1);
    // Scrolling back does not re-open it: it is no longer tracked.
    f.te.setScrollOffset({0, 0});
    f.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 1);
    // Folded away.
    REQUIRE(f.te.openPopupAt(p, {7, 2}) == &p);
    f.ctx.update(0);
    f.te.setFoldRegions({{6, 9}});
    f.te.fold(6);
    f.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 2);
    // The document's reset closes them too, and so does closePopups.
    f.te.unfoldAll();
    REQUIRE(f.te.openPopupAt(p, {2, 0}) == &p);
    f.ctx.update(0);
    f.te.setText("new text");
    f.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 3);
    wb::Popup& q = f.popup();
    REQUIRE(f.te.openPopupAt(p, {0, 0}) == &p);
    REQUIRE(f.te.openPopupAt(q, {0, 4}) == &q);
    f.ctx.update(0);
    f.te.closePopups();
    CHECK_FALSE(p.isOpen());
    CHECK_FALSE(q.isOpen());
    CHECK(closed == 4);
    // A popup the host closed is dropped: later edits do not re-open it.
    REQUIRE(f.te.openPopupAt(p, {0, 0}) == &p);
    f.ctx.update(0);
    p.close();
    f.te.setScrollOffset({0, 0});
    f.focus();
    f.type("Y");
    CHECK_FALSE(p.isOpen());
}

TEST_CASE("shrinking the window re-places a tracked popup or closes it when its position leaves the view") {
    Fixture f("aaaa bbbb cccc dddd eeee ffff gggg\n" + numberedLines(30), {600, 400}, wb::WrapMode::Viewport);
    wb::Popup& p = f.popup();
    wb::Popup& q = f.popup();
    int closedQ = 0;
    q.onClosed([&] { ++closedQ; });
    REQUIRE(f.te.openPopupAt(p, {0, 20}) == &p);  // 'e'
    REQUIRE(f.te.openPopupAt(q, {16, 0}) == &q);
    f.ctx.update(0);
    CHECK(p.bounds().x == doctest::Approx(kX + 20 * kCell));
    CHECK(p.bounds().y == doctest::Approx(rowTop(1) + p.gap()));
    // 200 wide: a text box of 184 holds 21 cells, so "eeee" starts the second row; 200 high
    // shows rows 0 to 11 only.
    f.win.resize({200, 200});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(p.bounds().x == doctest::Approx(kX));
    CHECK(p.bounds().y == doctest::Approx(rowTop(2) + p.gap()));
    CHECK_FALSE(q.isOpen());
    CHECK(closedQ == 1);
}

TEST_CASE("re-placing a tracked popup keeps a later menu on top") {
    Fixture f(numberedLines(50));
    wb::Popup& p = f.popup();
    REQUIRE(f.te.openPopupAt(p, {5, 4}) == &p);
    f.ctx.update(0);
    auto& m = f.win.overlay().add<wb::Menu>();
    m.addAction("One", [] {});
    m.showAt(f.te, {300, 200});
    f.ctx.update(0);
    REQUIRE(m.isOpen());
    const float y = p.bounds().y;
    f.te.setScrollOffset({0, kLine});
    f.ctx.update(0);
    CHECK(p.bounds().y == doctest::Approx(y - kLine));
    CHECK(f.win.overlay().children().back().get() == &m);
    // Escape closes the topmost dismissible popup: the menu, not the re-placed popup.
    f.key(Key::Escape);
    CHECK_FALSE(m.isOpen());
    CHECK(p.isOpen());
    // Popup::moveNear is a no-op for a popup that is closed or not placed by openNear.
    wb::Popup& q = f.popup();
    q.moveNear({10, 10, 5, 5});
    f.ctx.update(0);
    CHECK_FALSE(q.isOpen());
    q.open(f.te);
    f.ctx.update(0);
    const wb::Rect below = q.bounds();
    q.moveNear({10, 10, 5, 5});
    f.ctx.update(0);
    CHECK(q.bounds() == below);
}

TEST_CASE("the TextEdit keeps focus while a popup is open") {
    Fixture f("hello");
    f.focus();
    f.te.setSelection(caretAt(0, 5));
    wb::Popup& p = f.popup();
    REQUIRE(f.te.openPopupAt(p, {0, 5}) == &p);
    f.ctx.update(0);
    CHECK(f.te.hasFocus());
    f.type("!");
    CHECK(f.te.text() == "hello!");
    CHECK(f.te.hasFocus());
    CHECK(p.isOpen());
}

TEST_CASE("Escape closes the popup before collapsing carets") {
    Fixture f("one\ntwo\nthree");
    f.focus();
    f.te.setSelections({caretAt(0, 1), caretAt(1, 1)}, 1);
    wb::Popup& p = f.popup();
    REQUIRE(f.te.openPopupAt(p, {1, 1}) == &p);
    f.ctx.update(0);
    f.key(Key::Escape);
    CHECK_FALSE(p.isOpen());
    CHECK(f.te.selections().size() == 2);
    f.key(Key::Escape);
    CHECK(f.te.selections().size() == 1);
    CHECK(f.te.caret() == TextPosition{1, 1});
}

TEST_CASE("hover rests after half a second and reports the cluster") {
    Fixture f(numberedLines(10));
    std::vector<std::pair<TextPosition, wb::Rect>> rests;
    f.te.onHoverRested([&](TextPosition at, wb::Rect r) { rests.emplace_back(at, r); });
    CHECK(wb::TextEdit::kHoverSeconds == 0.5);
    // Inside the right half of the cluster at column 4: still that cluster.
    f.move({kX + 4.8f * kCell, rowMid(1)});
    f.ctx.update(0.3);
    f.move({kX + 4.2f * kCell, rowMid(1)});  // the same cluster: the rest goes on
    f.ctx.update(0.15);
    CHECK(rests.empty());
    f.ctx.update(0.1);
    REQUIRE(rests.size() == 1);
    CHECK(rests[0].first == TextPosition{1, 4});
    CHECK(rests[0].second == *f.te.rectAt({1, 4}));
    f.ctx.update(1);
    CHECK(rests.size() == 1);
    // Past a line's end there is no cluster: nothing rests.
    f.move({kX + 30 * kCell, rowMid(2)});
    f.ctx.update(1);
    CHECK(rests.size() == 1);
    // Not during a drag.
    f.ptr(PointerAction::Down, cellMid(0, 0), 0, 1);
    f.move(cellMid(3, 2));
    f.ctx.update(1);
    f.ctx.update(1);
    CHECK(rests.size() == 1);
    f.ptr(PointerAction::Up, cellMid(3, 2));
    // Touch never hovers.
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Touch, cellMid(4, 1)});
    f.ctx.update(0);
    f.ctx.update(1);
    CHECK(rests.size() == 1);
    // A fresh move rests again.
    f.move(cellMid(4, 1));
    f.ctx.update(0.6);
    REQUIRE(rests.size() == 2);
    CHECK(rests[1].first == TextPosition{4, 1});
}

TEST_CASE("typing ends the hover") {
    Fixture f(numberedLines(40));
    int rested = 0, ended = 0;
    f.te.onHoverRested([&](TextPosition, wb::Rect) { ++rested; });
    f.te.onHoverEnded([&] { ++ended; });
    f.focus();
    f.te.setSelection(caretAt(0, 0));
    f.move(cellMid(2, 2));
    f.ctx.update(0.6);
    REQUIRE(rested == 1);
    f.type("x");
    CHECK(ended == 1);
    f.ctx.update(1);
    CHECK(ended == 1);
    CHECK(rested == 1);
    // A move in the same cluster starts a new rest; another cluster ends it.
    f.move(cellMid(2, 2));
    f.ctx.update(0.6);
    REQUIRE(rested == 2);
    f.move(cellMid(2, 3));
    CHECK(ended == 2);
    // Leaving the text box (into the right padding).
    f.ctx.update(0.6);
    REQUIRE(rested == 3);
    f.move({595, rowMid(2)});
    CHECK(ended == 3);
    // Scrolling.
    f.move(cellMid(3, 1));
    f.ctx.update(0.6);
    REQUIRE(rested == 4);
    f.te.setScrollOffset({0, kLine});
    f.ctx.update(0);
    CHECK(ended == 4);
    // A button press.
    f.move(cellMid(5, 1));
    f.ctx.update(0.6);
    REQUIRE(rested == 5);
    f.click(cellMid(5, 1));
    CHECK(ended == 5);
    // A key press.
    f.move(cellMid(6, 1));
    f.ctx.update(0.6);
    REQUIRE(rested == 6);
    f.key(Key::Left);
    CHECK(ended == 6);
    // An edit by code (the text changed).
    f.move(cellMid(7, 1));
    f.ctx.update(0.6);
    REQUIRE(rested == 7);
    f.te.document().replace({{0, 0}, {0, 0}}, "z");
    f.ctx.update(0);
    CHECK(ended == 7);
    // The pointer leaves the TextEdit (from the next layout).
    f.move(cellMid(8, 1));
    f.ctx.update(0.6);
    REQUIRE(rested == 8);
    f.ptr(PointerAction::Leave, {-1, -1});
    CHECK(ended == 8);
    // setDocument (from the next layout).
    f.move(cellMid(8, 1));
    f.ctx.update(0.6);
    REQUIRE(rested == 9);
    f.te.setDocument(std::make_shared<wb::TextDocument>(numberedLines(40)));
    CHECK(ended == 8);
    f.ctx.update(0);
    CHECK(ended == 9);
    // Nothing more without a rest.
    f.ctx.update(1);
    f.key(Key::Right);
    CHECK(ended == 9);
    CHECK(rested == 9);
}

TEST_CASE("viewChanged follows scrolls and edits") {
    Fixture f(numberedLines(50));
    int changes = 0;
    f.te.onViewChanged([&] { ++changes; });
    f.ctx.update(0);
    CHECK(changes == 0);
    f.te.setScrollOffset({0, kLine});
    f.ctx.update(0);
    CHECK(changes == 1);
    f.focus();
    const int afterFocus = changes;
    f.te.setSelection(caretAt(3, 0));
    f.type("abc");
    CHECK(changes == afterFocus + 1);
    f.ctx.update(0);
    CHECK(changes == afterFocus + 1);
    f.te.setFoldRegions({{10, 12}});
    f.te.fold(10);
    f.ctx.update(0);
    CHECK(changes == afterFocus + 2);
    f.win.resize({500, 400});
    f.ctx.update(0);
    CHECK(changes == afterFocus + 3);
    f.ctx.update(0);
    CHECK(changes == afterFocus + 3);
}

TEST_CASE("the context menu offers the editing actions and the host's items") {
    Fixture f("hello world");
    wb::Menu* m = f.te.contextMenu();
    REQUIRE(m != nullptr);
    CHECK(m->window() == &f.win);
    int opening = 0, wentTo = 0;
    TextPosition openedAt{99, 99};
    f.te.onContextMenuOpening([&](wb::Menu& menu, TextPosition at) {
        ++opening;
        openedAt = at;
        menu.addAction("Go to Definition", [&] { ++wentTo; });
    });
    f.focus();
    f.te.setSelection(caretAt(0, 11));
    f.type("!");
    f.platform.clipboard = "pasted";
    f.rightClick(cellMid(0, 3));
    REQUIRE(m->isOpen());
    CHECK(opening == 1);
    CHECK(openedAt == TextPosition{0, 3});
    CHECK(itemTexts(*m) == std::vector<std::string>{"Undo", "Redo", "Cut", "Copy", "Paste", "Select All", "Find...",
                                                  "Go to Definition"});
    CHECK(itemNamed(*m, "Undo")->enabled());
    CHECK_FALSE(itemNamed(*m, "Redo")->enabled());
    CHECK(itemNamed(*m, "Paste")->enabled());
    int separators = 0;
    for (auto& c : m->children())
        for (auto& g : c->children())
            if (dynamic_cast<wb::Separator*>(g.get())) ++separators;
    CHECK(separators == 2);
    // Select All runs as input.
    int selChanges = 0;
    f.te.onSelectionChanged([&] { ++selChanges; });
    f.click(itemNamed(*m, "Select All")->bounds().center());
    CHECK_FALSE(m->isOpen());
    CHECK(f.te.selections().front().range() == wb::TextRange{{0, 0}, {0, 12}});
    CHECK(selChanges == 1);
    CHECK(f.te.hasFocus());
    // Opened again: refilled, not appended to.
    f.rightClick(cellMid(0, 3));
    REQUIRE(m->isOpen());
    CHECK(itemTexts(*m).size() == 8);
    f.click(itemNamed(*m, "Go to Definition")->bounds().center());
    CHECK(wentTo == 1);
    // Undo through the menu.
    f.rightClick(cellMid(0, 3));
    f.click(itemNamed(*m, "Undo")->bounds().center());
    CHECK(f.te.text() == "hello world");
    // Read-only hides the editing items.
    f.te.setReadOnly(true);
    f.rightClick(cellMid(0, 3));
    REQUIRE(m->isOpen());
    CHECK(itemTexts(*m) == std::vector<std::string>{"Copy", "Select All", "Find...", "Go to Definition"});
    f.key(Key::Escape);
    CHECK_FALSE(m->isOpen());
    // A host menu replaces it: the TextEdit neither fills it nor emits.
    auto& own = f.win.overlay().add<wb::Menu>();
    own.addAction("Mine", [] {});
    f.te.setContextMenu(&own);
    f.rightClick(cellMid(0, 3));
    CHECK(own.isOpen());
    CHECK_FALSE(m->isOpen());
    CHECK(itemTexts(own) == std::vector<std::string>{"Mine"});
    CHECK(opening == 4);
}

TEST_CASE("a right click outside the selection moves the caret") {
    Fixture f("alpha beta\ngamma delta\nepsilon");
    f.focus();
    f.te.setSelection({{0, 1}, {0, 8}});
    int selChanges = 0;
    f.te.onSelectionChanged([&] { ++selChanges; });
    // Inside the selection: kept.
    f.rightClick(cellMid(0, 4));
    CHECK(f.te.selections().size() == 1);
    CHECK(f.te.selections().front().range() == wb::TextRange{{0, 1}, {0, 8}});
    CHECK(selChanges == 0);
    f.key(Key::Escape);
    // Outside every selection: one caret there.
    f.te.setSelections({{{0, 1}, {0, 3}}, caretAt(2, 2)}, 0);
    f.rightClick(cellMid(1, 3));
    CHECK(f.te.selections().size() == 1);
    CHECK(f.te.caret() == TextPosition{1, 3});
    CHECK(selChanges == 1);
    CHECK(f.te.contextMenu()->isOpen());
}

TEST_CASE("the context menu moves with the TextEdit to another window") {
    Fixture f("text");
    wb::Menu* m = f.te.contextMenu();
    REQUIRE(m != nullptr);
    wb::Window& w2 = f.ctx.createWindow({.size = {300, 300}});
    auto& col2 = w2.root().add<wb::Column>();
    int opening = 0;
    f.te.onContextMenuOpening([&](wb::Menu&, TextPosition) { ++opening; });
    REQUIRE(f.te.moveTo(col2));
    f.ctx.update(0);
    REQUIRE(f.te.contextMenu() != nullptr);
    CHECK(f.te.contextMenu()->window() == &w2);
    f.ctx.queueEvent(w2.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, cellMid(0, 1), 2, 0, 1, {}});
    f.ctx.update(0);
    CHECK(f.te.contextMenu()->isOpen());
    CHECK(opening == 1);
}

TEST_CASE("removing the TextEdit from a hoverRested handler is safe") {
    Fixture f(numberedLines(10));
    wb::Popup& p = f.popup();
    REQUIRE(f.te.openPopupAt(p, {1, 1}) == &p);
    f.ctx.update(0);
    int views = 0;
    f.te.onViewChanged([&] { ++views; });
    f.te.onHoverRested([&](TextPosition, wb::Rect) { f.te.remove(); });
    f.move(cellMid(8, 3));  // away from the popup below row 1
    f.ctx.update(0.6);
    CHECK(f.col.children().empty());
    CHECK_FALSE(p.isOpen());
    f.ctx.update(1);
    f.move(cellMid(3, 3));
    f.ctx.update(1);

    // From the other handlers too.
    Fixture g(numberedLines(50));
    wb::Popup& q = g.popup();
    g.te.onViewChanged([&] { g.te.remove(); });
    REQUIRE(g.te.openPopupAt(q, {1, 1}) == &q);
    g.te.setScrollOffset({0, kLine});
    g.ctx.update(0);
    CHECK(g.col.children().empty());
    g.ctx.update(1);

    Fixture h(numberedLines(10));
    wb::Popup& r = h.popup();
    REQUIRE(h.te.openPopupAt(r, {1, 1}) == &r);
    h.ctx.update(0);
    r.onClosed([&] { h.te.remove(); });
    h.te.closePopups();
    CHECK_FALSE(r.isOpen());
    h.ctx.update(0);
    CHECK(h.col.children().empty());

    Fixture k("abc");
    k.te.onContextMenuOpening([&](wb::Menu&, TextPosition) { k.te.remove(); });
    k.rightClick(cellMid(0, 1));
    k.ctx.update(0);
    CHECK(k.col.children().empty());
    k.ctx.update(0);
}

TEST_CASE("a right click on the find bar never opens the editing menu") {
    Fixture f("hello world");
    f.focus();
    f.te.openFind(false);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.te.findBar() != nullptr);
    wb::TextField* field = nullptr;
    std::vector<wb::Widget*> stack{f.te.findBar()};
    while (!stack.empty() && !field) {
        wb::Widget* w = stack.back();
        stack.pop_back();
        if (!w->visible()) continue;  // the hidden replace row
        if (auto* tf = dynamic_cast<wb::TextField*>(w)) field = tf;
        for (auto& c : w->children()) stack.push_back(c.get());
    }
    REQUIRE(field != nullptr);
    int opening = 0;
    f.te.onContextMenuOpening([&](wb::Menu&, TextPosition) { ++opening; });
    f.platform.clipboard = "PASTED";
    f.rightClick(field->bounds().center());
    REQUIRE(f.te.contextMenu() != nullptr);
    CHECK_FALSE(f.te.contextMenu()->isOpen());
    CHECK(opening == 0);
    // Nothing acted on the document either (no Paste there).
    f.ctx.update(0);
    CHECK(f.te.text() == "hello world");
    // From the keyboard with the find field focused: nothing either.
    field->focus();
    f.key(Key::Menu);
    CHECK_FALSE(f.te.contextMenu()->isOpen());
    CHECK(opening == 0);
    // The text itself still has it.
    f.rightClick(cellMid(0, 2));
    CHECK(f.te.contextMenu()->isOpen());
    CHECK(opening == 1);
}

TEST_CASE("a host menu opened from gutterPressed stays open") {
    Fixture f(numberedLines(10));
    f.te.addGutter("bp", 16);
    f.ctx.update(0);
    auto& host = f.win.overlay().add<wb::Menu>();
    host.addAction("Toggle Breakpoint", [] {});
    std::size_t pressedLine = 99;
    f.te.onGutterPressed([&](std::string_view, std::size_t line, const wb::PointerEvent& e) {
        pressedLine = line;
        if (e.button == 2) host.showAt(f.te, e.pos);
    });
    f.rightClick({kX + 4, rowTop(2) + 4});
    CHECK(pressedLine == 2);
    CHECK(host.isOpen());
    REQUIRE(f.te.contextMenu() != nullptr);
    CHECK_FALSE(f.te.contextMenu()->isOpen());
    f.key(Key::Escape);
    CHECK_FALSE(host.isOpen());
    // Without a host menu a gutter right click opens nothing; the caret stays.
    Fixture g(numberedLines(10));
    g.te.addGutter("bp", 16);
    g.te.setSelection(caretAt(5, 1));
    g.ctx.update(0);
    g.rightClick({kX + 4, rowTop(2) + 4});
    CHECK_FALSE(g.te.contextMenu()->isOpen());
    CHECK(g.te.caret() == TextPosition{5, 1});
}

TEST_CASE("closePopups leaves a popup another TextEdit now tracks") {
    Fixture f(numberedLines(10));
    wb::TextEdit& other = f.col.add<wb::TextEdit>("other text");
    f.ctx.update(0);
    wb::Popup& p = f.popup();
    REQUIRE(f.te.openPopupAt(p, {1, 1}) == &p);
    REQUIRE(other.openPopupAt(p, {0, 2}) == &p);
    f.ctx.update(0);
    CHECK(p.anchor() == &other);
    f.te.closePopups();
    CHECK(p.isOpen());
    other.closePopups();
    CHECK_FALSE(p.isOpen());
}

TEST_CASE("clearing a host context menu reinstalls the TextEdit's own") {
    Fixture f("abc");
    wb::Menu* own = f.te.contextMenu();
    REQUIRE(own != nullptr);
    auto& host = f.win.overlay().add<wb::Menu>();
    host.addAction("Mine", [] {});
    f.te.setContextMenu(&host);
    f.ctx.update(0);
    CHECK(f.te.contextMenu() == &host);
    f.te.setContextMenu(nullptr);
    // The next context click finds it installed again (and the next layout of the TextEdit
    // reinstalls it too).
    f.rightClick(cellMid(0, 1));
    CHECK(f.te.contextMenu() == own);
    CHECK(own->isOpen());
    CHECK(itemTexts(*own).size() == 7);
    f.key(Key::Escape);
    f.te.setContextMenu(&host);
    f.te.setContextMenu(nullptr);
    f.te.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.te.contextMenu() == own);
}

TEST_CASE("no hover rests while composing") {
    Fixture f(numberedLines(10));
    int rested = 0;
    f.te.onHoverRested([&](TextPosition, wb::Rect) { ++rested; });
    f.focus();
    f.te.setSelection(caretAt(0, 2));
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"ka", -1, -1});
    f.ctx.update(0);
    REQUIRE(f.te.composing());
    f.move(cellMid(5, 2));
    f.ctx.update(1);
    f.move(cellMid(6, 1));
    f.ctx.update(1);
    CHECK(rested == 0);
    // A hover resting when a composition starts never reports.
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"", -1, -1});
    f.ctx.update(0);
    REQUIRE_FALSE(f.te.composing());
    f.move(cellMid(7, 1));
    f.ctx.update(0.3);
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"ka", -1, -1});
    f.ctx.update(0.3);
    f.ctx.update(1);
    CHECK(rested == 0);
}

TEST_CASE("setEditMenu(false) lets the host's and the ancestors' menus open over the text") {
    Fixture f("alpha beta");
    CHECK(f.te.editMenu());
    wb::Menu* own = f.te.contextMenu();
    REQUIRE(own != nullptr);
    auto countMenus = [&] {
        int n = 0;
        for (auto& c : f.win.overlay().children())
            if (dynamic_cast<wb::Menu*>(c.get())) ++n;
        return n;
    };
    auto& panel = f.win.overlay().add<wb::Menu>();
    panel.addAction("Panel", [] {});
    f.col.setContextMenu(&panel);
    // On (the default): the TextEdit's own menu shadows the ancestor's.
    f.rightClick(cellMid(0, 2));
    CHECK(own->isOpen());
    CHECK_FALSE(panel.isOpen());
    f.key(Key::Escape);
    // Off: no own menu, kept off through layouts and context clicks.
    CHECK(&f.te.setEditMenu(false) == &f.te);
    CHECK_FALSE(f.te.editMenu());
    CHECK(f.te.contextMenu() == nullptr);
    f.te.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.te.contextMenu() == nullptr);
    CHECK(countMenus() == 1);  // the panel's only
    int opening = 0;
    f.te.onContextMenuOpening([&](wb::Menu&, TextPosition) { ++opening; });
    f.te.setSelection(caretAt(0, 0));
    f.rightClick(cellMid(0, 6));
    CHECK(panel.isOpen());
    CHECK(opening == 0);
    CHECK(f.te.caret() == TextPosition{0, 6});  // the secondary press still places the caret
    CHECK(f.te.contextMenu() == nullptr);
    f.key(Key::Escape);
    // A host menu set on the TextEdit opens, and stays when the host clears it (nothing reinstalls).
    auto& host = f.win.overlay().add<wb::Menu>();
    host.addAction("Mine", [] {});
    f.te.setContextMenu(&host);
    f.rightClick(cellMid(0, 2));
    CHECK(host.isOpen());
    CHECK(itemTexts(host) == std::vector<std::string>{"Mine"});
    f.key(Key::Escape);
    f.te.setContextMenu(nullptr);
    f.te.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.te.contextMenu() == nullptr);
    // On again: built and installed by the next layout, and it opens with the editing items.
    f.te.setEditMenu(true);
    f.te.invalidateLayout();
    f.ctx.update(0);
    wb::Menu* again = f.te.contextMenu();
    REQUIRE(again != nullptr);
    CHECK(again != &panel);
    CHECK(again != &host);
    f.rightClick(cellMid(0, 2));
    CHECK(again->isOpen());
    CHECK_FALSE(panel.isOpen());
    CHECK(itemTexts(*again).size() == 7);
    CHECK(opening == 1);
    f.key(Key::Escape);
    // Turned off while a host menu is installed: the host's stays.
    f.te.setContextMenu(&host);
    f.te.setEditMenu(false);
    CHECK(f.te.contextMenu() == &host);
}

TEST_CASE("setEditMenu(false) while the own menu is open closes it and returns focus to the TextEdit") {
    Fixture f("alpha beta");
    wb::Menu* own = f.te.contextMenu();
    REQUIRE(own != nullptr);
    f.rightClick(cellMid(0, 2));
    REQUIRE(own->isOpen());
    f.te.setEditMenu(false);
    f.ctx.update(0);
    CHECK(f.te.hasFocus());
    for (auto& c : f.win.overlay().children())
        if (auto* m = dynamic_cast<wb::Menu*>(c.get())) CHECK_FALSE(m->isOpen());
}

TEST_CASE("a plug-in that consumes a secondary press stops that click's context menu") {
    struct TakesRight : wb::TextEditPlugin {
        bool take = true;
        int seen = 0;
        bool pointerDown(wb::TextEdit&, const wb::PointerEvent& e, TextPosition) override {
            if (e.button != 2) return false;
            ++seen;
            return take;
        }
    };
    Fixture f("alpha beta");
    auto plug = std::make_shared<TakesRight>();
    f.te.addPlugin(plug);
    auto& panel = f.win.overlay().add<wb::Menu>();
    panel.addAction("Panel", [] {});
    f.col.setContextMenu(&panel);
    f.rightClick(cellMid(0, 2));
    CHECK(plug->seen == 1);
    CHECK_FALSE(f.te.contextMenu()->isOpen());
    CHECK_FALSE(panel.isOpen());
    // One-shot: a press it declines opens the menu as usual.
    plug->take = false;
    f.rightClick(cellMid(0, 2));
    CHECK(plug->seen == 2);
    CHECK(f.te.contextMenu()->isOpen());
    f.key(Key::Escape);
    // A consumed press, then the context-menu key: the key still opens it.
    plug->take = true;
    f.focus();
    f.rightClick(cellMid(0, 2));
    CHECK_FALSE(f.te.contextMenu()->isOpen());
    f.key(Key::Menu);
    CHECK(f.te.contextMenu()->isOpen());
    f.key(Key::Escape);
    // With the own menu off it suppresses the ancestors' menu too.
    f.te.setEditMenu(false);
    f.rightClick(cellMid(0, 2));
    CHECK_FALSE(panel.isOpen());
    plug->take = false;
    f.rightClick(cellMid(0, 2));
    CHECK(panel.isOpen());
}

TEST_CASE("a rested hover ends when the view moves other text under the pointer") {
    Fixture f(numberedLines(12));
    int rested = 0, ended = 0;
    f.te.onHoverRested([&](TextPosition, wb::Rect) { ++rested; });
    f.te.onHoverEnded([&] { ++ended; });
    f.te.setFoldRegions({{2, 5}, {7, 9}});  // the fold markers' column shifts the text
    f.ctx.update(0);
    REQUIRE(f.te.rectAt({3, 1}));
    f.move(f.te.rectAt({3, 1})->center());
    f.ctx.update(0.6);
    REQUIRE(rested == 1);
    // A fold below the pointer moves nothing under it: the hover goes on.
    REQUIRE(f.te.fold(7));
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(ended == 0);
    // Folding the hovered line: another line is under the still pointer, ended from the layout.
    REQUIRE(f.te.fold(2));
    f.ctx.update(0);
    CHECK(ended == 1);
    f.ctx.update(1);
    CHECK(ended == 1);
    CHECK(rested == 1);
    // Wrapping that moves the text under a resting pointer ends it as well.
    Fixture g("short\n" + std::string(200, 'x') + "\nend");
    int gEnded = 0;
    g.te.onHoverEnded([&] { ++gEnded; });
    g.move(cellMid(2, 1));
    g.ctx.update(0.6);
    g.te.setWrapMode(wb::WrapMode::Viewport);
    g.ctx.update(0);
    CHECK(gEnded == 1);
}

TEST_CASE("pointerMoved reports the cluster under a hovering pointer as it changes") {
    Fixture f(numberedLines(10));
    std::vector<std::optional<TextPosition>> moves;
    f.te.onPointerMoved([&](std::optional<TextPosition> at) { moves.push_back(at); });
    f.move(cellMid(1, 4));
    REQUIRE(moves.size() == 1);
    CHECK(moves[0] == TextPosition{1, 4});
    f.move({kX + 4.8f * kCell, rowMid(1)});  // the same cluster: nothing
    CHECK(moves.size() == 1);
    f.move(cellMid(1, 5));
    REQUIRE(moves.size() == 2);
    CHECK(moves[1] == TextPosition{1, 5});
    // Past a line's end: no cluster, reported once.
    f.move({kX + 30 * kCell, rowMid(2)});
    f.move({kX + 31 * kCell, rowMid(2)});
    REQUIRE(moves.size() == 3);
    CHECK_FALSE(moves[2].has_value());
    // From inside the handler, so a hover rest that moves on is reported after hoverEnded.
    f.move(cellMid(3, 1));
    f.ctx.update(0.6);
    {
        std::vector<std::string> order;
        wb::ScopedConnection ended = f.te.hoverEnded.connect([&] { order.push_back("ended"); });
        wb::ScopedConnection moved =
            f.te.pointerMoved.connect([&](std::optional<TextPosition>) { order.push_back("moved"); });
        f.move(cellMid(3, 2));
        CHECK(order == std::vector<std::string>{"ended", "moved"});
    }
    // Not during a drag, and touch never reports.
    const std::size_t n = moves.size();
    f.ptr(PointerAction::Down, cellMid(0, 0), 0, 1);
    f.move(cellMid(3, 4));
    f.ptr(PointerAction::Up, cellMid(3, 4));
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Touch, cellMid(4, 1)});
    f.ctx.update(0);
    CHECK(moves.size() == n);
    // A handler removing the TextEdit is safe.
    f.te.onPointerMoved([&](std::optional<TextPosition>) { f.te.remove(); });
    f.move(cellMid(5, 1));
    CHECK(f.col.children().empty());
    f.ctx.update(0);
}
