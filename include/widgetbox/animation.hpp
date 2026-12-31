#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

/// @addtogroup animation
/// @{

class Context;
class Widget;
namespace detail {
struct AnimatorCore;
/// @cond WB_INTERNAL
float exitProgress(const Widget& w);
bool mayMove(const Widget& w);
/// @endcond
}

/// What a track animates. TranslateX/Y are layout units, ScaleX/Y factors, Rotate degrees
/// clockwise, OriginX/Y fractions of the widget's bounds (RenderTransform), Opacity the widget's
/// own opacity (Widget::setOpacity). Background, Foreground and BorderColor are colours (the
/// keys' `color`), Radius and Custom (a host property named by AnimationTrack::custom, see
/// Widget::setAnimatableProperty) floats. The style values are overrides of the widget's own
/// Style (not its parts), kept until Widget::clearAnimatedStyle() or a Revert fill; they never
/// relayout. A Custom track whose name the target does not have is dropped at start.
/// The effect values (effects.hpp) animate one field of a slot of the widget's resolved effects
/// (Widget::effects(), the code override or the style's): EffectAmount the colour slot's
/// `amount`, EffectColor its `color` (the keys' `color`), SpreadRadius and SpreadStrength the
/// spread's, DeformAmplitude and DeformPhase the deform's, BackdropRadius the backdrop's, and
/// ShaderParam one of the custom shader's params, its index in AnimationTrack::custom ("0" to
/// "15"; any other text drops the track at start). An animated value replaces that field while
/// the slot is set (on a widget whose slot is not set it does nothing) and is sanitised with the
/// rest (detail::sanitize), so an overshooting easing stays in range. Kept like the style values
/// (until Widget::clearAnimatedStyle() or a Revert fill); they repaint, never relayout.
/// The skin values animate the widget's own skin (Style::skin, not its parts'): SkinTint its
/// Style::skinTint (the keys' `color`), SkinFrame the frame of its sprite sheet, floored and
/// clamped to [0, count - 1], which replaces the frame clock's while held (and the widget then
/// requests no clock redraws for its skin). Kept like the style values: each replaces its field,
/// outlives the skin it was written on (applying again to a skin set later), and goes with
/// Widget::clearAnimatedStyle() or a Revert fill; they repaint, never relayout.
/// The values are stable (new properties take new values; none is renumbered), but theme files
/// name properties, and data meant to outlive a version should too.
enum class AnimProperty : std::uint8_t {
    TranslateX = 0, TranslateY = 1, ScaleX = 2, ScaleY = 3, Rotate = 4, OriginX = 5, OriginY = 6,
    Opacity = 7, Background = 8, Foreground = 9, BorderColor = 10, Radius = 11, Custom = 12,
    EffectAmount = 13, SpreadRadius = 14, SpreadStrength = 15, DeformAmplitude = 16, DeformPhase = 17,
    BackdropRadius = 18, ShaderParam = 19, EffectColor = 20, SkinTint = 21, SkinFrame = 22
};
/// Hold keeps the last values when an animation ends; Revert restores each property's underlying
/// value: the one it had when the animation started, or, when the animation took the property
/// from another still running, the one that animation would have restored.
enum class AnimFill : std::uint8_t { Hold, Revert };
enum class AnimationEnd : std::uint8_t { Completed, Stopped };
/// A side of a widget's own box (slideFrom, ValueBar::setFillFrom). Popup's Placement (a side of
/// an anchor) and DockSide (which also has Center) are kept apart: they name other things.
enum class Edge : std::uint8_t { Left, Top, Right, Bottom };

/// One keyframe. `at` is a fraction of the track's duration. `fromCurrent` takes a value from the
/// property instead of `value`: at offset 0 its value when the instance starts (so an animation
/// interrupting another continues from where it was), at a later offset its underlying value
/// (see AnimFill::Revert; so a key that "returns to the start" returns to the resting value, not
/// to a half-finished one an interrupted animation left). `ofSize` makes `value` a fraction of
/// the target's own width (TranslateX) or height (TranslateY), read at every evaluation (a
/// widget not laid out yet is evaluated again after its layout, before it is painted). `easing`
/// shapes the segment from this key to the next. `color` is the value of a colour property.
struct AnimationKey {
    float at = 0;
    float value = 0;
    Color color{};
    bool fromCurrent = false;
    bool ofSize = false;
    Easing easing{};
    friend bool operator==(const AnimationKey&, const AnimationKey&) = default;
};

/// Keyframes of one property of one target. `target` indexes the instance's targets (0 is the
/// widget the animation was started on, i the i-th of StartOptions::extraTargets); `start` and
/// `duration` are seconds within one iteration.
struct AnimationTrack {
    AnimProperty property = AnimProperty::Opacity;
    std::string custom{};
    std::uint16_t target = 0;
    float start = 0, duration = 0;
    std::vector<AnimationKey> keys{};
    friend bool operator==(const AnimationTrack&, const AnimationTrack&) = default;
};

/// An animation as data (a timeline editor may edit it), started any number of times by
/// Animator::start.
///
/// - `repeat` counts extra iterations; -1 repeats forever (any other negative counts as 0). Idle:
///   an endless animation is an exception to the rest rule (a still window has needsRedraw()
///   false and Context::timeUntilNextTimer() nullopt): it asks for frames until it is stopped,
///   paused or finished (under reducedMotion() it holds and requests no redraws).
/// - `yoyo` plays every odd iteration backwards.
/// - `stagger` > 0: started on a widget, the animation plays on each of that widget's visible
///   children instead (the tracks of target 0), child i (counting visible children) offset by
///   i * stagger seconds.
/// - Evaluation at track time tau: u = tau / duration clamped to [0, 1] (1 for a duration of 0;
///   0 before the track's start); a key whose `at` is below the previous key's counts as the
///   previous key's; before the first key the first value, between keys i and i + 1
///   lerp(v_i, v_i+1, keys[i].easing(local)), after the last the last value. Every track applies
///   its first value from the instance's start (during the delay too). A track with no keys is
///   dropped at start. A result that is not finite leaves the property unchanged.
/// - Tracks on the same property of the same target form a sequence, ordered by `start` (ties
///   by track order): only the latest track that has started writes; before any has started,
///   only the first one (its first value). So `fade 0 -> 1, then 1 -> 0` plays both steps, also
///   backwards in a yoyo iteration.
/// - Do not modify an Animation while an instance runs on it (the instances read it every
///   update): change a copy and start that. Theme reloads and editors replace the shared_ptr.
/// - The Animator cleans timings as normalize() does without changing the data: a start,
///   duration, delay or stagger that is NaN, infinite or negative counts as 0. An iteration of 0
///   seconds ends at once (also with repeat -1).
struct Animation {
    std::string name{};
    std::vector<AnimationTrack> tracks{};
    float delay = 0;
    int repeat = 0;
    bool yoyo = false;
    AnimFill fill = AnimFill::Hold;
    float stagger = 0;

    /// The largest start + duration of the tracks (cleaned timings).
    float iterationSeconds() const;
    /// delay + iterationSeconds() * (repeat + 1); nullopt when repeat is -1.
    std::optional<float> totalSeconds() const;
    /// Sorts each track's keys stably by `at`, clamps `at` to [0, 1], drops keys whose `at` is
    /// not finite, and cleans timings (see above); a repeat below -1 becomes 0.
    void normalize();

    friend bool operator==(const Animation&, const Animation&) = default;
};

/// A running animation instance (Animator::start). A default handle, one for an instance that has
/// ended, and one whose Context is destroyed are all inert: running() and paused() answer false,
/// elapsed() 0, and the mutators do nothing. Copyable; does not keep anything alive.
class AnimationHandle {
public:
    AnimationHandle() = default;
    /// Not ended (paused and delayed instances run).
    bool running() const;
    bool paused() const;
    /// Paused instances keep their values and request no redraws. Paused in an update that took long,
    /// it first gets the time that passed before (its values follow in that update, and it may end);
    /// resumed in one, at most 1/60 s of it (times the scales).
    void pause();
    void resume();
    /// Ends the instance Stopped: its values stay where they are (by now, in an update that took long: one
    /// that has reached its end meanwhile ends Completed), or with an AnimFill::Revert fill
    /// return to those from before its start. It ends also when a host setter throws, which propagates.
    void stop();
    /// Ends it Completed: jumps to the end (the last iteration's end; for repeat -1, the current
    /// iteration's), then the fill applies.
    void finish();
    /// Seconds since the start, the delay included (scaled by the time scale).
    float elapsed() const;
    /// Sets elapsed() (NaN is ignored, a negative value counts as 0, a value past the end clamps
    /// to it) and applies the values at once; the next update continues from there (the one under way
    /// gives it at most 1/60 s, times the scales).
    void seek(float seconds);
    // Neither stop() nor finish() calls back synchronously: the onFinish runs in the next
    // Context::update.

private:
    /// @cond WB_INTERNAL
    friend struct detail::AnimatorCore;
    /// @endcond
    friend class ScopedAnimation;
    AnimationHandle(std::weak_ptr<detail::AnimatorCore> core, std::uint32_t slot, std::uint32_t generation)
        : core_(std::move(core)), slot_(slot), generation_(generation) {}
    std::weak_ptr<detail::AnimatorCore> core_;
    std::uint32_t slot_ = 0;
    std::uint32_t generation_ = 0;
};

/// Owns a handle and stops it on destruction (or on assignment of another). Move-only.
/// Its values stay where the last update left them: unlike AnimationHandle::stop() it never catches
/// up, since that would call host setters while their owner is being destroyed. Only a Revert fill
/// calls them: an exception one throws there is stored and
/// rethrown from the next Context::update(), never from the destructor or the assignment.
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
    /// Gives the handle up without stopping it.
    AnimationHandle release() { return std::exchange(handle_, {}); }

private:
    AnimationHandle handle_;
};

/// The Context's animation runtime (Context::animator()). The frame clock is Context::update(dt):
/// each update (between the timers and the styles) first ticks the widgets that asked for ticks
/// (Widget::startTicking), then advances every instance by dt * timeScale() times the subtree
/// time scale of the widget it was started on (Widget::setTimeScale, effectiveTimeScale), then
/// runs the
/// onFinish callbacks of the instances that ended, in end order, inside a DispatchGuard. A
/// throwing callback propagates from update() and the remaining callbacks run in the next update.
/// Callbacks may start, stop and destroy anything; instances started from a callback, a tick or a
/// setter advance from the next update. One started earlier in the update (by an event, a job or a
/// timer) advances in it, by at most 1/60 s of its dt (times the scales).
///
/// The newest instance wins a property: starting an animation takes each (widget, property) it
/// animates from the instance that drove it, which drops that track (and passes on the
/// property's underlying value: see AnimFill::Revert); an instance left with no tracks ends
/// Stopped.
///
/// Lifetime: an instance whose target is destroyed drops that target's tracks and never calls
/// its onFinish (it runs on for its other targets); handles outlive their instances and the
/// Context. An onFinish that will not run is destroyed at the end of the next update (or of the
/// start() that displaced its instance), never inside ~Widget.
///
/// Redraw on demand: while a tick ran (but one of a widget that is not drawn and needs no ticks
/// then: Widget::ticksWhenHidden) or an unpaused instance past its delay advanced with a
/// target that is drawn, the update requests a redraw; delayed and paused instances, and those
/// whose targets are not drawn (hidden, under a hidden ancestor, in no window, or under an
/// ancestor's transform that draws nothing; a target's own transform does not count, since the
/// animation may be growing it from scale 0), do not, and changes they make request none.
/// Context::timeUntilNextTimer() reports the earliest delayed start and, for an instance whose
/// targets are not drawn, its end (none for an endless one: a looping animation on a hidden
/// widget lets the app sleep, and catches up when something wakes it).
///
/// A running instance allocates nothing per update; ended instances return to a pool whose
/// vectors keep their capacity, so restarting an animation on a warm pool allocates nothing.
class Animator {
public:
    /// Options for start(). The defaults animate the target alone, without a callback, and let
    /// reduced motion end the animation.
    struct StartOptions {
        /// Targets 1, 2, ... of the animation's tracks (target 0 is the started widget). Tracks
        /// of a target that is null or in no window of this Context are dropped.
        std::vector<Widget*> extraTargets{};
        /// Runs once when the instance ends (Completed or Stopped), in an update's callback
        /// phase; never when a target is destroyed first.
        std::function<void(AnimationEnd)> onFinish{};
        /// Runs normally under Context::reducedMotion() (it conveys meaning: a progress
        /// indicator, a loading spinner). A non-essential instance under reduced motion ends at
        /// its final values in the next update (Completed), or, repeating forever, holds its
        /// first values (running, requesting no redraws) until stopped or finished.
        bool essential = false;
    };

    /// Starts `animation` on `target`, applying every track's first value at once. In an update that
    /// took long, one that already drives a property of it first moves on to where it is by now.
    /// A target in no
    /// window of this Context (or being destroyed), or a null animation, gives an inert handle.
    /// An animation with nothing to animate (no track with keys, other than Custom tracks whose
    /// host property the target lacks and ShaderParam tracks whose index is not "0" to "15", or a
    /// stagger on a widget with no visible children) ends
    /// at once, Completed: the handle is not running and its onFinish runs in the next update.
    /// Starting reads a host getter for a Custom track that starts from the current value (or
    /// has a Revert fill) and applies the first values through the host setters: an exception
    /// either throws ends the instance without calling back (no revert) and propagates from
    /// start().
    // (Two overloads rather than `StartOptions options = {}`: GCC rejects a default argument of
    // a nested class with member initialisers inside its enclosing class.)
    AnimationHandle start(Widget& target, std::shared_ptr<const Animation> animation, StartOptions options);
    AnimationHandle start(Widget& target, std::shared_ptr<const Animation> animation);
    /// Stops (AnimationEnd::Stopped) every running instance that has `target` among its targets
    /// or was started on it (a stagger started on a parent), as AnimationHandle::stop() does. When
    /// host setters throw, all are stopped, then the first exception propagates.
    void stopAll(Widget& target);
    /// How many instances run (not ended; paused and delayed ones included).
    std::size_t running() const;
    /// Scales the time every update gives instances and ticks, on top of each subtree's
    /// Widget::setTimeScale (Widget::effectiveTimeScale). Default 1; 0 freezes them (no
    /// redraws). Set to 0 in an update that took long, they first get the time that passed before; set
    /// back, at most 1/60 s of it. A NaN, negative or infinite value is ignored. One update gives at most 1e9
    /// seconds, so a huge dt times a huge scale stays finite.
    void setTimeScale(float s);
    float timeScale() const;

    /// The longest an exit animation (Widget::remove, Widget::setVisible(false)) may run, in
    /// animation time (dt * the exiting widget's effectiveTimeScale()): it then ends Completed,
    /// its values restored. A frozen subtree's exit waits with it.
    static constexpr float kMaxExitSeconds = 5.f;

    /// Counters for tests and profiling.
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
    friend class AnimationBuilder;
    /// @cond WB_INTERNAL
    friend float detail::exitProgress(const Widget& w);
    friend bool detail::mayMove(const Widget& w);
    /// @endcond
    explicit Animator(Context& ctx);
    detail::AnimatorCore& core() const { return *core_; }
    std::shared_ptr<detail::AnimatorCore> core_;
};

class AnimationBuilder;

/// A fluent way to write and start an animation:
///
///     animate(panel).slideFrom(Edge::Left).fade(0, 1);            // starts at the ';'
///     animate(card).scaleTo(1.1f).then().scaleTo(1);               // 1 -> 1.1 -> 1
///     animate(title).fade(0, 1).then().with(body).fade(0, 1);      // body after title
///     animate(rows, 0.04f).slideFrom(Edge::Bottom, 20).fade(0, 1); // staggered
///     auto h = animate(w).duration(2).ease(Ease::Linear).rotate(0, 360).repeat(-1).start();
///
/// The targets must outlive the builder (it is meant to be a temporary). Do not keep a reference
/// to it: in `auto& b = animate(w).fade(0, 1);` the temporary has already started the animation
/// and been destroyed at the ';', so `b` dangles; write `auto b = animate(w); b.fade(0, 1);`.
/// See AnimationBuilder.
AnimationBuilder animate(Widget& target);
/// One builder for several targets: every track is added once per target, target i offset by
/// i * stagger seconds (a NaN, infinite or negative stagger counts as 0). Null entries are
/// skipped. The first target is the started widget, the others its extra targets. A then() after
/// staggered tracks starts after the last target's tracks end (the step follows everything so
/// far), so with a stagger, put each target's whole sequence in one step (delay() offsets
/// within it) when every target should run its steps back to back.
AnimationBuilder animate(std::span<Widget* const> targets, float stagger = 0);

/// Builds an Animation step by step.
///
/// - duration (default 0.25 s) and ease (default Ease::OutCubic) apply to the tracks added after
///   them, in this step and the later ones (so write `duration(2).rotate(0, 360)`, not
///   `rotate(0, 360).duration(2)`); delay (default 0) applies to the tracks added after it in the
///   current step (then() resets it to 0; with() keeps it). The easing shapes each track's
///   segment from its first key to its last. NaN, infinite or negative times count as 0.
/// - Tracks go into the current step, at the step's start plus delay. then() opens a step that
///   starts where everything so far ends; with(w) sends the tracks added after it to w (its own
///   target; with() on a builder over several targets sends them to w alone).
/// - The two-value forms go from `from` to `to`. The ...To forms start from the property's value
///   when the animation starts, or, when a track of an earlier step (before the latest then())
///   already animates the property on that target, from where the one ending last ends (so
///   `scaleTo(1.1).then().scaleTo(1)` goes 1 -> 1.1 -> 1). Two To forms in one step both start
///   from the current value.
/// - slideFrom(edge) translates from one own width (Left: -width, Right: +width) or height (Top,
///   Bottom) away to 0, read at every update; slideFrom(edge, distance) from `distance` layout
///   units away; slideTo(edge) from the current translation to one own size away. scale writes
///   ScaleX and ScaleY, translate TranslateX and TranslateY. origin is a zero-length pair of
///   OriginX/OriginY tracks at the step's start. color/colorTo take Background, Foreground,
///   BorderColor, EffectColor or SkinTint (any other property is ignored). radius/radiusTo
///   animate the style's radius. skinTint and skinFrame animate the widget's own skin's tint
///   and frame (SkinTint, SkinFrame). effectAmount, spreadRadius and deformAmplitude animate
///   those effect values, and shaderParam(index, ...) the custom shader's param `index` (0 to
///   15; another index adds a track that is dropped at start).
///   property/propertyTo animate a host property (Widget::setAnimatableProperty; propertyTo
///   starts from its getter). keys adds a track with the given keys (none: ignored).
/// - repeat, yoyo, fill and startDelay (Animation::delay) apply to the whole animation;
///   onFinish runs when a started instance ends (Animator::StartOptions::onFinish). Animation
///   holds no callback, so build() leaves it out: it reaches only start() and the destructor's
///   start.
/// - build() returns the data and marks the builder built (a second build() returns the same
///   data); start() starts it on the first target and returns the handle. Each start() starts a
///   new instance with its own copy of onFinish (the newest takes the properties).
/// - The destructor starts the animation unless start() or build() ran, the builder was moved
///   from, or an exception is unwinding (std::uncaught_exceptions() grew since the builder was
///   made). Starting applies the first values and may call host setters: an exception thrown
///   during the destructor's start is stored and rethrown from the next Context::update();
///   start() propagates it. Either way the instance has ended (without calling onFinish), as
///   with Animator::start.
/// - A moved-from builder is inert: its calls do nothing and its destructor starts nothing.
class AnimationBuilder {
public:
    AnimationBuilder(AnimationBuilder&& o) noexcept;
    AnimationBuilder& operator=(AnimationBuilder&&) = delete;
    AnimationBuilder(const AnimationBuilder&) = delete;
    AnimationBuilder& operator=(const AnimationBuilder&) = delete;
    ~AnimationBuilder();

    AnimationBuilder& duration(float seconds);
    AnimationBuilder& ease(Easing e);
    AnimationBuilder& delay(float seconds);
    AnimationBuilder& translate(Vec2 from, Vec2 to);
    AnimationBuilder& translateTo(Vec2 to);
    AnimationBuilder& slideFrom(Edge edge);
    AnimationBuilder& slideFrom(Edge edge, float distance);
    AnimationBuilder& slideTo(Edge edge);
    AnimationBuilder& fade(float from, float to);
    AnimationBuilder& fadeTo(float to);
    AnimationBuilder& scale(float from, float to);
    AnimationBuilder& scaleTo(float to);
    AnimationBuilder& rotate(float fromDegrees, float toDegrees);
    AnimationBuilder& rotateTo(float degrees);
    AnimationBuilder& origin(Vec2 fraction);
    AnimationBuilder& color(AnimProperty p, Color from, Color to);
    AnimationBuilder& colorTo(AnimProperty p, Color to);
    AnimationBuilder& radius(float from, float to);
    AnimationBuilder& radiusTo(float to);
    AnimationBuilder& skinTint(Color from, Color to);
    AnimationBuilder& skinFrame(float from, float to);
    AnimationBuilder& effectAmount(float from, float to);
    AnimationBuilder& spreadRadius(float from, float to);
    AnimationBuilder& deformAmplitude(float from, float to);
    AnimationBuilder& shaderParam(int index, float from, float to);
    AnimationBuilder& property(std::string name, float from, float to);
    AnimationBuilder& propertyTo(std::string name, float to);
    AnimationBuilder& keys(AnimProperty p, std::vector<AnimationKey> keys);
    AnimationBuilder& then();
    AnimationBuilder& with(Widget& other);
    AnimationBuilder& repeat(int count);
    AnimationBuilder& yoyo(bool on = true);
    AnimationBuilder& fill(AnimFill f);
    AnimationBuilder& startDelay(float seconds);
    AnimationBuilder& onFinish(std::function<void(AnimationEnd)> fn);
    Animation build();
    AnimationHandle start();

private:
    friend AnimationBuilder animate(Widget& target);
    friend AnimationBuilder animate(std::span<Widget* const> targets, float stagger);
    struct Impl;
    explicit AnimationBuilder(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// @}

}  // namespace wb
