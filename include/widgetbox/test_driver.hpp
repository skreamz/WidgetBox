#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "widgetbox/accessibility.hpp"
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

/// Where a TestDriver call acts: a widget, a point or an area, each of which converts to it, or what
/// TestDriver::find found, which may also be a part of a widget that is no widget itself (a row, a
/// cell, a tab). Such a part is followed as rows and tabs come, go and move. It does not keep a
/// widget alive: used after the widget or the part is gone, the call throws. The widget's Context
/// must outlive it.
class TestTarget {
public:
    /// The widget, looked up again at each use.
    TestTarget(Widget& w);  // NOLINT(google-explicit-constructor)
    /// A point in the window's layout units, used as it is: nothing is scrolled or checked.
    TestTarget(Vec2 point);  // NOLINT(google-explicit-constructor)
    /// The centre of an area in the window's layout units, used as it is (a row's
    /// ItemView::itemRect, a tab's TabBar::tabRect).
    TestTarget(Rect area);  // NOLINT(google-explicit-constructor)

    /// The widget, or for a found row, cell or tab the widget that shows it. Null for a point or an
    /// area, and once the widget is gone (destroyed, or removed and only playing its exit) or in no
    /// window, or the part is gone.
    Widget* widget() const;

private:
    friend class TestDriver;
    enum class Kind : std::uint8_t { Point, Widget, Part };

    std::uint32_t partIn(const Widget& owner) const;  // the part's number now, 1-based; 0: gone
    Rect boxIn(const Widget& w) const;                // in w's own frame; a part's: what lies in w
    std::string nameIn(const Widget& w) const;

    Kind kind_ = Kind::Point;
    Vec2 point_{};
    Context* ctx_ = nullptr;    // the widget's, null when it was in no window
    std::uint64_t serial_ = 0;  // Widget::serial
    std::string name_;          // the widget's or part's name when the target was made, for errors
    // A part: followed by item_. Without one, its number, which holds while the widget's parts do
    // not change (Widget::accessibilityPartsChange).
    std::shared_ptr<detail::AccessPartTarget> item_;
    std::uint32_t part_ = 0;
    std::uint64_t partsChange_ = 0;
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

/// Works a window in a test as a user would, with the mouse, fingers, the keyboard and gamepads. It
/// queues the events a platform would (Context::queueEvent) and runs updates, so it needs no window on
/// a screen, no GPU and no particular test framework. It drives one window, with the popups, menus and
/// dialogs shown in it.
///
/// @code
/// wb::TestDriver ui(window);
/// ui.click(ui.find("Name"));
/// ui.type("Ada");
/// ui.shortcut("Primary+S");
/// CHECK(saved == "Ada");
/// @endcode
///
/// - **Things are found by the name a screen reader uses** (find): a button's text, a control's
///   label, a row's, a cell's or a tab's text. No screen reader has to run, and finding changes
///   nothing in the app.
/// - **Acting on a widget is what a user could do.** The call scrolls it into view, waits for it to
///   stop moving, and uses the centre of the part that shows. One that never stops (a pulsing
///   button) is used where it is after 2 seconds. When the widget is hidden, disabled, empty or
///   covered, or a press on it would land on something disabled inside it, the call throws a
///   TestDriverError that says so. A point or an area is used as it is. A found row, cell or tab is
///   treated as a widget is, except that its own view is not scrolled to it (when the view shows none
///   of it, the call throws), and that a press keeps off what is not the row, cell or tab itself:
///   see find.
/// - **Input takes no time.** Each event gets an update of 0 seconds. Time passes only in wait and
///   waitUntil, in the touch calls that need it (longPress, swipe, pinch, and between two taps
///   that could be a double tap), and while a target moves, in frames of 1/60 s. A target that ticks, or is inside a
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

    /// The one thing in the window with exactly this accessible name now: a widget, or a row, cell or
    /// tab. As for a screen reader, nothing hidden, behind a modal or Widget::accessibilityHidden is
    /// found, nor a row far out of view, which its view has not made. A view added since the last
    /// update may have no rows yet: wait(0) first. The widgets of a WorldScreen are left out, as their
    /// input does not come from this window.
    ///
    /// When several things have the name, those that label or hold others step back if that leaves
    /// exactly one: the roles Text, Heading, Generic, Group, Image, Tooltip, Row, TabPanel, Menu,
    /// Dialog, Window and ScrollArea. So the name means the slider and not the Label that names it, a table
    /// row's first cell and not the row, the tab and not its page, the title and not the menu it
    /// opened, a dialog's button and not the dialog of that title. Give the role for the other one.
    /// A heading that is a part of something else with the name, a dialog's title, is never the other
    /// thing: the name means the dialog, and with AccessRole::Heading the title.
    /// Else the call throws and lists them.
    /// Throws when nothing has the name, with the names there are, and for an empty name.
    ///
    /// A click, a press, a double click or the start of a drag on a found row, cell or tab means that
    /// one itself. Where the centre of what shows is a scroll bar, a tab's close button, the edge that
    /// resizes a column, a tree row's arrow, or a widget inside it that a press acts on (a button in the
    /// row, an open editor), the call uses another point of it, and throws when there is none. Such a
    /// widget is one that is interactive or focusable, offers AccessAction::Activate, or has the role of
    /// a control, as a Button that takes no focus. Find the button itself to press it. A Label or an
    /// Image in the row is part of the row.
    TestTarget find(std::string_view name) const;
    /// The same among the things with this role, none of which steps back.
    TestTarget find(std::string_view name, AccessRole role) const;
    /// The one widget in the window with this tag (Widget::setTag), shown or not. Throws for none or
    /// several, and for an empty tag.
    Widget& findByTag(std::string_view tag) const;
    /// Whether anything has this name, one or several, whatever the role: also where find would throw
    /// because several have it. False for an empty name.
    bool exists(std::string_view name) const;
    /// The same with this role.
    bool exists(std::string_view name, AccessRole role) const;

    /// Moves the mouse there and clicks. The mouse stays there.
    void click(const TestTarget& at, TestClick how = {});
    /// A double click with the primary button.
    void doubleClick(const TestTarget& at, Modifiers mods = {});
    /// A click with the secondary button, which opens a context menu.
    void rightClick(const TestTarget& at, Modifiers mods = {});
    /// Moves the mouse there. When it comes from elsewhere, the widget's tooltip shows after wait(1).
    /// As for a user, a click, a key or the wheel ends it, and it shows again only once the mouse has
    /// left the widget, or the spot in it that the tooltip belongs to (Widget::tooltipAt, such as a
    /// tab's), and come back: hover something else first. The widget may be disabled: it is then
    /// not hovered (no WidgetState::Hovered, no hoverChanged), but its tooltip shows all the same.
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
    /// The widget may be disabled: the wheel then only scrolls a ScrollArea around it, as for a user.
    /// mods are held for the move and the turn (ScrollEvent::mods), with those of a press that is held.
    void wheel(const TestTarget& at, Vec2 notches, Modifiers mods = {});

    /// Taps with a finger: a touch down and up at once. The mouse stays where it is. As every touch call
    /// it reaches what a finger reaches, which may not be what the mouse does (a scroll bar takes no
    /// finger), and throws for a point outside the window. Two calls are two taps and never a double
    /// tap: less than GestureSettings::doubleTapSeconds after the last touch, one at the same place, or
    /// on something with a gesture recogniser on it or around it, first lets that time pass. A
    /// TapRecognizer beside a DoubleTapRecognizer waits for it too: wait for doubleTapSeconds before
    /// checking its tap.
    void tap(const TestTarget& at);
    /// Holds a finger there for GestureSettings::longPressSeconds and lifts it, which opens a context
    /// menu.
    void longPress(const TestTarget& at);
    /// Moves a finger from `from` to `to` in `seconds`, at one speed, and lifts it. Both are scrolled
    /// into view first and must show at the same time. `from`, or what lies at its centre, may be disabled
    /// where an enabled ScrollArea around it can take the finger: nothing else then hears of the swipe.
    /// `to` only says where the finger goes: it may be disabled or covered. The finger does not rest
    /// before it is lifted, so what it scrolls goes on scrolling after a quick swipe
    /// (ScrollArea::kFlingMinSpeed): wait for the end of that, or take more seconds. A swipe that throws
    /// is cancelled, so no finger stays down.
    void swipe(const TestTarget& from, const TestTarget& to, double seconds = 0.2);
    /// Puts two fingers down, one on each side of the target's centre, and moves them until they are
    /// `scale` times as far apart: above 1 zooms in, below 1 out. They start 50 units from the centre,
    /// or nearer to it to land on the target and stay inside the window, side by side or else one above
    /// the other. Throws when there is no room for that, and for a scale that is not finite and above
    /// 0. As for a user, a scale so near to 1 that the fingers move less than
    /// GestureSettings::touchSlop is no pinch.
    void pinch(const TestTarget& at, float scale, double seconds = 0.3);

    /// Connects a gamepad, as Context::queueGamepadDevice, or changes the type of the one with that id.
    /// A button works without it, as one of a pad of no known type. Throws for kVirtualGamepadId.
    void connectPad(GamepadType type, int id = 0);
    /// Presses and lets go of a gamepad button.
    void pad(GamepadButton b, int id = 0);
    /// Moves a stick or a trigger and leaves it there, until 0 lets it rest: a stick held to one side
    /// moves the focus again as time passes (Context::setNavRepeat). The value is clamped as in
    /// Context::queueEvent.
    void padAxis(GamepadAxis a, float value, int id = 0);

    /// Presses and lets go of a key. It types no text: use type for that.
    /// The key is where a US keyboard has it (KeyEvent::position is k), unless another position is
    /// given: key(Key::Z, {}, Key::W) is a French keyboard's Z, and key(Key::Unknown, {},
    /// Key::Semicolon) a German keyboard's O with two dots, a letter without a Key.
    void key(Key k, Modifiers mods = {}, Key position = Key::Unknown);
    /// Presses a shortcut written as in Shortcut ("Primary+Shift+S"). Throws for a text that is not
    /// one.
    void shortcut(std::string_view text);
    /// Types UTF-8 text into the focused widget, one event for each character. A line end in it (LF,
    /// CR or CR LF) presses Enter once and a tab presses Tab. Throws when a character finds nothing
    /// focused.
    void type(std::string_view text);

    /// Queues any other event, then runs an update of 0 seconds. Positions are as a platform sends
    /// them: layout units times Context::userScale(). A KeyEvent without a position gets its key's,
    /// as key does.
    void send(Event e);

    /// Lets time pass in frames of 1/60 s, the last one shorter if need be. 0 runs one update.
    void wait(double seconds);
    /// Lets time pass until `condition` holds, which is asked first at once and then after each
    /// frame. Throws when it does not hold within the timeout. `what` says for the error what is
    /// awaited: "the dialog closing" gives "gave up waiting for the dialog closing after 5 s".
    void waitUntil(const std::function<bool()>& condition, double timeoutSeconds = 5, std::string_view what = {});
    /// Runs every frame through `frame` in place of Context::update, for a game that runs its own
    /// step first. It gets the frame's seconds (0 for input) and must call Context::update itself.
    /// An empty function brings Context::update back. `frame` may call setFrame itself: it takes
    /// effect from the next frame.
    void setFrame(std::function<void(double)> frame);

    /// The window's accessibility tree as text, to print when a test fails: in the form of
    /// Context::dumpAccessibilityTree, but always as the window is now, as find sees it, also while
    /// a screen reader is active.
    std::string tree() const;

private:
    enum class Aim : std::uint8_t;
    struct Part;
    struct Held {
        int button = 0;
        Modifiers mods{};
    };

    Window& window() const;
    TestTarget findOne(std::string_view name, std::optional<AccessRole> role) const;
    Widget& widgetOf(const TestTarget& at) const;
    Vec2 aim(const TestTarget& at, Aim how, PointerType type);
    Rect targetRect(const TestTarget& at) const;
    bool settle(const TestTarget& at, bool scrollsOnly = false);
    Vec2 shownPoint(const TestTarget& at, Aim how, PointerType type) const;
    static bool reaches(const TestTarget& at, const Widget& w, const Widget* hit);
    Widget* checkReached(const TestTarget& at, Vec2 p, PointerType type, Widget* dragged = nullptr) const;
    void checkPress(const TestTarget& at, Vec2 p, PointerType type, bool swipe = false) const;
    std::pair<Vec2, Vec2> ends(const TestTarget& from, const TestTarget& to, PointerType type);
    void checkNotHeld() const;
    void frame(double seconds);
    void queue(Event e);
    void run(double seconds, const std::function<bool()>& stop, const std::function<void(float)>& input = nullptr);
    void mouse(PointerAction action, Vec2 p, const Held& with, int clicks = 0);
    void pressAt(const TestTarget& at, Vec2 p, const Held& with, int count);
    void glide(Vec2 to, int steps, const Held& with);
    void orCancel(const Held& with, const std::function<void()>& act);
    void finger(PointerAction action, std::size_t which, Vec2 p);
    void lift(std::size_t which);
    void orLift(const std::function<void()>& act);
    bool apartFromLast(Vec2 p);
    void touch(const TestTarget& at, const std::function<void()>& held);
    bool passesSlop(Vec2 a, Vec2 b) const;
    void touchFrom(const TestTarget& at, Vec2 p, std::optional<Vec2> to, const std::function<void(Vec2)>& held);
    Vec2 pinchReach(const TestTarget& at, Vec2 middle, float scale) const;
    void downUp(const Event& down, const Event& up);
    Modifiers resolved(Modifiers mods) const;

    // A finger's last touch that may be the first of a double tap: where it came down and when it was lifted.
    struct Touch {
        Vec2 at;
        double lifted = 0;
    };

    Context* ctx_;
    WindowId id_;
    Vec2 mouse_{};              // where the mouse is, in layout units
    std::optional<Held> held_;  // the button press holds down
    std::array<std::optional<Vec2>, 2> fingers_;  // where each finger that is down is
    std::optional<Touch> lastTouch_;
    std::shared_ptr<const std::function<void(double)>> frame_;  // shared: it may replace itself
};

/// @}

}  // namespace wb
