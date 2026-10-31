#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/easing.hpp"

namespace wb {

class Context;
class Widget;
namespace detail {
struct AnimatorCore;
}

// What a track animates. TranslateX/Y are layout units, ScaleX/Y factors, Rotate degrees
// clockwise, OriginX/Y fractions of the widget's bounds (RenderTransform), Opacity the widget's
// own opacity (Widget::setOpacity). Background, Foreground and BorderColor are colours, Radius
// and Custom (a host property named by AnimationTrack::custom) floats.
// Not yet animated (their tracks are dropped at start): Background, Foreground, BorderColor,
// Radius and Custom.
enum class AnimProperty : std::uint8_t {
    TranslateX, TranslateY, ScaleX, ScaleY, Rotate, OriginX, OriginY, Opacity, Background, Foreground,
    BorderColor, Radius, Custom
};
// Hold keeps the last values when an animation ends; Revert restores the values its tracks had
// when it started.
enum class AnimFill : std::uint8_t { Hold, Revert };
enum class AnimationEnd : std::uint8_t { Completed, Stopped };
enum class Edge : std::uint8_t { Left, Top, Right, Bottom };

// One keyframe. `at` is a fraction of the track's duration. `fromCurrent` takes the property's
// value when the instance starts instead of `value`; `ofSize` makes `value` a fraction of the
// target's own width (TranslateX) or height (TranslateY), read at every evaluation. `easing`
// shapes the segment from this key to the next. `color` is the value of a colour property.
struct AnimationKey {
    float at = 0;
    float value = 0;
    Color color{};
    bool fromCurrent = false;
    bool ofSize = false;
    Easing easing{};
    friend bool operator==(const AnimationKey&, const AnimationKey&) = default;
};

// Keyframes of one property of one target. `target` indexes the instance's targets (0 is the
// widget the animation was started on, i the i-th of StartOptions::extraTargets); `start` and
// `duration` are seconds within one iteration.
struct AnimationTrack {
    AnimProperty property = AnimProperty::Opacity;
    std::string custom{};
    std::uint16_t target = 0;
    float start = 0, duration = 0;
    std::vector<AnimationKey> keys{};
    friend bool operator==(const AnimationTrack&, const AnimationTrack&) = default;
};

// An animation as data (a timeline editor may edit it), started any number of times by
// Animator::start.
//
// - `repeat` counts extra iterations; -1 repeats forever (any other negative counts as 0).
// - `yoyo` plays every odd iteration backwards.
// - `stagger` > 0: started on a widget, the animation plays on each of that widget's visible
//   children instead (the tracks of target 0), child i (counting visible children) offset by
//   i * stagger seconds.
// - Evaluation at track time tau: u = tau / duration clamped to [0, 1] (1 for a duration of 0;
//   0 before the track's start); a key whose `at` is below the previous key's counts as the
//   previous key's; before the first key the first value, between keys i and i + 1
//   lerp(v_i, v_i+1, keys[i].easing(local)), after the last the last value. Every track applies
//   its first value from the instance's start (during the delay too). A track with no keys is
//   dropped at start. A result that is not finite leaves the property unchanged.
// - Tracks on the same property of the same target form a sequence, ordered by `start` (ties
//   by track order): only the latest track that has started writes; before any has started,
//   only the first one (its first value). So `fade 0 -> 1, then 1 -> 0` plays both steps, also
//   backwards in a yoyo iteration.
// - Do not modify an Animation while an instance runs on it (the instances read it every
//   update): change a copy and start that. Theme reloads and editors replace the shared_ptr.
// - The Animator cleans timings as normalize() does without changing the data: a start,
//   duration, delay or stagger that is NaN, infinite or negative counts as 0. An iteration of 0
//   seconds ends at once (also with repeat -1).
struct Animation {
    std::string name{};
    std::vector<AnimationTrack> tracks{};
    float delay = 0;
    int repeat = 0;
    bool yoyo = false;
    AnimFill fill = AnimFill::Hold;
    float stagger = 0;

    // The largest start + duration of the tracks (cleaned timings).
    float iterationSeconds() const;
    // delay + iterationSeconds() * (repeat + 1); nullopt when repeat is -1.
    std::optional<float> totalSeconds() const;
    // Sorts each track's keys stably by `at`, clamps `at` to [0, 1], drops keys whose `at` is
    // not finite, and cleans timings (see above); a repeat below -1 becomes 0.
    void normalize();

    friend bool operator==(const Animation&, const Animation&) = default;
};

// A running animation instance (Animator::start). A default handle, one for an instance that has
// ended, and one whose Context is destroyed are all inert: running() and paused() answer false,
// elapsed() 0, and the mutators do nothing. Copyable; does not keep anything alive.
class AnimationHandle {
public:
    AnimationHandle() = default;
    // Not ended (paused and delayed instances run).
    bool running() const;
    bool paused() const;
    // Paused instances keep their values and request no redraws.
    void pause();
    void resume();
    // Ends the instance Stopped: its values stay where they are, or with an AnimFill::Revert fill
    // return to those from before its start.
    void stop();
    // Ends it Completed: jumps to the end (the last iteration's end; for repeat -1, the current
    // iteration's), then the fill applies.
    void finish();
    // Seconds since the start, the delay included (scaled by the time scale).
    float elapsed() const;
    // Sets elapsed() (NaN is ignored, a negative value counts as 0, a value past the end clamps
    // to it) and applies the values at once; the next update continues from there.
    void seek(float seconds);
    // Neither stop() nor finish() calls back synchronously: the onFinish runs in the next
    // Context::update.

private:
    friend struct detail::AnimatorCore;
    AnimationHandle(std::weak_ptr<detail::AnimatorCore> core, std::uint32_t slot, std::uint32_t generation)
        : core_(std::move(core)), slot_(slot), generation_(generation) {}
    std::weak_ptr<detail::AnimatorCore> core_;
    std::uint32_t slot_ = 0;
    std::uint32_t generation_ = 0;
};

// Owns a handle and stops it on destruction (or on assignment of another). Move-only.
class ScopedAnimation {
public:
    ScopedAnimation() = default;
    ScopedAnimation(AnimationHandle h) : handle_(std::move(h)) {}  // NOLINT(google-explicit-constructor)
    ScopedAnimation(ScopedAnimation&& o) noexcept : handle_(std::exchange(o.handle_, {})) {}
    ScopedAnimation& operator=(ScopedAnimation&& o) noexcept;
    ScopedAnimation(const ScopedAnimation&) = delete;
    ScopedAnimation& operator=(const ScopedAnimation&) = delete;
    ~ScopedAnimation();
    const AnimationHandle& handle() const { return handle_; }
    // Gives the handle up without stopping it.
    AnimationHandle release() { return std::exchange(handle_, {}); }

private:
    AnimationHandle handle_;
};

// The Context's animation runtime (Context::animator()). The frame clock is Context::update(dt):
// each update (between the timers and the styles) first ticks the widgets that asked for ticks
// (Widget::startTicking), then advances every instance by dt * timeScale(), then runs the
// onFinish callbacks of the instances that ended, in end order, inside a DispatchGuard. A
// throwing callback propagates from update() and the remaining callbacks run in the next update.
// Callbacks may start, stop and destroy anything; instances started from a callback, a tick or a
// setter advance from the next update.
//
// The newest instance wins a property: starting an animation takes each (widget, property) it
// animates from the instance that drove it, which drops that track; an instance left with no
// tracks ends Stopped.
//
// Lifetime: an instance whose target is destroyed drops that target's tracks and never calls
// its onFinish (it runs on for its other targets); handles outlive their instances and the
// Context. An onFinish that will not run is destroyed at the end of the next update (or of the
// start() that displaced its instance), never inside ~Widget.
//
// Redraw on demand: while a tick ran or an unpaused instance past its delay advanced, the update
// requests a redraw; delayed and paused instances do not, and Context::timeUntilNextTimer()
// reports the earliest delayed start.
//
// A running instance allocates nothing per update; ended instances return to a pool whose
// vectors keep their capacity, so restarting an animation on a warm pool allocates nothing.
class Animator {
public:
    struct StartOptions {
        // Targets 1, 2, ... of the animation's tracks (target 0 is the started widget). Tracks
        // of a target that is null or in no window of this Context are dropped.
        std::vector<Widget*> extraTargets{};
        // Runs once when the instance ends (Completed or Stopped), in an update's callback
        // phase; never when a target is destroyed first.
        std::function<void(AnimationEnd)> onFinish{};
    };

    // Starts `animation` on `target`, applying every track's first value at once. A target in no
    // window of this Context (or being destroyed), or a null animation, gives an inert handle.
    // An animation with nothing to animate (no track with keys on a property this stage
    // animates, or a stagger on a widget with no visible children) ends at once, Completed:
    // the handle is not running and its onFinish runs in the next update.
    // (Two overloads rather than `StartOptions options = {}`: GCC rejects a default argument of
    // a nested class with member initialisers inside its enclosing class.)
    AnimationHandle start(Widget& target, std::shared_ptr<const Animation> animation, StartOptions options);
    AnimationHandle start(Widget& target, std::shared_ptr<const Animation> animation);
    // Stops (AnimationEnd::Stopped) every running instance that has `target` among its targets
    // or was started on it (a stagger started on a parent).
    void stopAll(Widget& target);
    // How many instances run (not ended; paused and delayed ones included).
    std::size_t running() const;
    // Scales the time every update gives instances and ticks. Default 1; 0 freezes them (no
    // redraws). A NaN, negative or infinite value is ignored. One update gives at most 1e9
    // seconds, so a huge dt times a huge scale stays finite.
    void setTimeScale(float s);
    float timeScale() const;

    // The longest an exit animation may run (Layer 3a's exits; see Widget::remove).
    static constexpr double kMaxExitSeconds = 5.0;

    // Counters for tests and profiling.
    struct Stats {
        std::uint64_t updates = 0, trackEvaluations = 0, instancesStarted = 0, callbacksRun = 0;
    };
    const Stats& stats() const;

    Animator(const Animator&) = delete;
    Animator& operator=(const Animator&) = delete;
    ~Animator();

private:
    friend class Context;
    friend class Widget;
    explicit Animator(Context& ctx);
    detail::AnimatorCore& core() const { return *core_; }
    std::shared_ptr<detail::AnimatorCore> core_;
};

}  // namespace wb
