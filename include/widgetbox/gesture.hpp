#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <vector>

#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup input
/// @{

class Context;
class Widget;
enum class TimerId : std::uint64_t;
namespace detail {
class GestureArena;
struct VelocityTracker;
}

/// The most pointers one recogniser tracks at once.
inline constexpr int kMaxGesturePointers = 5;

enum class GestureState : std::uint8_t { Possible, Began, Changed, Ended, Cancelled, Failed };

/// The base of the gesture recognisers. A recogniser is attached to a widget
/// (Widget::addGesture) and lives exactly as long as it, or until Widget::removeGesture.
///
/// Participation. A pointer Down of an accepted type (touch and pen always, the mouse only with
/// setAcceptsMouse(true); only button 0) joins the enabled recognisers of every widget from the
/// Down's hit target up to the widget whose handleEvent consumed the Down (to the root when none
/// did). So a control that consumes its Down (a Slider, a TextField) keeps its gesture and no
/// recogniser above it sees that pointer. Recognisers are per pointer: each tracks the pointers
/// whose Downs reached it. Positions are in the recogniser's widget's own frame, as handleEvent
/// receives them: window-relative layout units for an untransformed widget (not relative to its
/// bounds() x/y), mapped through any render transforms on its chain. A non-finite position, or a
/// widget under a singular transform, fails it.
///
/// States. Discrete recognisers (tap) go Possible -> Ended or Failed; continuous ones (long press)
/// go Possible -> Began -> Changed* -> Ended or Cancelled. Failing, and losing to another
/// recogniser, is silent. A recogniser returns to Possible when the last of its pointers ends and
/// nothing of it is pending.
///
/// Arbitration (each window has one arena, created at the first Down that reaches a recogniser).
/// 1. Downs are dispatched first, then the recognisers join. A Move, Up or Cancel of a tracked
///    pointer is offered to its recognisers before it is dispatched, innermost first: path order,
///    then attach order within a widget.
/// 2. A recogniser wins its pointers when it begins (continuous) or recognises (discrete). Every
///    other recogniser tracking any of them fails, unless the two are linked with recognizeWith.
///    The widgets holding a won pointer get one PointerAction::Cancel through the window's usual
///    Cancel path (the capturer and its ancestors; a button pressed under a long press does not
///    click). From then on the pointer's events go to the winners only, until its Up or Cancel.
/// 3. a.requireToFail(b): when a would win while b is still Possible, a waits; a wins when b
///    fails and fails when b wins. A waiting recogniser with no pointers left (a tap after its Up)
///    is resolved by b's deadline, b's failure, or the next Down in the window. A recogniser that
///    is not taking part in the sequence, or is destroyed, counts as failed.
/// 4. A TapRecognizer and a DoubleTapRecognizer attached to the same widget are linked: the tap
///    requireToFail the double tap, whichever was added first. A lone tap fires at its Up; a tap
///    beside a double tap fires at the double-tap deadline (doubleTapSeconds after its Up) or at
///    the next Down in the window that does not join the double tap (before that Down is
///    dispatched when it lands outside the widget), whichever comes first. Across widgets the
///    link is the app's to make.
/// 5. Tap and double tap fail at the Down when the hit target is a focusable, enabled widget
///    strictly inside their widget: a Button in a tappable card clicks and the card does not
///    tap. Long press, pan, swipe, pinch and rotate do not yield: a long press on a card wins
///    over a button in it.
/// 6. A pointer joining a Possible recogniser that already has maxPointers() pointers fails it
///    (a second finger cancels a one-finger gesture). A begun recogniser at its maximum ignores
///    extra pointers: they are neither tracked nor routed to it. A pointer that gives a Possible
///    recogniser with minPointers() >= 2 enough pointers makes every ScrollArea from its widget
///    up to the root forget them: two fingers on a pinchable widget never scroll it or its
///    ancestors. A PanRecognizer and a PinchRecognizer or RotateRecognizer attached to the same
///    widget are linked with recognizeWith, whichever was added first: a second finger landing
///    during a begun one-finger pan starts the pinch, and the pan goes on. Across widgets, and
///    for a ScrollArea's own pan, the link is the app's to make.
/// 7. A widget's capturePointer of a tracked pointer (a ScrollArea's pan, whether the capture
///    moves to it from a descendant or it re-captures its own press), and a drag starting from
///    it, claim the pointer: every recogniser tracking it fails (a begun one is Cancelled). A
///    capturePointer during the Down's own dispatch claims nothing: the recognisers join after it.
///    The built-ins take their turns in rule 1's order, at their depth: a ScrollArea whose touch
///    pan would start at this Move, and a drag source whose press would start its drag, take
///    the Move ahead of the recognisers on themselves and further out (those inside go first),
///    then claim the pointer as they capture it. So an inner pan beats its ScrollArea, a
///    ScrollArea beats an outer pan along its axis, and an outer pan along an axis the
///    ScrollArea cannot scroll beats it. A Down on a flinging ScrollArea hits the ScrollArea
///    itself, so the tap that stops a fling reaches only recognisers on it and above. A long
///    press whose widget strictly contains the source of a pending drag press of its pointer (a
///    drag source's, or a drag-enabled item view's touch row drag) fails at its deadline: the
///    inner drag wins. A long press on the source itself, or inside it, wins and drops the press.
///    A built-in's turn may pass with no action, when its own handling then declines the Move
///    (a capture it cannot take): the recognisers lose that one Move's timing, not its travel,
///    which is measured from the Down.
/// 8. A platform Cancel, a Down for a pointer id that is still tracked, and Context::suspend()
///    notify Cancelled to a begun recogniser and fail the others. A widget hidden, disabled,
///    moved to another window, removed, or left outside a new modal stops its recognisers
///    silently, and a pointer they had won is ignored until its Up. When it is a finger's hit
///    target, the recognisers tracking that finger on its ancestors stop too (the rest of the
///    finger's events are ignored anyway). removeGesture stops one recogniser silently and
///    destroys it when the outermost dispatch ends. Context::suspend() also forgets every
///    pointer, a won one too: its later events, if any come, route as for a pointer no recogniser
///    tracks.
///
/// Signals run inside a Context dispatch scope (the routing's or the timer's), so a widget or a
/// recogniser removed from its own handler goes after the dispatch. Deadlines run on the Context's
/// frame clock (Context::addTimer): an idle recogniser schedules nothing.
class GestureRecognizer {
public:
    virtual ~GestureRecognizer();  ///< cancels its deadline; leaves its arena
    GestureRecognizer(const GestureRecognizer&) = delete;
    GestureRecognizer& operator=(const GestureRecognizer&) = delete;

    GestureState state() const { return state_; }
    /// The owner (never null once added).
    Widget* widget() const { return widget_; }
    /// Off: fails now (a begun one is Cancelled) and joins nothing. Default on. Outside a
    /// dispatch the Cancelled handler runs inside this call: a handler that removes the
    /// recogniser or its widget leaves the returned reference dangling.
    GestureRecognizer& setEnabled(bool on);
    bool enabled() const { return enabled_; }
    /// Whether the mouse (button 0) reaches it. Default false: touch and pen only.
    GestureRecognizer& setAcceptsMouse(bool on);
    bool acceptsMouse() const { return acceptsMouse_; }
    /// Rule 3 above. A destroyed `other` counts as failed. Linking a recogniser to itself is
    /// ignored.
    GestureRecognizer& requireToFail(GestureRecognizer& other);
    /// Symmetric: both may win one pointer.
    GestureRecognizer& recognizeWith(GestureRecognizer& other);
    /// The pointers tracked now.
    int pointerCount() const { return count_; }
    /// Their mean position, widget frame; {} with none.
    Vec2 centroid() const;

protected:
    GestureRecognizer() = default;
    /// A pointer the recogniser tracks, as its hooks receive it.
    struct Pointer {
        std::uint64_t id;
        PointerType type;
        Vec2 start, pos;  ///< widget frame: at the Down, and now
        double downTime;  ///< Context::time() at the Down
    };
    std::span<const Pointer> pointers() const {
        return {pointers_.data(), static_cast<std::size_t>(count_)};
    }
    /// The hooks. A pointer is in pointers() during its pointerDown, pointerMoved and pointerUp.
    ///@{
    virtual void pointerDown(const Pointer&) {}
    virtual void pointerMoved(const Pointer&) {}
    virtual void pointerUp(const Pointer&) {}
    ///@}
    /// The deadline set with setDeadline is due.
    virtual void deadlinePassed() {}
    /// Back to Possible: clear per-sequence state.
    virtual void sequenceReset() {}
    /// The fewest pointers the gesture needs and the most it tracks (rule 6; default 1 and 1).
    ///@{
    virtual int minPointers() const { return 1; }
    virtual int maxPointers() const { return 1; }
    ///@}
    /// Rule 5 above.
    virtual bool yieldsToControls() const { return false; }
    /// Began, Changed, Ended, Cancelled: emit the signal here. state() is already s.
    virtual void notify(GestureState s) = 0;
    /// Discrete: win (or wait), then Ended.
    void recognize();
    /// Continuous: win (or wait), then Began.
    void begin();
    /// After Began: Changed.
    void change();
    /// After Began: Ended.
    void end();
    /// Failed (a begun recogniser is Cancelled instead).
    void fail();
    /// Context::addTimer; replaces the previous deadline. deadlinePassed runs when it is due.
    void setDeadline(double seconds);
    void clearDeadline();
    /// The widget's Context's settings, else the defaults.
    const GestureSettings& settings() const;
    /// Context::time(), 0 outside one.
    double now() const;

private:
    /// @cond WB_INTERNAL
    friend class detail::GestureArena;
    /// @endcond
    friend class Widget;
    Context* context() const;
    int indexOf(PointerType t, std::uint64_t id) const;
    bool addPointer(const Pointer& p);
    void removePointer(PointerType t, std::uint64_t id);
    void deadlineFired();
    /// Back to Possible with no pointers, no deadline and nothing waiting.
    void resetSequence();

    Widget* widget_ = nullptr;
    detail::GestureArena* arena_ = nullptr;  ///< set while taking part in a sequence
    Context* timerContext_ = nullptr;
    TimerId timer_{};
    std::array<Pointer, kMaxGesturePointers> pointers_{};
    int count_ = 0;
    GestureState state_ = GestureState::Possible;
    bool enabled_ = true;
    bool acceptsMouse_ = false;
    bool waiting_ = false;         ///< would win, but a requireToFail recogniser is Possible
    bool waitContinuous_ = false;  ///< what it waits to do: begin (true) or recognize
    std::vector<GestureRecognizer*> requires_, requiredBy_, with_;
};

/// A single quick touch: Ended at the Up, unless the pointer moved past
/// GestureSettings::touchSlop. Yields to controls (rule 5).
struct TapGesture {
    Vec2 pos;  ///< the Down position, widget frame
};
/// Recognises a TapGesture and emits `tapped`.
class TapRecognizer final : public GestureRecognizer {
public:
    TapRecognizer() = default;
    Signal<const TapGesture&> tapped;

protected:
    void pointerDown(const Pointer& p) override;
    void pointerMoved(const Pointer& p) override;
    void pointerUp(const Pointer& p) override;
    bool yieldsToControls() const override { return true; }
    void notify(GestureState s) override;

private:
    Vec2 downPos_{};
};

/// Began after settings().longPressSeconds held within touchSlop; Changed per Move (no slop after
/// Began); Ended at the Up.
struct LongPressGesture {
    GestureState state;
    Vec2 pos;  ///< the pointer, widget frame
};
/// Recognises a LongPressGesture and emits `longPressed` at each state.
class LongPressRecognizer final : public GestureRecognizer {
public:
    LongPressRecognizer() = default;
    Signal<const LongPressGesture&> longPressed;
    /// Performed (Context::haptic) at Began. Default Medium; nullopt for none.
    LongPressRecognizer& setHaptic(std::optional<HapticFeedback> h) {
        haptic_ = h;
        return *this;
    }
    std::optional<HapticFeedback> haptic() const { return haptic_; }

protected:
    void pointerDown(const Pointer& p) override;
    void pointerMoved(const Pointer& p) override;
    void pointerUp(const Pointer& p) override;
    void deadlinePassed() override;
    void notify(GestureState s) override;

private:
    std::optional<HapticFeedback> haptic_ = HapticFeedback::Medium;
    Vec2 pos_{};
};

/// Two quick touches: Ended at the second Up, when the second Down lands within
/// settings().doubleTapSeconds of the first Up and within settings().doubleTapSlop of the first
/// Down, and neither touch moves past touchSlop. A second finger, a late or far second Down, or a
/// movement fails it. Yields to controls (rule 5). A TapRecognizer on the same widget waits for it
/// (rule 4).
class DoubleTapRecognizer final : public GestureRecognizer {
public:
    DoubleTapRecognizer() = default;
    Signal<const TapGesture&> doubleTapped;  ///< pos: the first Down, widget frame

protected:
    void pointerDown(const Pointer& p) override;
    void pointerMoved(const Pointer& p) override;
    void pointerUp(const Pointer& p) override;
    void deadlinePassed() override;
    void sequenceReset() override;
    bool yieldsToControls() const override { return true; }
    void notify(GestureState s) override;

private:
    enum class Phase : std::uint8_t { First, Between, Second };
    Phase phase_ = Phase::First;
    Vec2 firstDown_{};
    double firstUp_ = 0;  ///< now() at the first Up
};

/// A drag. Began when the centroid of its pointers moves past touchSlop along an allowed axis
/// with at least minPointers down; Changed per Move; Ended at the Up that leaves fewer than
/// minPointers (or none). A one-axis pan fails when the centroid leaves the slop along the other
/// axis only. translation is the centroid's travel since the Down (1:1, as ScrollArea's pan: the
/// slop is not subtracted); a pointer joining or leaving keeps it continuous. Ended's pos and
/// translation include the Up's position. velocity (units/s, ScrollArea's fling formula over the
/// centroid at the Moves) is set on every state.
struct PanGesture {
    GestureState state;
    Vec2 pos;          ///< the centroid now, widget frame
    Vec2 translation;  ///< widget frame units
    Vec2 velocity;     ///< units per second
    int pointers;      ///< tracked at this notification
};
/// Recognises a PanGesture and emits `panned` at each state.
class PanRecognizer final : public GestureRecognizer {
public:
    PanRecognizer();
    ~PanRecognizer() override;
    Signal<const PanGesture&> panned;
    /// The axes it pans along. Default both.
    PanRecognizer& setDirections(bool horizontal, bool vertical);
    /// Clamped to [1, kMaxGesturePointers], max >= min. Default 1, 1. Takes effect at once: the
    /// next joining pointer meets the new maximum, and the next Move or Up the new minimum.
    PanRecognizer& setPointers(int minPointers, int maxPointers);

protected:
    void pointerDown(const Pointer& p) override;
    void pointerMoved(const Pointer& p) override;
    void pointerUp(const Pointer& p) override;
    void sequenceReset() override;
    int minPointers() const override { return min_; }
    int maxPointers() const override { return max_; }
    void notify(GestureState s) override;

private:
    /// The centroid of the tracked pointers, without `skip` (a lifting one) when given.
    Vec2 centroidOf(const Pointer* skip) const;
    /// The pointer set changed: translation stays continuous from here.
    void rebase(Vec2 c);
    void sample(Vec2 c);

    std::unique_ptr<detail::VelocityTracker> tracker_;
    Vec2 base_{};  ///< the centroid that translation is measured from
    Vec2 pos_{}, translation_{}, velocity_{};
    int min_ = 1, max_ = 1;
    bool horizontal_ = true, vertical_ = true;
};

/// The direction of a SwipeGesture, along the dominant axis of the travel.
enum class SwipeDirection : std::uint8_t { Left, Right, Up, Down };
/// A fast flick. Ended at the Up when the speed over the last ScrollArea::kFlingSampleWindow
/// (the fling formula) is at least kMinSpeed and the travel from the Down at least kMinDistance,
/// both along the dominant axis of the travel and in the same direction, if that axis is allowed;
/// else it fails. One pointer.
struct SwipeGesture {
    SwipeDirection direction;
    Vec2 pos;       ///< the Down, widget frame
    Vec2 velocity;  ///< units per second
};
/// Recognises a SwipeGesture and emits `swiped`. kMinDistance is in widget frame units and
/// kMinSpeed in those units per second.
class SwipeRecognizer final : public GestureRecognizer {
public:
    static constexpr float kMinSpeed = 500, kMinDistance = 30;
    SwipeRecognizer();
    ~SwipeRecognizer() override;
    Signal<const SwipeGesture&> swiped;
    /// The axes it swipes along. Default both.
    SwipeRecognizer& setDirections(bool horizontal, bool vertical);

protected:
    void pointerDown(const Pointer& p) override;
    void pointerMoved(const Pointer& p) override;
    void pointerUp(const Pointer& p) override;
    void sequenceReset() override;
    void notify(GestureState s) override;

private:
    std::unique_ptr<detail::VelocityTracker> tracker_;
    SwipeGesture result_{};
    bool horizontal_ = true, vertical_ = true;
};

/// Two fingers spreading or closing. Began when the fingers' distance (the span) differs from
/// span0, the span when the second finger landed, by more than settings().touchSlop (fingers
/// landing less than a layout unit apart: span0 is the span when they first are); Changed per
/// Move; Ended when either finger lifts; Cancelled on a Cancel. scale = span / span0, continuous
/// from 1 (the slop is not subtracted); focus is the fingers' centroid. A third finger fails a
/// Possible pinch and is ignored by a begun one (rule 6). Two pointers exactly. A PanRecognizer on
/// the same widget is linked with it (rule 6).
struct PinchGesture {
    GestureState state;
    Vec2 focus;      ///< the centroid now, widget frame
    float scale;     ///< span / span0
    float velocity;  ///< scale per second
};
/// Recognises a PinchGesture and emits `pinched` at each state.
class PinchRecognizer final : public GestureRecognizer {
public:
    PinchRecognizer();
    ~PinchRecognizer() override;
    Signal<const PinchGesture&> pinched;

protected:
    void pointerDown(const Pointer& p) override;
    void pointerMoved(const Pointer& p) override;
    void pointerUp(const Pointer& p) override;
    void sequenceReset() override;
    int minPointers() const override { return 2; }
    int maxPointers() const override { return 2; }
    void notify(GestureState s) override;

private:
    void sample();

    std::unique_ptr<detail::VelocityTracker> tracker_;
    float span0_ = 0;  ///< 0 until the second finger lands (or while the fingers are < 1 apart)
    Vec2 focus_{};
    float scale_ = 1, velocity_ = 0;
};

/// Two fingers turning. degrees is the turn of the vector from the first finger to the second
/// since the second finger landed (unwrapped across a half turn, so it can pass 180; while the
/// fingers are less than a layout unit apart the turn holds), clockwise positive on screen
/// (y down), in degrees like every other angle in the API (RenderTransform::rotate takes it as
/// it is). Began when |degrees| passes kSlopDegrees; Changed per Move; Ended when either finger
/// lifts; Cancelled on a Cancel. focus is the fingers' centroid. Two pointers exactly, as the
/// pinch. A PanRecognizer on the same widget is linked with it (rule 6).
struct RotateGesture {
    GestureState state;
    Vec2 focus;      ///< the centroid now, widget frame
    float degrees;   ///< clockwise positive
    float velocity;  ///< degrees per second
};
/// Recognises a RotateGesture and emits `rotated` at each state.
class RotateRecognizer final : public GestureRecognizer {
public:
    /// The turn, in degrees, a rotate must pass before it begins (0.1 radians).
    static constexpr float kSlopDegrees = 0.1f * 180 / std::numbers::pi_v<float>;
    RotateRecognizer();
    ~RotateRecognizer() override;
    Signal<const RotateGesture&> rotated;

protected:
    void pointerDown(const Pointer& p) override;
    void pointerMoved(const Pointer& p) override;
    void pointerUp(const Pointer& p) override;
    void sequenceReset() override;
    int minPointers() const override { return 2; }
    int maxPointers() const override { return 2; }
    void notify(GestureState s) override;

private:
    void sample();

    std::unique_ptr<detail::VelocityTracker> tracker_;
    bool measuring_ = false;  ///< the angle is known (two fingers a layout unit apart)
    float last_ = 0;          ///< the raw atan2 at the last sample
    Vec2 focus_{};
    float degrees_ = 0, velocity_ = 0;
};

/// @}

}  // namespace wb
