#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

#include "animation_detail.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace {

// NaN, infinite and negative times count as 0.
float cleanTime(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }
double cleanTime(double v) { return std::isfinite(v) && v > 0 ? v : 0.0; }

bool owned(AnimProperty p) { return static_cast<std::size_t>(p) < detail::kOwnedProperties; }
// The properties this stage animates; the others' tracks are dropped at start.
bool supported(AnimProperty p) { return p <= AnimProperty::Opacity; }

float read(const Widget& w, AnimProperty p) {
    const RenderTransform t = w.renderTransform();
    switch (p) {
    case AnimProperty::TranslateX: return t.translate.x;
    case AnimProperty::TranslateY: return t.translate.y;
    case AnimProperty::ScaleX: return t.scale.x;
    case AnimProperty::ScaleY: return t.scale.y;
    case AnimProperty::Rotate: return t.rotate;
    case AnimProperty::OriginX: return t.origin.x;
    case AnimProperty::OriginY: return t.origin.y;
    case AnimProperty::Opacity: return w.opacity();
    default: return 0;
    }
}

void write(Widget& w, AnimProperty p, float v) {
    if (!std::isfinite(v)) return;  // a non-finite result leaves the property unchanged
    if (p == AnimProperty::Opacity) {
        w.setOpacity(v);
        return;
    }
    RenderTransform t = w.renderTransform();
    switch (p) {
    case AnimProperty::TranslateX: t.translate.x = v; break;
    case AnimProperty::TranslateY: t.translate.y = v; break;
    case AnimProperty::ScaleX: t.scale.x = v; break;
    case AnimProperty::ScaleY: t.scale.y = v; break;
    case AnimProperty::Rotate: t.rotate = v; break;
    case AnimProperty::OriginX: t.origin.x = v; break;
    case AnimProperty::OriginY: t.origin.y = v; break;
    default: return;
    }
    w.setRenderTransform(t);
}

using Run = detail::AnimatorCore::Run;
using Instance = detail::AnimatorCore::Instance;

float keyValue(const AnimationKey& k, const Run& r, const Widget& w) {
    if (k.fromCurrent) return r.before;
    if (k.ofSize) {
        if (r.property == AnimProperty::TranslateX) return k.value * w.bounds().w;
        if (r.property == AnimProperty::TranslateY) return k.value * w.bounds().h;
    }
    return k.value;
}

// The track's value at u in [0, 1]. A key whose `at` is below the previous key's (or NaN) counts
// as the previous key's, so unnormalised data is deterministic.
float sample(const AnimationTrack& tr, float u, const Run& r, const Widget& w) {
    const auto& ks = tr.keys;
    auto unit = [](float at, float floor) { return std::isnan(at) ? floor : std::clamp(at, floor, 1.f); };
    float prevAt = unit(ks.front().at, 0.f);
    if (u <= prevAt) return keyValue(ks.front(), r, w);
    for (std::size_t i = 0; i + 1 < ks.size(); ++i) {
        const float nextAt = unit(ks[i + 1].at, prevAt);
        if (u < nextAt) {  // so nextAt > prevAt
            const float local = (u - prevAt) / (nextAt - prevAt);
            const float a = keyValue(ks[i], r, w), b = keyValue(ks[i + 1], r, w);
            return a + (b - a) * ks[i].easing(local);
        }
        prevAt = nextAt;
    }
    return keyValue(ks.back(), r, w);
}

// The track's u for a run at the instance's time T. atEnd: the end of the last iteration (for
// repeat -1, of the current one).
float trackU(const Instance& in, const AnimationTrack& tr, const Run& r, double time, bool atEnd) {
    const double t = time - in.delay - r.offset;
    if (t < 0 && !atEnd) return 0;  // the backwards fill: the first value from the start
    const double iter = in.iteration;
    double tau = 0;
    if (iter > 0) {
        const double runTotal =
            in.repeat < 0 ? std::numeric_limits<double>::infinity() : iter * (static_cast<double>(in.repeat) + 1);
        double k, local;
        if (atEnd || t >= runTotal) {
            k = in.repeat < 0 ? std::floor(std::max(t, 0.0) / iter) : static_cast<double>(in.repeat);
            local = iter;
        } else {
            k = std::floor(t / iter);
            local = std::clamp(t - k * iter, 0.0, iter);
        }
        const bool backwards = in.animation->yoyo && std::fmod(k, 2.0) == 1.0;
        tau = backwards ? iter - local : local;
    }
    const double tt = tau - cleanTime(static_cast<double>(tr.start));
    const double dur = cleanTime(static_cast<double>(tr.duration));
    if (tt < 0) return 0;
    if (dur <= 0) return 1;
    return static_cast<float>(std::clamp(tt / dur, 0.0, 1.0));
}

bool sameOwner(const detail::AnimOwner& a, std::uint32_t slot, std::uint32_t generation) {
    return a.generation == generation && a.slot == slot;
}

}  // namespace

// ---- Animation ----

float Animation::iterationSeconds() const {
    float m = 0;
    for (const AnimationTrack& t : tracks) m = std::max(m, cleanTime(t.start) + cleanTime(t.duration));
    return m;
}

std::optional<float> Animation::totalSeconds() const {
    if (repeat == -1) return std::nullopt;
    return cleanTime(delay) + iterationSeconds() * static_cast<float>(std::max(repeat, 0) + 1);
}

void Animation::normalize() {
    delay = cleanTime(delay);
    stagger = cleanTime(stagger);
    if (repeat < -1) repeat = 0;
    for (AnimationTrack& t : tracks) {
        t.start = cleanTime(t.start);
        t.duration = cleanTime(t.duration);
        std::erase_if(t.keys, [](const AnimationKey& k) { return !std::isfinite(k.at); });
        for (AnimationKey& k : t.keys) k.at = std::clamp(k.at, 0.f, 1.f);
        std::stable_sort(t.keys.begin(), t.keys.end(),
                         [](const AnimationKey& a, const AnimationKey& b) { return a.at < b.at; });
    }
}

// ---- AnimatorCore ----

namespace detail {

bool AnimatorCore::writable(const Widget* w) const { return w && !w->dying_ && !ctx.tearingDown_; }

double AnimatorCore::total(const Instance& in) const {
    double t = in.delay + in.maxOffset;
    if (in.iteration > 0)
        t += in.repeat < 0 ? std::numeric_limits<double>::infinity()
                           : in.iteration * (static_cast<double>(in.repeat) + 1);
    return t;
}

AnimatorCore::Instance* AnimatorCore::find(std::uint32_t slot, std::uint32_t generation) const {
    if (slot >= slots.size()) return nullptr;
    Instance* in = slots[slot].get();
    return in->generation == generation && in->state == State::Running ? in : nullptr;
}

void AnimatorCore::releaseOwners(std::uint32_t slot) {
    Instance& in = *slots[slot];
    for (const Run& r : in.runs) {
        Widget* w = in.targets[r.target];
        if (!w || !w->visual_ || !owned(r.property)) continue;
        AnimOwner& o = w->visual_->owners[static_cast<std::size_t>(r.property)];
        if (sameOwner(o, slot, in.generation)) o = {};
    }
}

void AnimatorCore::freeSlot(std::uint32_t slot) {
    Instance& in = *slots[slot];
    releaseOwners(slot);
    for (Widget* w : in.targets)
        if (w && w->visual_ && w->visual_->animTargets > 0) --w->visual_->animTargets;
    in.targets.clear();  // the vectors keep their capacity for the next start
    in.runs.clear();
    // Destroyed last, once the slot is consistent: their destructors may call back in.
    auto fn = std::move(in.onFinish);
    in.onFinish = nullptr;
    auto anim = std::move(in.animation);
    in.state = State::Free;
    if (++in.generation == 0) in.generation = 1;
    in.paused = in.fresh = in.orphaned = false;
    in.elapsed = 0;
    freeSlots.push_back(slot);  // reserved as the pool grew
}

void AnimatorCore::end(std::uint32_t slot, AnimationEnd how, bool revert) {
    Instance& in = *slots[slot];
    if (in.state != State::Running) return;
    in.state = State::Ended;  // first: a setter called below sees it ended
    in.end = how;
    if (revert) {
        for (std::size_t i = 0; i < in.runs.size(); ++i) {
            const Run r = in.runs[i];
            Widget* w = in.targets[r.target];
            if (r.live && writable(w)) write(*w, r.property, r.before);
        }
    }
    releaseOwners(slot);
    if (in.onFinish && !in.orphaned) due.push_back({slot, in.generation});  // reserved
    else freeSlot(slot);
}

bool AnimatorCore::evaluate(std::uint32_t slot, bool atEnd) {
    Instance& in = *slots[slot];
    const std::uint32_t generation = in.generation;
    const Animation& a = *in.animation;
    const std::size_t n = in.runs.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Run r = in.runs[i];
        if (!r.live) continue;
        Widget* w = in.targets[r.target];
        if (!w) continue;
        const AnimationTrack& tr = a.tracks[r.track];
        const float v = sample(tr, trackU(in, tr, r, in.elapsed, atEnd), r, *w);
        ++stats.trackEvaluations;
        if (writable(w)) write(*w, r.property, v);
        // A setter may have ended or recycled this instance (later stages' host properties).
        if (in.generation != generation || in.state != State::Running) return false;
    }
    return true;
}

AnimationHandle AnimatorCore::start(Widget& target, std::shared_ptr<const Animation> animation,
                                    Animator::StartOptions options) {
    if (!animation || ctx.tearingDown_ || target.context() != &ctx || target.dying_) return {};
    // Taking a property may end an older instance and destroy its onFinish (user code); the
    // first values may call setters. Removals wait until the start is done.
    Context::DispatchGuard guard(ctx);
    const Animation& a = *animation;
    std::uint32_t slot;
    if (!freeSlots.empty()) {
        slot = freeSlots.back();
        freeSlots.pop_back();
    } else {
        slot = static_cast<std::uint32_t>(slots.size());
        slots.push_back(std::make_unique<Instance>());
        // Every slot may be free, or due, at once: neither push_back allocates later.
        freeSlots.reserve(slots.size());
        due.reserve(slots.size());
    }
    Instance& in = *slots[slot];
    in.state = State::Running;
    in.paused = false;
    in.fresh = stepping;
    in.orphaned = false;
    in.end = AnimationEnd::Completed;
    in.elapsed = 0;
    in.animation = std::move(animation);
    in.onFinish = std::move(options.onFinish);
    in.delay = cleanTime(static_cast<double>(a.delay));
    in.iteration = a.iterationSeconds();
    in.repeat = a.repeat == -1 ? -1 : std::max(a.repeat, 0);

    // Targets: the started widget (or, staggered, its visible children), then the extras.
    const float stagger = cleanTime(a.stagger);
    std::size_t children = 0;
    if (stagger > 0) {
        for (const auto& c : target.children_)
            if (c->visible() && !c->dying_) in.targets.push_back(c.get());
        children = in.targets.size();
    } else {
        in.targets.push_back(&target);
    }
    const std::size_t base = in.targets.size();  // extra target 1
    for (Widget* x : options.extraTargets)
        in.targets.push_back(x && x->context() == &ctx && !x->dying_ ? x : nullptr);
    for (Widget* w : in.targets)
        if (w) ++w->visual().animTargets;
    in.maxOffset = children > 1 ? static_cast<double>(stagger) * static_cast<double>(children - 1) : 0.0;

    auto addRun = [&](std::uint32_t track, std::size_t index, float offset) {
        if (index > 0xFFFF || index >= in.targets.size() || !in.targets[index]) return;
        Widget& w = *in.targets[index];
        const AnimProperty p = a.tracks[track].property;
        in.runs.push_back({.track = track, .target = static_cast<std::uint16_t>(index), .property = p,
                           .offset = offset, .before = read(w, p)});
        // The newest instance wins the property.
        AnimOwner& o = w.visual().owners[static_cast<std::size_t>(p)];
        if (o.generation != 0 && !sameOwner(o, slot, in.generation)) {
            if (Instance* old = find(o.slot, o.generation)) {
                const std::uint32_t oldSlot = o.slot;
                bool left = false;
                for (Run& r : old->runs) {
                    if (r.live && r.property == p && old->targets[r.target] == &w) r.live = false;
                    left |= r.live;
                }
                if (!left) end(oldSlot, AnimationEnd::Stopped, false);
            }
        }
        o = {slot, in.generation};
    };
    for (std::size_t t = 0; t < a.tracks.size(); ++t) {
        const AnimationTrack& tr = a.tracks[t];
        if (tr.keys.empty() || !supported(tr.property)) continue;
        const auto track = static_cast<std::uint32_t>(t);
        if (tr.target == 0 && stagger > 0) {
            for (std::size_t c = 0; c < children; ++c)
                addRun(track, c, stagger * static_cast<float>(c));
        } else {
            addRun(track, tr.target == 0 ? 0 : base + tr.target - 1, 0);
        }
    }
    ++stats.instancesStarted;
    const AnimationHandle handle{weak_from_this(), slot, in.generation};
    // Every track's first value applies now, so the first frame already shows it.
    evaluate(slot, false);
    return handle;
}

void AnimatorCore::step(double dt) {
    ++stats.updates;
    const double scaled = cleanTime(dt) * static_cast<double>(timeScale);
    Context::DispatchGuard guard(ctx);
    bool animating = false;
    for (auto& in : slots) in->fresh = false;  // what the previous step started joins now
    if (scaled > 0) {
        struct Reset {
            bool& f;
            ~Reset() { f = false; }
        } reset{stepping};
        stepping = true;
        // Widget ticks. Registrations made by a tick wait for the next update.
        const std::size_t nTicks = ticks.size();
        for (std::size_t i = 0; i < nTicks; ++i) {
            Widget* w = ticks[i];
            if (!w) continue;
            animating = true;
            const bool more = w->tick(static_cast<float>(scaled));
            if (!more && ticks[i] == w) {
                ticks[i] = nullptr;
                w->visual_->ticking = false;
            }
        }
        std::erase(ticks, nullptr);
        // Instances. Slots added meanwhile are fresh.
        const std::size_t nSlots = slots.size();
        for (std::size_t i = 0; i < nSlots; ++i) {
            const auto slot = static_cast<std::uint32_t>(i);
            Instance& in = *slots[i];
            if (in.state != State::Running || in.fresh || in.paused) continue;
            in.elapsed += scaled;
            if (in.elapsed >= in.delay) {  // delayed instances hold their first values
                animating = true;
                if (!evaluate(slot, false)) continue;
            }
            if (in.state == State::Running && in.elapsed >= total(in))
                end(slot, AnimationEnd::Completed, in.animation->fill == AnimFill::Revert);
        }
    }
    if (animating) ctx.requestRedraw();
    // Callbacks of the instances that ended, in end order. Those queued meanwhile wait for the
    // next update; after a throw the rest stay queued.
    const std::size_t nDue = due.size();
    std::size_t i = 0;
    try {
        for (; i < nDue; ++i) {
            const AnimOwner d = due[i];
            Instance& in = *slots[d.slot];
            if (in.generation != d.generation || in.state != State::Ended) continue;
            const bool call = !in.orphaned && in.onFinish;
            auto fn = std::move(in.onFinish);
            const AnimationEnd how = in.end;
            freeSlot(d.slot);
            if (call) {
                ++stats.callbacksRun;
                fn(how);
            }
        }
    } catch (...) {
        due.erase(due.begin(), due.begin() + static_cast<std::ptrdiff_t>(i + 1));
        throw;
    }
    due.erase(due.begin(), due.begin() + static_cast<std::ptrdiff_t>(nDue));
}

void AnimatorCore::widgetGone(Widget& w) {
    WidgetVisual* v = w.visual_.get();
    if (!v) return;
    if (v->ticking) {
        std::replace(ticks.begin(), ticks.end(), &w, static_cast<Widget*>(nullptr));
        v->ticking = false;
    }
    if (v->animTargets == 0) return;
    for (std::size_t s = 0; s < slots.size(); ++s) {
        Instance& in = *slots[s];
        if (in.state == State::Free) continue;
        bool hit = false;
        for (std::size_t t = 0; t < in.targets.size(); ++t) {
            if (in.targets[t] != &w) continue;
            in.targets[t] = nullptr;
            hit = true;
            for (Run& r : in.runs)
                if (r.target == t) r.live = false;
        }
        if (!hit) continue;
        in.orphaned = true;  // never calls back
        if (in.state == State::Running &&
            std::none_of(in.runs.begin(), in.runs.end(), [](const Run& r) { return r.live; }))
            freeSlot(static_cast<std::uint32_t>(s));
    }
    v->animTargets = 0;
}

void AnimatorCore::addTick(Widget& w) { ticks.push_back(&w); }

std::optional<double> AnimatorCore::nextWork() const {
    if (!due.empty()) return 0.0;
    if (!(timeScale > 0)) return std::nullopt;
    for (Widget* w : ticks)
        if (w) return 0.0;
    std::optional<double> best;
    for (const auto& p : slots) {
        const Instance& in = *p;
        if (in.state != State::Running || in.paused) continue;
        if (in.elapsed >= in.delay) return 0.0;
        const double wait = (in.delay - in.elapsed) / static_cast<double>(timeScale);
        if (!best || wait < *best) best = wait;
    }
    return best;
}

void AnimatorCore::stopAll(Widget& target) {
    if (!target.visual_ || target.visual_->animTargets == 0) return;
    Context::DispatchGuard guard(ctx);
    for (std::size_t s = 0; s < slots.size(); ++s) {
        Instance& in = *slots[s];
        if (in.state != State::Running) continue;
        if (std::find(in.targets.begin(), in.targets.end(), &target) == in.targets.end()) continue;
        end(static_cast<std::uint32_t>(s), AnimationEnd::Stopped, in.animation->fill == AnimFill::Revert);
    }
}

std::size_t AnimatorCore::runningCount() const {
    return static_cast<std::size_t>(std::count_if(
        slots.begin(), slots.end(), [](const auto& p) { return p->state == State::Running; }));
}

void AnimatorCore::pause(std::uint32_t slot, std::uint32_t generation, bool on) {
    if (Instance* in = find(slot, generation)) in->paused = on;
}

void AnimatorCore::stop(std::uint32_t slot, std::uint32_t generation) {
    Instance* in = find(slot, generation);
    if (!in) return;
    Context::DispatchGuard guard(ctx);
    end(slot, AnimationEnd::Stopped, in->animation->fill == AnimFill::Revert);
}

void AnimatorCore::finish(std::uint32_t slot, std::uint32_t generation) {
    Instance* in = find(slot, generation);
    if (!in) return;
    Context::DispatchGuard guard(ctx);
    const bool revert = in->animation->fill == AnimFill::Revert;
    if (!revert && !evaluate(slot, true)) return;  // a Revert fill restores anyway
    end(slot, AnimationEnd::Completed, revert);
}

void AnimatorCore::seek(std::uint32_t slot, std::uint32_t generation, double seconds) {
    Instance* in = find(slot, generation);
    if (!in || std::isnan(seconds)) return;
    in->elapsed = std::min(std::max(seconds, 0.0), total(*in));
    Context::DispatchGuard guard(ctx);
    evaluate(slot, false);
}

}  // namespace detail

// ---- Animator ----

Animator::Animator(Context& ctx) : core_(std::make_shared<detail::AnimatorCore>(ctx)) {}
Animator::~Animator() = default;

AnimationHandle Animator::start(Widget& target, std::shared_ptr<const Animation> animation, StartOptions options) {
    return core_->start(target, std::move(animation), std::move(options));
}
AnimationHandle Animator::start(Widget& target, std::shared_ptr<const Animation> animation) {
    return core_->start(target, std::move(animation), {});
}
void Animator::stopAll(Widget& target) { core_->stopAll(target); }
std::size_t Animator::running() const { return core_->runningCount(); }
void Animator::setTimeScale(float s) {
    if (std::isfinite(s) && s >= 0) core_->timeScale = s;
}
float Animator::timeScale() const { return core_->timeScale; }
const Animator::Stats& Animator::stats() const { return core_->stats; }

// ---- Handles ----

bool AnimationHandle::running() const {
    const auto c = core_.lock();
    return c && c->find(slot_, generation_);
}
bool AnimationHandle::paused() const {
    const auto c = core_.lock();
    const detail::AnimatorCore::Instance* in = c ? c->find(slot_, generation_) : nullptr;
    return in && in->paused;
}
void AnimationHandle::pause() {
    if (const auto c = core_.lock()) c->pause(slot_, generation_, true);
}
void AnimationHandle::resume() {
    if (const auto c = core_.lock()) c->pause(slot_, generation_, false);
}
void AnimationHandle::stop() {
    if (const auto c = core_.lock()) c->stop(slot_, generation_);
}
void AnimationHandle::finish() {
    if (const auto c = core_.lock()) c->finish(slot_, generation_);
}
float AnimationHandle::elapsed() const {
    const auto c = core_.lock();
    const detail::AnimatorCore::Instance* in = c ? c->find(slot_, generation_) : nullptr;
    return in ? static_cast<float>(in->elapsed) : 0.f;
}
void AnimationHandle::seek(float seconds) {
    if (const auto c = core_.lock()) c->seek(slot_, generation_, seconds);
}

ScopedAnimation& ScopedAnimation::operator=(ScopedAnimation&& o) noexcept {
    if (this != &o) {
        handle_.stop();
        handle_ = std::exchange(o.handle_, {});
    }
    return *this;
}
ScopedAnimation::~ScopedAnimation() { handle_.stop(); }

// ---- Widget ticks ----

void Widget::startTicking() {
    Context* c = context();
    if (!c || dying_ || c->tearingDown_) return;
    detail::WidgetVisual& v = visual();
    if (v.ticking) return;
    v.ticking = true;
    c->animator().core().addTick(*this);
}

}  // namespace wb
