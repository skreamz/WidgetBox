#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

class Context;
class Widget;
enum class TimerId : std::uint64_t;
namespace detail {
class GestureArena;
}

// Gesture recognisers (Layer 4a). A recogniser is attached to a widget (Widget::addGesture) and
// lives exactly as long as it, or until Widget::removeGesture.
//
// Participation. A pointer Down of an accepted type (touch and pen always, the mouse only with
// setAcceptsMouse(true); only button 0) joins the enabled recognisers of every widget from the
// Down's hit target up to the widget whose handleEvent consumed the Down (to the root when none
// did). So a control that consumes its Down (a Slider, a TextField) keeps its gesture and no
// recogniser above it sees that pointer. Recognisers are per pointer: each tracks the pointers
// whose Downs reached it. Positions are in the recogniser's widget's own frame, as handleEvent
// receives them; a non-finite position, or a widget under a singular transform, fails it.
//
// States. Discrete recognisers (tap) go Possible -> Ended or Failed; continuous ones (long press)
// go Possible -> Began -> Changed* -> Ended or Cancelled. Failing, and losing to another
// recogniser, is silent. A recogniser returns to Possible when the last of its pointers ends and
// nothing of it is pending.
//
// Arbitration (each window has one arena, created at the first Down that reaches a recogniser).
// 1. Downs are dispatched first, then the recognisers join. A Move, Up or Cancel of a tracked
//    pointer is offered to its recognisers before it is dispatched, innermost first: path order,
//    then attach order within a widget.
// 2. A recogniser wins its pointers when it begins (continuous) or recognises (discrete). Every
//    other recogniser tracking any of them fails, unless the two are linked with recognizeWith.
//    The widgets holding a won pointer get one PointerAction::Cancel through the window's usual
//    Cancel path (the capturer and its ancestors; a button pressed under a long press does not
//    click). From then on the pointer's events go to the winners only, until its Up or Cancel.
// 3. a.requireToFail(b): when a would win while b is still Possible, a waits; a wins when b
//    fails and fails when b wins. A waiting recogniser with no pointers left (a tap after its Up)
//    is resolved by b's deadline, b's failure, or the next Down in the window. A recogniser that
//    is not taking part in the sequence, or is destroyed, counts as failed.
// 5. Tap fails at the Down when the hit target is a focusable, enabled widget strictly inside its
//    widget: a Button in a tappable card clicks and the card does not tap. Long press does not
//    yield: a long press on a card wins over a button in it.
// 6. A pointer joining a Possible recogniser that already has maxPointers() pointers fails it
//    (a second finger cancels a one-finger gesture). A begun recogniser at its maximum ignores
//    extra pointers: they are neither tracked nor routed to it.
// 7. A widget's capturePointer of a tracked pointer (a ScrollArea's pan, whether the capture
//    moves to it from a descendant or it re-captures its own press), and a drag starting from
//    it, claim the pointer: every recogniser tracking it fails (a begun one is Cancelled). A
//    capturePointer during the Down's own dispatch claims nothing: the recognisers join after it.
// 8. A platform Cancel, a Down for a pointer id that is still tracked, and Context::suspend()
//    notify Cancelled to a begun recogniser and fail the others. A widget hidden, disabled,
//    moved to another window, removed, or left outside a new modal stops its recognisers
//    silently, and a pointer they had won is ignored until its Up. removeGesture stops one
//    recogniser silently and destroys it when the outermost dispatch ends.
//
// Signals run inside a Context dispatch scope (the routing's or the timer's), so a widget or a
// recogniser removed from its own handler goes after the dispatch. Deadlines run on the Context's
// frame clock (Context::addTimer): an idle recogniser schedules nothing.
inline constexpr int kMaxGesturePointers = 5;

enum class GestureState : std::uint8_t { Possible, Began, Changed, Ended, Cancelled, Failed };

class GestureRecognizer {
public:
    virtual ~GestureRecognizer();  // cancels its deadline; leaves its arena
    GestureRecognizer(const GestureRecognizer&) = delete;
    GestureRecognizer& operator=(const GestureRecognizer&) = delete;

    GestureState state() const { return state_; }
    // The owner (never null once added).
    Widget* widget() const { return widget_; }
    // Off: fails now (a begun one is Cancelled) and joins nothing. Default on.
    GestureRecognizer& setEnabled(bool on);
    bool enabled() const { return enabled_; }
    // Whether the mouse (button 0) reaches it. Default false: touch and pen only.
    GestureRecognizer& setAcceptsMouse(bool on);
    bool acceptsMouse() const { return acceptsMouse_; }
    // Rule 3 above. A destroyed `other` counts as failed. Linking a recogniser to itself is
    // ignored.
    GestureRecognizer& requireToFail(GestureRecognizer& other);
    // Symmetric: both may win one pointer.
    GestureRecognizer& recognizeWith(GestureRecognizer& other);
    // The pointers tracked now.
    int pointerCount() const { return count_; }
    // Their mean position, widget frame; {} with none.
    Vec2 centroid() const;

protected:
    GestureRecognizer() = default;
    struct Pointer {
        std::uint64_t id;
        PointerType type;
        Vec2 start, pos;  // widget frame: at the Down, and now
        double downTime;  // Context::time() at the Down
    };
    std::span<const Pointer> pointers() const {
        return {pointers_.data(), static_cast<std::size_t>(count_)};
    }
    // The hooks. A pointer is in pointers() during its pointerDown, pointerMoved and pointerUp.
    virtual void pointerDown(const Pointer&) {}
    virtual void pointerMoved(const Pointer&) {}
    virtual void pointerUp(const Pointer&) {}
    virtual void deadlinePassed() {}
    // Back to Possible: clear per-sequence state.
    virtual void sequenceReset() {}
    virtual int minPointers() const { return 1; }
    virtual int maxPointers() const { return 1; }
    // Rule 5 above.
    virtual bool yieldsToControls() const { return false; }
    // Began, Changed, Ended, Cancelled: emit the signal here. state() is already s.
    virtual void notify(GestureState s) = 0;
    // Discrete: win (or wait), then Ended.
    void recognize();
    // Continuous: win (or wait), then Began.
    void begin();
    // After Began: Changed.
    void change();
    // After Began: Ended.
    void end();
    // Failed (a begun recogniser is Cancelled instead).
    void fail();
    // Context::addTimer; replaces the previous deadline. deadlinePassed runs when it is due.
    void setDeadline(double seconds);
    void clearDeadline();
    // The widget's Context's settings, else the defaults.
    const GestureSettings& settings() const;
    // Context::time(), 0 outside one.
    double now() const;

private:
    friend class detail::GestureArena;
    friend class Widget;
    Context* context() const;
    int indexOf(PointerType t, std::uint64_t id) const;
    bool addPointer(const Pointer& p);
    void removePointer(PointerType t, std::uint64_t id);
    void deadlineFired();
    // Back to Possible with no pointers, no deadline and nothing waiting.
    void resetSequence();

    Widget* widget_ = nullptr;
    detail::GestureArena* arena_ = nullptr;  // set while taking part in a sequence
    Context* timerContext_ = nullptr;
    TimerId timer_{};
    std::array<Pointer, kMaxGesturePointers> pointers_{};
    int count_ = 0;
    GestureState state_ = GestureState::Possible;
    bool enabled_ = true;
    bool acceptsMouse_ = false;
    bool waiting_ = false;         // would win, but a requireToFail recogniser is Possible
    bool waitContinuous_ = false;  // what it waits to do: begin (true) or recognize
    std::vector<GestureRecognizer*> requires_, requiredBy_, with_;
};

// A single quick touch: Ended at the Up, unless the pointer moved past
// GestureSettings::touchSlop. Yields to controls (rule 5).
struct TapGesture {
    Vec2 pos;  // the Down position, widget frame
};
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

// Began after settings().longPressSeconds held within touchSlop; Changed per Move (no slop after
// Began); Ended at the Up.
struct LongPressGesture {
    GestureState state;
    Vec2 pos;  // the pointer, widget frame
};
class LongPressRecognizer final : public GestureRecognizer {
public:
    LongPressRecognizer() = default;
    Signal<const LongPressGesture&> longPressed;
    // Performed (Context::haptic) at Began. Default Medium; nullopt for none.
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

}  // namespace wb
