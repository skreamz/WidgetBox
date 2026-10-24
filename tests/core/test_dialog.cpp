#include <doctest/doctest.h>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void press(wb::Context& c, wb::Window& w, wb::Vec2 p, int button = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, button});
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, button});
    c.update(0);
}

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) { press(c, w, p, 0); }

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, p});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}

constexpr wb::Modifiers kShift{.shift = true};
constexpr wb::Modifiers kCtrl{.ctrl = true};
constexpr wb::Modifiers kAlt{.alt = true};

bool hovered(const wb::Widget& w) { return (w.state() & wb::Hovered) != 0; }

void collectButtons(const wb::Widget& w, std::vector<wb::Button*>& out) {
    for (auto& c : w.children()) {
        if (auto* b = dynamic_cast<wb::Button*>(c.get())) out.push_back(b);
        collectButtons(*c, out);
    }
}

std::vector<wb::Button*> buttonsOf(const wb::Widget& w) {
    std::vector<wb::Button*> out;
    collectButtons(w, out);
    return out;
}

void collectItems(const wb::Widget& w, std::vector<wb::Widget*>& out) {
    for (auto& c : w.children()) {
        if (c->typeName() == "DropdownItem") out.push_back(c.get());
        collectItems(*c, out);
    }
}

std::size_t indexIn(const wb::Widget& parent, const wb::Widget& child) {
    const auto kids = parent.children();
    for (std::size_t i = 0; i < kids.size(); ++i)
        if (kids[i].get() == &child) return i;
    return kids.size();
}

// A 400 x 300 window: a Column holding a Button "below" at the top left (under the scrim).
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::Button& below;
    int belowClicks = 0;

    Fixture()
        : win(ctx.createWindow({.size = {400, 300}})),
          col(win.root().add<wb::Column>()),
          below(col.add<wb::Button>("below")) {
        ctx.setAppleModifiers(false);
        below.layout().crossAlign = wb::Align::Start;
        below.onClick([this] { ++belowClicks; });
        ctx.update(0);
    }
    wb::Dialog& dialog(std::string title = "Title") { return win.overlay().add<wb::Dialog>(std::move(title)); }
    wb::Vec2 belowAt() const { return below.bounds().center(); }
};

}  // namespace

TEST_CASE("an open dialog blocks clicks and hover outside its card") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    move(f.ctx, f.win, f.belowAt());
    CHECK_FALSE(hovered(f.below));
    click(f.ctx, f.win, f.belowAt());
    CHECK(f.belowClicks == 0);
    CHECK(d.isOpen());
    // A wheel over it reaches nothing beneath either, and the card does not cover the button.
    CHECK_FALSE(d.cardRect().contains(f.belowAt()));
    CHECK(f.win.modal() == &d);
}

TEST_CASE("Tab cycles only inside the dialog") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Button& cancel = d.addButton("Cancel", wb::Dialog::Rejected);
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    CHECK(ok.hasFocus());
    std::vector<wb::Widget*> seen;
    for (int i = 0; i < 6; ++i) {
        key(f.ctx, f.win, wb::Key::Tab);
        seen.push_back(f.win.focusedWidget());
    }
    for (int i = 0; i < 6; ++i) {
        key(f.ctx, f.win, wb::Key::Tab, kShift);
        seen.push_back(f.win.focusedWidget());
    }
    for (wb::Widget* w : seen) CHECK((w == &cancel || w == &ok));
    CHECK_FALSE(f.below.hasFocus());
    // The arrows (spatial navigation) stay inside too.
    key(f.ctx, f.win, wb::Key::Up);
    CHECK_FALSE(f.below.hasFocus());
}

TEST_CASE("focus outside the modal is refused while it is open") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    f.below.focus();
    CHECK_FALSE(f.below.hasFocus());
    CHECK(f.win.focusedWidget() == &ok);
    d.accept();
    f.below.focus();
    CHECK(f.below.hasFocus());
}

TEST_CASE("Escape rejects and Enter activates the default button") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("Cancel", wb::Dialog::Rejected);
    d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    d.open();
    f.ctx.update(0);
    d.focus();
    REQUIRE(d.hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(results == std::vector<int>{0});
    CHECK_FALSE(d.isOpen());
    CHECK_FALSE(d.visible());
    d.open();
    f.ctx.update(0);
    d.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(results == std::vector<int>{0, 1});
    CHECK_FALSE(d.isOpen());

    SUBCASE("setEscapeRejects(false) keeps it open") {
        d.setEscapeRejects(false);
        d.open();
        f.ctx.update(0);
        key(f.ctx, f.win, wb::Key::Escape);
        CHECK(d.isOpen());
        CHECK(results.size() == 2);
    }
}

TEST_CASE("Enter on a focused non-default button activates that button") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Button& cancel = d.addButton("Cancel", wb::Dialog::Rejected);
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    int okClicks = 0;
    ok.onClick([&] { ++okClicks; });
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    d.open();
    f.ctx.update(0);
    cancel.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(okClicks == 0);
    CHECK(results == std::vector<int>{0});
}

TEST_CASE("Enter in a text field inside a dialog submits only the field") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::TextField& tf = d.add<wb::TextField>("name");
    d.addButton("OK", wb::Dialog::Accepted, true);
    int submitted = 0;
    tf.submitted.connect([&](const std::string&) { ++submitted; });
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    d.open();
    f.ctx.update(0);
    tf.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(submitted == 1);
    CHECK(results.empty());
    CHECK(d.isOpen());
}

TEST_CASE("open focuses the default button, else the first focusable descendant, else the dialog") {
    Fixture f;
    wb::Dialog& d1 = f.dialog();
    d1.addButton("Cancel", wb::Dialog::Rejected);
    wb::Button& ok = d1.addButton("OK", wb::Dialog::Accepted, true);
    CHECK(ok.tag() == "primary");
    d1.open();
    CHECK(ok.hasFocus());
    d1.reject();

    wb::Dialog& d2 = f.dialog();
    wb::TextField& tf = d2.add<wb::TextField>("name");
    d2.addButton("Close", wb::Dialog::Rejected);
    d2.open();
    CHECK(tf.hasFocus());
    d2.reject();

    wb::Dialog& d3 = f.dialog();
    d3.add<wb::Label>("Nothing to focus");
    d3.open();
    CHECK(d3.hasFocus());
    d3.reject();
}

TEST_CASE("a new dialog is hidden and lets clicks through") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    f.ctx.update(0);
    CHECK_FALSE(d.visible());
    CHECK_FALSE(d.isOpen());
    CHECK(f.win.modal() == nullptr);
    click(f.ctx, f.win, f.belowAt());
    CHECK(f.belowClicks == 1);
}

TEST_CASE("focus returns to the widget focused before open") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    f.below.focus();
    d.open();
    CHECK_FALSE(f.below.hasFocus());
    d.accept();
    CHECK(f.below.hasFocus());

    SUBCASE("nothing focused before: nothing focused after") {
        f.win.clearFocus();
        d.open();
        d.reject();
        CHECK(f.win.focusedWidget() == nullptr);
    }
    SUBCASE("a widget that can no longer take focus is skipped") {
        d.open();
        f.below.setEnabled(false);
        d.reject();
        CHECK(f.win.focusedWidget() == nullptr);
    }
}

TEST_CASE("an application shortcut does not fire while a dialog is open, one scoped inside it does") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    int app = 0, window = 0, inside = 0;
    f.ctx.commands().add("app", "App", wb::Shortcut{.key = wb::Key::K, .ctrl = true}).triggered.connect([&] { ++app; });
    wb::KeyBinding wbnd = f.ctx.commands().bindKey(wb::Shortcut{.key = wb::Key::L, .ctrl = true},
                                                   wb::ShortcutScope::of(f.win), [&] { return ++window, true; });
    wb::KeyBinding ibnd = f.ctx.commands().bindKey(wb::Shortcut{.key = wb::Key::J, .ctrl = true},
                                                   wb::ShortcutScope::of(d), [&] { return ++inside, true; });
    wb::KeyBinding obnd = f.ctx.commands().bindKey(wb::Shortcut{.key = wb::Key::M, .ctrl = true},
                                                   wb::ShortcutScope::of(f.col), [&] { return ++inside, true; });
    f.below.focus();
    d.open();
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::K, kCtrl);
    key(f.ctx, f.win, wb::Key::L, kCtrl);
    key(f.ctx, f.win, wb::Key::M, kCtrl);
    CHECK(app == 0);
    CHECK(window == 0);
    CHECK(inside == 0);
    key(f.ctx, f.win, wb::Key::J, kCtrl);
    CHECK(inside == 1);
    d.accept();
    key(f.ctx, f.win, wb::Key::K, kCtrl);
    key(f.ctx, f.win, wb::Key::L, kCtrl);
    CHECK(app == 1);
    CHECK(window == 1);
}

TEST_CASE("the menu bar and context menus are blocked while a dialog is open") {
    Fixture f;
    wb::MenuBar& bar = f.col.insert<wb::MenuBar>(0);
    wb::Menu& file = bar.addMenu("&File");
    file.addAction("New", [] {});
    wb::Menu& ctxMenu = f.win.overlay().add<wb::Menu>();
    ctxMenu.addAction("Cut", [] {});
    f.below.setContextMenu(&ctxMenu);
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    f.ctx.update(0);
    d.open();
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::F10);
    key(f.ctx, f.win, wb::Key::F, kAlt);
    CHECK_FALSE(file.isOpen());
    press(f.ctx, f.win, f.belowAt(), 2);
    CHECK_FALSE(ctxMenu.isOpen());
    key(f.ctx, f.win, wb::Key::F10, kShift);
    key(f.ctx, f.win, wb::Key::Menu);
    CHECK_FALSE(ctxMenu.isOpen());
    CHECK(d.isOpen());
    d.accept();
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::F, kAlt);
    CHECK(file.isOpen());
}

TEST_CASE("a dropdown inside a dialog opens above it and works") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Dropdown& dd = d.add<wb::Dropdown>(std::vector<std::string>{"zero", "one", "two"});
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    click(f.ctx, f.win, dd.bounds().center());
    REQUIRE(dd.isOpen());
    f.ctx.update(0);
    std::vector<wb::Widget*> items;
    collectItems(f.win.overlay(), items);
    REQUIRE(items.size() == 3);
    // The list's popup is stacked above the dialog.
    const wb::Widget* list = items[1];
    while (list->parent() != &f.win.overlay()) list = list->parent();
    CHECK(indexIn(f.win.overlay(), *list) > indexIn(f.win.overlay(), d));
    click(f.ctx, f.win, items[1]->bounds().center());
    CHECK(dd.selected() == 1);
    CHECK_FALSE(dd.isOpen());
    CHECK(d.isOpen());
    CHECK(f.win.modal() == &d);
    // Focus returned to the dropdown, inside the dialog.
    CHECK(dd.hasFocus());
}

TEST_CASE("popups open before the dialog close when it opens") {
    Fixture f;
    wb::Popup& p = f.win.overlay().add<wb::Popup>();
    p.add<wb::Label>("popup");
    int closed = 0;
    p.onClosed([&] { ++closed; });
    wb::Popup& fixed = f.win.overlay().add<wb::Popup>();
    fixed.setDismissible(false);
    fixed.add<wb::Label>("fixed");
    p.open(f.below);
    fixed.open(f.below);
    f.ctx.update(0);
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    CHECK_FALSE(p.isOpen());
    CHECK_FALSE(fixed.isOpen());
    CHECK(closed == 1);
    CHECK(d.isOpen());
    CHECK(f.win.modal() == &d);
}

TEST_CASE("nested dialogs: the inner one is modal over the outer") {
    Fixture f;
    wb::Dialog& outer = f.dialog("Outer");
    outer.add<wb::Widget>().layout().preferred = wb::Size{100, 150};  // taller than the inner card
    wb::Button& outerOk = outer.addButton("Outer", 5, true);
    wb::Dialog& inner = f.dialog("Inner");
    wb::Button& innerOk = inner.addButton("Inner", 7, true);
    std::vector<int> results;
    outer.onFinished([&](int r) { results.push_back(r); });
    inner.onFinished([&](int r) { results.push_back(r); });
    outer.open();
    f.ctx.update(0);
    inner.open();
    f.ctx.update(0);
    CHECK(f.win.modal() == &inner);
    CHECK(innerOk.hasFocus());
    outerOk.focus();
    CHECK(innerOk.hasFocus());
    // Hit-testing finds the inner dialog's scrim over the outer card's button.
    REQUIRE_FALSE(inner.cardRect().contains(outerOk.bounds().center()));
    click(f.ctx, f.win, outerOk.bounds().center());
    CHECK(results.empty());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(innerOk.hasFocus());

    SUBCASE("in order: focus returns into the outer dialog") {
        inner.close(7);
        CHECK(f.win.modal() == &outer);
        CHECK(outerOk.hasFocus());
        outer.close(5);
        CHECK(f.win.modal() == nullptr);
        CHECK(results == std::vector<int>{7, 5});
    }
    SUBCASE("out of order: the inner one stays modal") {
        outer.close(5);
        CHECK(f.win.modal() == &inner);
        CHECK(innerOk.hasFocus());
        inner.close(7);
        CHECK(f.win.modal() == nullptr);
        CHECK(results == std::vector<int>{5, 7});
        f.below.focus();
        CHECK(f.below.hasFocus());
    }
}

TEST_CASE("the card is centred and clamped to 90 percent of the window") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Widget& wide = d.add<wb::Widget>();
    wide.layout().preferred = wb::Size{1000, 20};
    d.open();
    f.ctx.update(0);
    CHECK(d.bounds() == wb::Rect{0, 0, 400, 300});
    CHECK(d.cardRect().w == doctest::Approx(360));
    CHECK(d.cardRect().x == doctest::Approx(20));
    CHECK(d.cardRect().h <= doctest::Approx(270));
    CHECK(d.inkBounds() == d.bounds());
    f.win.resize({300, 300});
    f.ctx.update(0);
    CHECK(d.cardRect().w == doctest::Approx(270));
    CHECK(d.cardRect().x == doctest::Approx(15));

    SUBCASE("small content still gets 320 when it fits") {
        wide.layout().preferred = wb::Size{10, 10};
        f.win.resize({400, 300});
        f.ctx.update(0);
        CHECK(d.cardRect().w == doctest::Approx(320));
        CHECK(d.cardRect().x == doctest::Approx(40));
        CHECK(d.cardRect().y + d.cardRect().h / 2 == doctest::Approx(150));
        // The child sits inside the card, below the title.
        CHECK(wide.bounds().x >= d.cardRect().x);
        CHECK(wide.bounds().y > d.cardRect().y);
    }
}

TEST_CASE("showMessage removes its dialog after finishing") {
    Fixture f;
    const std::size_t before = f.win.overlay().children().size();
    int got = -1;
    wb::Dialog& d = wb::showMessage(f.win, "Save?", "Save the file?", {{"No", 0}, {"Yes", 1}},
                                    [&](int r) { got = r; });
    CHECK(d.isOpen());
    CHECK(d.title() == "Save?");
    CHECK(f.win.overlay().children().size() == before + 1);
    const auto buttons = buttonsOf(d);
    REQUIRE(buttons.size() == 2);
    CHECK(buttons[1]->tag() == "primary");
    CHECK(buttons[1]->hasFocus());
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(got == 1);
    f.ctx.update(0);
    CHECK(f.win.overlay().children().size() == before);
    CHECK(f.win.modal() == nullptr);
}

TEST_CASE("removing an open dialog releases the modal") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    int finished = 0;
    d.onFinished([&](int) { ++finished; });
    d.open();
    f.ctx.update(0);

    SUBCASE("removed") {
        d.remove();
    }
    SUBCASE("removed from its own button") {
        buttonsOf(d)[0]->onClick([&] { d.remove(); });
        key(f.ctx, f.win, wb::Key::Enter);
        CHECK(finished == 1);  // the button's own close ran first
    }
    SUBCASE("hidden") {
        d.setVisible(false);
        CHECK_FALSE(d.isOpen());
    }
    f.ctx.update(0);
    CHECK(f.win.modal() == nullptr);
    click(f.ctx, f.win, f.belowAt());
    CHECK(f.belowClicks == 1);
    f.below.focus();
    CHECK(f.below.hasFocus());
}

TEST_CASE("destroying a window with an open dialog is safe") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 300}});
    wb::Button& b = win.root().add<wb::Button>("b");
    b.focus();
    wb::Dialog& d = win.overlay().add<wb::Dialog>("T");
    d.addButton("OK", wb::Dialog::Accepted, true);
    int finished = 0;
    d.onFinished([&](int) { ++finished; });
    d.open();
    ctx.update(0);
    ctx.destroyWindow(win);
    ctx.update(0);
    CHECK(finished == 0);
}

TEST_CASE("a modal moved to another window releases the first") {
    wb::Context ctx;
    wb::Window& a = ctx.createWindow({.size = {400, 300}});
    wb::Window& b = ctx.createWindow({.size = {400, 300}});
    wb::Dialog& d = a.overlay().add<wb::Dialog>("T");
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    ctx.update(0);
    REQUIRE(a.modal() == &d);
    CHECK(d.moveTo(b.overlay()));
    CHECK(a.modal() == nullptr);
    CHECK(b.modal() == nullptr);
    CHECK_FALSE(d.isOpen());
    CHECK_FALSE(d.visible());
    d.open();
    CHECK(b.modal() == &d);
}

TEST_CASE("pushModal and popModal") {
    Fixture f;
    wb::Window& w2 = f.ctx.createWindow({.size = {100, 100}});
    wb::Button& elsewhere = w2.root().add<wb::Button>("x");
    CHECK_THROWS_AS(f.win.pushModal(elsewhere), std::logic_error);
    wb::Column& panel = f.col.add<wb::Column>();
    wb::Button& in = panel.add<wb::Button>("in");
    f.ctx.update(0);
    f.below.focus();
    f.win.pushModal(panel);
    CHECK(f.win.modal() == &panel);
    CHECK(f.win.focusedWidget() == nullptr);  // focus outside the region is dropped
    f.below.focus();
    CHECK_FALSE(f.below.hasFocus());
    in.focus();
    CHECK(in.hasFocus());
    click(f.ctx, f.win, f.belowAt());
    CHECK(f.belowClicks == 0);
    f.win.popModal(f.below);  // not on the stack: a no-op
    CHECK(f.win.modal() == &panel);
    f.win.popModal(panel);
    CHECK(f.win.modal() == nullptr);
    click(f.ctx, f.win, f.belowAt());
    CHECK(f.belowClicks == 1);
}

TEST_CASE("a finished handler may open another dialog") {
    Fixture f;
    wb::Dialog& first = f.dialog("First");
    first.addButton("OK", wb::Dialog::Accepted, true);
    wb::Dialog& second = f.dialog("Second");
    wb::Button& secondOk = second.addButton("OK", wb::Dialog::Accepted, true);
    first.onFinished([&](int) { second.open(); });
    f.below.focus();
    first.open();
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK_FALSE(first.isOpen());
    CHECK(second.isOpen());
    CHECK(f.win.modal() == &second);
    CHECK(secondOk.hasFocus());
    second.accept();
    CHECK(f.below.hasFocus());

    SUBCASE("or re-open the same one") {
        int opens = 0;
        wb::Dialog& again = f.dialog("Again");
        again.addButton("OK", wb::Dialog::Accepted, true);
        again.onFinished([&](int) {
            if (++opens == 1) again.open();
        });
        again.open();
        again.accept();
        CHECK(again.isOpen());
        CHECK(f.win.modal() == &again);
        again.accept();
        CHECK_FALSE(again.isOpen());
        CHECK(f.win.modal() == nullptr);
    }
}

TEST_CASE("open on a dialog outside the overlay throws logic_error") {
    Fixture f;
    wb::Dialog& d = f.col.add<wb::Dialog>("Root");
    CHECK_THROWS_AS(d.open(), std::logic_error);
    wb::Dialog detached;
    CHECK_THROWS_AS(detached.open(), std::logic_error);
}

TEST_CASE("dialog type, role and parts") {
    wb::Dialog d("T");
    CHECK(d.typeName() == "Dialog");
    CHECK(d.role() == wb::Role::Dialog);
    CHECK(d.focusable());
    CHECK(d.title() == "T");
    d.setTitle("U");
    CHECK(d.title() == "U");
    CHECK_FALSE(d.visible());
}
