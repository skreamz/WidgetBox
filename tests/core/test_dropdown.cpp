#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p});
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true});
    c.queueEvent(w.id(), wb::KeyEvent{k, false});
    c.update(0);
}

void pad(wb::Context& c, wb::Window& w, wb::GamepadButton b) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, true});
    c.queueEvent(w.id(), wb::GamepadEvent{b, false});
    c.update(0);
}

void wheel(wb::Context& c, wb::Window& w, wb::Vec2 p, wb::Vec2 delta) {
    c.queueEvent(w.id(), wb::ScrollEvent{p, delta});
    c.update(0);
}

float bottom(wb::Rect r) { return r.y + r.h; }

std::vector<std::string> names(int n) {
    std::vector<std::string> v;
    for (int i = 0; i < n; ++i) v.push_back("item " + std::to_string(i));
    return v;
}

// Every overlay child whose typeName is "Popup".
std::vector<wb::Popup*> popups(wb::Window& w) {
    std::vector<wb::Popup*> out;
    for (auto& c : w.overlay().children())
        if (c->typeName() == "Popup") out.push_back(dynamic_cast<wb::Popup*>(c.get()));
    return out;
}

void collectItems(const wb::Widget& w, std::vector<wb::Widget*>& out) {
    for (auto& c : w.children()) {
        if (c->typeName() == "DropdownItem") out.push_back(c.get());
        collectItems(*c, out);
    }
}

// The DropdownItems of the window's (single) Dropdown list.
std::vector<wb::Widget*> items(wb::Window& w) {
    std::vector<wb::Widget*> out;
    for (wb::Popup* p : popups(w)) collectItems(*p, out);
    return out;
}

wb::ScrollArea* listOf(wb::Window& w) {
    for (wb::Popup* p : popups(w))
        for (auto& c : p->children())
            if (auto* sa = dynamic_cast<wb::ScrollArea*>(c.get())) return sa;
    return nullptr;
}

bool checked(const wb::Widget& w) { return w.state().has(wb::WidgetState::Checked); }

// A 300 x 300 window with a Dropdown at the top-left of a Column.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::Dropdown& dd;
    std::vector<std::size_t> changes;

    explicit Fixture(std::vector<std::string> list = {"alpha", "beta", "gamma"}, wb::Size size = {300, 300})
        : win(ctx.createWindow({.size = size})),
          col(win.root().add<wb::Column>()),
          dd(col.add<wb::Dropdown>(std::move(list))) {
        dd.layout().crossAlign = wb::Align::Start;
        dd.onChange([this](std::size_t i) { changes.push_back(i); });
        ctx.update(0);
    }
    wb::Widget& item(int i) { return *items(win).at(static_cast<std::size_t>(i)); }
};

}  // namespace

TEST_CASE("a Dropdown is focusable, with Role::Dropdown, a placeholder and the Button-like style") {
    Fixture f;
    CHECK(f.dd.typeName() == "Dropdown");
    CHECK(f.dd.role() == wb::Role::Dropdown);
    CHECK(f.dd.focusable());
    CHECK(f.dd.selected() == std::nullopt);
    CHECK(f.dd.selectedText().empty());
    CHECK(f.dd.items().size() == 3);
    const wb::Style& s = f.dd.style();
    CHECK(s.padding.left == 12);
    CHECK(s.padding.top == 6);
    CHECK(s.padding.right == 32);
    CHECK(s.padding.bottom == 6);
    CHECK(s.background == f.ctx.theme().tokens().palette.surfaceRaised);
    f.dd.setSelected(2);
    CHECK(f.dd.selectedText() == "gamma");
    CHECK_FALSE(f.dd.isOpen());
    CHECK(popups(f.win).empty());  // the list is created on the first open
}

TEST_CASE("clicking a Dropdown opens one item per entry below it with the selected one Checked") {
    Fixture f;
    f.dd.setSelected(1);
    f.ctx.update(0);
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    auto ps = popups(f.win);
    REQUIRE(ps.size() == 1);
    wb::Popup& p = *ps[0];
    CHECK(p.anchor() == &f.dd);
    CHECK(p.bounds().y == doctest::Approx(bottom(f.dd.bounds()) + 4));
    CHECK(p.bounds().x == doctest::Approx(f.dd.bounds().x));
    CHECK(p.bounds().w == doctest::Approx(f.dd.bounds().w));
    auto its = items(f.win);
    REQUIRE(its.size() == 3);
    CHECK_FALSE(checked(*its[0]));
    CHECK(checked(*its[1]));
    CHECK_FALSE(checked(*its[2]));
    CHECK(its[0]->focusable());
    CHECK(f.dd.hasFocus());  // a pointer open leaves focus on the Dropdown
    // The items are stacked inside the list, in order.
    CHECK(its[0]->bounds().y < its[1]->bounds().y);
    CHECK(its[1]->bounds().y < its[2]->bounds().y);
}

TEST_CASE("choosing an item selects it, closes the list and emits changed once") {
    Fixture f;
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    click(f.ctx, f.win, f.item(2).bounds().center());
    CHECK(f.dd.selected() == 2u);
    CHECK(f.dd.selectedText() == "gamma");
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.changes == std::vector<std::size_t>{2});
    CHECK(f.dd.hasFocus());
    // Re-opening shows the new selection Checked.
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    CHECK(checked(f.item(2)));
    CHECK_FALSE(checked(f.item(0)));
}

TEST_CASE("choosing the selected item emits nothing") {
    Fixture f;
    f.dd.setSelected(1);
    f.ctx.update(0);
    click(f.ctx, f.win, f.dd.bounds().center());
    click(f.ctx, f.win, f.item(1).bounds().center());
    CHECK(f.dd.selected() == 1u);
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.changes.empty());
}

TEST_CASE("clicking the Dropdown again only closes the list") {
    Fixture f;
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    click(f.ctx, f.win, f.dd.bounds().center());
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.changes.empty());
}

TEST_CASE("Enter opens with focus on the selected item, Down moves, Enter chooses and focus returns") {
    Fixture f;
    f.dd.setSelected(0);
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(f.dd.isOpen());
    CHECK(f.win.focusVisible());
    CHECK(f.item(0).hasFocus());
    key(f.ctx, f.win, wb::Key::Up);  // at the first item: consumed, focus stays in the list
    CHECK(f.item(0).hasFocus());
    CHECK(f.dd.isOpen());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.item(1).hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    key(f.ctx, f.win, wb::Key::Down);  // at the last item: consumed
    CHECK(f.item(2).hasFocus());
    key(f.ctx, f.win, wb::Key::Up);
    CHECK(f.item(1).hasFocus());
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(f.dd.selected() == 1u);
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.dd.hasFocus());
    CHECK(f.changes == std::vector<std::size_t>{1});
}

TEST_CASE("with no selection, a keyboard open focuses the first item, and Space chooses") {
    Fixture f;
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Space);
    REQUIRE(f.dd.isOpen());
    CHECK(f.item(0).hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    key(f.ctx, f.win, wb::Key::Space);
    CHECK(f.dd.selected() == 1u);
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.changes == std::vector<std::size_t>{1});
}

TEST_CASE("gamepad A opens, the D-pad moves and A chooses") {
    Fixture f;
    f.dd.setSelected(2);
    f.dd.focus();
    pad(f.ctx, f.win, wb::GamepadButton::A);
    REQUIRE(f.dd.isOpen());
    CHECK(f.item(2).hasFocus());
    pad(f.ctx, f.win, wb::GamepadButton::DPadUp);
    CHECK(f.item(1).hasFocus());
    pad(f.ctx, f.win, wb::GamepadButton::DPadUp);
    pad(f.ctx, f.win, wb::GamepadButton::DPadUp);
    CHECK(f.item(0).hasFocus());
    pad(f.ctx, f.win, wb::GamepadButton::DPadDown);
    pad(f.ctx, f.win, wb::GamepadButton::A);
    CHECK(f.dd.selected() == 1u);
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.dd.hasFocus());
    CHECK(f.changes == std::vector<std::size_t>{1});
}

TEST_CASE("Down on a Dropdown opened by the pointer moves focus into the list") {
    Fixture f;
    f.dd.setSelected(1);
    f.ctx.update(0);
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    REQUIRE(f.dd.hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.item(1).hasFocus());
}

TEST_CASE("Escape and gamepad B close without changing the selection") {
    Fixture f;
    f.dd.setSelected(0);
    f.dd.focus();
    SUBCASE("Escape") {
        key(f.ctx, f.win, wb::Key::Enter);
        key(f.ctx, f.win, wb::Key::Down);
        REQUIRE(f.item(1).hasFocus());
        key(f.ctx, f.win, wb::Key::Escape);
    }
    SUBCASE("gamepad B") {
        pad(f.ctx, f.win, wb::GamepadButton::A);
        pad(f.ctx, f.win, wb::GamepadButton::DPadDown);
        REQUIRE(f.item(1).hasFocus());
        pad(f.ctx, f.win, wb::GamepadButton::B);
    }
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.dd.selected() == 0u);
    CHECK(f.changes.empty());
    CHECK(f.dd.hasFocus());
}

TEST_CASE("a long list scrolls inside a popup that stays inside the window") {
    Fixture f(names(50), {300, 300});
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    wb::Popup& p = *popups(f.win).at(0);
    CHECK(p.bounds().h <= 300 - 2 * 4);
    CHECK(p.bounds().h <= 320);
    CHECK(bottom(p.bounds()) <= 300);
    CHECK(p.bounds().y >= 0);
    wb::ScrollArea* sa = listOf(f.win);
    REQUIRE(sa);
    CHECK(sa->contentSize().h > sa->viewportSize().h);
    auto its = items(f.win);
    REQUIRE(its.size() == 50);
    for (int i = 0; i < 100 && bottom(its.back()->bounds()) > bottom(sa->bounds()) + 0.01f; ++i)
        wheel(f.ctx, f.win, sa->bounds().center(), {0, -1});
    CHECK(bottom(its.back()->bounds()) == doctest::Approx(bottom(sa->bounds())));
    CHECK(f.dd.isOpen());
    // The last item can be chosen where it now shows.
    click(f.ctx, f.win, its.back()->bounds().center());
    CHECK(f.dd.selected() == 49u);
    CHECK(f.changes == std::vector<std::size_t>{49});
}

TEST_CASE("the list is at most 320 high in a tall window") {
    Fixture f(names(50), {300, 900});
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    CHECK(popups(f.win).at(0)->bounds().h == doctest::Approx(320));
}

TEST_CASE("a Dropdown opened from the keyboard reveals its selected item") {
    Fixture f(names(50), {300, 300});
    f.dd.setSelected(40);
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(f.dd.isOpen());
    wb::ScrollArea* sa = listOf(f.win);
    REQUIRE(sa);
    wb::Widget& it = f.item(40);
    CHECK(it.hasFocus());
    CHECK(it.bounds().y >= sa->bounds().y - 0.01f);
    CHECK(bottom(it.bounds()) <= bottom(sa->bounds()) + 0.01f);
    // Down past the bottom of the viewport scrolls the next item into view in the same layout.
    for (int i = 0; i < 9; ++i) key(f.ctx, f.win, wb::Key::Down);
    wb::Widget& last = f.item(49);
    CHECK(last.hasFocus());
    CHECK(bottom(last.bounds()) == doctest::Approx(bottom(sa->bounds())));
    // And back up to the top.
    for (int i = 0; i < 49; ++i) key(f.ctx, f.win, wb::Key::Up);
    CHECK(f.item(0).hasFocus());
    CHECK(f.item(0).bounds().y == doctest::Approx(sa->bounds().y));
}

TEST_CASE("destroying an open Dropdown removes its popup") {
    Fixture f;
    auto& b = f.col.add<wb::Button>("remove");
    b.onClick([&] { f.dd.remove(); });
    f.ctx.update(0);
    f.dd.open();
    f.ctx.update(0);
    REQUIRE(f.dd.isOpen());
    REQUIRE(popups(f.win).size() == 1);
    bool listGone = false;
    popups(f.win).at(0)->destroyed.connect([&] { listGone = true; });
    SUBCASE("directly, outside dispatch") {
        f.dd.remove();
        CHECK(listGone);
    }
    SUBCASE("deferred, from a click handler") {
        b.focus();  // the list stays open
        REQUIRE(f.dd.isOpen());
        key(f.ctx, f.win, wb::Key::Enter);  // clicked runs inside dispatch: the removal waits
        CHECK(listGone);
    }
    SUBCASE("deferred, from a timer") {
        f.ctx.addTimer(0, [&] { f.dd.remove(); });
        f.ctx.update(0);
        CHECK(listGone);
    }
    CHECK(popups(f.win).empty());
    REQUIRE(f.col.children().size() == 1);
    CHECK(f.col.children().front().get() == &b);
    key(f.ctx, f.win, wb::Key::Escape);  // nothing left on the popup stack
    f.ctx.update(1);
}

TEST_CASE("removing the popup directly leaves the Dropdown usable") {
    Fixture f;
    f.dd.open();
    f.ctx.update(0);
    REQUIRE(f.dd.isOpen());
    wb::Popup* first = popups(f.win).at(0);
    first->remove();
    CHECK_FALSE(f.dd.isOpen());
    CHECK(popups(f.win).empty());
    f.dd.open();
    f.ctx.update(0);
    REQUIRE(f.dd.isOpen());
    CHECK(popups(f.win).size() == 1);
    CHECK(items(f.win).size() == 3);
    click(f.ctx, f.win, f.item(1).bounds().center());
    CHECK(f.dd.selected() == 1u);
    f.dd.remove();
    CHECK(popups(f.win).empty());
}

TEST_CASE("a list closed by hiding the overlay is no longer open and opens again") {
    Fixture f;
    f.dd.open();
    f.ctx.update(0);
    REQUIRE(f.dd.isOpen());
    f.win.overlay().setVisible(false);
    CHECK_FALSE(f.dd.isOpen());
    f.win.overlay().setVisible(true);
    f.ctx.update(0);
    CHECK_FALSE(f.dd.isOpen());
    f.dd.open();
    f.ctx.update(0);
    CHECK(f.dd.isOpen());
}

TEST_CASE("removing a Dropdown from its changed handler while its list is open is safe") {
    Fixture f;
    f.dd.onChange([&](std::size_t) { f.dd.remove(); });
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    SUBCASE("click") { click(f.ctx, f.win, f.item(2).bounds().center()); }
    SUBCASE("keyboard") {
        key(f.ctx, f.win, wb::Key::Down);
        key(f.ctx, f.win, wb::Key::Down);
        key(f.ctx, f.win, wb::Key::Enter);
    }
    CHECK(f.changes.size() == 1);
    CHECK(f.col.children().empty());
    CHECK(popups(f.win).empty());
    f.ctx.update(1);
    key(f.ctx, f.win, wb::Key::Escape);
}

TEST_CASE("a changed handler may replace the items and re-open the list") {
    Fixture f;
    f.dd.onChange([&](std::size_t) {
        f.dd.setItems({"x", "y"});
        f.dd.open();
    });
    click(f.ctx, f.win, f.dd.bounds().center());
    click(f.ctx, f.win, f.item(1).bounds().center());
    f.ctx.update(0);
    CHECK(f.dd.isOpen());
    CHECK(f.dd.selected() == std::nullopt);  // setItems clears it
    CHECK(popups(f.win).size() == 1);
    CHECK(items(f.win).size() == 2);
}

TEST_CASE("setSelected out of range or nullopt, and setItems, clear the selection") {
    Fixture f;
    f.dd.setSelected(1);
    CHECK(f.dd.selected() == 1u);
    f.dd.setSelected(3);
    CHECK(f.dd.selected() == std::nullopt);
    f.dd.setSelected(2);
    f.dd.setSelected(std::nullopt);
    CHECK(f.dd.selected() == std::nullopt);
    f.dd.setSelected(2);
    f.dd.setItems({"one", "two", "three", "four"});
    CHECK(f.dd.selected() == std::nullopt);
    CHECK(f.dd.items().size() == 4);
    CHECK(f.changes.empty());  // neither emits
    // Changing the items of an open list closes it; the next open shows the new entries.
    f.dd.open();
    f.ctx.update(0);
    REQUIRE(f.dd.isOpen());
    f.dd.setItems({"a", "b"});
    f.ctx.update(0);
    CHECK_FALSE(f.dd.isOpen());
    f.dd.open();
    f.ctx.update(0);
    CHECK(items(f.win).size() == 2);
}

TEST_CASE("setSelected while the list is open moves the Checked item") {
    Fixture f;
    f.dd.setSelected(0);
    f.dd.open();
    f.ctx.update(0);
    CHECK(checked(f.item(0)));
    f.dd.setSelected(2);
    CHECK_FALSE(checked(f.item(0)));
    CHECK(checked(f.item(2)));
}

TEST_CASE("an empty or disabled Dropdown does not open") {
    Fixture f({});
    f.dd.open();
    f.ctx.update(0);
    CHECK_FALSE(f.dd.isOpen());
    f.dd.setItems({"a"});
    f.dd.setEnabled(false);
    f.dd.open();
    f.ctx.update(0);
    CHECK_FALSE(f.dd.isOpen());
}

TEST_CASE("destroying the window with an open list is safe") {
    auto ctx = std::make_unique<wb::Context>();
    auto& win = ctx->createWindow({.size = {300, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& dd = col.add<wb::Dropdown>(std::vector<std::string>{"a", "b"});
    bool listGone = false;
    dd.open();
    ctx->update(0);
    REQUIRE(dd.isOpen());
    popups(win).at(0)->destroyed.connect([&] { listGone = true; });
    SUBCASE("destroyWindow") {
        ctx->destroyWindow(win);
        CHECK(listGone);
        ctx->update(1);
    }
    SUBCASE("~Context") {
        ctx.reset();
        CHECK(listGone);
    }
}

TEST_CASE("a Dropdown removed with its list open inside a ScrollArea is safe") {
    Fixture f;
    auto& sa = f.col.add<wb::ScrollArea>();
    auto& dd2 = sa.add<wb::Dropdown>(names(5));
    sa.layout().preferred = wb::Size{200, 60};
    f.ctx.update(0);
    dd2.open();
    f.ctx.update(0);
    REQUIRE(dd2.isOpen());
    sa.remove();
    f.ctx.update(0);
    CHECK(popups(f.win).empty());
}

TEST_CASE("the Dropdown paints its text and a chevron arrow in the right padding") {
    Fixture f;
    f.ctx.update(0);
    const wb::Rect b = f.dd.bounds();
    const auto& dl = f.ctx.paintWindow(f.win);
    // The arrow: a 10 x 6 chevron whose right edge is 12 from the Dropdown's right edge.
    int arrow = 0;
    for (const auto& v : dl.vertices)
        if (v.pos.x > b.x + b.w - 32 && v.pos.x < b.x + b.w - 8 && v.pos.y > b.y + 2 && v.pos.y < b.y + b.h - 2)
            ++arrow;
    CHECK(arrow > 0);
}

TEST_CASE("setItems outside dispatch is safe when a focused handler removes the Dropdown") {
    Fixture f;
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(f.dd.isOpen());
    REQUIRE_FALSE(f.dd.hasFocus());  // focus is in the list
    bool gone = false;
    f.dd.destroyed.connect([&] { gone = true; });
    f.dd.focused.connect([&] { f.dd.remove(); });
    f.dd.setItems({"x"});  // closing returns focus to the Dropdown, whose handler removes it
    CHECK(gone);
    CHECK(f.col.children().empty());
    f.ctx.update(0);
    CHECK(popups(f.win).empty());
}

TEST_CASE("Tab and Left/Right in an open list close it and navigate on from the Dropdown") {
    Fixture f;
    auto& after = f.col.add<wb::Button>("after");
    f.ctx.update(0);
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(f.dd.isOpen());
    REQUIRE(f.item(0).hasFocus());
    SUBCASE("Tab") {
        key(f.ctx, f.win, wb::Key::Tab);
        CHECK(after.hasFocus());
    }
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.changes.empty());
}

TEST_CASE("Right and D-pad left in an open list move focus to the Dropdown's neighbours") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{600, 300}});
    auto& row = win.root().add<wb::Row>();
    row.layout().crossAlign = wb::Align::Start;
    auto& left = row.add<wb::Button>("left");
    auto& dd = row.add<wb::Dropdown>(std::vector<std::string>{"alpha", "beta"});
    auto& right = row.add<wb::Button>("right");
    for (wb::Widget* w : {static_cast<wb::Widget*>(&left), static_cast<wb::Widget*>(&dd),
                          static_cast<wb::Widget*>(&right)})
        w->layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    auto openFromKeyboard = [&] {
        dd.focus();
        key(ctx, win, wb::Key::Enter);
        REQUIRE(dd.isOpen());
        REQUIRE_FALSE(dd.hasFocus());
    };
    openFromKeyboard();
    key(ctx, win, wb::Key::Right);
    CHECK_FALSE(dd.isOpen());
    CHECK(right.hasFocus());
    openFromKeyboard();
    pad(ctx, win, wb::GamepadButton::DPadLeft);
    CHECK_FALSE(dd.isOpen());
    CHECK(left.hasFocus());
    openFromKeyboard();
    pad(ctx, win, wb::GamepadButton::DPadRight);
    CHECK(right.hasFocus());
    openFromKeyboard();
    key(ctx, win, wb::Key::Left);
    CHECK(left.hasFocus());
}

TEST_CASE("Up, Down, Home, End and PageDown skip disabled and hidden items") {
    Fixture f(names(8));
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(f.item(0).hasFocus());
    f.item(1).setEnabled(false);
    f.item(2).setVisible(false);
    f.item(6).setEnabled(false);
    f.item(7).setVisible(false);
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.item(3).hasFocus());
    key(f.ctx, f.win, wb::Key::Up);
    CHECK(f.item(0).hasFocus());
    key(f.ctx, f.win, wb::Key::End);
    CHECK(f.item(5).hasFocus());
    key(f.ctx, f.win, wb::Key::Down);  // nothing further: stays, consumed
    CHECK(f.item(5).hasFocus());
    f.item(0).setEnabled(false);
    key(f.ctx, f.win, wb::Key::Home);
    CHECK(f.item(3).hasFocus());
    key(f.ctx, f.win, wb::Key::PageDown);  // the page target, or the nearest before it
    CHECK(f.item(5).hasFocus());
    pad(f.ctx, f.win, wb::GamepadButton::DPadUp);
    CHECK(f.item(4).hasFocus());
    CHECK(f.dd.isOpen());
}

TEST_CASE("Home, End, PageUp and PageDown move focus within the list") {
    Fixture f(names(50), {300, 300});
    f.dd.setSelected(10);
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(f.item(10).hasFocus());
    wb::ScrollArea* sa = listOf(f.win);
    REQUIRE(sa);
    auto visible = [&](wb::Widget& w) {
        return w.bounds().y >= sa->bounds().y - 0.01f && bottom(w.bounds()) <= bottom(sa->bounds()) + 0.01f;
    };
    key(f.ctx, f.win, wb::Key::End);
    CHECK(f.item(49).hasFocus());
    CHECK(visible(f.item(49)));
    key(f.ctx, f.win, wb::Key::Home);
    CHECK(f.item(0).hasFocus());
    CHECK(visible(f.item(0)));
    const int perPage = static_cast<int>(sa->viewportSize().h / f.item(0).bounds().h);
    REQUIRE(perPage > 1);
    key(f.ctx, f.win, wb::Key::PageDown);
    CHECK(f.item(perPage).hasFocus());
    CHECK(visible(f.item(perPage)));
    key(f.ctx, f.win, wb::Key::PageUp);
    CHECK(f.item(0).hasFocus());
    key(f.ctx, f.win, wb::Key::PageUp);  // at the top: stays, consumed
    CHECK(f.item(0).hasFocus());
    CHECK(f.dd.isOpen());
}

TEST_CASE("a touch tap on an item selects it and closes the list") {
    Fixture f;
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    const wb::Vec2 at = f.item(1).bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Touch, at, 0, 5});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, at, 0, 5});
    f.ctx.update(0);
    CHECK(f.dd.selected() == 1u);
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.changes == std::vector<std::size_t>{1});
}

TEST_CASE("a touch drag on the list scrolls it without selecting") {
    Fixture f(names(50), {300, 300});
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    wb::ScrollArea* sa = listOf(f.win);
    REQUIRE(sa);
    const wb::Vec2 start = sa->bounds().center();
    auto touch = [&](PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 5});
        f.ctx.update(0);
    };
    touch(PointerAction::Down, start);
    touch(PointerAction::Move, start + wb::Vec2{0, -30});
    touch(PointerAction::Move, start + wb::Vec2{0, -60});
    touch(PointerAction::Up, start + wb::Vec2{0, -60});
    CHECK(sa->scrollOffset().y == doctest::Approx(60));
    CHECK(f.dd.selected() == std::nullopt);
    CHECK(f.dd.isOpen());
    CHECK(f.changes.empty());
}

TEST_CASE("the Dropdown placeholder colour comes from the part placeholder") {
    Fixture f;
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    const wb::Color kHint{200, 20, 120, 255};
    th->rule({"Dropdown", "", {}, "placeholder"}, {.foreground = kHint});
    f.ctx.setTheme(th);
    f.dd.setPlaceholder("Pick");
    f.ctx.update(0);
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    int n = 0;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i)
            n += dl.vertices[dl.indices[i]].color == kHint.packABGR() ? 1 : 0;
    }
    CHECK(n == 4 * 6);  // four glyph quads
}

namespace {
// Counts measure calls for item text ("item N").
struct CountingFont : wb::MonoTestFont {
    int* itemMeasures;
    explicit CountingFont(int* n) : itemMeasures(n) {}
    wb::Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                     const wb::TextOptions& opts) override {
        if (utf8.starts_with("item ")) ++*itemMeasures;
        return MonoTestFont::measure(utf8, family, size, scale, opts);
    }
};
}  // namespace

TEST_CASE("a relayout does not measure a Dropdown's items again until they change") {
    int n = 0;
    Fixture f(names(200));
    f.ctx.setFontProvider(std::make_unique<CountingFont>(&n));
    f.ctx.update(0);
    CHECK(n == 200);
    // Each step clears the Context's text cache, so n counts the Dropdown's own measure
    // requests rather than only the ones the text cache misses.
    n = 0;
    f.ctx.textCache().clear();
    f.col.add<wb::Label>("another");  // a window relayout
    f.ctx.update(0);
    CHECK(n == 0);
    f.ctx.textCache().clear();
    f.dd.setPlaceholder("Pick one");
    f.ctx.update(0);
    CHECK(n == 200);
    n = 0;
    f.ctx.textCache().clear();
    f.dd.setItems(names(3));
    f.ctx.update(0);
    CHECK(n == 3);
    n = 0;
    f.ctx.textCache().clear();
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    f.ctx.setTheme(th);
    f.ctx.update(0);
    CHECK(n == 3);  // a different theme
    n = 0;
    f.ctx.textCache().clear();
    th->rule({"Label"}, {.fontSize = 20});  // the same theme, mutated
    f.ctx.update(0);
    CHECK(n == 3);
    n = 0;
    f.ctx.textCache().clear();
    f.ctx.setUserScale(2);
    f.ctx.update(0);
    CHECK(n == 3);
    const float before = f.dd.bounds().w;
    f.dd.setItems({"a much longer entry than before"});
    f.ctx.update(0);
    CHECK(f.dd.bounds().w > before);
}

TEST_CASE("a wheel step over a long open list measures no item and moves the items") {
    int n = 0;
    Fixture f(names(200));
    f.ctx.setFontProvider(std::make_unique<CountingFont>(&n));
    f.ctx.update(0);
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    wb::ScrollArea* sa = listOf(f.win);
    REQUIRE(sa);
    std::vector<int> scrolled;
    sa->scrolled.connect([&](wb::Vec2 o) { scrolled.push_back(static_cast<int>(o.y)); });
    const wb::Rect first = f.item(0).bounds();
    const wb::Vec2 at = sa->bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, at});
    f.ctx.update(0);
    n = 0;
    wheel(f.ctx, f.win, at, {0, -1});
    CHECK(n == 0);
    CHECK(sa->scrollOffset().y == doctest::Approx(wb::ScrollArea::kWheelStep));
    CHECK(f.item(0).bounds().y == doctest::Approx(first.y - wb::ScrollArea::kWheelStep));
    CHECK(scrolled == std::vector<int>{static_cast<int>(wb::ScrollArea::kWheelStep)});
    // The hover follows the content under the resting mouse.
    int hovered = -1;
    for (int i = 0; i < 200; ++i)
        if (f.item(i).state().has(wb::WidgetState::Hovered)) hovered = i;
    REQUIRE(hovered >= 0);
    CHECK(f.item(hovered).bounds().contains(at));
}

namespace {
// A provider whose added fonts widen every text (as FontSystem::addFont can change a family).
struct AddableFont : wb::MonoTestFont {
    float widen = 1;
    std::uint64_t generation = 0;
    wb::Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                     const wb::TextOptions& opts) override {
        wb::Size s = MonoTestFont::measure(utf8, family, size, scale, opts);
        s.w *= widen;
        return s;
    }
    std::uint64_t fontsGeneration() const override { return generation; }
};
}  // namespace

TEST_CASE("a Dropdown re-measures its items after the font provider's fonts change") {
    Fixture f(names(3));
    auto font = std::make_unique<AddableFont>();
    AddableFont* p = font.get();
    f.ctx.setFontProvider(std::move(font));
    f.ctx.update(0);
    const float before = f.dd.measure({}).w;
    p->widen = 2;
    ++p->generation;  // what FontSystem::addFont does
    CHECK(f.dd.measure({}).w > before);
}

TEST_CASE("a Dropdown moved to another window opens its list there") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {300, 300}});
    auto& w2 = ctx.createWindow({.size = {300, 300}});
    auto& col1 = w1.root().add<wb::Column>();
    auto& col2 = w2.root().add<wb::Column>();
    auto& d = col1.add<wb::Dropdown>(names(3));
    ctx.update(0);
    click(ctx, w1, d.bounds().center());
    REQUIRE(d.isOpen());
    REQUIRE(popups(w1).size() == 1);
    wb::Popup* const list = popups(w1)[0];
    CHECK(d.moveTo(col2));
    CHECK_FALSE(d.isOpen());
    CHECK(popups(w1).empty());
    ctx.update(0);
    click(ctx, w2, d.bounds().center());
    auto ps = popups(w2);
    REQUIRE(ps.size() == 1);
    CHECK(ps[0] == list);  // the same list, moved (not rebuilt)
    CHECK(ps[0]->window() == &w2);
    CHECK(ps[0]->isOpen());
    CHECK(ps[0]->anchor() == &d);
    CHECK(d.isOpen());
    CHECK(popups(w1).empty());
}

// ---- Type-ahead and disabled entries ----

TEST_CASE("a closed Dropdown opens at the letter") {
    Fixture f({"alpha", "beta", "gamma", "blue"});
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::G);
    REQUIRE(f.dd.isOpen());
    CHECK(f.item(2).hasFocus());
    CHECK(f.changes.empty());
    CHECK_FALSE(f.dd.selected());
    key(f.ctx, f.win, wb::Key::Enter);  // Enter chooses
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.dd.hasFocus());
    CHECK(f.dd.selected() == std::size_t{2});
    CHECK(f.changes == std::vector<std::size_t>{2});
    // From the selected entry on, round the end.
    f.ctx.update(2);
    f.dd.setSelected(1);
    key(f.ctx, f.win, wb::Key::B);
    REQUIRE(f.dd.isOpen());
    CHECK(f.item(3).hasFocus());
    CHECK(f.dd.selected() == std::size_t{1});
}

TEST_CASE("a letter without a match leaves a closed Dropdown alone and the key unused") {
    Fixture f;
    f.dd.focus();
    int fired = 0;
    f.ctx.commands().add("x", "X", wb::Shortcut{.key = wb::Key::X}).triggered.connect([&] { ++fired; });
    key(f.ctx, f.win, wb::Key::X);
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.dd.hasFocus());
    CHECK(fired == 1);
    // It starts no prefix either: the next letter counts on its own.
    key(f.ctx, f.win, wb::Key::B);
    REQUIRE(f.dd.isOpen());
    CHECK(f.item(1).hasFocus());
}

TEST_CASE("a letter with Ctrl, Alt or Super is no type-ahead, one with Shift is") {
    for (const wb::Modifiers m : {wb::Modifiers{.ctrl = true}, wb::Modifiers{.alt = true}, wb::Modifiers{.super = true}}) {
        Fixture f;
        f.dd.focus();
        const auto press = [&](wb::Modifiers mods) {
            f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::B, true, false, mods});
            f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::B, false, false, mods});
            f.ctx.update(0);
        };
        press(m);
        CHECK_FALSE(f.dd.isOpen());
        key(f.ctx, f.win, wb::Key::Enter);
        REQUIRE(f.item(0).hasFocus());
        press(m);
        CHECK(f.item(0).hasFocus());
        press({.shift = true});
        CHECK(f.item(1).hasFocus());
    }
}

TEST_CASE("letters in an open list move the focus by a prefix, and one letter repeated cycles") {
    Fixture f({"beta", "alpha", "blue", "Black", "2 dogs"});
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::B);  // opens; the prefix goes on in the list
    REQUIRE(f.item(0).hasFocus());
    key(f.ctx, f.win, wb::Key::L);
    CHECK(f.item(2).hasFocus());
    key(f.ctx, f.win, wb::Key::A);
    CHECK(f.item(3).hasFocus());
    f.ctx.update(1.5);  // the prefix is forgotten
    key(f.ctx, f.win, wb::Key::B);
    CHECK(f.item(0).hasFocus());  // round the end
    key(f.ctx, f.win, wb::Key::B);
    CHECK(f.item(2).hasFocus());
    key(f.ctx, f.win, wb::Key::B);
    CHECK(f.item(3).hasFocus());
    f.ctx.update(1.5);
    key(f.ctx, f.win, wb::Key::Num2);
    CHECK(f.item(4).hasFocus());
    key(f.ctx, f.win, wb::Key::Z);  // nothing: stays
    CHECK(f.item(4).hasFocus());
    CHECK(f.dd.isOpen());
    CHECK(f.changes.empty());
}

TEST_CASE("a prefix typed in one list does not go on in the next") {
    Fixture f;
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::B);
    key(f.ctx, f.win, wb::Key::Escape);
    REQUIRE_FALSE(f.dd.isOpen());
    key(f.ctx, f.win, wb::Key::G);
    REQUIRE(f.dd.isOpen());
    CHECK(f.item(2).hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    key(f.ctx, f.win, wb::Key::Enter);
    key(f.ctx, f.win, wb::Key::A);
    CHECK(f.item(0).hasFocus());
}

TEST_CASE("a letter on a Dropdown opened by the pointer moves focus into the list, scrolled to the match") {
    std::vector<std::string> list = names(50);
    list.push_back("zebra");
    Fixture f(list);
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    REQUIRE(f.dd.hasFocus());
    key(f.ctx, f.win, wb::Key::Z);
    f.ctx.update(0);
    CHECK(f.item(50).hasFocus());
    CHECK(bottom(f.item(50).bounds()) <= bottom(listOf(f.win)->bounds()) + 0.01f);
    // A closed one scrolls there too.
    key(f.ctx, f.win, wb::Key::Escape);
    f.ctx.update(2);
    key(f.ctx, f.win, wb::Key::Z);
    f.ctx.update(0);
    REQUIRE(f.item(50).hasFocus());
    CHECK(bottom(f.item(50).bounds()) <= bottom(listOf(f.win)->bounds()) + 0.01f);
}

TEST_CASE("setItemEnabled and itemEnabled on a Dropdown") {
    Fixture f;
    CHECK(f.dd.itemEnabled(0));
    CHECK_FALSE(f.dd.itemEnabled(3));
    f.dd.setItemEnabled(3, false).setItemEnabled(1, false);
    CHECK(f.dd.itemEnabled(0));
    CHECK_FALSE(f.dd.itemEnabled(1));
    CHECK_FALSE(f.dd.itemEnabled(3));
    f.dd.setSelected(1);  // app code may
    CHECK(f.dd.selected() == std::size_t{1});
    f.dd.setItemEnabled(0, false);
    CHECK(f.dd.selected() == std::size_t{1});
    f.dd.setItemEnabled(0, true);
    CHECK(f.dd.itemEnabled(0));
    f.dd.setItems({"a", "b", "c"});  // enables everything
    for (std::size_t i = 0; i < 3; ++i) CHECK(f.dd.itemEnabled(i));
    CHECK(f.changes.empty());
}

TEST_CASE("a disabled Dropdown entry is not chosen by pointer, finger or key, and the list passes over it") {
    Fixture f(names(5));
    f.dd.setItemEnabled(1, false).setItemEnabled(4, false);
    click(f.ctx, f.win, f.dd.bounds().center());
    REQUIRE(f.dd.isOpen());
    CHECK(f.item(1).state().has(wb::WidgetState::Disabled));
    CHECK_FALSE(f.item(2).state().has(wb::WidgetState::Disabled));
    click(f.ctx, f.win, f.item(1).bounds().center());
    CHECK(f.dd.isOpen());
    for (const PointerAction a : {PointerAction::Down, PointerAction::Up})
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, f.item(1).bounds().center(), 0, 7});
    f.ctx.update(0);
    CHECK(f.dd.isOpen());
    CHECK_FALSE(f.dd.selected());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.item(0).hasFocus());
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.item(2).hasFocus());
    key(f.ctx, f.win, wb::Key::End);
    CHECK(f.item(3).hasFocus());
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(f.changes == std::vector<std::size_t>{3});
}

TEST_CASE("type-ahead passes over a disabled entry") {
    Fixture f({"beta", "blue", "black", "gamma"});
    f.dd.setItemEnabled(0, false).setItemEnabled(3, false);
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::G);  // the only match is disabled: unused
    CHECK_FALSE(f.dd.isOpen());
    key(f.ctx, f.win, wb::Key::B);
    REQUIRE(f.dd.isOpen());
    CHECK(f.item(1).hasFocus());
    key(f.ctx, f.win, wb::Key::B);
    CHECK(f.item(2).hasFocus());
    key(f.ctx, f.win, wb::Key::B);
    CHECK(f.item(1).hasFocus());
}

TEST_CASE("a Dropdown opens with the focus on the nearest enabled entry") {
    struct Case { std::optional<std::size_t> selected; std::vector<std::size_t> off; int focus; };
    for (const Case& c : {Case{1, {}, 1}, Case{1, {1}, 2}, Case{1, {1, 2}, 3}, Case{3, {3}, 2}, Case{3, {2, 3}, 1},
                          Case{std::nullopt, {0}, 1}}) {
        Fixture f(names(4));
        f.dd.setSelected(c.selected);
        for (const std::size_t i : c.off) f.dd.setItemEnabled(i, false);
        f.dd.focus();
        key(f.ctx, f.win, wb::Key::Enter);
        CAPTURE(c.focus);
        CHECK(f.item(c.focus).hasFocus());
        CHECK(f.dd.selected() == c.selected);
        if (c.selected) CHECK(checked(f.item(static_cast<int>(*c.selected))));
    }
}

TEST_CASE("all entries disabled in a Dropdown") {
    Fixture f({"alpha", "beta"});
    f.dd.setSelected(0);
    f.dd.setItemEnabled(0, false).setItemEnabled(1, false);
    auto& other = f.col.add<wb::Button>("other");
    f.ctx.update(0);
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::A);
    CHECK_FALSE(f.dd.isOpen());
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(f.dd.isOpen());
    CHECK(listOf(f.win)->hasFocus());
    for (const wb::Key k : {wb::Key::Down, wb::Key::Up, wb::Key::Home, wb::Key::End, wb::Key::PageDown,
                            wb::Key::PageUp, wb::Key::A, wb::Key::Enter, wb::Key::Space}) {
        key(f.ctx, f.win, k);
        CHECK(f.dd.isOpen());
        CHECK(listOf(f.win)->hasFocus());
    }
    pad(f.ctx, f.win, wb::GamepadButton::DPadDown);
    CHECK(listOf(f.win)->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(f.dd.isOpen());
    CHECK(f.dd.hasFocus());
    // Tab leaves it as it leaves an entry.
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(listOf(f.win)->hasFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK_FALSE(f.dd.isOpen());
    CHECK(other.hasFocus());
    CHECK(f.changes.empty());
    CHECK(f.dd.selected() == std::size_t{0});
}

TEST_CASE("an open Dropdown list follows setItemEnabled, and its focus is not lost") {
    Fixture f(names(4));
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    key(f.ctx, f.win, wb::Key::Down);
    REQUIRE(f.item(1).hasFocus());
    f.dd.setItemEnabled(1, false);
    CHECK(f.item(1).state().has(wb::WidgetState::Disabled));
    CHECK(f.item(2).hasFocus());
    f.dd.setItemEnabled(3, false);
    CHECK(f.item(2).hasFocus());
    f.dd.setItemEnabled(2, false);
    CHECK(f.item(0).hasFocus());
    f.dd.setItemEnabled(0, false);
    CHECK(listOf(f.win)->hasFocus());
    CHECK(f.dd.isOpen());
    f.dd.setItemEnabled(3, true);
    CHECK_FALSE(f.item(3).state().has(wb::WidgetState::Disabled));
    CHECK(f.item(3).hasFocus());
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(f.changes == std::vector<std::size_t>{3});
}

TEST_CASE("an entry disabled while it is pressed is not chosen") {
    Fixture f;
    click(f.ctx, f.win, f.dd.bounds().center());
    const wb::Vec2 at = f.item(1).bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, at});
    f.ctx.update(0);
    f.dd.setItemEnabled(1, false);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, at});
    f.ctx.update(0);
    CHECK(f.changes.empty());
    CHECK(f.dd.isOpen());
}

TEST_CASE("a blurred handler may remove the Dropdown while setItemEnabled moves the focus") {
    Fixture f;
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(f.item(0).hasFocus());
    f.item(0).blurred.connect([&] { f.dd.remove(); });
    f.dd.setItemEnabled(0, false);
    f.ctx.update(0);
    CHECK(f.col.children().empty());
    CHECK(popups(f.win).empty());
}

TEST_CASE("Down and Up at a Dropdown list's ends show the focused entry again") {
    for (const bool last : {true, false}) {
        CAPTURE(last);
        Fixture f(names(50));
        const int i = last ? 49 : 0;
        f.dd.setSelected(static_cast<std::size_t>(i));
        f.dd.focus();
        key(f.ctx, f.win, wb::Key::Enter);
        f.ctx.update(0);
        wb::ScrollArea* sa = listOf(f.win);
        REQUIRE(sa);
        const auto inView = [&] {
            const wb::Rect r = f.item(i).bounds(), b = sa->bounds();
            return r.y >= b.y - 0.01f && bottom(r) <= bottom(b) + 0.01f;
        };
        REQUIRE(f.item(i).hasFocus());
        REQUIRE(inView());
        for (const bool jump : {false, true}) {
            wheel(f.ctx, f.win, sa->bounds().center(), {0, last ? 5.f : -5.f});
            REQUIRE_FALSE(inView());
            if (jump) key(f.ctx, f.win, last ? wb::Key::End : wb::Key::Home);
            else key(f.ctx, f.win, last ? wb::Key::Down : wb::Key::Up);
            f.ctx.update(0);
            CHECK(f.item(i).hasFocus());
            CHECK(inView());
        }
    }
}

TEST_CASE("a Dropdown list without an enabled entry uses up the keys an entry does") {
    Fixture f({"alpha", "beta"});
    f.dd.setItemEnabled(0, false).setItemEnabled(1, false);
    int fired = 0;
    for (const wb::Key k : {wb::Key::Home, wb::Key::End, wb::Key::PageUp, wb::Key::PageDown})
        f.ctx.commands()
            .add("k" + std::to_string(static_cast<int>(k)), "K", wb::Shortcut{.key = k})
            .triggered.connect([&] { ++fired; });
    f.dd.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    REQUIRE(listOf(f.win)->hasFocus());
    for (const wb::Key k : {wb::Key::Home, wb::Key::End, wb::Key::PageUp, wb::Key::PageDown}) key(f.ctx, f.win, k);
    CHECK(fired == 0);
    CHECK(listOf(f.win)->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    key(f.ctx, f.win, wb::Key::Home);  // the shortcut works
    CHECK(fired == 1);
}
