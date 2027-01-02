#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/toast.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0});
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 0});
    c.update(0);
}

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, p});
    c.update(0);
}

void leave(wb::Context& c, wb::Window& w) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Leave, PointerType::Mouse, {0, 0}});
    c.update(0);
}

// The overlay child holding the toasts (null when there is none).
wb::Widget* stackOf(wb::Window& w) {
    for (const auto& c : w.overlay().children())
        if (c->typeName() == "ToastStack") return c.get();
    return nullptr;
}

std::size_t toastCount(wb::Window& w) {
    wb::Widget* s = stackOf(w);
    return s ? s->children().size() : 0;
}

// The centre of the toast's close part: a 16 square at the top right inside the padding.
wb::Vec2 closeAt(const wb::Toast& t) {
    const wb::Rect b = t.bounds();
    const wb::Insets pad = t.style().padding;
    return {b.x + b.w - pad.right - 8, b.y + pad.top + 8};
}

wb::Button* actionOf(const wb::Toast& t) {
    for (const auto& c : t.children())
        if (auto* b = dynamic_cast<wb::Button*>(c.get()); b && b->tag() == "toast-action") return b;
    return nullptr;
}

// An 800 x 600 window whose root holds a Button at the top left.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::Button& button;
    int buttonClicks = 0;

    explicit Fixture(wb::Size size = {800, 600})
        : win(ctx.createWindow({.size = size})),
          col(win.root().add<wb::Column>()),
          button(col.add<wb::Button>("root")) {
        button.layout().crossAlign = wb::Align::Start;
        button.onClick([this] { ++buttonClicks; });
        ctx.update(0);
    }
};

// Records hoverWithinChanged calls.
struct Probe : wb::Column {
    std::vector<bool> calls;
    explicit Probe(bool leaf = false) {
        if (leaf) {
            setHitTestVisible(true);
            layout().preferred = wb::Size{50, 20};
        }
    }

protected:
    void hoverWithinChanged(bool inside) override { calls.push_back(inside); }
};

}  // namespace

TEST_CASE("notify shows a toast at the bottom right") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved");
    f.ctx.update(0);
    CHECK(t.text() == "Saved");
    CHECK(t.typeName() == "Toast");
    CHECK(t.role() == wb::Role::Toast);
    CHECK_FALSE(t.focusable());
    CHECK(t.tag() == "info");
    const wb::Rect b = t.bounds();
    CHECK(b.x + b.w == doctest::Approx(784));
    CHECK(b.y + b.h == doctest::Approx(584));
    CHECK(b.w == doctest::Approx(360));
    CHECK(b.h > 0);
    REQUIRE(stackOf(f.win));
    CHECK_FALSE(stackOf(f.win)->hitTestVisible());
}

TEST_CASE("toasts stack upward, newest at the bottom, 8 apart") {
    Fixture f;
    wb::Toast& a = wb::notify(f.win, "first");
    wb::Toast& b = wb::notify(f.win, "second");
    wb::Toast& c = wb::notify(f.win, "third");
    f.ctx.update(0);
    CHECK(c.bounds().y + c.bounds().h == doctest::Approx(584));
    CHECK(b.bounds().y + b.bounds().h == doctest::Approx(c.bounds().y - 8));
    CHECK(a.bounds().y + a.bounds().h == doctest::Approx(b.bounds().y - 8));
    CHECK(toastCount(f.win) == 3);
    // A click on the free area of the window still reaches the root.
    click(f.ctx, f.win, f.button.bounds().center());
    CHECK(f.buttonClicks == 1);
}

TEST_CASE("a toast closes after its seconds and a hover pauses the timer") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved");
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    f.ctx.update(3);
    move(f.ctx, f.win, t.bounds().center());  // hovered at 3 s, with 1 s left
    CHECK(t.state().has(wb::WidgetState::Hovered));
    // Paused through hoverWithinChanged: no timer is pending (no polling).
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    f.ctx.update(5);
    CHECK(closed == 0);
    CHECK(toastCount(f.win) == 1);
    leave(f.ctx, f.win);
    f.ctx.update(0.98);
    CHECK(closed == 0);
    f.ctx.update(0.03);
    CHECK(closed == 1);
    CHECK(toastCount(f.win) == 0);
}

TEST_CASE("seconds that are not positive keep a toast until closed") {
    Fixture f;
    for (double s : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN()}) {
        CAPTURE(s);
        wb::Toast& t = wb::notify(f.win, "kept", {.seconds = s});
        f.ctx.update(0);
        f.ctx.update(1000);
        CHECK(toastCount(f.win) == 1);
        CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
        t.close();
        f.ctx.update(0);
        CHECK(toastCount(f.win) == 0);
    }
}

TEST_CASE("at most 4 show and the rest wait") {
    Fixture f;
    std::vector<wb::Toast*> ts;
    for (int i = 0; i < 6; ++i) ts.push_back(&wb::notify(f.win, "toast " + std::to_string(i)));
    f.ctx.update(0);
    for (int i = 0; i < 4; ++i) CHECK(ts[static_cast<std::size_t>(i)]->visible());
    CHECK_FALSE(ts[4]->visible());
    CHECK_FALSE(ts[5]->visible());
    CHECK(ts[3]->bounds().y + ts[3]->bounds().h == doctest::Approx(584));

    f.ctx.update(3);
    ts[0]->close();  // the fifth shows at 3 s and starts its 4 s then
    CHECK(ts[4]->visible());
    CHECK_FALSE(ts[5]->visible());
    f.ctx.update(0);
    CHECK(ts[4]->bounds().y + ts[4]->bounds().h == doctest::Approx(584));
    CHECK(toastCount(f.win) == 5);

    // Removing a shown toast directly also frees its place (after the next layout).
    ts[1]->remove();
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(ts[5]->visible());

    // At 4 s the first ones expire; the fifth (shown at 3 s) lasts until 7 s.
    f.ctx.update(1.5);  // 4.5 s
    CHECK(toastCount(f.win) == 2);
    CHECK(ts[4]->visible());
    f.ctx.update(2);  // 6.5 s
    CHECK(toastCount(f.win) == 2);
    f.ctx.update(0.6);  // 7.1 s: the fifth goes, the sixth (shown at 3 s) too
    CHECK(toastCount(f.win) == 0);
}

TEST_CASE("the close part closes the toast and emits closed once") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved");
    int closed = 0;
    t.closed.connect([&] {
        ++closed;
        t.close();  // re-entrant: a no-op
    });
    f.ctx.update(0);
    // A click on the body does nothing.
    click(f.ctx, f.win, {t.bounds().x + 40, t.bounds().y + t.bounds().h * 0.5f});
    CHECK(closed == 0);
    CHECK(toastCount(f.win) == 1);
    click(f.ctx, f.win, closeAt(t));
    CHECK(closed == 1);
    CHECK(toastCount(f.win) == 0);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("a toast that is not closable has no close part") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved", {.closable = false});
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    click(f.ctx, f.win, closeAt(t));
    CHECK(closed == 0);
    CHECK(toastCount(f.win) == 1);
}

TEST_CASE("the action button runs the action and closes") {
    Fixture f;
    int ran = 0, closed = 0;
    wb::Toast& t = wb::notify(f.win, "Deleted", {.actionText = "Undo", .action = [&] {
        CHECK(closed == 0);  // the action runs first
        ++ran;
    }});
    t.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    wb::Button* undo = actionOf(t);
    REQUIRE(undo);
    CHECK(undo->typeName() == "Button");
    CHECK(undo->text() == "Undo");
    CHECK_FALSE(undo->focusable());
    CHECK(t.bounds().contains(undo->bounds().center()));
    click(f.ctx, f.win, undo->bounds().center());
    CHECK(ran == 1);
    CHECK(closed == 1);
    CHECK(toastCount(f.win) == 0);
}

TEST_CASE("narrow windows give toasts the window width minus 32") {
    Fixture f({300, 400});
    wb::Toast& t = wb::notify(f.win, "A longer message that wraps in a narrow window");
    f.ctx.update(0);
    CHECK(t.bounds().w == doctest::Approx(268));
    CHECK(t.bounds().x == doctest::Approx(16));
    CHECK(t.bounds().y + t.bounds().h == doctest::Approx(384));
}

TEST_CASE("a toast never takes focus") {
    Fixture f;
    f.button.focus();
    REQUIRE(f.button.hasFocus());
    wb::Toast& t = wb::notify(f.win, "Saved", {.actionText = "Open", .action = [] {}});
    f.ctx.update(0);
    CHECK(f.button.hasFocus());
    click(f.ctx, f.win, {t.bounds().x + 40, t.bounds().y + t.bounds().h * 0.5f});
    CHECK(f.button.hasFocus());
    wb::Button* open = actionOf(t);
    REQUIRE(open);
    click(f.ctx, f.win, open->bounds().center());
    CHECK(f.button.hasFocus());
    CHECK(toastCount(f.win) == 0);
}

TEST_CASE("hoverWithinChanged fires on the ancestors that gain or lose the hovered widget") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 300}});
    Probe& shared = win.root().add<Probe>();
    Probe& left = shared.add<Probe>();
    Probe& leftLeaf = left.add<Probe>(true);
    Probe& right = shared.add<Probe>();
    Probe& rightLeaf = right.add<Probe>(true);
    ctx.update(0);
    move(ctx, win, leftLeaf.bounds().center());
    CHECK(shared.calls == std::vector<bool>{true});
    CHECK(left.calls == std::vector<bool>{true});
    CHECK(leftLeaf.calls == std::vector<bool>{true});
    CHECK(right.calls.empty());
    for (Probe* p : {&shared, &left, &leftLeaf}) p->calls.clear();

    move(ctx, win, rightLeaf.bounds().center());
    CHECK(shared.calls.empty());
    CHECK(left.calls == std::vector<bool>{false});
    CHECK(leftLeaf.calls == std::vector<bool>{false});
    CHECK(right.calls == std::vector<bool>{true});
    CHECK(rightLeaf.calls == std::vector<bool>{true});
    for (Probe* p : {&left, &leftLeaf, &right, &rightLeaf}) p->calls.clear();

    // Leaving the window: every ancestor of the old hover loses it.
    leave(ctx, win);
    CHECK(shared.calls == std::vector<bool>{false});
    CHECK(right.calls == std::vector<bool>{false});
    CHECK(rightLeaf.calls == std::vector<bool>{false});
    CHECK(left.calls.empty());
}

TEST_CASE("a dialog opened while a toast shows keeps the toast above it, and its close part works") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved", {.seconds = 0});
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    wb::Dialog& d = f.win.overlay().add<wb::Dialog>("Title");
    d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    wb::Widget* stack = stackOf(f.win);
    REQUIRE(stack);
    CHECK(f.win.overlay().indexOf(*stack) > f.win.overlay().indexOf(d));
    // The dialog still blocks the rest of the window.
    click(f.ctx, f.win, f.button.bounds().center());
    CHECK(f.buttonClicks == 0);
    CHECK(d.isOpen());
    // A hover over the toast reaches it.
    move(f.ctx, f.win, {t.bounds().x + 40, t.bounds().y + t.bounds().h * 0.5f});
    CHECK(t.state().has(wb::WidgetState::Hovered));
    click(f.ctx, f.win, closeAt(t));
    CHECK(closed == 1);
    CHECK(toastCount(f.win) == 0);
    CHECK(d.isOpen());
}

TEST_CASE("a toast posted while a dialog is open is shown above it and its close part works") {
    Fixture f;
    wb::Dialog& d = f.win.overlay().add<wb::Dialog>("Title");
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    REQUIRE(ok.hasFocus());
    int ran = 0;
    wb::Toast& t = wb::notify(f.win, "Saved", {.seconds = 0, .actionText = "Undo", .action = [&] { ++ran; }});
    f.ctx.update(0);
    wb::Widget* stack = stackOf(f.win);
    REQUIRE(stack);
    CHECK(f.win.overlay().indexOf(*stack) > f.win.overlay().indexOf(d));
    wb::Button* undo = actionOf(t);
    REQUIRE(undo);
    click(f.ctx, f.win, undo->bounds().center());
    CHECK(ran == 1);
    CHECK(ok.hasFocus());  // focus stays in the dialog
    CHECK(toastCount(f.win) == 0);

    wb::Toast& t2 = wb::notify(f.win, "Again", {.seconds = 0});
    int closed = 0;
    t2.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    click(f.ctx, f.win, closeAt(t2));
    CHECK(closed == 1);
    // The dialog still blocks everything else.
    click(f.ctx, f.win, f.button.bounds().center());
    CHECK(f.buttonClicks == 0);
    CHECK(d.isOpen());
    CHECK(ok.hasFocus());
}

TEST_CASE("kind tags style the accent bar") {
    Fixture f;
    const struct {
        wb::ToastKind kind;
        const char* tag;
    } cases[] = {{wb::ToastKind::Info, "info"},
                 {wb::ToastKind::Success, "success"},
                 {wb::ToastKind::Warning, "warning"},
                 {wb::ToastKind::Error, "error"}};
    for (const auto& c : cases) {
        wb::Toast& t = wb::notify(f.win, "x", {.kind = c.kind});
        CHECK(t.tag() == c.tag);
    }
    wb::Toast& e = wb::notify(f.win, "x", {.kind = wb::ToastKind::Error});
    const auto& pal = e.theme().tokens().palette;
    CHECK(e.theme().resolve("Toast", e.tag(), e.state(), "accent").background == pal.danger);
    CHECK(e.theme().resolve("Toast", "success", {}, "accent").background == pal.success);
    CHECK(e.theme().resolve("Toast", "warning", {}, "accent").background == pal.warning);
    CHECK(e.theme().resolve("Toast", "info", {}, "accent").background == pal.primary);
    CHECK(e.theme().resolve("Toast", "info", {}, "close").foreground == pal.textMuted);
    CHECK(e.theme().resolve("Toast", "info", wb::WidgetState::Hovered, "close").foreground == pal.text);
    CHECK(e.style().background == pal.surfaceRaised);
}

TEST_CASE("destroying the window with pending toasts cancels their timers") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {800, 600}});
    int closed = 0;
    for (int i = 0; i < 6; ++i) wb::notify(win, "pending").closed.connect([&] { ++closed; });
    ctx.update(0);
    REQUIRE(ctx.timeUntilNextTimer().has_value());
    ctx.destroyWindow(win);
    ctx.update(0);
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());
    ctx.update(10);
    CHECK(closed == 0);
}

TEST_CASE("removing a toast or hiding it cancels its timer") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "a");
    f.ctx.update(0);
    REQUIRE(f.ctx.timeUntilNextTimer().has_value());
    t.setVisible(false);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    f.ctx.update(10);
    CHECK(toastCount(f.win) == 1);
    // Shown again, it resumes with the time it had left.
    t.setVisible(true);
    f.ctx.update(0);
    REQUIRE(f.ctx.timeUntilNextTimer().has_value());
    CHECK(*f.ctx.timeUntilNextTimer() == doctest::Approx(4));
    t.remove();
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    f.ctx.update(10);
}

TEST_CASE("a toast moved to another window keeps its timer") {
    Fixture f;
    wb::Window& other = f.ctx.createWindow({.size = {400, 300}});
    wb::Toast& t = wb::notify(f.win, "moving");
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    CHECK(t.moveTo(other.root()));
    f.ctx.update(4.01);
    CHECK(closed == 1);
}

TEST_CASE("under a modal the toast stack takes pointer input only") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved", {.seconds = 0});
    wb::Button& inside = t.add<wb::Button>("focusable");  // not placed by the toast, but focusable
    f.ctx.update(0);
    inside.focus();
    CHECK(inside.hasFocus());  // without a modal, nothing refuses it
    wb::Dialog& d = f.win.overlay().add<wb::Dialog>("Title");
    wb::Button& cancel = d.addButton("Cancel", wb::Dialog::Rejected);
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    d.open();
    f.ctx.update(0);
    CHECK(ok.hasFocus());
    CHECK_FALSE(inside.hasFocus());
    inside.focus();
    CHECK_FALSE(inside.hasFocus());  // refused: outside the region for focus
    CHECK(ok.hasFocus());
    for (int i = 0; i < 6; ++i) {
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Tab, true, false, {}});
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Tab, false, false, {}});
        f.ctx.update(0);
        CHECK((f.win.focusedWidget() == &ok || f.win.focusedWidget() == &cancel));
    }
    // Pointer input still reaches the toast.
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    click(f.ctx, f.win, closeAt(t));
    CHECK(closed == 1);
}

TEST_CASE("a touch on a toast pauses its timer while the finger is down") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved");
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    f.ctx.update(3);
    const wb::Vec2 at{t.bounds().x + 40, t.bounds().y + t.bounds().h * 0.5f};
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Touch, at, 0, 7});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    f.ctx.update(5);
    CHECK(closed == 0);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, at, 0, 7});
    f.ctx.update(0);  // the finger's hover ends: 1 s left
    CHECK(closed == 0);
    REQUIRE(f.ctx.timeUntilNextTimer().has_value());
    CHECK(*f.ctx.timeUntilNextTimer() == doctest::Approx(1));
    f.ctx.update(1.01);
    CHECK(closed == 1);
}

TEST_CASE("hoverWithinChanged fires false when the hovered widget is hidden or removed") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 300}});
    Probe& outer = win.root().add<Probe>();
    Probe& leaf = outer.add<Probe>(true);
    Probe& other = outer.add<Probe>(true);
    ctx.update(0);
    move(ctx, win, leaf.bounds().center());
    CHECK(outer.calls == std::vector<bool>{true});
    CHECK(leaf.calls == std::vector<bool>{true});
    outer.calls.clear();
    leaf.calls.clear();
    leaf.setVisible(false);
    CHECK(outer.calls == std::vector<bool>{false});
    CHECK(leaf.calls == std::vector<bool>{false});
    outer.calls.clear();
    // `other` moves up into the hidden leaf's place: the resting pointer hovers it after layout.
    ctx.update(0);
    move(ctx, win, other.bounds().center());
    CHECK(outer.calls == std::vector<bool>{true});
    CHECK(other.state().has(wb::WidgetState::Hovered));
    outer.calls.clear();
    other.remove();
    CHECK(outer.calls == std::vector<bool>{false});
    // A toast whose hovered action button is removed resumes its count.
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Deleted", {.actionText = "Undo", .action = [] {}});
    f.ctx.update(0);
    wb::Button* undo = actionOf(t);
    REQUIRE(undo);
    move(f.ctx, f.win, undo->bounds().center());
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    undo->remove();
    CHECK(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("toasts stay above nested dialogs and their close part works") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "first", {.seconds = 0});
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    wb::Dialog& a = f.win.overlay().add<wb::Dialog>("A");
    a.addButton("OK", wb::Dialog::Accepted, true);
    a.open();
    wb::Dialog& b = f.win.overlay().add<wb::Dialog>("B");
    wb::Button& bOk = b.addButton("OK", wb::Dialog::Accepted, true);
    b.open();
    f.ctx.update(0);
    wb::Widget* stack = stackOf(f.win);
    REQUIRE(stack);
    wb::Widget& ov = f.win.overlay();
    CHECK(ov.indexOf(*stack) > ov.indexOf(b));
    CHECK(ov.indexOf(b) > ov.indexOf(a));
    CHECK(bOk.hasFocus());

    b.close(wb::Dialog::Accepted);
    f.ctx.update(0);
    CHECK(a.isOpen());
    CHECK(ov.indexOf(*stack) > ov.indexOf(a));
    click(f.ctx, f.win, closeAt(t));
    CHECK(closed == 1);
    CHECK(a.isOpen());

    // Posted under A, re-opened B: still above both.
    wb::Toast& t2 = wb::notify(f.win, "second", {.seconds = 0});
    int closed2 = 0;
    t2.closed.connect([&] { ++closed2; });
    b.open();
    f.ctx.update(0);
    CHECK(ov.indexOf(*stackOf(f.win)) > ov.indexOf(b));
    click(f.ctx, f.win, closeAt(t2));
    CHECK(closed2 == 1);
    CHECK(b.isOpen());
    CHECK(f.buttonClicks == 0);
}

TEST_CASE("a toast posted while a popup is open shows above it and the popup stays open") {
    Fixture f;
    wb::Popup& p = f.win.overlay().add<wb::Popup>();
    p.add<wb::Button>("in popup").layout().preferred = wb::Size{80, 30};
    p.open(f.button);
    f.ctx.update(0);
    REQUIRE(p.isOpen());
    wb::Toast& t = wb::notify(f.win, "Saved", {.seconds = 0});
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    CHECK(p.isOpen());
    wb::Widget* stack = stackOf(f.win);
    REQUIRE(stack);
    CHECK(f.win.overlay().indexOf(*stack) > f.win.overlay().indexOf(p));
    // A Down on the toast light-dismisses the popup and is consumed (the toast is not a popup).
    click(f.ctx, f.win, closeAt(t));
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 0);
    click(f.ctx, f.win, closeAt(t));
    CHECK(closed == 1);
}

TEST_CASE("the onClosed helper connects and chains") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {400, 300}});
    wb::Toast& t = wb::notify(win, "Saved");
    int closed = 0;
    CHECK(&t.onClosed([&] { ++closed; }) == &t);
    t.closed.emit();
    CHECK(closed == 1);
}

// --- Placement ----------------------------------------------------------------------------------

TEST_CASE("toastPlacement defaults to the bottom right with an inset of 16") {
    Fixture f;
    const wb::ToastPlacement p = wb::toastPlacement(f.win);
    CHECK(p.horizontal == wb::Align::End);
    CHECK(p.vertical == wb::Align::End);
    CHECK(p.inset == wb::Insets{16.f, 16.f, 16.f, 16.f});
}

TEST_CASE("top-centre toasts stack downward, newest at the top") {
    Fixture f;
    wb::setToastPlacement(f.win, {wb::Align::Center, wb::Align::Start, {16.f, 16.f, 16.f, 16.f}});
    wb::Toast& a = wb::notify(f.win, "first");
    wb::Toast& b = wb::notify(f.win, "second");
    wb::Toast& c = wb::notify(f.win, "third");
    f.ctx.update(0);
    CHECK(c.bounds().y == doctest::Approx(16));
    CHECK(b.bounds().y == doctest::Approx(c.bounds().y + c.bounds().h + 8.f));
    CHECK(a.bounds().y == doctest::Approx(b.bounds().y + b.bounds().h + 8.f));
    for (const wb::Toast* t : {&a, &b, &c}) {
        CHECK(t->bounds().x == doctest::Approx((800.f - 360.f) / 2.f));
        CHECK(t->bounds().w == doctest::Approx(360));
    }
}

TEST_CASE("top-left and bottom-left anchors") {
    Fixture f;
    wb::setToastPlacement(f.win, {.horizontal = wb::Align::Start, .vertical = wb::Align::Start});
    wb::Toast& t = wb::notify(f.win, "Saved");
    f.ctx.update(0);
    CHECK(t.bounds().x == doctest::Approx(16));
    CHECK(t.bounds().y == doctest::Approx(16));
    wb::setToastPlacement(f.win, {.horizontal = wb::Align::Start, .vertical = wb::Align::End});
    f.ctx.update(0);
    CHECK(t.bounds().x == doctest::Approx(16));
    CHECK(t.bounds().y + t.bounds().h == doctest::Approx(584));
}

TEST_CASE("vertically centred toasts form one centred block") {
    Fixture f;
    wb::setToastPlacement(f.win, {.horizontal = wb::Align::End, .vertical = wb::Align::Center});
    wb::Toast& a = wb::notify(f.win, "first");
    wb::Toast& b = wb::notify(f.win, "second, with a longer message that wraps onto another line or two");
    f.ctx.update(0);
    const float top = a.bounds().y, bottom = b.bounds().y + b.bounds().h;
    CHECK(std::abs((top + bottom) / 2.f - 300.f) <= 0.5f);
    CHECK(b.bounds().y == doctest::Approx(a.bounds().y + a.bounds().h + 8.f));
    CHECK(b.bounds().x + b.bounds().w == doctest::Approx(784));
}

TEST_CASE("the inset replaces the margin") {
    Fixture f;
    wb::setToastPlacement(f.win, {wb::Align::End, wb::Align::End, {10.f, 20.f, 30.f, 40.f}});
    wb::Toast& t = wb::notify(f.win, "Saved");
    f.ctx.update(0);
    CHECK(t.bounds().x + t.bounds().w == doctest::Approx(770));
    CHECK(t.bounds().y + t.bounds().h == doctest::Approx(560));
}

TEST_CASE("bad insets count as 0") {
    Fixture f;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const wb::Insets bad{-5.f, nan, inf, -1.f};
    wb::setToastPlacement(f.win, {wb::Align::End, wb::Align::End, bad});
    wb::Toast& t = wb::notify(f.win, "Saved");
    f.ctx.update(0);
    CHECK(t.bounds().x + t.bounds().w == doctest::Approx(800));
    CHECK(t.bounds().y + t.bounds().h == doctest::Approx(600));
    // Stored as set: cleaning happens when the placement is used.
    CHECK(wb::toastPlacement(f.win).inset.left == -5.f);
    CHECK(std::isinf(wb::toastPlacement(f.win).inset.right));
}

TEST_CASE("Fill counts as End") {
    Fixture f;
    wb::setToastPlacement(f.win, {.horizontal = wb::Align::Fill, .vertical = wb::Align::Fill});
    wb::Toast& t = wb::notify(f.win, "Saved");
    f.ctx.update(0);
    CHECK(t.bounds().x + t.bounds().w == doctest::Approx(784));
    CHECK(t.bounds().y + t.bounds().h == doctest::Approx(584));
    CHECK(t.bounds().w == doctest::Approx(360));
}

TEST_CASE("toast placement in a narrow window") {
    Fixture f({300, 400});
    wb::setToastPlacement(f.win, {.horizontal = wb::Align::Center, .vertical = wb::Align::Start});
    wb::Toast& t = wb::notify(f.win, "A longer message that wraps in a narrow window");
    f.ctx.update(0);
    CHECK(t.bounds().w == doctest::Approx(300 - 32));
    CHECK(t.bounds().x == doctest::Approx(16));
    CHECK(t.bounds().y == doctest::Approx(16));
}

TEST_CASE("changing the placement moves shown toasts") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved", {.seconds = 4});
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    f.ctx.update(0);
    CHECK(t.bounds().y + t.bounds().h == doctest::Approx(584));
    f.ctx.update(1);
    wb::setToastPlacement(f.win, {.horizontal = wb::Align::Center, .vertical = wb::Align::Start});
    f.ctx.update(0);
    CHECK(t.bounds().y == doctest::Approx(16));
    CHECK(t.bounds().x == doctest::Approx(220));
    CHECK(t.visible());
    CHECK(closed == 0);
    CHECK(toastCount(f.win) == 1);
    f.ctx.update(2.98);
    CHECK(closed == 0);  // not re-timed: the 3 s left still run
    f.ctx.update(0.03);
    CHECK(closed == 1);
    CHECK(toastCount(f.win) == 0);
}

TEST_CASE("setToastPlacement before any toast keeps the placement for later toasts") {
    Fixture f;
    wb::setToastPlacement(f.win, {.horizontal = wb::Align::Start, .vertical = wb::Align::Start});
    CHECK(wb::toastPlacement(f.win).horizontal == wb::Align::Start);
    wb::Toast& t = wb::notify(f.win, "Saved");
    f.ctx.update(0);
    CHECK(t.bounds().x == doctest::Approx(16));
    CHECK(t.bounds().y == doctest::Approx(16));
}

TEST_CASE("a toast ahead of an announced update has its whole time") {
    Fixture f;
    wb::detail::UpdateHook::announce(f.ctx, 10);
    wb::Toast& t = wb::notify(f.win, "Saved", {.seconds = 4});
    int closed = 0;
    t.closed.connect([&] { ++closed; });
    f.ctx.update(10);
    wb::detail::UpdateHook::done(f.ctx);
    CHECK(closed == 0);
    f.ctx.update(3);
    // Hidden in a handler after another rest: what is left counts from then.
    wb::detail::UpdateHook::announce(f.ctx, 0.5);
    t.setVisible(false, wb::Transition::Immediate);
    f.ctx.update(0.5);
    wb::detail::UpdateHook::done(f.ctx);
    f.ctx.update(100);
    CHECK(closed == 0);
    wb::detail::UpdateHook::announce(f.ctx, 50);
    t.setVisible(true, wb::Transition::Immediate);
    f.ctx.update(50);
    wb::detail::UpdateHook::done(f.ctx);
    CHECK(closed == 0);
    f.ctx.update(0.45);
    CHECK(closed == 0);
    f.ctx.update(0.1);
    CHECK(closed == 1);
}

TEST_CASE("another finger's lost release leaves a press on the close part alone") {
    Fixture f;
    wb::Toast& t = wb::notify(f.win, "Saved");
    f.ctx.update(0);
    int closed = 0;
    t.onClosed([&] { ++closed; });
    const auto touch = [&](PointerAction a, wb::Vec2 p, std::uint64_t id) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, id});
        f.ctx.update(0);
    };
    const wb::Vec2 close = closeAt(t);
    touch(PointerAction::Down, {t.bounds().x + 40, t.bounds().center().y}, 2);
    touch(PointerAction::Down, close, 1);
    touch(PointerAction::Down, {5, 400}, 2);  // finger 2's release never came
    touch(PointerAction::Up, close, 1);
    CHECK(closed == 1);
}
