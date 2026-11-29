// Gesture recognisers (gesture.hpp): the base class, tap, long press, and Widget's storage.
#include "widgetbox/gesture.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

#include "gesture_arena.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace detail {
void GestureListDeleter::operator()(GestureList* l) const noexcept { delete l; }
}  // namespace detail

namespace {

float distance(Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

bool listed(const std::vector<GestureRecognizer*>& v, const GestureRecognizer* r) {
    return std::find(v.begin(), v.end(), r) != v.end();
}

}  // namespace

// ---- GestureRecognizer ----

GestureRecognizer::~GestureRecognizer() {
    if (arena_) arena_->detach(*this);
    clearDeadline();
    for (GestureRecognizer* b : requires_) std::erase(b->requiredBy_, this);
    for (GestureRecognizer* a : requiredBy_) std::erase(a->requires_, this);
    for (GestureRecognizer* o : with_) std::erase(o->with_, this);
}

Context* GestureRecognizer::context() const { return widget_ ? widget_->context() : nullptr; }

GestureRecognizer& GestureRecognizer::setEnabled(bool on) {
    if (enabled_ == on) return *this;
    enabled_ = on;
    if (!on && arena_) arena_->disable(*this);
    return *this;
}

GestureRecognizer& GestureRecognizer::setAcceptsMouse(bool on) {
    acceptsMouse_ = on;
    return *this;
}

GestureRecognizer& GestureRecognizer::requireToFail(GestureRecognizer& other) {
    if (&other == this || listed(requires_, &other)) return *this;
    requires_.push_back(&other);
    other.requiredBy_.push_back(this);
    return *this;
}

GestureRecognizer& GestureRecognizer::recognizeWith(GestureRecognizer& other) {
    if (&other == this || listed(with_, &other)) return *this;
    with_.push_back(&other);
    other.with_.push_back(this);
    return *this;
}

Vec2 GestureRecognizer::centroid() const {
    if (count_ == 0) return {};
    Vec2 sum{};
    for (int i = 0; i < count_; ++i) sum = sum + pointers_[static_cast<std::size_t>(i)].pos;
    return sum * (1.0f / static_cast<float>(count_));
}

void GestureRecognizer::recognize() {
    if (arena_) arena_->requestWin(*this, false);
}

void GestureRecognizer::begin() {
    if (arena_) arena_->requestWin(*this, true);
}

void GestureRecognizer::change() {
    if (arena_) arena_->requestChange(*this);
}

void GestureRecognizer::end() {
    if (arena_) arena_->requestEnd(*this);
}

void GestureRecognizer::fail() {
    if (arena_) arena_->requestFail(*this);
}

void GestureRecognizer::setDeadline(double seconds) {
    clearDeadline();
    Context* c = context();
    if (!c) return;
    // Captures only `this`: fits every standard library's small-function buffer.
    timer_ = c->addTimer(seconds, [this] { deadlineFired(); });
    if (timer_ != TimerId::Invalid) timerContext_ = c;
}

void GestureRecognizer::clearDeadline() {
    if (timer_ != TimerId::Invalid && timerContext_) timerContext_->cancelTimer(timer_);
    timer_ = TimerId::Invalid;
    timerContext_ = nullptr;
}

void GestureRecognizer::deadlineFired() {
    timer_ = TimerId::Invalid;
    timerContext_ = nullptr;
    if (arena_) arena_->deadline(*this);
}

const GestureSettings& GestureRecognizer::settings() const {
    static const GestureSettings defaults{};
    const Context* c = context();
    return c ? c->gestureSettings() : defaults;
}

double GestureRecognizer::now() const {
    const Context* c = context();
    return c ? c->time() : 0;
}

int GestureRecognizer::indexOf(PointerType t, std::uint64_t id) const {
    for (int i = 0; i < count_; ++i) {
        const Pointer& p = pointers_[static_cast<std::size_t>(i)];
        if (p.type == t && p.id == id) return i;
    }
    return -1;
}

bool GestureRecognizer::addPointer(const Pointer& p) {
    if (count_ >= kMaxGesturePointers) return false;
    pointers_[static_cast<std::size_t>(count_++)] = p;
    return true;
}

void GestureRecognizer::removePointer(PointerType t, std::uint64_t id) {
    const int i = indexOf(t, id);
    if (i < 0) return;
    for (int k = i + 1; k < count_; ++k)
        pointers_[static_cast<std::size_t>(k - 1)] = pointers_[static_cast<std::size_t>(k)];
    --count_;
}

void GestureRecognizer::resetSequence() {
    count_ = 0;
    state_ = GestureState::Possible;
    waiting_ = false;
    waitContinuous_ = false;
    clearDeadline();
    sequenceReset();
}

// ---- TapRecognizer ----

void TapRecognizer::pointerDown(const Pointer& p) { downPos_ = p.start; }

void TapRecognizer::pointerMoved(const Pointer& p) {
    if (!(distance(p.pos, p.start) <= settings().touchSlop)) fail();
}

void TapRecognizer::pointerUp(const Pointer& p) {
    if (!(distance(p.pos, p.start) <= settings().touchSlop)) {
        fail();
        return;
    }
    recognize();
}

void TapRecognizer::notify(GestureState s) {
    if (s == GestureState::Ended) tapped.emit(TapGesture{downPos_});
}

// ---- LongPressRecognizer ----

void LongPressRecognizer::pointerDown(const Pointer& p) {
    pos_ = p.pos;
    if (state() == GestureState::Possible) setDeadline(settings().longPressSeconds);
}

void LongPressRecognizer::pointerMoved(const Pointer& p) {
    if (state() == GestureState::Possible) {
        if (!(distance(p.pos, p.start) <= settings().touchSlop)) fail();
        return;
    }
    pos_ = p.pos;
    change();
}

void LongPressRecognizer::pointerUp(const Pointer& p) {
    if (state() == GestureState::Possible) {
        fail();
        return;
    }
    pos_ = p.pos;
    end();
}

void LongPressRecognizer::deadlinePassed() {
    if (state() != GestureState::Possible || pointerCount() == 0) return;
    pos_ = pointers()[0].pos;
    begin();
}

void LongPressRecognizer::notify(GestureState s) {
    if (s == GestureState::Began && haptic_)
        if (Context* c = widget()->context()) c->haptic(*haptic_);
    longPressed.emit(LongPressGesture{s, pos_});
}

// ---- Widget's recognisers ----

GestureRecognizer& Widget::addGesture(std::unique_ptr<GestureRecognizer> r) {
    if (!r) throw std::invalid_argument("wb::Widget::addGesture: null recognizer");
    if (!gestures_) gestures_.reset(new detail::GestureList);
    GestureRecognizer& ref = *r;
    gestures_->list.push_back(std::move(r));
    ref.widget_ = this;
    return ref;
}

void Widget::removeGesture(GestureRecognizer& r) {
    if (!gestures_ || r.widget_ != this) return;
    auto& list = gestures_->list;
    auto it = std::find_if(list.begin(), list.end(),
                           [&](const std::unique_ptr<GestureRecognizer>& u) { return u.get() == &r; });
    if (it == list.end()) return;
    std::unique_ptr<GestureRecognizer> owned = std::move(*it);
    list.erase(it);
    if (r.arena_) r.arena_->detach(r);
    r.clearDeadline();
    // Inside a dispatch the recogniser may be on the stack (its own handler): destroyed when the
    // outermost dispatch ends.
    if (Context* c = context(); c && c->dispatching()) c->retiredGestures_.push_back(std::move(owned));
}

std::span<const std::unique_ptr<GestureRecognizer>> Widget::gestures() const {
    if (!gestures_) return {};
    return gestures_->list;
}

}  // namespace wb
