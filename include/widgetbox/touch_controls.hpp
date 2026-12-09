#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

// On-screen touch controls (Layer 3e): a virtual stick, touch buttons, and a container that shows
// them only while touch is the active input family. Each control owns the pointer that pressed
// it (its window's capture), so any number work at once with several fingers. With a gamepad
// stick or button set, a control also drives the virtual pad (kVirtualGamepadId) through
// Context::queueEvent, so game code can read one input path: the events arrive in the same
// update, navigate, and trigger gamepad bindings like a real pad's, without switching the family.
//
// Touch and pen pointers drive the controls; the mouse (its primary button) only after
// setAcceptsMouse(true), for testing on a desktop.
//
// Held controls are polled in Context::update, right before the gamepad poll, against
// Context::time() (no timers): a stick's moved, a button's held and repeated, and any release a
// control owes. A control is released, exactly once per press, by its pointer's Up or Cancel,
// by losing the capture (another widget takes it), by being hidden, disabled, moved to another
// window or removed, and by a switch of Context::inputFamily() away from Touch (before
// inputFamilyChanged is emitted). Up, Cancel and a family switch release at once; the other
// causes run no user code where they happen, so the release follows at the next poll, or at
// once from the removal of the control (inside its destroyed signal, before the slots
// connected after construction). A window or Context being destroyed releases nothing: its
// controls drop their presses with no signal and no virtual pad event, and the virtual pad's
// stick and directions held for that window are forgotten, so nothing reaches another window.
namespace wb {

/// @addtogroup game
/// @{

enum class GamepadStick : std::uint8_t { Left, Right };

/// A thumb stick. typeName "VirtualStick"; style parts {"base", "knob"}: each draws its part
/// style's skin over the circle's square, else a circle in palette.surface at 60% alpha (base)
/// and palette.primary (knob). The knob is 0.4 radius.
///
/// A press inside the bounds (by a pointer it accepts) makes it active:
/// - Floating (default) puts the base under the finger, clamped so the base circle stays inside
///   the bounds (centred on an axis too short for it);
/// - Fixed keeps the base at the bounds' centre.
/// value() is the finger's offset from the base over the radius, kept inside the unit disc, with
/// a magnitude m below the dead zone d giving 0 and m above it rescaled to (m - d) / (1 - d)
/// (y grows downward, like SDL's stick axes). moved fires once per update in which value()
/// changed (from the touch poll, not per pointer Move). A second pointer is ignored while the
/// stick is active. The release sets 0, emits moved({0, 0}) and then released.
///
/// With setGamepadStick, every emitted change also queues GamepadAxisEvent{X, value.x} and
/// {Y, value.y} (LeftX/LeftY or RightX/RightY) with kVirtualGamepadId to its window, and the
/// release queues both at 0. A virtual left stick navigates like a real one (the D-pad
/// synthesis) when no widget consumes its axes.
class VirtualStick : public Widget {
public:
    enum class Mode : std::uint8_t { Fixed, Floating };

    VirtualStick();
    ~VirtualStick() override;
    VirtualStick(const VirtualStick&) = delete;
    VirtualStick& operator=(const VirtualStick&) = delete;

    /// Where the base sits on a press: Floating (default) or Fixed (see the class description).
    ///@{
    VirtualStick& setMode(Mode m);
    Mode mode() const;
    ///@}
    /// Layout units; default 64, clamped to [8, 512] (NaN is ignored).
    VirtualStick& setRadius(float r);
    float radius() const;
    /// Default 0.15, clamped to [0, 0.9] (NaN is ignored).
    VirtualStick& setDeadZone(float d);
    float deadZone() const;
    /// The virtual pad stick this one drives; nullopt (default) drives none.
    VirtualStick& setGamepadStick(std::optional<GamepadStick> s);
    std::optional<GamepadStick> gamepadStick() const;
    /// Whether the mouse drives it too (default false).
    VirtualStick& setAcceptsMouse(bool on);
    bool acceptsMouse() const;

    Vec2 value() const;
    bool active() const;
    /// Where the base is drawn, in the bounds' frame: under the press while active (Floating),
    /// else the bounds' centre.
    Vec2 baseCenter() const;

    Signal<Vec2> moved;
    Signal<> released;

    /// A square of twice the radius.
    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "VirtualStick"; }

protected:
    /// AccessRole Group, named by Widget::label(), else "Movement stick". No actions: a stick
    /// has no screen-reader equivalent (a game maps its movement to keys or a pad instead).
    void describeAccessibility(AccessInfo& out) const override;
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    ScopedConnection gone_;  ///< destroyed: a release owed by the removal is paid there
};

/// A button for a finger. typeName "TouchButton" (the built-in themes style it like a Button);
/// its skin and text paint like a Button's (the text centred), and it has the Pressed state
/// while it holds its pointer's capture. Not focusable.
///
/// A press inside it (by a pointer it accepts) makes it down() and emits pressed; it stays down
/// while the finger slides off, until the release, which emits released. While down, held fires
/// once when the hold time has passed since the press, and with a repeat set, repeated fires
/// after the delay and then every interval, at most once per update. A second pointer on a down
/// button is ignored.
///
/// With setGamepadButton, the press queues GamepadEvent{b, true, kVirtualGamepadId} to its
/// window and the release GamepadEvent{b, false, kVirtualGamepadId}: they arrive in the same
/// update, go to the focused widget, and otherwise trigger the button's bindings.
class TouchButton : public Widget {
public:
    /// A button that draws `text` (setText).
    explicit TouchButton(std::string text = {});
    ~TouchButton() override;
    TouchButton(const TouchButton&) = delete;
    TouchButton& operator=(const TouchButton&) = delete;

    /// The text drawn on the button. Screen readers use Widget::label() (the accessible name)
    /// first, then this text.
    ///@{
    TouchButton& setText(std::string text);
    const std::string& text() const;
    ///@}
    /// The virtual pad button it presses (see the class description); nullopt (default) presses
    /// none. A press already down still releases the button it pressed.
    ///@{
    TouchButton& setGamepadButton(std::optional<GamepadButton> b);
    std::optional<GamepadButton> gamepadButton() const;
    ///@}
    /// Seconds; default 0.5. 0 (or a negative or non-finite value) disables held.
    TouchButton& setHold(double seconds);
    double hold() const;
    /// Off by default. A delay that is <= 0 or not finite turns repeat off; the interval is at
    /// least 1/240 s, and a non-finite one (NaN or infinite) counts as 1/240 s (as
    /// Context::setNavRepeat).
    TouchButton& setRepeat(double delaySeconds, double intervalSeconds);
    /// Whether the mouse presses it too (default false).
    TouchButton& setAcceptsMouse(bool on);
    bool acceptsMouse() const;

    bool down() const;

    Signal<> pressed, released, held, repeated;

    /// The text's size plus the padding.
    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "TouchButton"; }
    Role role() const override { return Role::Button; }

protected:
    /// AccessRole Button, named by Widget::label(), else text(). While enabled and not down,
    /// Activate taps it: pressed, then released (with a gamepad button, its down and up are
    /// queued as a finger's tap queues them).
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    void paintContent(Painter& p) override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    ScopedConnection gone_;
};

/// A Canvas for touch controls: its children are placed by their anchors and offsets inside the
/// part of its bounds that lies in Window::safeRect() (whether or not the window respects the
/// safe area), and its empty space passes the pointer through (it is not hit-test visible).
///
/// It is visible only while Context::inputFamily() is Touch, unless setAlwaysVisible(true): it
/// hides and shows itself with setVisible(v, Transition::Immediate) when the family changes, and
/// on its first layout in a window. A switch away from Touch releases every held control first.
class TouchControls : public Canvas {
public:
    TouchControls();
    ~TouchControls() override;

    /// Shows the controls whatever the input family (default false: only while it is Touch).
    ///@{
    TouchControls& setAlwaysVisible(bool on);
    bool alwaysVisible() const { return alwaysVisible_; }
    ///@}

    void arrange(Rect r) override;
    std::string_view typeName() const override { return "TouchControls"; }

protected:
    void afterLayout() override;
    void windowChanged(Window* old) override;

private:
    void follow();
    bool shouldShow() const;
    void sync();

    bool alwaysVisible_ = false;
    const Context* followed_ = nullptr;  ///< the Context familyConn_ listens to
    ScopedConnection familyConn_;
};

/// @}

}  // namespace wb
