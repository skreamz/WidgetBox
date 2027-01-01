#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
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

bool hovered(const wb::Widget& w) { return w.state().has(wb::WidgetState::Hovered); }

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

TEST_CASE("Enter on a focused Switch inside a dialog toggles it and keeps the dialog open") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Switch& sw = d.add<wb::Switch>("Wi-Fi");
    d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    d.open();
    f.ctx.update(0);
    sw.focus();
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(sw.checked());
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
    CHECK(dd.selected() == 1u);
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
    f.below.focus();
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
        CHECK(f.below.hasFocus());  // the outermost dialog's saved target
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
    CHECK(finished == 1);  // hiding or removing an open dialog rejects it, once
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

// Fix round 1.

namespace {

// Records the wheel events and pointer Downs it gets (and consumes them).
struct Sink : wb::Widget {
    int wheels = 0, downs = 0;
    wb::Size measure(wb::Size) override { return {60, 30}; }
    bool handleEvent(const wb::Event& e) override {
        if (std::holds_alternative<wb::ScrollEvent>(e)) return ++wheels, true;
        if (auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == PointerAction::Down) return ++downs, true;
        return false;
    }
};

}  // namespace

TEST_CASE("hiding or removing an open dialog rejects it once and returns focus") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    f.below.focus();
    d.open();
    REQUIRE_FALSE(f.below.hasFocus());

    SUBCASE("hidden") {
        d.setVisible(false);
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
        CHECK(f.below.hasFocus());
        d.setVisible(true);
        d.setVisible(false);
        CHECK(results.size() == 1);
    }
    SUBCASE("removed") {
        d.remove();
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
        CHECK(f.below.hasFocus());
    }
    SUBCASE("removed while dispatching") {
        f.ctx.post([&] { d.remove(); });
        f.ctx.update(0);
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
        CHECK(f.below.hasFocus());
    }
    CHECK(f.win.modal() == nullptr);
}

TEST_CASE("showMessage survives being hidden or removed while open") {
    Fixture f;
    const std::size_t before = f.win.overlay().children().size();
    int got = -1;
    wb::Dialog& d = wb::showMessage(f.win, "T", "text", {{"OK", 1}}, [&](int r) { got = r; });

    SUBCASE("removed: its handler's remove() on the dying dialog is harmless") {
        d.remove();
    }
    SUBCASE("hidden: its handler removes it") {
        d.setVisible(false);
    }
    SUBCASE("hidden while dispatching") {
        f.ctx.post([&] { d.setVisible(false); });
    }
    f.ctx.update(0);
    CHECK(got == wb::Dialog::Rejected);
    CHECK(f.win.overlay().children().size() == before);
    CHECK(f.win.modal() == nullptr);
}

TEST_CASE("the arrows never move focus onto the dialog itself") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Button& cancel = d.addButton("Cancel", wb::Dialog::Rejected);
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    d.open();
    f.ctx.update(0);
    for (wb::Button* from : {&cancel, &ok})
        for (wb::Key k : {wb::Key::Left, wb::Key::Right, wb::Key::Up, wb::Key::Down}) {
            from->focus();
            key(f.ctx, f.win, k);
            CHECK_FALSE(d.hasFocus());
            CHECK((cancel.hasFocus() || ok.hasFocus()));
        }
    cancel.focus();
    key(f.ctx, f.win, wb::Key::Left);
    REQUIRE(cancel.hasFocus());
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(results == std::vector<int>{wb::Dialog::Rejected});

    SUBCASE("nor does Tab from the dialog itself land on it") {
        d.open();
        d.focus();
        key(f.ctx, f.win, wb::Key::Tab);
        CHECK_FALSE(d.hasFocus());
        CHECK(cancel.hasFocus());
    }
}

TEST_CASE("a popup opened from code with an anchor outside the dialog is blocked") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    wb::Popup& p = f.win.overlay().add<wb::Popup>();
    wb::Button& inPopup = p.add<wb::Button>("in popup");
    int clicks = 0;
    inPopup.onClick([&] { ++clicks; });
    p.open(f.below);
    f.ctx.update(0);
    REQUIRE(p.isOpen());
    REQUIRE_FALSE(d.cardRect().contains(inPopup.bounds().center()));
    click(f.ctx, f.win, inPopup.bounds().center());
    CHECK(clicks == 0);
    inPopup.focus();
    CHECK_FALSE(inPopup.hasFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK_FALSE(inPopup.hasFocus());
    CHECK(ok.hasFocus());
}

TEST_CASE("a click on the scrim or the card keeps focus already inside the dialog") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::TextField& tf = d.add<wb::TextField>("name");
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    tf.focus();
    click(f.ctx, f.win, {5, 5});  // the scrim
    CHECK(tf.hasFocus());
    const wb::Rect card = d.cardRect();
    click(f.ctx, f.win, {card.x + 2, card.y + 2});  // the card's padding
    CHECK(tf.hasFocus());
    f.win.clearFocus();
    click(f.ctx, f.win, {5, 5});
    CHECK(d.hasFocus());
}

TEST_CASE("nested dialogs closed out of order fall back to the next modal or the outermost target") {
    Fixture f;
    wb::Dialog& outer = f.dialog("Outer");
    wb::TextField& field = outer.add<wb::TextField>("field");
    wb::Button& outerOk = outer.addButton("Outer", 5, true);
    wb::Dialog& inner = f.dialog("Inner");
    inner.addButton("Inner", 7, true);
    f.below.focus();
    outer.open();
    f.ctx.update(0);

    SUBCASE("the inner target is gone: focus goes to the outer dialog's first tab stop") {
        field.focus();
        inner.open();
        field.remove();
        inner.close(7);
        CHECK(outerOk.hasFocus());
    }
    SUBCASE("the inner target is hidden: the same") {
        field.focus();
        inner.open();
        field.setVisible(false);
        inner.close(7);
        CHECK(outerOk.hasFocus());
    }
    SUBCASE("out of order: the outermost saved target") {
        inner.open();
        outer.close(5);
        inner.close(7);
        CHECK(f.below.hasFocus());
    }
    SUBCASE("out of order, the outermost saved target destroyed") {
        inner.open();
        outer.close(5);
        f.below.remove();
        inner.close(7);
        CHECK(f.win.focusedWidget() == nullptr);
        CHECK(f.win.modal() == nullptr);
    }
}

TEST_CASE("gamepad B rejects the dialog") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    d.open();
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::B, true});
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::B, false});
    f.ctx.update(0);
    CHECK(results == std::vector<int>{wb::Dialog::Rejected});

    SUBCASE("also with nothing focused") {
        d.open();
        f.win.clearFocus();
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::B, true});
        f.ctx.update(0);
        CHECK(results.size() == 2);
    }
}

TEST_CASE("dialog-scoped bindings fire with nothing focused") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    int inside = 0;
    wb::KeyBinding b = f.ctx.commands().bindKey(wb::Shortcut{.key = wb::Key::J, .ctrl = true},
                                                wb::ShortcutScope::of(d), [&] { return ++inside, true; });
    d.open();
    f.win.clearFocus();
    key(f.ctx, f.win, wb::Key::J, kCtrl);
    CHECK(inside == 1);
}

TEST_CASE("open's first focusable descendant respects skipsTab") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Column& group = d.add<wb::Column>();
    group.add<wb::Radio>("a");
    wb::Radio& b = group.add<wb::Radio>("b");
    b.setChecked(true);
    d.addButton("Close", wb::Dialog::Rejected);
    d.open();
    CHECK(b.hasFocus());
}

TEST_CASE("pushModal refuses hidden and dying widgets") {
    Fixture f;
    wb::Column& hidden = f.col.add<wb::Column>();
    hidden.setVisible(false);
    f.win.pushModal(hidden);
    CHECK(f.win.modal() == nullptr);
    wb::Column& doomed = f.col.add<wb::Column>();
    bool pushedPending = true;
    f.below.onClick([&] {
        doomed.remove();
        f.win.pushModal(doomed);
        pushedPending = f.win.modal() != nullptr;
    });
    f.ctx.update(0);
    click(f.ctx, f.win, f.belowAt());
    CHECK_FALSE(pushedPending);
    CHECK(f.win.modal() == nullptr);
    bool pushedDying = true;
    wb::Column& dying = f.col.add<wb::Column>();
    wb::Widget& child = dying.add<wb::Widget>();
    child.destroyed.connect([&] {
        f.win.pushModal(dying);
        pushedDying = f.win.modal() != nullptr;
    });
    dying.remove();
    CHECK_FALSE(pushedDying);
    CHECK(f.win.modal() == nullptr);
}

TEST_CASE("the context-menu key opens no menu from outside a modal in the root") {
    Fixture f;
    wb::Menu& m = f.win.overlay().add<wb::Menu>();
    m.addAction("Cut", [] {});
    f.col.setContextMenu(&m);
    wb::Column& panel = f.col.add<wb::Column>();
    wb::Button& in = panel.add<wb::Button>("in");
    f.ctx.update(0);
    f.win.pushModal(panel);
    in.focus();
    REQUIRE(in.hasFocus());
    key(f.ctx, f.win, wb::Key::Menu);
    CHECK_FALSE(m.isOpen());
    press(f.ctx, f.win, in.bounds().center(), 2);
    CHECK_FALSE(m.isOpen());
    f.win.popModal(panel);
    in.focus();
    key(f.ctx, f.win, wb::Key::Menu);
    CHECK(m.isOpen());
}

TEST_CASE("showMessage removes a dialog it could not open") {
    Fixture f;
    const std::size_t before = f.win.overlay().children().size();
    f.win.overlay().setVisible(false);
    wb::showMessage(f.win, "T", "text");
    CHECK(f.win.modal() == nullptr);
    f.ctx.update(0);
    CHECK(f.win.overlay().children().size() == before);
}

TEST_CASE("a dialog button outliving its dialog is safe to click") {
    Fixture f;
    wb::Dialog& d = f.dialog();
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    REQUIRE(ok.moveTo(f.col));
    d.remove();
    f.ctx.update(0);
    click(f.ctx, f.win, ok.bounds().center());
    CHECK(f.win.modal() == nullptr);
}

TEST_CASE("wheel and touch input do not reach under the dialog") {
    Fixture f;
    Sink& sink = f.col.add<Sink>();
    sink.layout().crossAlign = wb::Align::Start;
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    f.ctx.update(0);
    const wb::Vec2 at = sink.bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{at, {0, 1}});
    f.ctx.update(0);
    REQUIRE(sink.wheels == 1);
    d.open();
    f.ctx.update(0);
    REQUIRE_FALSE(d.cardRect().contains(at));
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{at, {0, 1}});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Touch, at, 0, 3});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, at, 0, 3});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Touch, f.belowAt(), 0, 4});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, f.belowAt(), 0, 4});
    f.ctx.update(0);
    CHECK(sink.wheels == 1);
    CHECK(sink.downs == 0);
    CHECK(f.belowClicks == 0);
}

TEST_CASE("pushing a modal drops the hover beneath it") {
    Fixture f;
    move(f.ctx, f.win, f.belowAt());
    REQUIRE(hovered(f.below));
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    CHECK_FALSE(hovered(f.below));
    f.ctx.update(0);
    CHECK_FALSE(hovered(f.below));
    d.accept();
    f.ctx.update(0);
    CHECK(hovered(f.below));  // the hover refresh finds it again
}

TEST_CASE("removing a dialog from the middle of the stack") {
    Fixture f;
    wb::Dialog& a = f.dialog("A");
    a.addButton("A", 1, true);
    wb::Dialog& b = f.dialog("B");
    b.addButton("B", 2, true);
    wb::Dialog& c = f.dialog("C");
    wb::Button& cOk = c.addButton("C", 3, true);
    std::vector<int> results;
    b.onFinished([&](int r) { results.push_back(r); });
    a.open();
    b.open();
    c.open();
    b.remove();
    CHECK(results == std::vector<int>{wb::Dialog::Rejected});
    CHECK(f.win.modal() == &c);
    CHECK(cOk.hasFocus());
    c.close(3);
    CHECK(f.win.modal() == &a);
    CHECK(a.isOpen());
    a.close(1);
    CHECK(f.win.modal() == nullptr);
}

TEST_CASE("an open dialog moved to another window is rejected in the old window before the move") {
    Fixture f;
    wb::Window& w2 = f.ctx.createWindow({.size = {400, 300}});
    wb::Window& w3 = f.ctx.createWindow({.size = {400, 300}});
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    std::vector<wb::Window*> windows;  // d.window() when finished ran
    bool focusBack = false;            // focus had returned when finished ran
    f.below.focus();
    d.open();
    f.ctx.update(0);
    REQUIRE(f.win.modal() == &d);

    SUBCASE("finished runs while it is still in the old window, after focus returns") {
        d.onFinished([&](int r) {
            results.push_back(r);
            windows.push_back(d.window());
            focusBack = f.below.hasFocus();
        });
        CHECK(d.moveTo(w2.overlay()));
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
        CHECK(windows == std::vector<wb::Window*>{&f.win});
        CHECK(focusBack);
        CHECK(d.window() == &w2);
        CHECK_FALSE(d.isOpen());
        CHECK_FALSE(d.visible());
        CHECK(f.win.modal() == nullptr);
        CHECK(w2.modal() == nullptr);
        CHECK(f.below.hasFocus());
    }
    SUBCASE("a finished handler that re-opens it: the move returns false, it stays open in the old window") {
        d.onFinished([&](int r) {
            results.push_back(r);
            if (results.size() == 1) d.open();
        });
        bool moved = true;
        CHECK_NOTHROW(moved = d.moveTo(w2.overlay()));
        CHECK_FALSE(moved);
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
        CHECK(d.window() == &f.win);
        CHECK(d.isOpen());
        CHECK(d.visible());
        CHECK(f.win.modal() == &d);
        CHECK(w2.modal() == nullptr);
        d.accept();
        CHECK(results == std::vector<int>{wb::Dialog::Rejected, wb::Dialog::Accepted});
        CHECK(f.below.hasFocus());
    }
    SUBCASE("a finished handler that moves it elsewhere: that move wins, the outer one returns false") {
        d.onFinished([&](int r) {
            results.push_back(r);
            CHECK(d.moveTo(w3.overlay()));
        });
        bool moved = true;
        CHECK_NOTHROW(moved = d.moveTo(w2.overlay()));
        CHECK_FALSE(moved);
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
        CHECK(d.window() == &w3);
        CHECK_FALSE(d.isOpen());
        CHECK_FALSE(d.visible());
        CHECK(f.win.modal() == nullptr);
        CHECK(w3.modal() == nullptr);
        d.open();
        CHECK(w3.modal() == &d);
    }
}

TEST_CASE("a focus handler that re-opens a hidden dialog cancels its rejection") {
    Fixture f;
    const std::size_t before = f.win.overlay().children().size();
    f.below.focus();
    int got = -1, finishedCount = 0;
    wb::Dialog& d = wb::showMessage(f.win, "T", "text", {{"OK", 1}}, [&](int r) {
        got = r;
        ++finishedCount;
    });
    REQUIRE(d.isOpen());
    int reopens = 0;
    f.below.focused.connect([&] {
        if (++reopens == 1) d.open();
    });
    f.ctx.post([&] { d.setVisible(false); });
    f.ctx.update(0);
    CHECK(reopens == 1);
    CHECK(finishedCount == 0);  // the re-open superseded the lost one
    CHECK(d.isOpen());
    CHECK(f.win.modal() == &d);
    REQUIRE(f.win.overlay().children().size() == before + 1);  // not removed by showMessage
    d.accept();
    f.ctx.update(0);
    CHECK(got == 1);
    CHECK(finishedCount == 1);
    CHECK(f.win.overlay().children().size() == before);
}

TEST_CASE("a dialog whose return target was destroyed closes safely") {
    Fixture f;
    wb::Button& target = f.col.add<wb::Button>("target");
    f.ctx.update(0);
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    int finished = 0;
    d.onFinished([&](int) { ++finished; });
    target.focus();
    REQUIRE(target.hasFocus());
    d.open();
    REQUIRE(d.isOpen());
    target.remove();  // destroyed now (not dispatching): the saved target must be forgotten
    f.ctx.update(0);

    SUBCASE("accepted") {
        d.accept();
    }
    SUBCASE("hidden") {
        d.setVisible(false);
    }
    SUBCASE("removed") {
        d.remove();
        f.ctx.update(0);
    }
    CHECK(finished == 1);
    CHECK(f.win.modal() == nullptr);
    CHECK(f.win.focusedWidget() == nullptr);
    f.below.focus();
    CHECK(f.below.hasFocus());
}

TEST_CASE("a throwing finished handler still lets every lost dialog finish") {
    Fixture f;
    // A Dialog must be a direct child of the overlay, so one hidden ancestor is the overlay.
    wb::Dialog& d1 = f.dialog("one");
    wb::Dialog& d2 = f.dialog("two");
    d1.addButton("OK", wb::Dialog::Accepted, true);
    d2.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> log;
    d1.onFinished([&](int) {
        log.push_back(1);
        throw std::runtime_error("boom");
    });
    d2.onFinished([&](int) { log.push_back(2); });
    d1.open();
    d2.open();
    f.win.overlay().setVisible(false);
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(log.size() == 2);
    CHECK_FALSE(d1.isOpen());
    CHECK_FALSE(d2.isOpen());
    CHECK_NOTHROW(f.ctx.update(0));
}

TEST_CASE("a throwing finished handler still lets every dialog lost by a cross-window move finish") {
    Fixture f;
    wb::Window& w2 = f.ctx.createWindow({.size = {400, 300}});
    wb::Dialog& d1 = f.dialog("one");
    wb::Dialog& d2 = f.dialog("two");
    d1.addButton("OK", wb::Dialog::Accepted, true);
    d2.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> log;
    d1.onFinished([&](int) {
        log.push_back(1);
        throw std::runtime_error("boom");
    });
    d2.onFinished([&](int) { log.push_back(2); });
    d1.open();
    d2.open();
    REQUIRE(d2.moveTo(d1));  // same window: d2 stays modal, now inside d1
    REQUIRE(f.win.modal() == &d2);
    CHECK_NOTHROW(d1.moveTo(w2.overlay()));
    CHECK(log.size() == 2);
    CHECK_FALSE(d1.isOpen());
    CHECK_FALSE(d2.isOpen());
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK_NOTHROW(f.ctx.update(0));
}

TEST_CASE("an aborted cross-window moveTo hides the rejected dialog") {
    Fixture f;
    wb::Window& w2 = f.ctx.createWindow({.size = {400, 300}});
    wb::Column& holder = w2.root().add<wb::Column>();
    wb::Dialog& d = f.dialog();
    d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    f.below.focus();
    d.open();
    f.ctx.update(0);
    REQUIRE(f.win.modal() == &d);

    SUBCASE("the move no longer applies: the dialog, still closed, is hidden") {
        // Removing the new parent (deferred) makes a refusal hold; moving the dialog itself
        // from here would be a nested move.
        d.onFinished([&](int r) {
            results.push_back(r);
            holder.remove();
        });
        bool moved = true;
        CHECK_NOTHROW(moved = d.moveTo(holder));
        CHECK_FALSE(moved);
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});  // once
        CHECK(d.window() == &f.win);
        CHECK_FALSE(d.isOpen());
        CHECK_FALSE(d.visible());
        CHECK(f.win.modal() == nullptr);
        CHECK(f.below.hasFocus());
        f.ctx.update(0);
        CHECK(results.size() == 1);
        // It opens again as usual.
        d.open();
        CHECK(d.visible());
        CHECK(f.win.modal() == &d);
    }
    SUBCASE("a finished handler that moves the new parent into the old window: it is hidden there") {
        d.onFinished([&](int r) {
            results.push_back(r);
            CHECK(holder.moveTo(f.win.root()));
        });
        CHECK(d.moveTo(holder));
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
        CHECK(d.window() == &f.win);
        CHECK(d.parent() == &holder);
        CHECK_FALSE(d.isOpen());
        CHECK_FALSE(d.visible());
    }
    SUBCASE("a finished handler that re-opens it: it stays open and visible") {
        d.onFinished([&](int r) {
            results.push_back(r);
            if (results.size() == 1) {
                holder.remove();
                d.open();
            }
        });
        bool moved = true;
        CHECK_NOTHROW(moved = d.moveTo(holder));
        CHECK_FALSE(moved);
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
        CHECK(d.window() == &f.win);
        CHECK(d.isOpen());
        CHECK(d.visible());
        CHECK(f.win.modal() == &d);
    }
}

// --- Movable and resizable dialogs ---------------------------------------------------------------

namespace {

using Cursor = wb::PlatformBackend::Cursor;

void pointer(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse,
             std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{a, t, p, 0, id});
    c.update(0);
}

// An 800 x 600 window: a TextField at the top left under the scrim, and an open, movable,
// resizable dialog holding a 300 x 200 Panel (stretching, so it follows the card's height).
struct MoveFixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    wb::TextField& field;
    wb::Dialog& d;
    wb::Panel& panel;
    std::vector<int> results;

    explicit MoveFixture(bool movable = true, bool resizable = true)
        : win(ctx.createWindow({.size = {800, 600}})),
          field(win.root().add<wb::Column>().add<wb::TextField>()),
          d(win.overlay().add<wb::Dialog>("Title")),
          panel(d.add<wb::Panel>()) {
        ctx.setPlatform(&plat);
        ctx.setAppleModifiers(false);
        field.layout().crossAlign = wb::Align::Start;
        panel.layout().preferred = wb::Size{300, 200};
        panel.layout().stretch = 1;
        d.setMovable(movable).setResizable(resizable);
        d.onFinished([this](int r) { results.push_back(r); });
        d.open();
        ctx.update(0);
    }
    ~MoveFixture() { ctx.setPlatform(nullptr); }
    // The middle of the title band (from the card's top to the content below the title).
    wb::Vec2 titleAt() const {
        const wb::Rect c = d.cardRect();
        return {c.x + c.w * 0.5f, (c.y + panel.bounds().y) * 0.5f};
    }
    wb::Vec2 cornerAt() const {
        const wb::Rect c = d.cardRect();
        return {c.x + c.w - 2, c.y + c.h - 2};
    }
};

bool sameRect(wb::Rect a, wb::Rect b) {
    return a.x == doctest::Approx(b.x) && a.y == doctest::Approx(b.y) && a.w == doctest::Approx(b.w) &&
           a.h == doctest::Approx(b.h);
}

}  // namespace

TEST_CASE("dragging a movable dialog's title moves the card") {
    MoveFixture f;
    const wb::Rect start = f.d.cardRect();
    const wb::Vec2 at = f.titleAt();
    move(f.ctx, f.win, at);
    CHECK(f.plat.cursor == Cursor::Move);
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 100, at.y + 50});
    CHECK(f.plat.cursor == Cursor::Move);
    CHECK(sameRect(f.d.cardRect(), {start.x + 100, start.y + 50, start.w, start.h}));
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 100, at.y + 50});
    CHECK(sameRect(f.d.cardRect(), {start.x + 100, start.y + 50, start.w, start.h}));
    // The content moved with it.
    CHECK(f.d.cardRect().contains(f.panel.bounds().center()));
    CHECK(f.d.isOpen());
    CHECK(f.results.empty());
    // Over the content the cursor is the arrow again.
    move(f.ctx, f.win, f.panel.bounds().center());
    CHECK(f.plat.cursor == Cursor::Arrow);
}

TEST_CASE("Escape during a move or resize restores the card and keeps the dialog open") {
    MoveFixture f;
    const wb::Rect start = f.d.cardRect();
    SUBCASE("a move") {
        const wb::Vec2 at = f.titleAt();
        pointer(f.ctx, f.win, PointerAction::Down, at);
        pointer(f.ctx, f.win, PointerAction::Move, {at.x + 100, at.y + 50});
        CHECK_FALSE(sameRect(f.d.cardRect(), start));
        key(f.ctx, f.win, wb::Key::Escape);
        CHECK(sameRect(f.d.cardRect(), start));
        // The rest of the gesture changes nothing.
        pointer(f.ctx, f.win, PointerAction::Move, {at.x + 150, at.y + 80});
        pointer(f.ctx, f.win, PointerAction::Up, {at.x + 150, at.y + 80});
        CHECK(sameRect(f.d.cardRect(), start));
    }
    SUBCASE("a resize") {
        const wb::Vec2 at = f.cornerAt();
        pointer(f.ctx, f.win, PointerAction::Down, at);
        pointer(f.ctx, f.win, PointerAction::Move, {at.x + 60, at.y + 40});
        CHECK_FALSE(sameRect(f.d.cardRect(), start));
        key(f.ctx, f.win, wb::Key::Escape);
        CHECK(sameRect(f.d.cardRect(), start));
        pointer(f.ctx, f.win, PointerAction::Up, {at.x + 60, at.y + 40});
        CHECK(sameRect(f.d.cardRect(), start));
    }
    CHECK(f.d.isOpen());
    CHECK(f.results.empty());
    // With no gesture left, Escape rejects as before.
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(f.d.isOpen());
    CHECK(f.results == std::vector<int>{wb::Dialog::Rejected});
}

TEST_CASE("dragging the bottom-right corner resizes the card") {
    MoveFixture f;
    const wb::Rect start = f.d.cardRect();
    const wb::Rect content = f.panel.bounds();
    const wb::Vec2 at = f.cornerAt();
    move(f.ctx, f.win, at);
    CHECK(f.plat.cursor == Cursor::ResizeNWSE);
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 60, at.y + 40});
    CHECK(f.plat.cursor == Cursor::ResizeNWSE);
    CHECK(sameRect(f.d.cardRect(), {start.x, start.y, start.w + 60, start.h + 40}));
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 60, at.y + 40});
    CHECK(sameRect(f.d.cardRect(), {start.x, start.y, start.w + 60, start.h + 40}));
    // The content is laid out again inside the larger card.
    CHECK(sameRect(f.panel.bounds(), {content.x, content.y, content.w + 60, content.h + 40}));
    // The other edges show their own cursors.
    const wb::Rect c = f.d.cardRect();
    move(f.ctx, f.win, {c.x + 1, c.y + c.h * 0.5f});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    move(f.ctx, f.win, {c.x + c.w * 0.5f, c.y + c.h + 3});
    CHECK(f.plat.cursor == Cursor::ResizeV);
    move(f.ctx, f.win, {c.x + c.w - 1, c.y + 1});
    CHECK(f.plat.cursor == Cursor::ResizeNESW);
    move(f.ctx, f.win, {c.x - 3, c.y - 3});
    CHECK(f.plat.cursor == Cursor::ResizeNWSE);
}

TEST_CASE("a resizable dialog never leaves the window and never shrinks below its minimum") {
    MoveFixture f;
    // A title dragged far away keeps kKeepVisible of the title inside on each axis: the card's
    // right edge, and the bottom of its title band (where the content starts).
    wb::Vec2 at = f.titleAt();
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x - 1000, at.y - 1000});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x - 1000, at.y - 1000});
    CHECK(f.d.cardRect().x + f.d.cardRect().w == doctest::Approx(wb::Dialog::kKeepVisible));
    CHECK(f.panel.bounds().y == doctest::Approx(wb::Dialog::kKeepVisible));
    // Shrinking stops at the minimum size.
    f.d.resetPlacement();
    f.ctx.update(0);
    at = f.cornerAt();
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x - 1000, at.y - 1000});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x - 1000, at.y - 1000});
    CHECK(f.d.cardRect().w == doctest::Approx(wb::Dialog::kMinCardSize.w));
    CHECK(f.d.cardRect().h == doctest::Approx(wb::Dialog::kMinCardSize.h));
    // Growing stops at the window's edge.
    at = f.cornerAt();
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 2000, at.y + 2000});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 2000, at.y + 2000});
    CHECK(f.d.cardRect().x + f.d.cardRect().w <= 800.f);
    CHECK(f.d.cardRect().y + f.d.cardRect().h <= 600.f);
    // A card dragged to the bottom right, then a window shrunk to 400 x 300: the card is inside it
    // after one update.
    f.d.setCardSize(wb::Size{300, 200});
    f.ctx.update(0);
    at = f.titleAt();
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 1000, at.y + 1000});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 1000, at.y + 1000});
    CHECK(f.d.cardRect().x + f.d.cardRect().w > 800.f);
    f.win.resize({400, 300});
    f.ctx.update(0);
    const wb::Rect c = f.d.cardRect();
    CHECK(c.x >= 0.f);
    CHECK(c.y >= 0.f);
    CHECK(c.x + c.w <= 400.f);
    CHECK(c.y + c.h <= 300.f);
    CHECK(f.d.isOpen());
}

TEST_CASE("a touch drag on the card's edge resizes within the touch zone") {
    MoveFixture f;
    const wb::Rect start = f.d.cardRect();
    const wb::Vec2 at{start.x + start.w + 10, start.y + start.h * 0.5f};  // outside the 6 of a mouse
    // A mouse there presses the scrim: nothing resizes.
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 50, at.y});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 50, at.y});
    CHECK(sameRect(f.d.cardRect(), start));
    // A finger there is within kTouchResizeZone.
    pointer(f.ctx, f.win, PointerAction::Down, at, PointerType::Touch, 7);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 50, at.y}, PointerType::Touch, 7);
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 50, at.y}, PointerType::Touch, 7);
    CHECK(sameRect(f.d.cardRect(), {start.x, start.y, start.w + 50, start.h}));
}

TEST_CASE("the moved card keeps its place across close and open and resetPlacement centres it") {
    MoveFixture f;
    const wb::Rect start = f.d.cardRect();
    const wb::Vec2 at = f.titleAt();
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 100, at.y + 50});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 100, at.y + 50});
    const wb::Rect moved = f.d.cardRect();
    CHECK(sameRect(moved, {start.x + 100, start.y + 50, start.w, start.h}));
    f.d.reject();
    f.ctx.update(0);
    f.d.open();
    f.ctx.update(0);
    CHECK(sameRect(f.d.cardRect(), moved));
    f.d.resetPlacement();
    f.ctx.update(0);
    CHECK(sameRect(f.d.cardRect(), start));
    // An explicit size is centred too.
    f.d.setCardSize(wb::Size{500, 400});
    f.ctx.update(0);
    CHECK(sameRect(f.d.cardRect(), {150, 100, 500, 400}));
    // Clamped to 90 % of the window, as before.
    f.d.setCardSize(wb::Size{2000, 2000});
    f.ctx.update(0);
    CHECK(sameRect(f.d.cardRect(), {40, 30, 720, 540}));
    f.d.setCardSize(std::nullopt);
    f.ctx.update(0);
    CHECK(sameRect(f.d.cardRect(), start));
}

TEST_CASE("a dialog that is neither movable nor resizable ignores title drags") {
    MoveFixture f(false, false);
    CHECK_FALSE(f.d.movable());
    CHECK_FALSE(f.d.resizable());
    const wb::Rect start = f.d.cardRect();
    wb::Vec2 at = f.titleAt();
    move(f.ctx, f.win, at);
    CHECK(f.plat.cursor == Cursor::Arrow);
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 100, at.y + 50});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 100, at.y + 50});
    CHECK(sameRect(f.d.cardRect(), start));
    at = f.cornerAt();
    move(f.ctx, f.win, at);
    CHECK(f.plat.cursor == Cursor::Arrow);
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 60, at.y + 40});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 60, at.y + 40});
    CHECK(sameRect(f.d.cardRect(), start));
    CHECK(f.d.isOpen());
}

TEST_CASE("a dropped capture during a move keeps the card where it was dragged") {
    MoveFixture f;
    wb::Dialog& above = f.win.overlay().add<wb::Dialog>("Above");
    int aboveFinished = 0;
    above.onFinished([&](int) { ++aboveFinished; });
    const wb::Rect start = f.d.cardRect();
    const wb::Vec2 at = f.titleAt();
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 100, at.y + 50});
    const wb::Rect moved{start.x + 100, start.y + 50, start.w, start.h};
    CHECK(sameRect(f.d.cardRect(), moved));
    above.open();  // pushModal drops the move's capture
    f.ctx.update(0);
    CHECK(sameRect(f.d.cardRect(), moved));
    // The rest of the gesture is ignored.
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 300, at.y + 100});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 300, at.y + 100});
    CHECK(sameRect(f.d.cardRect(), moved));
    CHECK(f.results.empty());
    CHECK(f.d.isOpen());
    above.reject();
    f.ctx.update(0);
    CHECK(aboveFinished == 1);
    CHECK(sameRect(f.d.cardRect(), moved));
    CHECK(f.results.empty());
}

TEST_CASE("removing the dialog during a resize drops the capture and restores the cursor") {
    MoveFixture f;
    const wb::Vec2 at = f.cornerAt();
    move(f.ctx, f.win, at);
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 20, at.y + 20});
    CHECK(f.plat.cursor == Cursor::ResizeNWSE);
    f.ctx.addTimer(0, [&] { f.d.remove(); });
    f.ctx.update(0);
    CHECK(f.results == std::vector<int>{wb::Dialog::Rejected});
    CHECK(f.win.modal() == nullptr);
    // The dialog no longer owns the cursor: it is the hovered widget's (none: the arrow).
    CHECK(f.plat.cursor == Cursor::Arrow);
    // The rest of the dropped gesture is ignored; after its release the field under the pointer
    // takes hover and shows its I-beam.
    pointer(f.ctx, f.win, PointerAction::Move, f.field.bounds().center());
    pointer(f.ctx, f.win, PointerAction::Up, f.field.bounds().center());
    move(f.ctx, f.win, f.field.bounds().center() + wb::Vec2{1, 0});
    CHECK(hovered(f.field));
    CHECK(f.plat.cursor == Cursor::IBeam);
    f.ctx.update(0);
    CHECK(f.results.size() == 1);
}

TEST_CASE("a window that grows leaves a partly offscreen card where it was") {
    MoveFixture f;
    const wb::Vec2 at = f.titleAt();
    pointer(f.ctx, f.win, PointerAction::Down, at);
    pointer(f.ctx, f.win, PointerAction::Move, {at.x + 1000, at.y});
    pointer(f.ctx, f.win, PointerAction::Up, {at.x + 1000, at.y});
    const wb::Rect placed = f.d.cardRect();
    CHECK(placed.x + placed.w > 800.f);
    // Growing on both axes moves nothing.
    f.win.resize({900, 700});
    f.ctx.update(0);
    CHECK(sameRect(f.d.cardRect(), placed));
    // Shrinking the width brings it inside on that axis only.
    f.win.resize({700, 700});
    f.ctx.update(0);
    const wb::Rect c = f.d.cardRect();
    CHECK(c.x + c.w == doctest::Approx(700));
    CHECK(c.y == doctest::Approx(placed.y));
}

TEST_CASE("a resize zone stays inside a compact card's padding") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {800, 600}});
    ctx.setTheme(wb::themes::editorDark());  // card padding 6
    wb::Dialog& d = win.overlay().add<wb::Dialog>("Title");
    d.add<wb::Panel>().layout().preferred = wb::Size{300, 200};
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    d.setResizable(true);
    d.open();
    ctx.update(0);
    const wb::Rect card = d.cardRect(), b = ok.bounds();
    // The button sits in the card's bottom-right corner, 6 in from each edge.
    REQUIRE(b.x + b.w == doctest::Approx(card.x + card.w - 6));
    REQUIRE(b.y + b.h == doctest::Approx(card.y + card.h - 6));
    SUBCASE("a touch on the button's lower edge clicks it") {
        const wb::Vec2 at{b.x + b.w * 0.5f, b.y + b.h - 2};  // inside the touch zone's 12
        pointer(ctx, win, PointerAction::Down, at, PointerType::Touch, 3);
        pointer(ctx, win, PointerAction::Up, at, PointerType::Touch, 3);
    }
    SUBCASE("a mouse on the button's bottom-right corner clicks it") {
        const wb::Vec2 at{b.x + b.w - 2, b.y + b.h - 2};  // inside the 10 of the grip's corner
        pointer(ctx, win, PointerAction::Down, at);
        pointer(ctx, win, PointerAction::Up, at);
    }
    CHECK(results == std::vector<int>{wb::Dialog::Accepted});
    CHECK(sameRect(d.cardRect(), card));
}

// --- Input dialogs: askText, askNumber, askChoice and confirm ------------------------------------

namespace {

template <class T>
T* findIn(const wb::Widget& w) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) return t;
        if (T* t = findIn<T>(*c)) return t;
    }
    return nullptr;
}

wb::Label* errorLabel(const wb::Widget& w) {
    for (const auto& c : w.children()) {
        if (auto* l = dynamic_cast<wb::Label*>(c.get()); l && l->tag() == "dialog-error") return l;
        if (wb::Label* l = errorLabel(*c)) return l;
    }
    return nullptr;
}

// The shown error under the field ("" when hidden).
std::string shownError(const wb::Widget& d) {
    const wb::Label* l = errorLabel(d);
    return l && l->visible() ? l->text() : std::string{};
}

// The dialog's buttons: [0] cancel (or no), [1] OK (or yes).
wb::Button& okOf(const wb::Widget& d) { return *buttonsOf(d).at(1); }
wb::Button& cancelOf(const wb::Widget& d) { return *buttonsOf(d).at(0); }

void collectRows(const wb::Widget& w, std::vector<wb::Widget*>& out) {
    for (const auto& c : w.children()) {
        if (c->typeName() == "ListRow" && c->visible()) out.push_back(c.get());
        collectRows(*c, out);
    }
}

// The list's row widgets, top to bottom.
std::vector<wb::Widget*> rowsOf(const wb::Widget& list) {
    std::vector<wb::Widget*> rows;
    collectRows(list, rows);
    std::sort(rows.begin(), rows.end(), [](auto* a, auto* b) { return a->bounds().y < b->bounds().y; });
    return rows;
}

// A Fixture with a fake platform (for the clipboard), the window 600 x 400.
struct AskFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window* win;
    std::size_t overlayBefore = 0;

    explicit AskFixture(wb::Size size = {600, 400}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);
        win = &ctx.createWindow({.size = size});
        win->root().add<wb::Column>().add<wb::Button>("below");
        ctx.update(0);
        overlayBefore = win->overlay().children().size();
    }
    void type(std::string s) {
        ctx.queueEvent(win->id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void press(wb::Key k, wb::Modifiers m = {}) { key(ctx, *win, k, m); }
    void clickAt(wb::Vec2 p) { click(ctx, *win, p); }
    void doubleClickAt(wb::Vec2 p) {
        wb::PointerEvent down{PointerAction::Down, PointerType::Mouse, p, 0};
        down.clicks = 1;
        ctx.queueEvent(win->id(), down);
        ctx.queueEvent(win->id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 0});
        down.clicks = 2;
        ctx.queueEvent(win->id(), down);
        ctx.queueEvent(win->id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 0});
        ctx.update(0);
    }
    bool dialogGone() const { return win->overlay().children().size() == overlayBefore && win->modal() == nullptr; }
};

}  // namespace

TEST_CASE("askText: OK, Enter, Cancel and Escape answer once, and the dialog removes itself") {
    AskFixture f;
    int calls = 0;
    std::optional<std::string> got;
    wb::Dialog& d = wb::askText(*f.win, "Rename", "Name:", "old", [&](std::optional<std::string> s) {
        ++calls;
        got = std::move(s);
    });
    REQUIRE(d.isOpen());
    CHECK(d.title() == "Rename");
    wb::TextField* field = findIn<wb::TextField>(d);
    REQUIRE(field);
    CHECK(field->hasFocus());
    CHECK(field->text() == "old");
    CHECK(field->selectedText() == "old");  // typing replaces the initial text
    CHECK(field->label() == "Name:");
    CHECK(okOf(d).text() == "OK");
    CHECK(cancelOf(d).text() == "Cancel");
    CHECK(okOf(d).enabled());
    f.ctx.update(0);
    f.type("new");
    CHECK(field->text() == "new");

    SUBCASE("Enter in the field accepts") {
        f.press(wb::Key::Enter);
        CHECK(got == std::optional<std::string>{"new"});
    }
    SUBCASE("OK accepts") {
        f.clickAt(okOf(d).bounds().center());
        CHECK(got == std::optional<std::string>{"new"});
    }
    SUBCASE("Cancel cancels") {
        f.clickAt(cancelOf(d).bounds().center());
        CHECK_FALSE(got.has_value());
    }
    SUBCASE("Escape cancels") {
        f.press(wb::Key::Escape);
        CHECK_FALSE(got.has_value());
    }
    CHECK(calls == 1);
    f.ctx.update(0);
    CHECK(f.dialogGone());
}

TEST_CASE("askText: the validator disables OK and shows its message under the field") {
    AskFixture f;
    int calls = 0;
    std::optional<std::string> got;
    wb::InputOptions o;
    o.validate = [](std::string_view s) -> std::optional<std::string> {
        if (s.empty()) return "A name is needed";
        if (s.find('/') != std::string_view::npos) return "No slashes";
        return std::nullopt;
    };
    o.okText = "Rename";
    o.cancelText = "Keep";
    wb::Dialog& d = wb::askText(*f.win, "Rename", "Name:", "", [&](std::optional<std::string> s) {
        ++calls;
        got = std::move(s);
    }, o);
    wb::TextField& field = *findIn<wb::TextField>(d);
    CHECK(okOf(d).text() == "Rename");
    CHECK(cancelOf(d).text() == "Keep");
    // The initial (empty) text is refused: OK is off, the message shows, the field is invalid.
    CHECK_FALSE(okOf(d).enabled());
    CHECK(shownError(d) == "A name is needed");
    CHECK(field.invalidReason() == "A name is needed");
    CHECK(field.state().has(wb::WidgetState::Invalid));
    CHECK(field.hasFocus());  // the field, not the disabled default button
    f.ctx.update(0);

    f.type("a/b");
    CHECK_FALSE(okOf(d).enabled());
    CHECK(shownError(d) == "No slashes");
    // Enter while OK is disabled does nothing.
    f.press(wb::Key::Enter);
    CHECK(calls == 0);
    CHECK(d.isOpen());
    // Nor does Enter with focus on the dialog itself.
    d.focus();
    f.press(wb::Key::Enter);
    CHECK(calls == 0);
    CHECK(d.isOpen());
    field.focus();
    field.setSelection(3, 3);
    f.press(wb::Key::Backspace);
    f.press(wb::Key::Backspace);
    CHECK(field.text() == "a");
    CHECK(okOf(d).enabled());
    CHECK(shownError(d).empty());
    CHECK(field.invalidReason().empty());
    CHECK_FALSE(field.state().has(wb::WidgetState::Invalid));
    f.press(wb::Key::Enter);
    CHECK(calls == 1);
    CHECK(got == std::optional<std::string>{"a"});
}

TEST_CASE("askText: maxLength and the filter apply to typing and paste") {
    AskFixture f;
    std::optional<std::string> got;
    wb::InputOptions o;
    o.maxLength = 4;
    o.filter = [](char32_t c) { return c >= U'a' && c <= U'z'; };
    wb::Dialog& d = wb::askText(*f.win, "T", "L", "", [&](std::optional<std::string> s) { got = std::move(s); }, o);
    wb::TextField& field = *findIn<wb::TextField>(d);
    CHECK(field.maxLength() == 4);
    f.ctx.update(0);
    f.type("aB1c");
    CHECK(field.text() == "ac");
    f.platform.clipboard = "X-yz-w-q";
    f.press(wb::Key::V, kCtrl);
    CHECK(field.text() == "acyz");  // filtered to "yzwq", then cut at 4 clusters
    f.type("k");
    CHECK(field.text() == "acyz");
    f.press(wb::Key::Enter);
    CHECK(got == std::optional<std::string>{"acyz"});
}

TEST_CASE("askText: an accept from code while the value is invalid answers as a cancel") {
    AskFixture f;
    int calls = 0;
    std::optional<std::string> got{"unset"};
    wb::InputOptions o;
    o.validate = [](std::string_view s) -> std::optional<std::string> {
        return s.empty() ? std::optional<std::string>{"Empty"} : std::nullopt;
    };
    wb::Dialog& d = wb::askText(*f.win, "T", "L", "", [&](std::optional<std::string> s) {
        ++calls;
        got = std::move(s);
    }, o);
    d.accept();
    CHECK(calls == 1);
    CHECK_FALSE(got.has_value());
}

TEST_CASE("askNumber: accepts in-range values, refuses the rest, and Escape cancels at once") {
    AskFixture f;
    int calls = 0;
    std::optional<double> got;
    wb::Dialog& d = wb::askNumber(*f.win, "Size", "Pixels:", 0.12345, 0, 100, [&](std::optional<double> v) {
        ++calls;
        got = v;
    });
    wb::NumberField* field = findIn<wb::NumberField>(d);
    REQUIRE(field);
    CHECK(field->hasFocus());
    CHECK(field->minimum() == 0);
    CHECK(field->maximum() == 100);
    CHECK(okOf(d).enabled());
    f.ctx.update(0);

    SUBCASE("OK on the untouched value gives it exactly (not the shown 0.123)") {
        f.clickAt(okOf(d).bounds().center());
        CHECK(calls == 1);
        CHECK(got == std::optional<double>{0.12345});
    }
    SUBCASE("a typed value, accepted by OK") {
        f.type("4*5");
        CHECK(okOf(d).enabled());
        f.clickAt(okOf(d).bounds().center());
        CHECK(got == std::optional<double>{20.0});
    }
    SUBCASE("a typed value, accepted by Enter") {
        f.type("42");
        f.press(wb::Key::Enter);
        CHECK(calls == 1);
        CHECK(got == std::optional<double>{42.0});
    }
    SUBCASE("out of range: OK is off, Enter does nothing, the field keeps the entry") {
        f.type("500");
        CHECK_FALSE(okOf(d).enabled());
        CHECK_FALSE(shownError(d).empty());
        CHECK(field->invalidReason() == shownError(d));
        f.press(wb::Key::Enter);
        CHECK(calls == 0);
        CHECK(d.isOpen());
        CHECK(field->text() == "500");  // not clamped to 100 by a commit
        f.press(wb::Key::Backspace);
        CHECK(field->text() == "50");
        CHECK(okOf(d).enabled());
        CHECK(shownError(d).empty());
        f.press(wb::Key::Enter);
        CHECK(got == std::optional<double>{50.0});
    }
    SUBCASE("not a number: OK is off") {
        f.type("4*");
        CHECK_FALSE(okOf(d).enabled());
        CHECK_FALSE(shownError(d).empty());
        // Tab away: the field reverts the entry with no signal; the dialog follows.
        f.press(wb::Key::Tab);
        f.ctx.update(0);
        CHECK(field->text() == "0.123");
        CHECK(okOf(d).enabled());
        CHECK(shownError(d).empty());
        d.accept();
        CHECK(got == std::optional<double>{0.12345});
    }
    SUBCASE("Escape after typing cancels at once") {
        f.type("7");
        f.press(wb::Key::Escape);
        CHECK(calls == 1);
        CHECK_FALSE(got.has_value());
    }
    f.ctx.update(0);
    CHECK(f.dialogGone());
}

TEST_CASE("askNumber: maxLength and validate apply, the range may be given reversed") {
    AskFixture f;
    std::optional<double> got;
    wb::InputOptions o;
    o.maxLength = 3;
    o.validate = [](std::string_view s) -> std::optional<std::string> {
        return s == "13" ? std::optional<std::string>{"Unlucky"} : std::nullopt;
    };
    wb::Dialog& d = wb::askNumber(*f.win, "T", "L", 5, 20, -20, [&](std::optional<double> v) { got = v; }, o);
    wb::NumberField& field = *findIn<wb::NumberField>(d);
    CHECK(field.minimum() == -20);
    CHECK(field.maximum() == 20);
    CHECK(field.maxLength() == 3);
    f.ctx.update(0);
    f.type("1234");
    CHECK(field.text() == "123");
    CHECK_FALSE(okOf(d).enabled());  // out of range
    f.press(wb::Key::Backspace);
    f.press(wb::Key::Backspace);
    f.type("3");
    CHECK(field.text() == "13");
    CHECK_FALSE(okOf(d).enabled());  // in range, refused by validate
    CHECK(shownError(d) == "Unlucky");
    f.press(wb::Key::Backspace);
    f.press(wb::Key::Enter);
    CHECK(got == std::optional<double>{1.0});
}

TEST_CASE("askChoice: the initial item, arrows, Enter, a double click, OK and Escape") {
    AskFixture f;
    int calls = 0;
    std::optional<std::size_t> got;
    wb::Dialog& d = wb::askChoice(*f.win, "Pick", "Fruit:", {"apple", "pear", "plum"}, 1,
                                  [&](std::optional<std::size_t> i) {
                                      ++calls;
                                      got = i;
                                  });
    wb::ListView* list = findIn<wb::ListView>(d);
    REQUIRE(list);
    CHECK(list->hasFocus());
    CHECK(list->selectionMode() == wb::SelectionMode::Single);
    CHECK(list->isSelected(1));
    CHECK(list->currentIndex() == std::optional<std::size_t>{1});
    CHECK(okOf(d).enabled());
    f.ctx.update(0);

    SUBCASE("OK gives the selected item") {
        f.clickAt(okOf(d).bounds().center());
        CHECK(got == std::optional<std::size_t>{1});
    }
    SUBCASE("Down then Enter gives the next one") {
        f.press(wb::Key::Down);
        f.press(wb::Key::Enter);
        CHECK(got == std::optional<std::size_t>{2});
    }
    SUBCASE("a double click on an item accepts it") {
        const auto rows = rowsOf(*list);
        REQUIRE(rows.size() == 3);
        f.doubleClickAt(rows[0]->bounds().center());
        CHECK(got == std::optional<std::size_t>{0});
    }
    SUBCASE("Escape cancels") {
        f.press(wb::Key::Escape);
        CHECK_FALSE(got.has_value());
    }
    CHECK(calls == 1);
    f.ctx.update(0);
    CHECK(f.dialogGone());
}

TEST_CASE("askChoice: no items, or none selected, keeps OK off, Escape still cancels") {
    AskFixture f;
    int calls = 0;
    std::optional<std::size_t> got{7};
    std::vector<std::string> items;
    SUBCASE("no items") {}
    SUBCASE("an initial index past the end") { items = {"a", "b"}; }
    wb::Dialog& d = wb::askChoice(*f.win, "Pick", "", items, 5, [&](std::optional<std::size_t> i) {
        ++calls;
        got = i;
    });
    CHECK_FALSE(okOf(d).enabled());
    f.ctx.update(0);
    f.press(wb::Key::Enter);
    CHECK(calls == 0);
    CHECK(d.isOpen());
    if (!items.empty()) {
        // Selecting a row turns OK on.
        f.clickAt(rowsOf(*findIn<wb::ListView>(d)).at(1)->bounds().center());
        CHECK(okOf(d).enabled());
        d.focus();
    }
    f.press(wb::Key::Escape);
    CHECK(calls == 1);
    CHECK_FALSE(got.has_value());
}

TEST_CASE("confirm: the yes button is the default, Enter accepts and Escape declines") {
    AskFixture f;
    int calls = 0;
    std::optional<bool> got;
    wb::Dialog& d = wb::confirm(*f.win, "Delete", "Delete the file?", [&](bool yes) {
        ++calls;
        got = yes;
    }, "Delete", "Keep");
    CHECK(okOf(d).text() == "Delete");
    CHECK(cancelOf(d).text() == "Keep");
    CHECK(okOf(d).hasFocus());
    CHECK(okOf(d).tag() == "primary");
    f.ctx.update(0);
    SUBCASE("Enter") {
        f.press(wb::Key::Enter);
        CHECK(got == std::optional<bool>{true});
    }
    SUBCASE("Escape") {
        f.press(wb::Key::Escape);
        CHECK(got == std::optional<bool>{false});
    }
    SUBCASE("the no button") {
        f.clickAt(cancelOf(d).bounds().center());
        CHECK(got == std::optional<bool>{false});
    }
    CHECK(calls == 1);
    f.ctx.update(0);
    CHECK(f.dialogGone());
}

TEST_CASE("confirm: the default texts") {
    AskFixture f;
    wb::Dialog& d = wb::confirm(*f.win, "T", "Sure?", {});
    CHECK(okOf(d).text() == "OK");
    CHECK(cancelOf(d).text() == "Cancel");
    f.press(wb::Key::Enter);  // no done: harmless
    f.ctx.update(0);
    CHECK(f.dialogGone());
}

TEST_CASE("confirm: ConfirmDefault::No makes the no button the default") {
    AskFixture f;
    int calls = 0;
    std::optional<bool> got;
    wb::Dialog& d = wb::confirm(*f.win, "Discard", "Discard unsaved changes?", [&](bool yes) {
        ++calls;
        got = yes;
    }, "Discard", "Cancel", wb::ConfirmDefault::No);
    // The buttons keep their order; the no button is the default: focused, tagged primary.
    CHECK(okOf(d).text() == "Discard");
    CHECK(cancelOf(d).text() == "Cancel");
    CHECK(cancelOf(d).hasFocus());
    CHECK(cancelOf(d).tag() == "primary");
    CHECK(okOf(d).tag() != "primary");
    f.ctx.update(0);
    SUBCASE("Enter presses the no button") {
        f.press(wb::Key::Enter);
        CHECK(got == std::optional<bool>{false});
    }
    SUBCASE("Enter with focus on the dialog itself presses the default, the no button") {
        d.focus();
        REQUIRE(d.hasFocus());
        f.press(wb::Key::Enter);
        CHECK(got == std::optional<bool>{false});
    }
    SUBCASE("the yes button still answers yes") {
        f.clickAt(okOf(d).bounds().center());
        CHECK(got == std::optional<bool>{true});
    }
    SUBCASE("Escape declines") {
        f.press(wb::Key::Escape);
        CHECK(got == std::optional<bool>{false});
    }
    CHECK(calls == 1);
    f.ctx.update(0);
    CHECK(f.dialogGone());
}

TEST_CASE("confirm: ConfirmDefault::Yes is the default argument") {
    AskFixture f;
    wb::Dialog& d = wb::confirm(*f.win, "T", "Sure?", {}, "Yes", "No", wb::ConfirmDefault::Yes);
    CHECK(okOf(d).hasFocus());
    CHECK(okOf(d).tag() == "primary");
    CHECK(cancelOf(d).tag() != "primary");
    static_assert(static_cast<int>(wb::ConfirmDefault::Yes) == 0);
}

TEST_CASE("confirm: with ConfirmDefault::No a removed or unopened dialog answers as before") {
    AskFixture f;
    int calls = 0;
    std::optional<bool> got;
    SUBCASE("removed while open answers no once") {
        wb::Dialog& d = wb::confirm(*f.win, "T", "?", [&](bool v) {
            ++calls;
            got = v;
        }, "OK", "Cancel", wb::ConfirmDefault::No);
        d.remove();
        f.ctx.update(0);
        CHECK(calls == 1);
        CHECK(got == std::optional<bool>{false});
    }
    SUBCASE("a hidden overlay: removed on the next update, no answer") {
        f.win->overlay().setVisible(false);
        wb::Dialog& d = wb::confirm(*f.win, "T", "?", [&](bool) { ++calls; }, "OK", "Cancel",
                                    wb::ConfirmDefault::No);
        CHECK_FALSE(d.isOpen());
        f.ctx.update(0);
        CHECK(f.win->overlay().children().size() == f.overlayBefore);
        CHECK(calls == 0);
    }
}

// Review Focus 5: a torn-down window, and a done that opens another dialog or destroys the window.
TEST_CASE("input dialogs: removed or hidden while open, each answers a cancel once") {
    AskFixture f;
    int text = 0, number = 0, choice = 0, yesNo = 0;
    bool lastYes = true;
    wb::Dialog& a = wb::askText(*f.win, "T", "L", "x", [&](std::optional<std::string> s) {
        ++text;
        CHECK_FALSE(s.has_value());
    });
    wb::Dialog& b = wb::askNumber(*f.win, "N", "L", 1, 0, 2, [&](std::optional<double> v) {
        ++number;
        CHECK_FALSE(v.has_value());
    });
    wb::Dialog& c = wb::askChoice(*f.win, "C", "L", {"a"}, 0, [&](std::optional<std::size_t> i) {
        ++choice;
        CHECK_FALSE(i.has_value());
    });
    wb::Dialog& y = wb::confirm(*f.win, "Y", "?", [&](bool v) {
        ++yesNo;
        lastYes = v;
    });
    REQUIRE(y.isOpen());
    SUBCASE("removed") {
        y.remove();
        c.remove();
        b.remove();
        a.remove();
    }
    SUBCASE("hidden") {
        y.setVisible(false);
        c.setVisible(false);
        b.setVisible(false);
        a.setVisible(false);
    }
    f.ctx.update(0);
    CHECK(text == 1);
    CHECK(number == 1);
    CHECK(choice == 1);
    CHECK(yesNo == 1);
    CHECK_FALSE(lastYes);
    f.ctx.update(0);
    CHECK(f.dialogGone());
}

TEST_CASE("input dialogs: a destroyed window answers nothing and nothing crashes") {
    AskFixture f;
    int calls = 0;
    wb::askText(*f.win, "T", "L", "x", [&](std::optional<std::string>) { ++calls; });
    wb::askNumber(*f.win, "N", "L", 1, 0, 2, [&](std::optional<double>) { ++calls; });
    wb::askChoice(*f.win, "C", "L", {"a"}, 0, [&](std::optional<std::size_t>) { ++calls; });
    wb::confirm(*f.win, "Y", "?", [&](bool) { ++calls; });
    f.ctx.destroyWindow(*f.win);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(calls == 0);  // as showMessage: destroying the window emits nothing
}

TEST_CASE("input dialogs: one that cannot open is removed on the next update and answers nothing") {
    AskFixture f;
    int calls = 0;
    f.win->overlay().setVisible(false);
    wb::Dialog& a = wb::askText(*f.win, "T", "L", "x", [&](std::optional<std::string>) { ++calls; });
    wb::askNumber(*f.win, "N", "L", 1, 0, 2, [&](std::optional<double>) { ++calls; });
    wb::askChoice(*f.win, "C", "L", {"a"}, 0, [&](std::optional<std::size_t>) { ++calls; });
    wb::confirm(*f.win, "Y", "?", [&](bool) { ++calls; });
    CHECK_FALSE(a.isOpen());
    CHECK(f.win->modal() == nullptr);
    f.ctx.update(0);
    CHECK(f.win->overlay().children().size() == f.overlayBefore);
    CHECK(calls == 0);
}

TEST_CASE("input dialogs: done runs once, even when accepted twice or accepted then removed") {
    AskFixture f;
    int calls = 0;
    wb::Dialog& d = wb::askText(*f.win, "T", "L", "x", [&](std::optional<std::string> s) {
        ++calls;
        CHECK(s == std::optional<std::string>{"x"});
    });
    // A finished handler of the app's own that re-opens the dialog: the removal wins.
    d.onFinished([&](int) { d.open(); });
    // In one dispatch, so the deferred removal waits until all of them ran.
    f.ctx.post([&] {
        d.accept();
        d.accept();
        d.reject();
        d.remove();
    });
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(calls == 1);
    CHECK(f.dialogGone());
}

TEST_CASE("input dialogs: done may open another dialog") {
    AskFixture f;
    std::vector<std::string> log;
    wb::askText(*f.win, "First", "L", "one", [&](std::optional<std::string> s) {
        log.push_back("first:" + s.value_or("-"));
        wb::askNumber(*f.win, "Second", "L", 2, 0, 9, [&](std::optional<double> v) {
            log.push_back(v ? "second:" + std::to_string(static_cast<int>(*v)) : "second:-");
            wb::confirm(*f.win, "Third", "?", [&](bool yes) { log.push_back(yes ? "third:yes" : "third:no"); });
        });
    });
    f.press(wb::Key::Enter);
    REQUIRE(f.win->modal() != nullptr);
    CHECK(static_cast<wb::Dialog*>(f.win->modal())->title() == "Second");
    CHECK(findIn<wb::NumberField>(*f.win->modal())->hasFocus());
    f.press(wb::Key::Enter);
    REQUIRE(f.win->modal() != nullptr);
    CHECK(static_cast<wb::Dialog*>(f.win->modal())->title() == "Third");
    f.press(wb::Key::Escape);
    f.ctx.update(0);
    CHECK(log == std::vector<std::string>{"first:one", "second:2", "third:no"});
    CHECK(f.dialogGone());
}

TEST_CASE("input dialogs: done may destroy the window") {
    AskFixture f;
    int calls = 0;
    SUBCASE("askText") {
        wb::askText(*f.win, "T", "L", "x", [&](std::optional<std::string>) {
            ++calls;
            f.ctx.destroyWindow(*f.win);
        });
    }
    SUBCASE("askNumber") {
        wb::askNumber(*f.win, "T", "L", 1, 0, 2, [&](std::optional<double>) {
            ++calls;
            f.ctx.destroyWindow(*f.win);
        });
    }
    SUBCASE("askChoice") {
        wb::askChoice(*f.win, "T", "L", {"a"}, 0, [&](std::optional<std::size_t>) {
            ++calls;
            f.ctx.destroyWindow(*f.win);
        });
    }
    SUBCASE("confirm") {
        wb::confirm(*f.win, "T", "?", [&](bool) {
            ++calls;
            f.ctx.destroyWindow(*f.win);
        });
    }
    f.press(wb::Key::Enter);
    f.ctx.update(0);
    CHECK(calls == 1);
}

TEST_CASE("input dialogs: the field stays put when validity flips") {
    AskFixture f;
    wb::InputOptions o;
    o.validate = [](std::string_view s) -> std::optional<std::string> {
        return s.find('/') != std::string_view::npos ? std::optional<std::string>{"No slashes"} : std::nullopt;
    };
    SUBCASE("askText") {
        wb::Dialog& d = wb::askText(*f.win, "T", "L", "ok", {}, o);
        f.ctx.update(0);
        wb::TextField& field = *findIn<wb::TextField>(d);
        const wb::Rect at = field.bounds();
        const wb::Rect card = d.cardRect();
        f.type("/");
        REQUIRE(shownError(d) == "No slashes");
        CHECK(sameRect(field.bounds(), at));
        CHECK(sameRect(d.cardRect(), card));
        f.press(wb::Key::Backspace);
        REQUIRE(shownError(d).empty());
        CHECK(sameRect(field.bounds(), at));
        CHECK(sameRect(d.cardRect(), card));
    }
    SUBCASE("askNumber") {
        wb::Dialog& d = wb::askNumber(*f.win, "T", "L", 1, 0, 10, {});
        f.ctx.update(0);
        wb::NumberField& field = *findIn<wb::NumberField>(d);
        const wb::Rect at = field.bounds();
        f.type("99");
        REQUIRE_FALSE(shownError(d).empty());
        CHECK(sameRect(field.bounds(), at));
        f.press(wb::Key::Backspace);
        REQUIRE(shownError(d).empty());
        CHECK(sameRect(field.bounds(), at));
    }
}

TEST_CASE("askNumber: Enter with any modifier does nothing on an invalid entry") {
    AskFixture f;
    int calls = 0;
    wb::Dialog& d = wb::askNumber(*f.win, "T", "L", 1, 0, 10, [&](std::optional<double>) { ++calls; });
    wb::NumberField& field = *findIn<wb::NumberField>(d);
    f.ctx.update(0);
    f.type("500");
    for (wb::Modifiers m : {kShift, kCtrl, kAlt, wb::Modifiers{.shift = true, .ctrl = true}}) {
        f.press(wb::Key::Enter, m);
        CHECK(field.text() == "500");  // not committed (clamped to 10)
        CHECK(field.value() == 1);
        CHECK_FALSE(okOf(d).enabled());
    }
    CHECK(calls == 0);
    CHECK(d.isOpen());
}

TEST_CASE("askChoice: the list is min(count, 8) rows tall, at least 2") {
    AskFixture f({800, 900});
    std::size_t count = 0, rows = 0;
    SUBCASE("2 items") { count = 2; rows = 2; }
    SUBCASE("50 items") { count = 50; rows = 8; }
    SUBCASE("no items") { count = 0; rows = 2; }
    std::vector<std::string> items;
    for (std::size_t i = 0; i < count; ++i) items.push_back("item " + std::to_string(i));
    wb::Dialog& d = wb::askChoice(*f.win, "T", "L", items, 0, {});
    f.ctx.update(0);
    wb::ListView& list = *findIn<wb::ListView>(d);
    REQUIRE(list.rowHeight() > 0);
    CHECK(list.bounds().h == doctest::Approx(static_cast<float>(rows) * list.rowHeight()));
    CHECK(rowsOf(list).size() >= std::min<std::size_t>(count, rows));
}

TEST_CASE("askChoice: okText and cancelText name its buttons") {
    AskFixture f;
    wb::InputOptions o;
    o.okText = "Pick";
    o.cancelText = "Back";
    wb::Dialog& d = wb::askChoice(*f.win, "T", "L", {"a"}, 0, {}, o);
    CHECK(okOf(d).text() == "Pick");
    CHECK(cancelOf(d).text() == "Back");
}

namespace {

// A dialog while a screen reader runs.
struct ReaderFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window* win;
    wb::test::RecordingAccessBridge bridge;

    ReaderFixture() {
        ctx.setPlatform(&platform);
        win = &ctx.createWindow({.title = "Main", .size = {600, 400}});
        win->root().add<wb::Column>().add<wb::Button>("below");
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        frame();
    }
    ~ReaderFixture() { ctx.setAccessibilityBridge(nullptr); }
    void frame() {
        for (int i = 0; i < 2; ++i) {
            ctx.update(0.016);
            ctx.render();
        }
    }
    static wb::AccessNodeId titleId(const wb::Dialog& d) { return {d.serial(), 1}; }
    const wb::AccessNode* dialogNode(const wb::Dialog& d) { return ctx.accessibilityTree()->node({d.serial(), 0}); }
    const wb::AccessNode* titleNode(const wb::Dialog& d) { return ctx.accessibilityTree()->node(titleId(d)); }
};

bool inside(wb::Rect in, wb::Rect out) {
    constexpr float e = 0.01f;
    return in.x >= out.x - e && in.y >= out.y - e && in.x + in.w <= out.x + out.w + e && in.y + in.h <= out.y + out.h + e;
}

}  // namespace

TEST_CASE("a dialog's title is a heading of level 1 inside it") {
    ReaderFixture f;
    auto& d = f.win->overlay().add<wb::Dialog>("Settings");
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    f.bridge.clear();
    d.open();
    f.frame();
    const wb::AccessNode* dialog = f.dialogNode(d);
    const wb::AccessNode* title = f.titleNode(d);
    REQUIRE(dialog != nullptr);
    REQUIRE(title != nullptr);
    CHECK(dialog->info.role == wb::AccessRole::Dialog);
    CHECK(dialog->info.name == "Settings");
    CHECK(title->info.role == wb::AccessRole::Heading);
    CHECK(title->info.level == 1);
    CHECK(title->info.name == "Settings");
    CHECK(title->info.actions == wb::AccessActions{});
    CHECK(title->parent == dialog->id);
    REQUIRE_FALSE(dialog->children.empty());
    CHECK(dialog->children.front() == title->id);  // read first
    // Where it is drawn: in the card, above the content.
    CHECK_FALSE(title->rect.empty());
    CHECK(inside(title->rect, d.cardRect()));
    CHECK(title->rect.y + title->rect.h <= ok.bounds().y);
    CHECK(f.ctx.accessibilityTree()->hitTest(f.win->id(), title->rect.center()) == title->id);
    // Opening it says nothing more than before.
    CHECK(f.bridge.count(wb::AccessEvent::Kind::Announcement) == 0);
    CHECK(f.bridge.count(wb::AccessEvent::Kind::ScreenChanged) == 1);
    CHECK(f.ctx.accessibilityTree()->focus() == wb::AccessNodeId{ok.serial(), 0});
}

TEST_CASE("a dialog's heading is its title, whatever the dialog is named") {
    ReaderFixture f;
    auto& d = f.win->overlay().add<wb::Dialog>("Settings");
    d.setAccessibleName("Settings of the game");
    d.open();
    f.frame();
    REQUIRE(f.titleNode(d) != nullptr);
    CHECK(f.dialogNode(d)->info.name == "Settings of the game");
    CHECK(f.titleNode(d)->info.name == "Settings");
}

TEST_CASE("a dialog without a title has no heading, and one follows a changed title") {
    ReaderFixture f;
    auto& d = f.win->overlay().add<wb::Dialog>();
    d.setAccessibleName("Pick one");
    d.open();
    f.frame();
    REQUIRE(f.dialogNode(d) != nullptr);
    CHECK(f.dialogNode(d)->children.empty());
    CHECK(f.titleNode(d) == nullptr);

    f.bridge.clear();
    d.setTitle("Colours");
    f.frame();
    CHECK(f.bridge.count(wb::AccessEvent::Kind::TreeChanged, f.dialogNode(d)->id) == 1);
    REQUIRE(f.titleNode(d) != nullptr);
    CHECK(f.titleNode(d)->info.name == "Colours");

    f.bridge.clear();
    d.setTitle("Shades");
    f.frame();
    CHECK(f.bridge.count(wb::AccessEvent::Kind::NodeChanged, f.titleId(d)) == 1);
    CHECK(f.bridge.count(wb::AccessEvent::Kind::Announcement) == 0);
    REQUIRE(f.titleNode(d) != nullptr);
    CHECK(f.titleNode(d)->info.name == "Shades");

    d.setTitle("");
    f.frame();
    CHECK(f.dialogNode(d)->children.empty());
    CHECK(f.titleNode(d) == nullptr);
}

TEST_CASE("the heading of a dialog with the library's own title follows the language") {
    ReaderFixture f;
    wb::FileDialog* d = wb::openFileDialog(*f.win, std::make_shared<wb::MemoryFileSystem>(), {},
                                           [](const wb::FileDialogResult&) {});
    REQUIRE(d != nullptr);
    f.frame();
    REQUIRE(f.titleNode(*d) != nullptr);
    const std::string before = d->title();
    CHECK(f.titleNode(*d)->info.name == before);
    wb::Strings marked;
    for (const wb::StringId id : wb::Strings::all())
        CHECK_FALSE(marked.set(id, "<" + std::string(wb::Strings::english(id)) + ">"));
    f.bridge.clear();
    f.ctx.setStrings(std::move(marked));
    f.frame();
    REQUIRE(f.titleNode(*d) != nullptr);
    CHECK(f.titleNode(*d)->info.name == "<" + before + ">");
    CHECK(f.bridge.count(wb::AccessEvent::Kind::NodeChanged, f.titleId(*d)) >= 1);
}

TEST_CASE("the dialogs of showMessage, confirm and the ask helpers have their title as a heading") {
    ReaderFixture f;
    wb::Dialog* d = nullptr;
    SUBCASE("showMessage") { d = &wb::showMessage(*f.win, "T", "text"); }
    SUBCASE("confirm") { d = &wb::confirm(*f.win, "T", "text", {}); }
    SUBCASE("askText") { d = &wb::askText(*f.win, "T", "L", "", {}); }
    SUBCASE("askNumber") { d = &wb::askNumber(*f.win, "T", "L", 1, 0, 10, {}); }
    SUBCASE("askChoice") { d = &wb::askChoice(*f.win, "T", "L", {"a"}, 0, {}); }
    f.frame();
    REQUIRE(f.titleNode(*d) != nullptr);
    CHECK(f.titleNode(*d)->info.role == wb::AccessRole::Heading);
    CHECK(f.titleNode(*d)->info.name == "T");
}

TEST_CASE("the heading's rect is the title's, right to left and scaled too") {
    ReaderFixture f;
    auto& d = f.win->overlay().add<wb::Dialog>("Settings");
    // More room before the title than after it.
    d.setStylePatch("title", {}, wb::StylePatch{.padding = wb::Insets{40, 4, 6, 4}});
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.frame();
    REQUIRE(f.titleNode(d) != nullptr);
    const wb::Rect card = d.cardRect(), ltr = f.titleNode(d)->rect;
    const float before = ltr.x - card.x, after = card.x + card.w - (ltr.x + ltr.w);
    CHECK(before - after == doctest::Approx(34));

    SUBCASE("right to left") {
        f.ctx.setLayoutDirection(wb::LayoutDirection::RightToLeft);
        f.frame();
        const wb::Rect c = d.cardRect(), r = f.titleNode(d)->rect;
        CHECK(r.x - c.x == doctest::Approx(after));
        CHECK(c.x + c.w - (r.x + r.w) == doctest::Approx(before));
        CHECK(r.y == doctest::Approx(ltr.y));
        CHECK(r.h == doctest::Approx(ltr.h));
    }
    SUBCASE("scaled") {
        d.setRenderTransform(wb::RenderTransform{.scale = {0.5f, 0.5f}});
        f.frame();
        const wb::Rect r = f.titleNode(d)->rect, want = d.mapRectToWindow(ltr);
        CHECK(r.w == doctest::Approx(ltr.w * 0.5f));
        CHECK(r.x == doctest::Approx(want.x));
        CHECK(r.y == doctest::Approx(want.y));
        CHECK(r.h == doctest::Approx(want.h));
    }
    SUBCASE("moved") {
        d.setMovable(true);
        const wb::Vec2 from = ltr.center(), to{from.x - 50, from.y + 30};
        const auto mouse = [&](PointerAction a, wb::Vec2 p) {
            f.ctx.queueEvent(f.win->id(), wb::PointerEvent{a, PointerType::Mouse, p, 0});
        };
        mouse(PointerAction::Down, from);
        mouse(PointerAction::Move, to);
        mouse(PointerAction::Up, to);
        f.frame();
        const wb::Rect c = d.cardRect(), r = f.titleNode(d)->rect;
        REQUIRE(c.x != card.x);
        CHECK(r.x - c.x == doctest::Approx(before));
        CHECK(r.y - c.y == doctest::Approx(ltr.y - card.y));
    }
}
