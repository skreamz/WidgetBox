#pragma once

/// @file
/// wb::Timer, an RAII timer object on a Context.
#include <functional>
#include <memory>

#include "widgetbox/context.hpp"

namespace wb {

/// @addtogroup app
/// @{

/// An RAII timer on a Context's app clock (Context::time(), real elapsed time; never scaled by
/// Animator::setTimeScale). It wraps Context::addTimer and Context::addRepeatingTimer and
/// cancels its schedule in its destructor, so a callback never outlives its owner.
///
/// - start(seconds, fn) fires fn once, startRepeating(interval, fn) every interval (drift-free,
///   as Context::addRepeatingTimer). Starting an active Timer replaces its schedule.
/// - restart() repeats the last start from now, with its delay and callback (nothing on a Timer
///   never started). A debounce calls start(delay, fn) on each change (start replaces the
///   pending fire), or restart() once a first start() has set the schedule, and does its work
///   when the changes stop.
/// - The callback may destroy, move, stop, restart or start the Timer: the running callback stays
///   alive until it returns, and nothing it does reaches a destroyed Timer.
///
/// Move-only; a moved-from Timer is stopped and safe to destroy. UI thread only. A Timer must not
/// outlive its Context (precondition).
class Timer {
public:
    /// A stopped Timer on `ctx`.
    explicit Timer(Context& ctx) : ctx_(&ctx) {}
    /// Cancels the schedule.
    ~Timer() { stop(); }
    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;
    /// Takes `o`'s schedule (and Context); `o` is left stopped.
    Timer(Timer&& o) noexcept : ctx_(o.ctx_), state_(std::move(o.state_)) {}
    /// Cancels this Timer's schedule, then takes `o`'s (and its Context); `o` is left stopped.
    Timer& operator=(Timer&& o) noexcept;

    /// Fires fn once, in the first update() at or past time() + seconds (as Context::addTimer: a
    /// NaN or negative delay counts as 0). An empty fn just stops the Timer.
    void start(double seconds, std::function<void()> fn);
    /// Fires fn every `interval` seconds (as Context::addRepeatingTimer). An empty fn just stops
    /// the Timer; an interval that is not positive and finite leaves it inactive.
    void startRepeating(double interval, std::function<void()> fn);
    /// Starts the last start() or startRepeating() again from now, with the same delay or
    /// interval and callback, also after it fired or was stopped. Does nothing on a Timer that
    /// was never started (or was moved from).
    void restart();
    /// Cancels the pending fire; restart() can start it again.
    void stop();
    /// Whether a fire is pending: a one-shot that has not fired yet, or a repeating timer.
    bool active() const;
    /// Seconds from now until the next fire, >= 0; 0 when stopped.
    double remaining() const;

private:
    struct State {
        TimerId id = TimerId::Invalid;
        double delay = 0;
        bool repeating = false;
        std::function<void()> fn;
    };
    void schedule();
    Context* ctx_;
    std::shared_ptr<State> state_;
};

/// @}

}  // namespace wb
