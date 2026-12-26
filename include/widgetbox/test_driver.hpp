#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "widgetbox/backend.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

/// @addtogroup testing
/// @{

class Context;
class Widget;
class Window;

/// What a TestDriver call throws when it cannot do what was asked: what() is a sentence for the
/// test's author that names the widget and says what is in the way.
class TestDriverError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Where a TestDriver call acts: a widget, a point or an area. Each converts to it, so a call
/// takes any of them. It does not keep a widget alive: used after the widget is gone, the call
/// throws. The widget's Context must outlive it.
class TestTarget {
public:
    /// The widget, looked up again at each use.
    TestTarget(Widget& w);  // NOLINT(google-explicit-constructor)
    /// A point in the window's layout units, used as it is: nothing is scrolled or checked.
    TestTarget(Vec2 point);  // NOLINT(google-explicit-constructor)
    /// The centre of an area in the window's layout units, used as it is (a row's
    /// ItemView::itemRect, a tab's TabBar::tabRect).
    TestTarget(Rect area);  // NOLINT(google-explicit-constructor)

    /// The widget, or null for a point or an area, and once the widget is gone (destroyed, or
    /// removed and only playing its exit) or in no window.
    Widget* widget() const;

private:
    friend class TestDriver;
    enum class Kind : std::uint8_t { Point, Widget };
    Kind kind_ = Kind::Point;
    Vec2 point_{};
    Context* ctx_ = nullptr;    // the widget's, null when it was in no window
    std::uint64_t serial_ = 0;  // Widget::serial
    std::string name_;          // the widget's name when the target was made, for errors
};

/// How TestDriver::click and press press the mouse.
struct TestClick {
    int button = 0;    ///< as PointerEvent::button: 0 primary, 1 middle, 2 secondary
    Modifiers mods{};  ///< held during the press; `primary` is Cmd or Ctrl (see TestDriver)
    int count = 1;     ///< 2 for a double click, 3 for a triple click (less than 1 counts as 1)
};

/// How TestDriver::drag drags.
struct TestDrag {
    int button = 0;    ///< as PointerEvent::button
    Modifiers mods{};  ///< held during the drag; `primary` is Cmd or Ctrl (see TestDriver)
    int steps = 8;     ///< the moves from one end to the other (less than 1 counts as 1)
};

/// Works a window in a test as a user would, with the mouse and the keyboard. It queues the events
/// a platform would (Context::queueEvent) and runs updates, so it needs no window on a screen, no
/// GPU and no particular test framework. It drives one window, with the popups, menus and dialogs
/// shown in it.
///
/// @code
/// wb::TestDriver ui(window);
/// ui.click(nameField);
/// ui.type("Ada");
/// ui.shortcut("Primary+S");
/// CHECK(saved == "Ada");
/// @endcode
///
/// - **Acting on a widget is what a user could do.** The call scrolls it into view, waits for it to
///   stop moving, and uses the centre of the part that shows. One that never stops (a pulsing
///   button) is used where it is after 2 seconds. When the widget is hidden, disabled, empty or
///   covered, or a press on it would land on something disabled inside it, the call throws a
///   TestDriverError that says so. A point or an area is used as it is.
/// - **Input takes no time.** Each event gets an update of 0 seconds. Time passes only in wait and
///   waitUntil, and while a target moves, in frames of 1/60 s. A target that ticks, or is inside a
///   widget that does (Widget::startTicking), costs a frame or more even when it stays still, as
///   only a frame shows whether it moves. It is Context::time(), so nothing sleeps.
/// - Two calls of click are two single clicks, however close: use doubleClick for a double click.
///   Only a DoubleTapRecognizer that accepts the mouse counts by its own time: put a
///   wait(GestureSettings::doubleTapSeconds) or longer between two clicks on its widget.
/// - While a menu or another popup that closes by itself is open, a click outside it only closes
///   it, as a user's does.
/// - Modifiers::primary in a call means Cmd with Context::appleModifiers(), else Ctrl.
/// - An exception from a handler comes out of the call that ran it.
///
/// The Context must outlive the driver. The window need not: once it is gone, every call that needs
/// it throws, while wait, waitUntil and setFrame go on working. No call may be made from inside an
/// update (a handler, a timer or a posted job).
class TestDriver {
public:
    /// Drives `window`. Throws for a drag preview's window and a WorldScreen's, whose input does
    /// not come from the event queue.
    explicit TestDriver(Window& window);

    /// Moves the mouse there and clicks. The mouse stays there.
    void click(const TestTarget& at, TestClick how = {});
    /// A double click with the primary button.
    void doubleClick(const TestTarget& at, Modifiers mods = {});
    /// A click with the secondary button, which opens a context menu.
    void rightClick(const TestTarget& at, Modifiers mods = {});
    /// Moves the mouse there. A tooltip shows after wait(1). The widget may be disabled: the mouse
    /// goes there, but the window gives a disabled widget no hover and so no tooltip of its own.
    void hover(const TestTarget& at);
    /// Moves the mouse there and holds the button down, until release. With a count of 2, a click
    /// comes first. Throws while a button is already down, as click and drag do.
    void press(const TestTarget& at, TestClick how = {});
    /// Moves the mouse there. Without a button down it is hover for an enabled widget. While one is
    /// down it takes several steps, and a widget target is not scrolled into view: some of it must
    /// show. It may then be disabled or covered.
    void moveTo(const TestTarget& at);
    /// Lets go of the button press holds down.
    void release();
    /// Presses at `from`, moves to `to` and lets go. Both are scrolled into view first and must
    /// show at the same time. `to` may be disabled. What holds `from` may cover `to` if the drag
    /// moves it (a floating window docked under itself); if it stays, the call throws before the
    /// release. A drag that throws is cancelled, so no button stays down.
    void drag(const TestTarget& from, const TestTarget& to, TestDrag how = {});
    /// Moves the mouse there and turns the wheel, as ScrollEvent::delta: +y scrolls the content up.
    /// The widget may be disabled: the wheel then does nothing, as for a user.
    void wheel(const TestTarget& at, Vec2 notches);

    /// Presses and lets go of a key. It types no text: use type for that.
    void key(Key k, Modifiers mods = {});
    /// Presses a shortcut written as in Shortcut ("Primary+Shift+S"). Throws for a text that is not
    /// one.
    void shortcut(std::string_view text);
    /// Types UTF-8 text into the focused widget, one event for each character. A line end in it (LF,
    /// CR or CR LF) presses Enter once and a tab presses Tab. Throws when a character finds nothing
    /// focused.
    void type(std::string_view text);

    /// Queues any other event, then runs an update of 0 seconds. Positions are as a platform sends
    /// them: layout units times Context::userScale().
    void send(Event e);

    /// Lets time pass in frames of 1/60 s, the last one shorter if need be. 0 runs one update.
    void wait(double seconds);
    /// Lets time pass until `condition` holds, which is asked first at once and then after each
    /// frame. Throws when it does not hold within the timeout.
    void waitUntil(const std::function<bool()>& condition, double timeoutSeconds = 5);
    /// Runs every frame through `frame` in place of Context::update, for a game that runs its own
    /// step first. It gets the frame's seconds (0 for input) and must call Context::update itself.
    /// An empty function brings Context::update back. `frame` may call setFrame itself: it takes
    /// effect from the next frame.
    void setFrame(std::function<void(double)> frame);

    /// The window's accessibility tree as text (Context::dumpAccessibilityTree), to print when a
    /// test fails.
    std::string tree() const;

private:
    enum class Aim : std::uint8_t;
    struct Held {
        int button = 0;
        Modifiers mods{};
    };

    Window& window() const;
    Widget& widgetOf(const TestTarget& at) const;
    Vec2 aim(const TestTarget& at, Aim how);
    bool settle(const TestTarget& at, bool scrollsOnly = false);
    Vec2 shownPoint(const TestTarget& at) const;
    Widget* checkReached(const TestTarget& at, Vec2 p, Widget* dragged = nullptr) const;
    void checkNotHeld() const;
    void frame(double seconds);
    void queue(Event e);
    void run(double seconds, const std::function<bool()>& stop);
    void mouse(PointerAction action, Vec2 p, const Held& with, int clicks = 0);
    void pressAt(const TestTarget& at, Vec2 p, const Held& with, int count);
    void glide(Vec2 to, int steps, const Held& with);
    void orCancel(const Held& with, const std::function<void()>& act);
    Modifiers resolved(Modifiers mods) const;

    Context* ctx_;
    WindowId id_;
    Vec2 mouse_{};              // where the mouse is, in layout units
    std::optional<Held> held_;  // the button press holds down
    std::shared_ptr<const std::function<void(double)>> frame_;  // shared: it may replace itself
};

/// @}

}  // namespace wb
