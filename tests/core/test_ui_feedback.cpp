// UI feedback (Context::feedback) and Window::focusChanged (gap 24, batch 9 Task 8).
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/calendar.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/list_view.hpp"

namespace {

using wb::GamepadButton;
using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::UiFeedback;
using Entry = std::pair<UiFeedback, wb::Widget*>;
using Log = std::vector<Entry>;

void key(wb::Context& c, wb::Window& w, Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}
void pad(wb::Context& c, wb::Window& w, GamepadButton b) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, true, 0, false});
    c.queueEvent(w.id(), wb::GamepadEvent{b, false, 0, false});
    c.update(0);
}
void pointer(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse,
             std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{a, t, p, 0, id});
    c.update(0);
}
void type(wb::Context& c, wb::Window& w, std::string s) {
    c.queueEvent(w.id(), wb::TextInputEvent{std::move(s)});
    c.update(0);
}

void collectItems(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
    for (auto& c : w.children()) {
        if (auto* it = dynamic_cast<wb::MenuItem*>(c.get())) out.push_back(it);
        collectItems(*c, out);
    }
}
std::vector<wb::MenuItem*> itemsOf(const wb::Menu& m) {
    std::vector<wb::MenuItem*> out;
    collectItems(m, out);
    return out;
}

// For failure messages: "Open Close ...".
std::string names(const Log& log) {
    static constexpr const char* kNames[] = {"Hover", "Activate", "Toggle", "Step", "FocusMove",
                                             "Back",  "Open",     "Close",  "Error"};
    std::string out;
    for (const Entry& e : log) {
        out += kNames[static_cast<std::size_t>(e.first)];
        out += ' ';
    }
    return out;
}

std::vector<UiFeedback> kinds(const Log& log) {
    std::vector<UiFeedback> out;
    for (const Entry& e : log) out.push_back(e.first);
    return out;
}

// A 300 x 300 window with a Column, recording every feedback emission.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    Log log;
    wb::ScopedConnection conn;
    Fixture()
        : win(ctx.createWindow({.size{300, 300}})),
          col(win.root().add<wb::Column>()),
          conn(ctx.feedback.connect([this](UiFeedback f, wb::Widget* w) { log.emplace_back(f, w); })) {
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("a keyboard menu walk emits the expected feedback sequence") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& anchor = f.col.add<wb::Button>("File");
    anchor.layout().crossAlign = wb::Align::Start;
    auto& m = f.win.overlay().add<wb::Menu>();
    int ran = 0;
    m.addAction("One", [] {});
    m.addAction("Two", [] {});
    m.addAction("Three", [&] { ++ran; });
    f.ctx.update(0);
    anchor.focus();
    f.log.clear();
    // Opened from the keyboard, the menu focuses its first item itself: code focus, so no
    // FocusMove. Each Down is a keyboard move; Enter activates the item, whose activation path
    // emits Activate before it closes the menu.
    m.showBelow(anchor, true);
    f.ctx.update(0);
    const auto items = itemsOf(m);
    REQUIRE(items.size() == 3);
    REQUIRE(items[0]->hasFocus());
    key(f.ctx, f.win, Key::Down);
    key(f.ctx, f.win, Key::Down);
    REQUIRE(items[2]->hasFocus());
    key(f.ctx, f.win, Key::Enter);
    CHECK(ran == 1);
    CHECK_FALSE(m.isOpen());
    CHECK(anchor.hasFocus());  // returned by code: no FocusMove
    CHECK(kinds(f.log) == std::vector<UiFeedback>{UiFeedback::Open, UiFeedback::FocusMove, UiFeedback::FocusMove,
                                                  UiFeedback::Activate, UiFeedback::Close});
    REQUIRE(f.log.size() == 5);
    CHECK(f.log[0].second == &m);
    CHECK(f.log[1].second == items[1]);
    CHECK(f.log[2].second == items[2]);
    CHECK(f.log[3].second == items[2]);
    CHECK(f.log[4].second == &m);
}

TEST_CASE("a submenu chain closing emits one Close and Escape on a menu emits Back then Close") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& anchor = f.col.add<wb::Button>("File");
    auto& m = f.win.overlay().add<wb::Menu>();
    wb::Menu& sub = m.addSubmenu("More");
    sub.addAction("Leaf", [] {});
    m.addAction("Plain", [] {});
    f.ctx.update(0);
    anchor.focus();
    m.showBelow(anchor, true);
    f.ctx.update(0);
    f.log.clear();
    key(f.ctx, f.win, Key::Right);  // opens the submenu on its first item (code focus)
    REQUIRE(sub.isOpen());
    CHECK(f.log == Log{{UiFeedback::Open, &sub}});
    f.log.clear();
    key(f.ctx, f.win, Key::Enter);  // the leaf: the whole chain closes
    CHECK_FALSE(m.isOpen());
    CHECK(f.log == Log{{UiFeedback::Activate, itemsOf(sub)[0]}, {UiFeedback::Close, &m}});
    m.showBelow(anchor, true);
    f.ctx.update(0);
    f.log.clear();
    key(f.ctx, f.win, Key::Escape);
    CHECK_FALSE(m.isOpen());
    CHECK(f.log == Log{{UiFeedback::Back, &m}, {UiFeedback::Close, &m}});
}

TEST_CASE("keyboard and gamepad focus moves emit FocusMove, pointer and code focus do not") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& a = f.col.add<wb::Button>("A");
    auto& b = f.col.add<wb::Button>("B");
    f.ctx.update(0);
    a.focus();  // code
    CHECK(f.log.empty());
    key(f.ctx, f.win, Key::Tab);
    CHECK(f.log == Log{{UiFeedback::FocusMove, &b}});
    f.log.clear();
    pad(f.ctx, f.win, GamepadButton::DPadUp);
    CHECK(a.hasFocus());
    CHECK(f.log == Log{{UiFeedback::FocusMove, &a}});
    f.log.clear();
    // A move that goes nowhere emits nothing.
    pad(f.ctx, f.win, GamepadButton::DPadUp);
    CHECK(a.hasFocus());
    CHECK(f.log.empty());
    // A press focuses by pointer: Hover and Activate, no FocusMove.
    pointer(f.ctx, f.win, PointerAction::Down, b.bounds().center());
    pointer(f.ctx, f.win, PointerAction::Up, b.bounds().center());
    CHECK(b.hasFocus());
    CHECK(f.log == Log{{UiFeedback::Hover, &b}, {UiFeedback::Activate, &b}});
}

TEST_CASE("hover feedback for mouse, not touch, not disabled widgets") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& a = f.col.add<wb::Button>("A");
    auto& b = f.col.add<wb::Button>("B");
    auto& off = f.col.add<wb::Button>("Off");
    auto& label = f.col.add<wb::Label>("text");
    off.setEnabled(false);
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Move, a.bounds().center());
    CHECK(f.log == Log{{UiFeedback::Hover, &a}});
    // Moving inside it does not enter it again.
    pointer(f.ctx, f.win, PointerAction::Move, a.bounds().center() + wb::Vec2{2, 1});
    CHECK(f.log.size() == 1);
    pointer(f.ctx, f.win, PointerAction::Move, b.bounds().center());
    pointer(f.ctx, f.win, PointerAction::Move, off.bounds().center());    // disabled
    pointer(f.ctx, f.win, PointerAction::Move, label.bounds().center());  // not activatable
    pointer(f.ctx, f.win, PointerAction::Move, a.bounds().center());      // enters again
    CHECK(f.log == Log{{UiFeedback::Hover, &a}, {UiFeedback::Hover, &b}, {UiFeedback::Hover, &a}});
    f.log.clear();
    // A finger: no Hover (its press still activates).
    constexpr std::uint64_t kFinger = (1ull << 63) | 1;
    pointer(f.ctx, f.win, PointerAction::Down, b.bounds().center(), PointerType::Touch, kFinger);
    pointer(f.ctx, f.win, PointerAction::Up, b.bounds().center(), PointerType::Touch, kFinger);
    CHECK(kinds(f.log) == std::vector<UiFeedback>{UiFeedback::Activate});
    f.log.clear();
    // A pen hovers like a mouse.
    constexpr std::uint64_t kPen = (1ull << 62) | 1;
    pointer(f.ctx, f.win, PointerAction::Move, b.bounds().center(), PointerType::Pen, kPen);
    CHECK(f.log == Log{{UiFeedback::Hover, &b}});
}

TEST_CASE("toggle and step feedback") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& cb = f.col.add<wb::Checkbox>("Check");
    auto& sw = f.col.add<wb::Switch>("Switch");
    auto& slider = f.col.add<wb::Slider>(0.f, 10.f, 0.f);
    slider.setStep(1);
    auto& checkable = f.col.add<wb::Button>("Mute");
    checkable.setCheckable(true);
    auto& plain = f.col.add<wb::Button>("Go");
    auto& r1 = f.col.add<wb::Radio>("R1", true);
    auto& r2 = f.col.add<wb::Radio>("R2");
    auto& num = f.col.add<wb::NumberField>(5);
    f.ctx.update(0);

    cb.focus();
    key(f.ctx, f.win, Key::Space);
    sw.focus();
    key(f.ctx, f.win, Key::Space);
    checkable.focus();
    key(f.ctx, f.win, Key::Space);  // a checkable button toggles: Toggle, not Activate
    plain.focus();
    key(f.ctx, f.win, Key::Enter);
    r2.focus();
    key(f.ctx, f.win, Key::Space);
    CHECK(r2.checked());
    CHECK_FALSE(r1.checked());
    key(f.ctx, f.win, Key::Space);  // already checked: nothing changes
    CHECK(f.log == Log{{UiFeedback::Toggle, &cb},
                       {UiFeedback::Toggle, &sw},
                       {UiFeedback::Toggle, &checkable},
                       {UiFeedback::Activate, &plain},
                       {UiFeedback::Toggle, &r2}});
    f.log.clear();

    // One Step per key press, PageUp's ten steps included; none at the end of the range.
    slider.focus();
    key(f.ctx, f.win, Key::Right);
    key(f.ctx, f.win, Key::Right);
    key(f.ctx, f.win, Key::PageUp);
    CHECK(slider.value() == doctest::Approx(10));
    key(f.ctx, f.win, Key::Right);
    CHECK(f.log == Log{{UiFeedback::Step, &slider}, {UiFeedback::Step, &slider}, {UiFeedback::Step, &slider}});
    f.log.clear();

    // A drag of a stepped slider: a Step each time it lands on another step.
    const wb::Rect r = slider.bounds();
    pointer(f.ctx, f.win, PointerAction::Down, {r.x + r.w - 1, r.y + r.h * 0.5f});  // at 10: no change
    CHECK(f.log == Log{{UiFeedback::Hover, &slider}});
    pointer(f.ctx, f.win, PointerAction::Move, {r.x + r.w * 0.5f, r.y + r.h * 0.5f});
    const float mid = slider.value();
    pointer(f.ctx, f.win, PointerAction::Move, {r.x + r.w * 0.5f + 0.2f, r.y + r.h * 0.5f});  // same step
    CHECK(slider.value() == doctest::Approx(mid));
    pointer(f.ctx, f.win, PointerAction::Move, {r.x + 1, r.y + r.h * 0.5f});
    pointer(f.ctx, f.win, PointerAction::Up, {r.x + 1, r.y + r.h * 0.5f});
    CHECK(slider.value() == doctest::Approx(0));
    CHECK(f.log == Log{{UiFeedback::Hover, &slider}, {UiFeedback::Step, &slider}, {UiFeedback::Step, &slider}});
    f.log.clear();

    // NumberField: an arrow key steps.
    num.focus();
    key(f.ctx, f.win, Key::Up);
    CHECK(num.value() == doctest::Approx(6));
    CHECK(f.log == Log{{UiFeedback::Step, &num}});
}

TEST_CASE("back feedback on a screen pop and a dialog reject") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& stack = f.col.add<wb::ScreenStack>();
    stack.push<wb::Button>("main");
    auto& second = stack.push<wb::Button>("second");
    f.ctx.update(0);
    f.log.clear();
    pad(f.ctx, f.win, GamepadButton::B);
    CHECK(stack.depth() == 1);
    CHECK(f.log == Log{{UiFeedback::Back, &stack}, {UiFeedback::Close, &second}});
    f.log.clear();
    // At depth 1 back is not consumed: no Back.
    key(f.ctx, f.win, Key::Back);
    CHECK(f.log.empty());

    auto& d = f.win.overlay().add<wb::Dialog>("Sure?");
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    CHECK(f.log == Log{{UiFeedback::Open, &d}});
    f.log.clear();
    key(f.ctx, f.win, Key::Escape);
    CHECK_FALSE(d.isOpen());
    CHECK(f.log == Log{{UiFeedback::Back, &d}, {UiFeedback::Close, &d}});
    f.log.clear();
    // Enter clicks the default button: Activate, then the dialog's Close.
    d.open();
    f.ctx.update(0);
    f.log.clear();
    key(f.ctx, f.win, Key::Enter);
    CHECK_FALSE(d.isOpen());
    REQUIRE(f.log.size() == 2);
    CHECK(f.log[0].first == UiFeedback::Activate);
    CHECK(f.log[1] == Entry{UiFeedback::Close, &d});
    f.log.clear();
    // reject() from code: Close only.
    d.open();
    f.ctx.update(0);
    f.log.clear();
    d.reject();
    CHECK(f.log == Log{{UiFeedback::Close, &d}});
}

TEST_CASE("open and close for push and pop") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& stack = f.col.add<wb::ScreenStack>();
    auto& a = stack.push<wb::Button>("a");
    CHECK(f.log == Log{{UiFeedback::Open, &a}});
    auto& b = stack.push<wb::Button>("b");
    auto& c = stack.push<wb::Button>("c");
    f.ctx.update(0);
    f.log.clear();
    CHECK(stack.pop());
    CHECK(f.log == Log{{UiFeedback::Close, &c}});
    f.log.clear();
    auto& d = stack.replace<wb::Button>("d");
    CHECK(f.log == Log{{UiFeedback::Close, &b}, {UiFeedback::Open, &d}});
    stack.push<wb::Button>("e");
    auto& top = stack.push<wb::Button>("f");
    f.ctx.update(0);
    f.log.clear();
    stack.popTo(a);  // one Close, for the screen that was on top
    CHECK(stack.depth() == 1);
    CHECK(f.log == Log{{UiFeedback::Close, &top}});
    f.log.clear();
    CHECK_FALSE(stack.pop());  // nothing to pop
    CHECK(f.log.empty());

    // A popup opening again while open (a move) is no second Open; a non-dismissible popup
    // (a tooltip-like one) emits neither.
    auto& p = f.win.overlay().add<wb::Popup>();
    p.add<wb::Label>("hi");
    p.open(a);
    p.open(a, wb::Placement::Above);
    p.close();
    p.close();
    CHECK(f.log == Log{{UiFeedback::Open, &p}, {UiFeedback::Close, &p}});
    f.log.clear();
    p.setDismissible(false);
    p.open(a);
    p.close();
    CHECK(f.log.empty());
}

TEST_CASE("an auto-close emits Close with closed, after the layout pass") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& anchor = f.col.add<wb::Button>("anchor");
    auto& p = f.win.overlay().add<wb::Popup>();
    p.add<wb::Label>("hi");
    f.ctx.update(0);
    p.open(anchor);
    f.ctx.update(0);
    std::vector<std::string> order;
    p.onClosed([&] { order.push_back("closed"); });
    auto c = f.ctx.feedback.connect([&](UiFeedback k, wb::Widget*) {
        if (k == UiFeedback::Close) order.push_back("Close");
    });
    anchor.setVisible(false);  // the anchor hides: the popup closes after the next layout
    CHECK(order.empty());
    f.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    CHECK(order == std::vector<std::string>{"Close", "closed"});
}

TEST_CASE("error feedback on a rejected text edit") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& tf = f.col.add<wb::TextField>();
    tf.setMaxLength(2);
    auto& num = f.col.add<wb::NumberField>(1);
    f.ctx.update(0);
    tf.focus();
    type(f.ctx, f.win, "abc");  // trimmed to "ab"
    CHECK(tf.text() == "ab");
    type(f.ctx, f.win, "d");  // refused
    CHECK(f.log == Log{{UiFeedback::Error, &tf}, {UiFeedback::Error, &tf}});
    f.log.clear();
    // A NumberField commit that does not evaluate is refused (it reverts).
    num.focus();
    type(f.ctx, f.win, "*");  // "*1" or "1*": no value
    key(f.ctx, f.win, Key::Enter);
    CHECK(num.value() == doctest::Approx(1));
    CHECK(f.log == Log{{UiFeedback::Error, &num}});
}

TEST_CASE("focusChanged fires once with old and new, including to null") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& a = f.col.add<wb::Button>("A");
    auto& b = f.col.add<wb::Button>("B");
    f.ctx.update(0);
    std::vector<std::pair<wb::Widget*, wb::Widget*>> seen;
    std::vector<wb::Widget*> nowAtEmit;
    f.win.focusChanged.connect([&](wb::Widget* o, wb::Widget* n) {
        seen.emplace_back(o, n);
        nowAtEmit.push_back(f.win.focusedWidget());
    });
    a.focus();
    b.focus();
    f.win.clearFocus();
    using P = std::pair<wb::Widget*, wb::Widget*>;
    CHECK(seen == std::vector<P>{{nullptr, &a}, {&a, &b}, {&b, nullptr}});
    CHECK(nowAtEmit == std::vector<wb::Widget*>{&a, &b, nullptr});  // after the change
    seen.clear();
    // A handler that moves focus again: each change is reported once, in order.
    auto redirect = f.win.focusChanged.connect([&](wb::Widget*, wb::Widget* n) {
        if (n == &a) b.focus();
    });
    a.focus();
    CHECK(seen == std::vector<P>{{nullptr, &a}, {&a, &b}});
    CHECK(b.hasFocus());
    redirect.disconnect();
    seen.clear();
    // Hiding the focused widget moves focus to null.
    b.setVisible(false);
    CHECK(seen == std::vector<P>{{&b, nullptr}});
    seen.clear();
    // Removing it: reported during the removal, while the widget still exists.
    a.focus();
    seen.clear();
    a.remove(wb::Transition::Immediate);
    CHECK(seen == std::vector<P>{{&a, nullptr}});
    f.ctx.update(0);
    CHECK(seen.size() == 1);
}

TEST_CASE("focusChanged is not emitted for an unchanged focus") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& a = f.col.add<wb::Button>("A");
    f.ctx.update(0);
    int n = 0;
    f.win.focusChanged.connect([&](wb::Widget*, wb::Widget*) { ++n; });
    f.win.clearFocus();  // already null
    a.focus();
    a.focus();
    CHECK(n == 1);
    key(f.ctx, f.win, Key::Tab);  // the only stop: it stays
    CHECK(a.hasFocus());
    CHECK(n == 1);
}

TEST_CASE("a feedback handler may destroy the widget") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& b = f.col.add<wb::Button>("B");
    auto& cb = f.col.add<wb::Checkbox>("C");
    auto& slider = f.col.add<wb::Slider>(0.f, 10.f, 0.f);
    auto& stack = f.col.add<wb::ScreenStack>();
    stack.push<wb::Button>("main");
    auto& screen = stack.push<wb::Button>("top");
    auto& m = f.win.overlay().add<wb::Menu>();
    m.addAction("One", [] {});
    auto& tf = f.col.add<wb::TextField>();
    tf.setInputFilter([](char32_t) { return false; });  // every typed character is refused
    f.ctx.update(0);
    auto destroy = f.ctx.feedback.connect([](UiFeedback, wb::Widget* w) {
        if (w) w->remove(wb::Transition::Immediate);
    });
    bool gone = false;
    b.destroyed.connect([&] { gone = true; });
    b.focus();
    key(f.ctx, f.win, Key::Enter);
    CHECK(gone);
    cb.focus();
    key(f.ctx, f.win, Key::Space);
    slider.focus();
    key(f.ctx, f.win, Key::Right);
    screen.focus();
    pad(f.ctx, f.win, GamepadButton::B);  // Back removes the stack itself, Close the screen
    bool menuGone = false;
    m.destroyed.connect([&] { menuGone = true; });
    m.showBelow(tf, true);
    f.ctx.update(0);
    tf.focus();
    CHECK(tf.hasFocus());
    CHECK(menuGone);
    type(f.ctx, f.win, "y");
    f.ctx.update(0);
    std::string left;
    for (const auto& c : f.col.children()) left += std::string(c->typeName()) + " ";
    INFO("left: ", left);
    CHECK(f.col.children().empty());
    CHECK(menuGone);
    destroy.disconnect();
    // Hover's widget may go too.
    auto& h = f.col.add<wb::Button>("H");
    f.ctx.update(0);
    auto destroy2 = f.ctx.feedback.connect([](UiFeedback k, wb::Widget* w) {
        if (k == UiFeedback::Hover && w) w->remove(wb::Transition::Immediate);
    });
    pointer(f.ctx, f.win, PointerAction::Move, h.bounds().center());
    f.ctx.update(0);
    CHECK(f.col.children().empty());
}

TEST_CASE("item-view keyboard moves emit FocusMove") {
    Fixture f;
    auto& list = f.col.add<wb::ListView>();
    list.setRowHeight(20);
    list.layout().preferred = wb::Size{200, 100};
    list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b"}));
    f.ctx.update(0);
    list.focus();
    auto moves = [&] {
        std::size_t n = 0;
        for (const Entry& e : f.log)
            if (e.first == UiFeedback::FocusMove) {
                CHECK(e.second == &list);
                ++n;
            }
        return n;
    };
    // No current row yet: Down picks the first, Down the second, Down at the last row changes nothing.
    key(f.ctx, f.win, Key::Down);
    key(f.ctx, f.win, Key::Down);
    key(f.ctx, f.win, Key::Down);
    CHECK(list.currentIndex() == std::optional<std::size_t>{1});
    CHECK(moves() == 2);
    f.log.clear();
    // The D-pad moves it too.
    pad(f.ctx, f.win, GamepadButton::DPadUp);
    CHECK(list.currentIndex() == std::optional<std::size_t>{0});
    CHECK(moves() == 1);
    const wb::ItemKey first = *list.current();
    f.log.clear();
    // A pointer click and a programmatic setCurrent move it without FocusMove.
    const wb::Rect b = list.bounds();
    pointer(f.ctx, f.win, PointerAction::Down, {b.x + 10, b.y + 30});
    pointer(f.ctx, f.win, PointerAction::Up, {b.x + 10, b.y + 30});
    CHECK(list.currentIndex() == std::optional<std::size_t>{1});
    list.setCurrent(first);
    CHECK(list.currentIndex() == std::optional<std::size_t>{0});
    f.ctx.update(0);
    CHECK(moves() == 0);
    f.log.clear();

    // A GridView: Right, Right, then Right at the last cell gives 2.
    auto& grid = f.col.add<wb::GridView>();
    grid.setCellSize({40, 40});
    grid.layout().preferred = wb::Size{200, 100};
    grid.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"x", "y"}));
    f.ctx.update(0);
    grid.focus();
    key(f.ctx, f.win, Key::Right);
    key(f.ctx, f.win, Key::Right);
    key(f.ctx, f.win, Key::Right);
    std::size_t gridMoves = 0;
    for (const Entry& e : f.log)
        if (e.first == UiFeedback::FocusMove && e.second == &grid) ++gridMoves;
    CHECK(gridMoves == 2);
}

TEST_CASE("error feedback on a rejected TextEdit edit") {
    Fixture f;
    auto& te = f.col.add<wb::TextEdit>();
    te.layout().preferred = wb::Size{200, 100};
    te.setInputFilter([](char32_t) { return false; });
    int rejected = 0;
    te.rejected.connect([&] { ++rejected; });
    f.ctx.update(0);
    te.focus();
    f.ctx.update(0);
    type(f.ctx, f.win, "a");
    CHECK(rejected == 1);
    CHECK(f.log == Log{{UiFeedback::Error, &te}});
    // A handler that removes the editor: rejected is not emitted on a destroyed one.
    auto destroy = f.ctx.feedback.connect([](UiFeedback, wb::Widget* w) {
        if (w) w->remove(wb::Transition::Immediate);
    });
    bool gone = false;
    te.destroyed.connect([&] { gone = true; });
    type(f.ctx, f.win, "b");
    f.ctx.update(0);
    CHECK(gone);
}

TEST_CASE("a feedback handler may destroy the widget from an API call outside any dispatch") {
    Fixture f;
    auto& te = f.col.add<wb::TextEdit>();
    te.layout().preferred = wb::Size{200, 60};
    te.setInputFilter([](char32_t) { return false; });
    auto& num = f.col.add<wb::NumberField>(1);
    num.setStep(1);
    f.ctx.update(0);
    te.focus();
    f.ctx.update(0);
    auto destroy = f.ctx.feedback.connect([](UiFeedback, wb::Widget* w) {
        if (w) w->remove(wb::Transition::Immediate);
    });
    int changes = 0;
    bool teGone = false, numGone = false;
    te.destroyed.connect([&] { teGone = true; });
    num.valueChanged.connect([&](double) { ++changes; });
    num.destroyed.connect([&] { numGone = true; });
    // Each call runs from app code, with no dispatch scope open: the widget's own signals still
    // reach a live widget (or are skipped for a destroyed one), and nothing is used after it goes.
    te.typeText("a");  // refused: Error (its handler removes the editor)
    CHECK(teGone);
    num.beginScrub();
    num.scrubBy(100.f, {});  // a stepped scrub: Step, then valueChanged on the live field
    CHECK(changes == 1);
    CHECK(numGone);
    CHECK(f.col.children().empty());
}

TEST_CASE("toolbar and menu bar keyboard moves emit FocusMove") {
    Fixture f;
    auto& bar = f.col.add<wb::Toolbar>();
    wb::ToolButton& t1 = bar.addCommand(f.ctx.commands().add("one", "One"));
    wb::ToolButton& t2 = bar.addCommand(f.ctx.commands().add("two", "Two"));
    f.ctx.update(0);
    t1.focus();
    key(f.ctx, f.win, Key::Right);
    REQUIRE(t2.hasFocus());
    CHECK(f.log == Log{{UiFeedback::FocusMove, &t2}});
    f.log.clear();

    auto& mb = f.col.add<wb::MenuBar>();
    mb.addMenu("&File").addAction("New", [] {});
    mb.addMenu("&Edit").addAction("Undo", [] {});
    f.ctx.update(0);
    key(f.ctx, f.win, Key::F10);  // focuses the first title: code focus
    std::vector<wb::Widget*> titles;
    auto collect = [&](auto&& self, const wb::Widget& w) -> void {
        for (const auto& c : w.children()) {
            if (dynamic_cast<wb::MenuBarItem*>(c.get())) titles.push_back(c.get());
            self(self, *c);
        }
    };
    collect(collect, mb);
    REQUIRE(titles.size() == 2);
    REQUIRE(titles[0]->hasFocus());
    f.log.clear();
    key(f.ctx, f.win, Key::Right);
    REQUIRE(titles[1]->hasFocus());
    CHECK(f.log == Log{{UiFeedback::FocusMove, titles[1]}});
}

TEST_CASE("tab bar and calendar keyboard moves emit FocusMove") {
    Fixture f;
    auto& tabs = f.col.add<wb::TabBar>();
    tabs.addTab({.text = "One"});
    tabs.addTab({.text = "Two"});
    f.ctx.update(0);
    tabs.focus();
    tabs.setCurrent(0);  // code: nothing
    key(f.ctx, f.win, Key::Right);
    key(f.ctx, f.win, Key::Home);
    key(f.ctx, f.win, Key::Home);  // already there: nothing
    CHECK(tabs.current() == std::optional<std::size_t>{0});
    CHECK(f.log == Log{{UiFeedback::FocusMove, &tabs}, {UiFeedback::FocusMove, &tabs}});
    f.log.clear();
    // A click on a tab selects it without FocusMove.
    pointer(f.ctx, f.win, PointerAction::Down, tabs.bounds().center() + wb::Vec2{tabs.bounds().w * 0.3f, 0});
    pointer(f.ctx, f.win, PointerAction::Up, tabs.bounds().center() + wb::Vec2{tabs.bounds().w * 0.3f, 0});
    for (const Entry& e : f.log) CHECK(e.first != UiFeedback::FocusMove);
    f.log.clear();

    auto& cal = f.col.add<wb::Calendar>(wb::Date{2026, 12, 22});
    cal.setRange(std::nullopt, wb::Date{2026, 12, 23});
    f.ctx.update(0);
    cal.focus();
    f.log.clear();
    key(f.ctx, f.win, Key::Right);  // the 23rd
    key(f.ctx, f.win, Key::Right);  // at the end of the range: nothing
    CHECK(cal.date() == wb::Date{2026, 12, 23});
    CHECK(f.log == Log{{UiFeedback::FocusMove, &cal}});
}

TEST_CASE("hover feedback needs the pointer to move, not content moving under a resting mouse") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& sa = f.col.add<wb::ScrollArea>();
    sa.layout().preferred = wb::Size{200, 150};
    std::vector<wb::Button*> rows;
    for (int i = 0; i < 20; ++i) rows.push_back(&sa.add<wb::Button>("row " + std::to_string(i)));
    f.ctx.update(0);
    const wb::Vec2 rest = rows[1]->bounds().center();
    pointer(f.ctx, f.win, PointerAction::Move, rest);
    CHECK(f.log == Log{{UiFeedback::Hover, rows[1]}});
    f.log.clear();

    // Wheel scrolling moves other rows under the still mouse: their hover state follows, but no
    // Hover feedback is emitted.
    for (int i = 0; i < 3; ++i) {
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{rest, {0, -1}});
        f.ctx.update(0);
        f.ctx.update(0);
    }
    REQUIRE(sa.scrollOffset().y > 0.f);
    wb::Button* under = nullptr;
    for (wb::Button* b : rows)
        if (b->bounds().contains(rest)) under = b;
    REQUIRE(under);
    CHECK(under != rows[1]);
    CHECK(under->hasHoverWithin());
    CHECK(f.log.empty());

    // Moving the mouse onto another row is a Hover, once.
    wb::Button* next = nullptr;
    for (std::size_t i = 0; i + 1 < rows.size(); ++i)
        if (rows[i] == under) next = rows[i + 1];
    REQUIRE(next);
    const wb::Vec2 there = next->bounds().center();
    pointer(f.ctx, f.win, PointerAction::Move, there);
    CHECK(f.log == Log{{UiFeedback::Hover, next}});
    f.log.clear();

    // A popup opening over the resting mouse and closing again: the popup's button and then the
    // row come under it, with no Hover (the popup's Open and Close only).
    auto& popup = f.win.overlay().add<wb::Popup>();
    auto& inner = popup.add<wb::Button>("inner");
    inner.layout().preferred = wb::Size{200, 200};
    popup.openAt(*next, there - wb::Vec2{20, 20});
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(inner.bounds().contains(there));
    CHECK(inner.hasHoverWithin());
    popup.close();
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(next->hasHoverWithin());
    CHECK(kinds(f.log) == std::vector<UiFeedback>{UiFeedback::Open, UiFeedback::Close});
}

TEST_CASE("a Dropdown or ComboBox pick is an Activate, a programmatic choice is not") {
    Fixture f;
    INFO("feedback: ", names(f.log));
    auto& d = f.col.add<wb::Dropdown>(std::vector<std::string>{"One", "Two", "Three"});
    d.layout().crossAlign = wb::Align::Start;
    auto& cb = f.col.add<wb::ComboBox>(std::vector<std::string>{"Red", "Green", "Blue"});
    cb.layout().crossAlign = wb::Align::Start;
    f.ctx.update(0);

    // Keyboard: open, move, Enter. The pick is an Activate with the Dropdown, before the list's
    // Close.
    d.focus();
    d.open();
    f.ctx.update(0);
    REQUIRE(d.isOpen());
    f.log.clear();
    key(f.ctx, f.win, Key::Down);
    key(f.ctx, f.win, Key::Enter);
    CHECK_FALSE(d.isOpen());
    CHECK(d.selected().has_value());
    REQUIRE(f.log.size() >= 2);
    CHECK(f.log[f.log.size() - 2] == Entry{UiFeedback::Activate, &d});
    CHECK(f.log.back().first == UiFeedback::Close);
    f.log.clear();

    // Pointer: a click on an entry.
    d.open();
    f.ctx.update(0);
    f.ctx.update(0);
    wb::Widget* entry = nullptr;
    for (auto& c : f.win.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen() && p->anchor() == &d) {
            std::vector<wb::Widget*> stack{p};
            while (!stack.empty() && !entry) {
                wb::Widget* x = stack.back();
                stack.pop_back();
                if (x->typeName() == "DropdownItem" && x->bounds().h > 0.f) entry = x;
                for (auto& k : x->children()) stack.push_back(k.get());
            }
        }
    REQUIRE(entry);
    f.log.clear();
    pointer(f.ctx, f.win, PointerAction::Down, entry->bounds().center());
    pointer(f.ctx, f.win, PointerAction::Up, entry->bounds().center());
    CHECK_FALSE(d.isOpen());
    std::vector<UiFeedback> got = kinds(f.log);
    std::erase(got, UiFeedback::Hover);
    CHECK(got == std::vector<UiFeedback>{UiFeedback::Activate, UiFeedback::Close});
    f.log.clear();

    // Gamepad: open, D-pad down, A.
    d.open();
    f.ctx.update(0);
    f.log.clear();
    pad(f.ctx, f.win, GamepadButton::DPadDown);
    pad(f.ctx, f.win, GamepadButton::A);
    CHECK_FALSE(d.isOpen());
    REQUIRE(f.log.size() >= 2);
    CHECK(f.log[f.log.size() - 2] == Entry{UiFeedback::Activate, &d});
    CHECK(f.log.back().first == UiFeedback::Close);
    f.log.clear();

    // From code: nothing.
    d.setSelected(0);
    f.ctx.update(0);
    CHECK(f.log.empty());

    // ComboBox: open, Down, Enter picks the highlighted row.
    cb.focus();
    f.ctx.update(0);
    cb.open();
    f.ctx.update(0);
    REQUIRE(cb.isOpen());
    f.log.clear();
    key(f.ctx, f.win, Key::Down);
    key(f.ctx, f.win, Key::Enter);
    CHECK_FALSE(cb.isOpen());
    REQUIRE(cb.currentIndex());
    REQUIRE(f.log.size() >= 2);
    CHECK(f.log[f.log.size() - 2] == Entry{UiFeedback::Activate, &cb});
    CHECK(f.log.back().first == UiFeedback::Close);
    f.log.clear();
    cb.setCurrentIndex(2);
    f.ctx.update(0);
    CHECK(f.log.empty());
}

TEST_CASE("a Dropdown pick's Activate handler may remove the Dropdown") {
    Fixture f;
    auto& d = f.col.add<wb::Dropdown>(std::vector<std::string>{"One", "Two"});
    f.ctx.update(0);
    bool gone = false;
    d.destroyed.connect([&] { gone = true; });
    int changes = 0;
    d.changed.connect([&](std::size_t) { ++changes; });
    auto c = f.ctx.feedback.connect([&](UiFeedback k, wb::Widget* w) {
        if (k == UiFeedback::Activate && w == &d) d.remove(wb::Transition::Immediate);
    });
    d.focus();
    d.open();
    f.ctx.update(0);
    key(f.ctx, f.win, Key::Down);
    key(f.ctx, f.win, Key::Enter);
    f.ctx.update(0);
    CHECK(gone);
}
