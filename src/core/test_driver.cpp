// TestDriver: works a window through the public event queue, for an app's own tests.
#include "widgetbox/test_driver.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <locale>
#include <sstream>
#include <utility>

#include "access_tree_builder.hpp"
#include "animation_detail.hpp"
#include "text_segment.hpp"
#include "tree_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

using detail::within;

// What the call does with its target.
enum class TestDriver::Aim : std::uint8_t {
    Act,   // a press or a hover: enabled, scrolled into view, nothing on top of it
    Drop,  // a drag's end before the press: scrolled into view, perhaps disabled
    Held,  // a move with a button down: as it is, some of it showing
};

namespace {

constexpr double kFrame = 1.0 / 60;
constexpr int kSettleFrames = 120;  // 2 s

// What an error calls w: its accessible name, else its tag, else its type.
std::string nameOf(const Widget& w) {
    std::string name;
    detail::AccessTreeBuilder::nameInto(w, name);
    if (name.empty()) name = w.tag();
    if (name.empty()) name = w.typeName();
    return name;
}

Window* findWindow(const Context& c, WindowId id) {
    for (Window* w : c.windows())
        if (w->id() == id) return w;
    return nullptr;
}

// The widget with this serial that is not awaiting removal, in any window of c.
Widget* findSerial(const Context& c, std::uint64_t serial) {
    for (Window* win : c.windows())
        for (Widget* top : {&win->root(), &win->overlay()}) {
            if (top->serial() == serial) return top;
            for (Widget* w : top->findChildren())
                if (w->serial() == serial) return w;
        }
    return nullptr;
}

void checkShown(const Widget& w) {
    for (const Widget* x = &w; x; x = x->parent()) {
        if (x->visible()) continue;
        if (x == &w) throw TestDriverError(nameOf(w) + " is hidden");
        throw TestDriverError(nameOf(w) + " is hidden, because " + nameOf(*x) + " around it is hidden");
    }
}

void checkEnabled(const Widget& w) {
    if (w.enabled()) return;
    // The outermost disabled widget: enabled() counts the ancestors.
    const Widget* off = &w;
    while (off->parent() && !off->parent()->enabled()) off = off->parent();
    if (off == &w) throw TestDriverError(nameOf(w) + " is disabled");
    throw TestDriverError(nameOf(w) + " is disabled, because " + nameOf(*off) + " around it is disabled");
}

// Whether a scroll, a fling or an animation is running that may move w.
bool moving(const Widget& w) {
    for (const Widget* x = w.parent(); x; x = x->parent())
        if (const auto* s = dynamic_cast<const ScrollArea*>(x); s && (s->flinging() || s->scrollAnimating()))
            return true;
    return detail::mayMove(w);
}

// Whether w or an ancestor ticks (Widget::startTicking), which moves it if at all in the next frame.
bool ticks(const Widget& w) {
    for (const Widget* x = &w; x; x = x->parent())
        if (x->isTicking()) return true;
    return false;
}

Rect drawnRect(const Widget& w) { return w.mapRectToWindow(w.bounds()); }

std::string secondsText(double s) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << s << " s";
    return out.str();
}

void checkSeconds(const char* call, double s) {
    if (std::isfinite(s) && s >= 0) return;
    throw TestDriverError(std::string(call) + " needs a time that is finite and not negative, not " + secondsText(s));
}

}  // namespace

// ---- TestTarget ----

TestTarget::TestTarget(Widget& w)
    : kind_(Kind::Widget), ctx_(w.context()), serial_(w.serial()), name_(nameOf(w)) {}

TestTarget::TestTarget(Vec2 point) : point_(point) {}

TestTarget::TestTarget(Rect area) : point_(area.center()) {}

Widget* TestTarget::widget() const {
    return kind_ == Kind::Widget && ctx_ ? findSerial(*ctx_, serial_) : nullptr;
}

// ---- TestDriver: finding the point ----

TestDriver::TestDriver(Window& window) : ctx_(&window.context()), id_(window.id()) {
    if (!detail::AccessTreeBuilder::isOsWindow(window))
        throw TestDriverError(
            "a TestDriver cannot drive a drag preview's window or a WorldScreen's, whose input does not come from the "
            "event queue");
}

Window& TestDriver::window() const {
    if (Window* w = findWindow(*ctx_, id_)) return *w;
    throw TestDriverError("the driven window is gone");
}

Widget& TestDriver::widgetOf(const TestTarget& at) const {
    const Window& win = window();
    Widget* const w = at.widget();
    if (!w && at.ctx_) throw TestDriverError(at.name_ + " is gone: it was destroyed or removed");
    if (!w || w->window() != &win) throw TestDriverError(at.name_ + " is not in this window");
    return *w;
}

// Runs updates until the target stays where it is: of 0 s, then frames while something moves it.
void TestDriver::settle(const TestTarget& at) {
    Rect was = drawnRect(widgetOf(at));
    bool moved = false;
    // The second one only when the first laid it out elsewhere.
    for (int i = 0; i < 2 && (i == 0 || moved); ++i) {
        frame(0);
        const Rect now = drawnRect(widgetOf(at));
        moved = !(now == was);
        was = now;
    }
    bool look = ticks(widgetOf(at));
    for (int i = 0; moved || look || moving(widgetOf(at)); ++i) {
        if (i == kSettleFrames) {
            if (!moved) return;  // the animation does not move it after all
            throw TestDriverError(nameOf(widgetOf(at)) +
                                  " is still moving after 2 s: stop its animation "
                                  "(Context::setReducedMotionOverride) or give a point");
        }
        frame(kFrame);
        const Rect now = drawnRect(widgetOf(at));
        moved = !(now == was);
        was = now;
        look = false;
    }
}

// The centre of the part of the widget that shows; a point as it is.
Vec2 TestDriver::shownPoint(const TestTarget& at) const {
    if (at.kind_ == TestTarget::Kind::Point) return at.point_;
    const Widget& w = widgetOf(at);
    const Vec2 p = w.mapToWindow(w.visibleBounds().center());
    if (w.visibleBounds().empty() || !w.visibleAt(p))
        throw TestDriverError(nameOf(w) + " is out of view, and scrolling does not bring it in");
    return p;
}

// Makes the target ready for `how` and gives the point to use, in layout units.
Vec2 TestDriver::aim(const TestTarget& at, Aim how) {
    const Window& win = window();
    if (at.kind_ == TestTarget::Kind::Point) {
        if (!std::isfinite(at.point_.x) || !std::isfinite(at.point_.y))
            throw TestDriverError("the point to use is not finite");
        return at.point_;
    }
    if (detail::InputBlockHook::blocked(win))
        throw TestDriverError(at.name_ + " cannot be reached: a system dialog is open over the window");
    const auto check = [&] {
        const Widget& w = widgetOf(at);
        checkShown(w);
        if (how == Aim::Act) checkEnabled(w);
        if (w.bounds().empty()) throw TestDriverError(nameOf(w) + " has no size");
    };
    settle(at);
    check();
    if (how != Aim::Held) {
        widgetOf(at).scrollIntoView();
        settle(at);
        check();
    }
    const Vec2 p = shownPoint(at);
    if (how == Aim::Act) checkReached(at, p);
    return p;
}

// Throws unless the mouse at p reaches the target. `dragged`: what a drag to it takes along, which
// may lie over it now.
void TestDriver::checkReached(const TestTarget& at, Vec2 p, const Widget* dragged) const {
    if (at.kind_ == TestTarget::Kind::Point) return;
    const Window& win = window();
    const Widget& w = widgetOf(at);
    const Widget* const hit = win.widgetAt(p);
    if (hit && within(hit, w)) return;
    if (const Widget* modal = win.modal(); modal && !within(&w, *modal) && (!hit || within(hit, *modal)))
        throw TestDriverError(nameOf(w) + " is behind " + nameOf(*modal) + ", which is modal");
    // The mouse passes through a widget that is not hit-test visible (a Label) to what holds it.
    const Widget* stands = &w;
    while (stands && !stands->hitTestVisible()) stands = stands->parent();
    if (stands != &w && hit == stands) return;
    if (!hit) throw TestDriverError(nameOf(w) + " does not take the mouse now, though it shows");
    // Part of what holds the dragged widget and not the target (a floating dock window).
    for (const Widget* x = dragged; x && !within(&w, *x); x = x->parent())
        if (within(hit, *x)) return;
    throw TestDriverError(nameOf(w) + " is covered by " + nameOf(*hit));
}

void TestDriver::checkNotHeld() const {
    window();  // a button held when the window went is of no use to name
    if (held_) throw TestDriverError("a mouse button is already down: call release first");
}

// ---- TestDriver: events and time ----

void TestDriver::frame(double seconds) {
    if (ctx_->dispatching()) throw TestDriverError("a TestDriver cannot be used from inside an update");
    if (frame_) frame_(seconds);
    else ctx_->update(seconds);
}

// The Context drops an event for a window that is gone, so the rest of a click whose press closed
// the window goes nowhere.
void TestDriver::queue(Event e) {
    if (ctx_->dispatching()) throw TestDriverError("a TestDriver cannot be used from inside an update");
    ctx_->queueEvent(id_, std::move(e));
}

void TestDriver::mouse(PointerAction action, Vec2 p, const Held& with, int clicks) {
    PointerEvent e{action, PointerType::Mouse, p * ctx_->userScale()};
    if (action != PointerAction::Move) e.button = with.button;
    e.clicks = clicks;
    e.mods = with.mods;
    queue(e);
    mouse_ = p;
    frame(0);
}

// Runs a part of a press. If it throws, the press is cancelled, so the button is up again.
void TestDriver::orCancel(const Held& with, const std::function<void()>& act) {
    try {
        act();
    } catch (...) {
        try {
            mouse(PointerAction::Cancel, mouse_, with);
        } catch (...) {
            // The first error is the one to report.
        }
        throw;
    }
}

// Moves to p and presses `count` times; the last press stays down.
void TestDriver::pressAt(const TestTarget& at, Vec2 p, const Held& with, int count) {
    mouse(PointerAction::Move, p, with);
    checkReached(at, p);  // the move may have opened, moved or closed something
    orCancel(with, [&] {
        for (int i = 1; i <= std::max(count, 1); ++i) {
            if (i > 1) mouse(PointerAction::Up, p, with);
            mouse(PointerAction::Down, p, with, i);
        }
    });
}

void TestDriver::glide(Vec2 to, int steps, const Held& with) {
    const Vec2 from = mouse_;
    const int n = std::max(steps, 1);
    for (int i = 1; i < n; ++i)
        mouse(PointerAction::Move, from + (to - from) * (static_cast<float>(i) / static_cast<float>(n)), with);
    mouse(PointerAction::Move, to, with);
}

Modifiers TestDriver::resolved(Modifiers mods) const {
    if (mods.primary) (primaryIsCmd(ctx_->appleModifiers()) ? mods.super : mods.ctrl) = true;
    return mods;
}

// ---- TestDriver: the mouse ----

void TestDriver::click(const TestTarget& at, TestClick how) {
    checkNotHeld();
    const Vec2 p = aim(at, Aim::Act);
    const Held with{how.button, resolved(how.mods)};
    pressAt(at, p, with, how.count);
    orCancel(with, [&] { mouse(PointerAction::Up, p, with); });
}

void TestDriver::doubleClick(const TestTarget& at, Modifiers mods) {
    click(at, {.button = 0, .mods = mods, .count = 2});
}

void TestDriver::rightClick(const TestTarget& at, Modifiers mods) {
    click(at, {.button = 2, .mods = mods, .count = 1});
}

void TestDriver::hover(const TestTarget& at) { moveTo(at); }

void TestDriver::press(const TestTarget& at, TestClick how) {
    checkNotHeld();
    const Vec2 p = aim(at, Aim::Act);
    const Held with{how.button, resolved(how.mods)};
    pressAt(at, p, with, how.count);
    held_ = with;
}

void TestDriver::moveTo(const TestTarget& at) {
    const Vec2 p = aim(at, held_ ? Aim::Held : Aim::Act);
    if (held_) glide(p, TestDrag{}.steps, *held_);
    else mouse(PointerAction::Move, p, {});
}

void TestDriver::release() {
    window();
    if (!held_) throw TestDriverError("no mouse button is down to release: call press first");
    const Held with = *std::exchange(held_, std::nullopt);
    orCancel(with, [&] { mouse(PointerAction::Up, mouse_, with); });
}

void TestDriver::drag(const TestTarget& from, const TestTarget& to, TestDrag how) {
    checkNotHeld();
    aim(to, Aim::Drop);
    aim(from, Aim::Act);
    // Showing `from` may have scrolled `to` away.
    if (to.kind_ == TestTarget::Kind::Widget) {
        settle(to);
        if (const Widget& w = widgetOf(to); w.visibleBounds().empty())
            throw TestDriverError(nameOf(w) + " does not show at the same time as " +
                                  (from.widget() ? nameOf(widgetOf(from)) : "the start of the drag") +
                                  ", so nothing can be dragged between them");
    }
    const Vec2 a = shownPoint(from), b = shownPoint(to);
    checkReached(to, b, window().widgetAt(a));
    const Held with{how.button, resolved(how.mods)};
    pressAt(from, a, with, 1);
    orCancel(with, [&] {
        glide(b, how.steps, with);
        mouse(PointerAction::Up, b, with);
    });
}

void TestDriver::wheel(const TestTarget& at, Vec2 notches) {
    const Vec2 p = aim(at, held_ ? Aim::Held : Aim::Act);
    mouse(PointerAction::Move, p, held_.value_or(Held{}));
    queue(ScrollEvent{p * ctx_->userScale(), notches});
    frame(0);
}

// ---- TestDriver: the keyboard ----

void TestDriver::key(Key k, Modifiers mods) {
    window();
    const Modifiers held = resolved(mods);
    queue(KeyEvent{k, true, false, held});
    try {
        frame(0);
    } catch (...) {
        queue(KeyEvent{k, false, false, held});
        try {
            frame(0);
        } catch (...) {
            // The first error is the one to report.
        }
        throw;
    }
    queue(KeyEvent{k, false, false, held});
    frame(0);
}

void TestDriver::shortcut(std::string_view text) {
    const std::optional<Shortcut> s = Shortcut::parse(text);
    if (!s) throw TestDriverError("\"" + std::string(text) + "\" is not a shortcut: write it like \"Primary+Shift+S\"");
    key(s->key, {.shift = s->shift, .ctrl = s->ctrl, .alt = s->alt, .super = s->super, .primary = s->primary});
}

void TestDriver::type(std::string_view text) {
    window();
    for (std::size_t i = 0; i < text.size();) {
        // A character: a code point with the marks, joiners and emoji modifiers that belong to it.
        std::size_t end = i + 1;
        while (end < text.size() &&
               ((static_cast<unsigned char>(text[end]) & 0xC0) == 0x80 || !detail::clusterBoundary(text, end)))
            ++end;
        const std::string_view one = text.substr(i, end - i);
        i = end;
        if (one == "\n" || one == "\t") {
            key(one == "\n" ? Key::Enter : Key::Tab);
            continue;
        }
        const Window& win = window();
        const Window* const reads = ctx_->inputRedirect() ? ctx_->inputRedirect() : &win;
        if (!reads->focusedWidget())
            throw TestDriverError("nothing has the keyboard focus, so \"" + std::string(one) +
                                  "\" cannot be typed: click a field first");
        queue(TextInputEvent{std::string(one)});
        frame(0);
    }
}

void TestDriver::send(Event e) {
    window();
    queue(std::move(e));
    frame(0);
}

// ---- TestDriver: time ----

// Frames until `seconds` have passed (one of 0 s for 0), or until `stop` holds after one.
void TestDriver::run(double seconds, const std::function<bool()>& stop) {
    const double end = ctx_->time() + seconds;
    const double frames = std::max(std::ceil(seconds / kFrame - 1e-6), 1.0);
    for (double i = 1; i <= frames; ++i) {
        double dt = kFrame;
        if (i == frames) {
            // To the very end, so a timer due then is; unless setFrame's function keeps its own time.
            const double left = end - ctx_->time();
            dt = left > 0 && left < 2 * kFrame ? left : seconds - (frames - 1) * kFrame;
        }
        frame(dt);
        if (stop && stop()) return;
    }
}

void TestDriver::wait(double seconds) {
    checkSeconds("wait", seconds);
    run(seconds, nullptr);
}

void TestDriver::waitUntil(const std::function<bool()>& condition, double timeoutSeconds) {
    checkSeconds("waitUntil", timeoutSeconds);
    if (!condition) throw TestDriverError("waitUntil needs a condition");
    if (condition()) return;
    bool holds = false;
    run(timeoutSeconds, [&] { return holds = condition(); });
    if (!holds) throw TestDriverError("the condition did not hold within " + secondsText(timeoutSeconds));
}

void TestDriver::setFrame(std::function<void(double)> frame) { frame_ = std::move(frame); }

std::string TestDriver::tree() const {
    window();
    return ctx_->dumpAccessibilityTree(id_);
}

}  // namespace wb
