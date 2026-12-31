#include "widgetbox/timer.hpp"

#include <algorithm>
#include <utility>

namespace wb {

Timer& Timer::operator=(Timer&& o) noexcept {
    if (this != &o) {
        stop();
        ctx_ = o.ctx_;
        state_ = std::move(o.state_);
    }
    return *this;
}

void Timer::start(double seconds, std::function<void()> fn) {
    stop();
    state_.reset();
    if (!fn) return;
    // A fresh State each start: a callback that starts its own Timer again keeps running on the
    // old State (its Context entry holds it) instead of having its function replaced under it.
    state_ = std::make_shared<State>(State{TimerId::Invalid, seconds, false, std::move(fn)});
    schedule();
}

void Timer::startRepeating(double interval, std::function<void()> fn) {
    stop();
    state_.reset();
    if (!fn) return;
    state_ = std::make_shared<State>(State{TimerId::Invalid, interval, true, std::move(fn)});
    schedule();
}

void Timer::restart() {
    if (!state_) return;
    stop();
    schedule();
}

void Timer::stop() {
    if (!state_) return;
    ctx_->cancelTimer(std::exchange(state_->id, TimerId::Invalid));
}

bool Timer::active() const { return state_ && state_->id != TimerId::Invalid; }

double Timer::remaining() const {
    if (!active()) return 0;
    const std::optional<double> due = ctx_->timerDue(state_->id);
    return due ? std::max(0.0, *due - ctx_->comingTime()) : 0.0;
}

void Timer::schedule() {
    // The Context's entry holds the State, not the Timer: the Timer may be moved or destroyed
    // while the entry (or its running callback) lives. The entry's function object stays alive
    // for the whole call, so the State and its fn outlive a callback that destroys the Timer.
    std::shared_ptr<State> s = state_;
    if (s->repeating) {
        s->id = ctx_->addRepeatingTimer(s->delay, [s] { s->fn(); });
    } else {
        s->id = ctx_->addTimer(s->delay, [s] {
            s->id = TimerId::Invalid;  // fired: a restart from fn schedules anew
            s->fn();
        });
    }
}

}  // namespace wb
