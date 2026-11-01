#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <tuple>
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

bool isColor(AnimProperty p) { return p >= AnimProperty::Background && p <= AnimProperty::BorderColor; }
// Background, Foreground, BorderColor, Radius: Widget's style override fields 0..3.
bool isStyle(AnimProperty p) { return p >= AnimProperty::Background && p <= AnimProperty::Radius; }
std::uint8_t styleField(AnimProperty p) {
    return static_cast<std::uint8_t>(static_cast<int>(p) - static_cast<int>(AnimProperty::Background));
}

using Run = detail::AnimatorCore::Run;
using Instance = detail::AnimatorCore::Instance;

// The host property a Custom run drives; null when it is gone or removed.
detail::HostProperty* hostProperty(const Widget& w, std::uint32_t index) {
    detail::WidgetVisual* v = detail::AnimatorCore::visualOf(w);
    return v && index < v->hostProperties.size() ? &v->hostProperties[index] : nullptr;
}

// The index of w's host property `name` (one with a setter), or nullopt.
std::optional<std::uint32_t> findHostProperty(const Widget& w, const std::string& name) {
    detail::WidgetVisual* v = detail::AnimatorCore::visualOf(w);
    if (!v) return std::nullopt;
    for (std::size_t i = 0; i < v->hostProperties.size(); ++i)
        if (v->hostProperties[i].set && v->hostProperties[i].name == name) return static_cast<std::uint32_t>(i);
    return std::nullopt;
}

// A float property's value. Custom calls the host getter (user code).
float read(const Widget& w, AnimProperty p, std::uint32_t custom) {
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
    case AnimProperty::Radius: return w.style().radius;
    case AnimProperty::Custom: {
        detail::HostProperty* h = hostProperty(w, custom);
        if (!h || !h->get) return 0;
        const auto get = h->get;  // alive through the call
        return (*get)();
    }
    default: return 0;
    }
}

Color readColor(const Widget& w, AnimProperty p) {
    const Style& s = w.style();
    return p == AnimProperty::Background ? s.background : p == AnimProperty::Foreground ? s.foreground : s.border;
}

// Writes a float property. Custom calls the host setter (user code).
void write(Widget& w, const Run& r, float v) {
    if (!std::isfinite(v)) return;  // a non-finite result leaves the property unchanged
    const AnimProperty p = r.property;
    if (p == AnimProperty::Opacity) {
        w.setOpacity(v);
        return;
    }
    if (p == AnimProperty::Radius) {
        detail::AnimatorCore::setStyleValue(w, styleField(p), {}, v);
        return;
    }
    if (p == AnimProperty::Custom) {
        detail::HostProperty* h = hostProperty(w, r.custom);
        if (!h || !h->set) return;
        const auto set = h->set;  // alive through the call, even if it replaces itself
        (*set)(v);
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

// The run's value from before its instance started (Revert).
void restore(Widget& w, const Run& r) {
    if (isStyle(r.property) && !r.hadOverride) {
        detail::AnimatorCore::clearStyleValue(w, styleField(r.property));
    } else if (isColor(r.property)) {
        detail::AnimatorCore::setStyleValue(w, styleField(r.property), r.beforeColor, 0);
    } else {
        write(w, r, r.before);
    }
}

float keyValue(const AnimationKey& k, const Run& r, const Widget& w) {
    if (k.fromCurrent) return r.before;
    if (k.ofSize) {
        if (r.property == AnimProperty::TranslateX) return k.value * w.bounds().w;
        if (r.property == AnimProperty::TranslateY) return k.value * w.bounds().h;
    }
    return k.value;
}

Color keyColor(const AnimationKey& k, const Run& r) { return k.fromCurrent ? r.beforeColor : k.color; }

// The track's value at u in [0, 1]: value(key) for each key, mixed by mix(a, b, t). A key whose
// `at` is below the previous key's (or NaN) counts as the previous key's, so unnormalised data
// is deterministic.
template <class Value, class Mix>
auto sampleKeys(const AnimationTrack& tr, float u, Value value, Mix mix) {
    const auto& ks = tr.keys;
    auto unit = [](float at, float floor) { return std::isnan(at) ? floor : std::clamp(at, floor, 1.f); };
    float prevAt = unit(ks.front().at, 0.f);
    if (u <= prevAt) return value(ks.front());
    for (std::size_t i = 0; i + 1 < ks.size(); ++i) {
        const float nextAt = unit(ks[i + 1].at, prevAt);
        if (u < nextAt) {  // so nextAt > prevAt
            const float local = (u - prevAt) / (nextAt - prevAt);
            return mix(value(ks[i]), value(ks[i + 1]), ks[i].easing(local));
        }
        prevAt = nextAt;
    }
    return value(ks.back());
}

float sample(const AnimationTrack& tr, float u, const Run& r, const Widget& w) {
    return sampleKeys(
        tr, u, [&](const AnimationKey& k) { return keyValue(k, r, w); },
        [](float a, float b, float t) { return a + (b - a) * t; });
}

Color sampleColor(const AnimationTrack& tr, float u, const Run& r) {
    return sampleKeys(
        tr, u, [&](const AnimationKey& k) { return keyColor(k, r); },
        [](Color a, Color b, float t) { return wb::lerp(a, b, t); });
}

// The run's track time (seconds since its track's start, within the current iteration) at the
// instance's time T; negative before the track starts, -infinity before the run itself starts
// (the delay and its stagger offset). atEnd: the end of the last iteration (for repeat -1, of
// the current one).
double trackTime(const Instance& in, const AnimationTrack& tr, const Run& r, double time, bool atEnd) {
    const double t = time - in.delay - r.offset;
    if (t < 0 && !atEnd) return -std::numeric_limits<double>::infinity();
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
    return tau - cleanTime(static_cast<double>(tr.start));
}

// u for a track time: 0 before the track starts (the backwards fill), 1 for a duration of 0.
float trackU(const AnimationTrack& tr, double tt) {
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

WidgetVisual* AnimatorCore::visualOf(const Widget& w) { return w.visual_.get(); }
void AnimatorCore::setStyleValue(Widget& w, std::uint8_t field, Color c, float r) { w.setStyleOverride(field, c, r); }
void AnimatorCore::clearStyleValue(Widget& w, std::uint8_t field) { w.clearStyleOverride(field); }
void AnimatorCore::deferError(std::exception_ptr e) { ctx.deferError(std::move(e)); }

AnimOwner* AnimatorCore::ownerOf(const Widget& w, const Run& r) {
    WidgetVisual* v = w.visual_.get();
    if (!v) return nullptr;
    if (r.property == AnimProperty::Custom)
        return r.custom < v->hostProperties.size() ? &v->hostProperties[r.custom].owner : nullptr;
    return &v->owners[static_cast<std::size_t>(r.property)];
}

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
        if (!w) continue;
        if (AnimOwner* o = ownerOf(*w, r); o && sameOwner(*o, slot, in.generation)) *o = {};
    }
}

void AnimatorCore::freeSlot(std::uint32_t slot) {
    Instance& in = *slots[slot];
    releaseOwners(slot);
    for (Widget* w : in.targets)
        if (w && w->visual_ && w->visual_->animTargets > 0) --w->visual_->animTargets;
    if (Widget* o = in.origin; o && o->visual_ && o->visual_->animTargets > 0) --o->visual_->animTargets;
    if (Widget* t = in.trigger; t && t->visual_ && t->visual_->triggerInstances > 0) --t->visual_->triggerInstances;
    in.trigger = nullptr;
    in.exit = false;
    in.targets.clear();  // the vectors keep their capacity for the next start
    in.runs.clear();
    // The callable's captures are user code: destroyed later, by bury().
    if (in.onFinish) graveyard.push_back(std::move(in.onFinish));  // reserved
    in.onFinish = nullptr;
    in.origin = nullptr;
    auto anim = std::move(in.animation);  // data only: no user code
    in.state = State::Free;
    if (++in.generation == 0) in.generation = 1;
    in.paused = in.fresh = in.orphaned = false;
    in.elapsed = 0;
    freeSlots.push_back(slot);  // reserved as the pool grew
}

void AnimatorCore::end(std::uint32_t slot, AnimationEnd how, bool revert) {
    Instance& in = *slots[slot];
    if (in.state != State::Running) return;
    // An exit always restores what it changed (the widget is hidden or gone afterwards, so the
    // next show starts clean). (startTrigger flags it after its start, so a throwing start,
    // which ends without a revert, never has the flag.)
    revert = revert || in.exit;
    in.state = State::Ended;  // first: a setter called below sees it ended
    in.end = how;
    const std::uint32_t generation = in.generation;
    // The bookkeeping runs even when a host setter throws during the revert (then the rest of
    // the revert is skipped and the exception propagates).
    struct Finish {
        AnimatorCore& core;
        std::uint32_t slot, generation;
        ~Finish() {
            Instance& i = *core.slots[slot];
            // A setter may have freed the slot meanwhile (its target destroyed).
            if (i.generation != generation || i.state != State::Ended) return;
            core.releaseOwners(slot);
            if (i.onFinish && !i.orphaned) core.due.push_back({slot, generation});  // reserved
            else core.freeSlot(slot);
        }
    } finish{*this, slot, generation};
    if (revert) {
        for (std::size_t i = 0; i < in.runs.size(); ++i) {
            const Run r = in.runs[i];
            Widget* w = in.targets[r.target];
            if (r.live && writable(w)) restore(*w, r);
            if (in.generation != generation) return;
        }
    }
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
        const double tt = trackTime(in, tr, r, in.elapsed, atEnd);
        // A sequence on one property: a later step writes once it has started, an earlier one
        // until then (and the first one before any has started).
        if (r.hasEarlier && tt < 0) continue;
        if (r.next != kNoRun) {
            const Run& nx = in.runs[r.next];
            if (nx.live && trackTime(in, a.tracks[nx.track], nx, in.elapsed, atEnd) >= 0) continue;
        }
        const float u = trackU(tr, tt);
        ++stats.trackEvaluations;
        if (isColor(r.property)) {
            const Color c = sampleColor(tr, u, r);
            if (writable(w)) setStyleValue(*w, styleField(r.property), c, 0);
        } else {
            const float v = sample(tr, u, r, *w);
            if (writable(w)) write(*w, r, v);
        }
        // A host setter may have ended or recycled this instance.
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
    // Kept alive through the start: a host getter may end this instance, which drops its
    // reference (a refcount, no allocation).
    const std::shared_ptr<const Animation> keep = animation;
    const Animation& a = *keep;
    std::uint32_t slot;
    if (!freeSlots.empty()) {
        slot = freeSlots.back();
        freeSlots.pop_back();
    } else {
        slot = static_cast<std::uint32_t>(slots.size());
        slots.push_back(std::make_unique<Instance>());
        // Every slot may be free, due or buried at once: no push_back allocates later.
        freeSlots.reserve(slots.size());
        due.reserve(slots.size());
        graveyard.reserve(slots.size());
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
        in.origin = &target;  // stopAll(target) finds it; counted like a target
        ++target.visual().animTargets;
    } else {
        in.targets.push_back(&target);
    }
    const std::size_t base = in.targets.size();  // extra target 1
    for (Widget* x : options.extraTargets)
        in.targets.push_back(x && x->context() == &ctx && !x->dying_ ? x : nullptr);
    for (Widget* w : in.targets)
        if (w) ++w->visual().animTargets;
    in.maxOffset = children > 1 ? static_cast<double>(stagger) * static_cast<double>(children - 1) : 0.0;

    // Whether a host getter (user code) ended or recycled this instance while it was built.
    const std::uint32_t generation = in.generation;
    auto alive = [&] { return in.generation == generation && in.state == State::Running; };
    auto addRun = [&](std::uint32_t track, std::size_t index, float offset) {
        if (index > 0xFFFF || index >= in.targets.size() || !in.targets[index]) return;
        Widget& w = *in.targets[index];
        const AnimationTrack& tr = a.tracks[track];
        const AnimProperty p = tr.property;
        Run run{.track = track, .target = static_cast<std::uint16_t>(index), .property = p, .offset = offset};
        if (p == AnimProperty::Custom) {
            const std::optional<std::uint32_t> i = findHostProperty(w, tr.custom);
            if (!i) return;  // the target has no such property: the track is dropped
            run.custom = *i;
            // The getter is user code: called only when a key or a Revert fill needs the value.
            const bool needed = a.fill == AnimFill::Revert ||
                                std::any_of(tr.keys.begin(), tr.keys.end(), [](const AnimationKey& k) { return k.fromCurrent; });
            if (needed) {
                run.before = read(w, p, run.custom);
                if (!alive() || !in.targets[index]) return;
            }
        } else if (isColor(p)) {
            run.beforeColor = readColor(w, p);
        } else {
            run.before = read(w, p, 0);
        }
        if (isStyle(p)) run.hadOverride = w.hasStyleOverride(styleField(p));
        in.runs.push_back(run);
        // The newest instance wins the property.
        w.visual();  // the owner slots live in the visual block
        AnimOwner* own = ownerOf(w, run);
        if (!own) return;
        const AnimOwner o = *own;
        if (o.generation != 0 && !sameOwner(o, slot, in.generation)) {
            if (Instance* old = find(o.slot, o.generation)) {
                bool left = false;
                for (Run& r : old->runs) {
                    if (r.live && r.property == p && old->targets[r.target] == &w &&
                        (p != AnimProperty::Custom || r.custom == run.custom))
                        r.live = false;
                    left |= r.live;
                }
                if (!left) end(o.slot, AnimationEnd::Stopped, false);
            }
        }
        *own = {slot, in.generation};
    };
    try {
        for (std::size_t t = 0; alive() && t < a.tracks.size(); ++t) {
            const AnimationTrack& tr = a.tracks[t];
            if (tr.keys.empty()) continue;
            const auto track = static_cast<std::uint32_t>(t);
            if (tr.target == 0 && stagger > 0) {
                for (std::size_t c = 0; alive() && c < children; ++c)
                    addRun(track, c, stagger * static_cast<float>(c));
            } else {
                addRun(track, tr.target == 0 ? 0 : base + tr.target - 1, 0);
            }
        }
    } catch (...) {
        // A host getter threw: the instance ends without calling back, then the exception
        // propagates from start().
        if (alive()) {
            in.orphaned = true;
            end(slot, AnimationEnd::Stopped, false);
        }
        bury();
        throw;
    }
    const AnimationHandle handle{weak_from_this(), slot, generation};
    if (!alive()) {
        // A getter ended it (stopAll, or a start that took every property it had).
        ++stats.instancesStarted;
        bury();
        return handle;
    }
    ++stats.instancesStarted;
    if (in.runs.empty()) {
        // Nothing to animate (no keys, no visible children, or only host properties the targets
        // do not have): it ends at once, Completed, and requests no redraws.
        end(slot, AnimationEnd::Completed, false);
    } else {
        linkSequences(in);
        // Every track's first value applies now, so the first frame already shows it. A
        // throwing setter ends the instance as a throwing getter does (the caller never gets
        // its handle): no callback, no revert.
        try {
            evaluate(slot, false);
        } catch (...) {
            if (alive()) {
                in.orphaned = true;
                end(slot, AnimationEnd::Stopped, false);
            }
            bury();
            throw;
        }
    }
    bury();  // displaced instances' callables, now that this one is complete
    return handle;
}

void AnimatorCore::step(double dt) {
    ++stats.updates;
    const double scaled =
        std::min(cleanTime(dt) * static_cast<double>(timeScale), AnimatorCore::kMaxStepSeconds);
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
            WidgetVisual& v = *w->visual_;
            v.tickSlept += scaled;
            if (v.tickSleep > 0) {
                v.tickSleep -= scaled;
                // Asleep: no tick, no redraw. A float wake time rounds within kWakeSlack.
                if (v.tickSleep > kWakeSlack) continue;
                v.tickSleep = 0;
            }
            animating = true;
            const double tickDt = std::min(v.tickSlept, AnimatorCore::kMaxStepSeconds);
            v.tickSlept = 0;
            const bool more = w->tick(static_cast<float>(tickDt));
            if (!more && ticks[i] == w) {
                ticks[i] = nullptr;
                v.ticking = false;
                v.tickSleep = v.tickSlept = 0;
            }
        }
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
            // An exit ends by kMaxExitSeconds of animation time (an endless one included).
            if (in.state == State::Running &&
                (in.elapsed >= total(in) || (in.exit && in.elapsed >= Animator::kMaxExitSeconds)))
                end(slot, AnimationEnd::Completed, in.animation->fill == AnimFill::Revert);
        }
    }
    std::erase(ticks, nullptr);
    // The exits that ended (also by a stop or a newer instance) let their ghosts go; their
    // removals happen when this scope ends.
    settleExits();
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
    bury();
    settleExits();  // an exit a callback stopped (or a newer instance took) goes this update
}

void AnimatorCore::bury() {
    while (!graveyard.empty()) {
        auto fn = std::move(graveyard.back());
        graveyard.pop_back();
    }  // fn is destroyed here, after leaving the vector
}

void AnimatorCore::linkSequences(Instance& in) {
    const auto n = static_cast<std::uint32_t>(in.runs.size());
    order.clear();
    for (std::uint32_t i = 0; i < n; ++i) order.push_back(i);  // capacity kept between starts
    const Animation& a = *in.animation;
    auto key = [&](std::uint32_t i) {
        const Run& r = in.runs[i];
        return std::tuple(r.target, r.property, r.custom, cleanTime(a.tracks[r.track].start), r.track, i);
    };
    std::sort(order.begin(), order.end(), [&](std::uint32_t x, std::uint32_t y) { return key(x) < key(y); });
    for (std::uint32_t k = 0; k + 1 < n; ++k) {
        Run& r = in.runs[order[k]];
        Run& s = in.runs[order[k + 1]];
        if (r.target != s.target || r.property != s.property || r.custom != s.custom) continue;
        r.next = order[k + 1];
        s.hasEarlier = true;
    }
}

void AnimatorCore::widgetGone(Widget& w) {
    // Queued triggers: nulled, so a list being walked never dangles.
    if (w.appearQueued_) std::replace(appears.begin(), appears.end(), &w, static_cast<Widget*>(nullptr));
    if (!appearing.empty())  // only while runAppears starts them
        std::replace(appearing.begin(), appearing.end(), &w, static_cast<Widget*>(nullptr));
    for (TriggerStart& t : triggerStarts)
        if (t.widget == &w) t.widget = nullptr;
    WidgetVisual* v = w.visual_.get();
    if (!v) return;
    if (!restarts.empty()) std::replace(restarts.begin(), restarts.end(), &w, static_cast<Widget*>(nullptr));
    if (v->exiting) {
        std::replace(exits.begin(), exits.end(), &w, static_cast<Widget*>(nullptr));
        v->exiting = v->exitRemoves = false;
    }
    if (v->ticking) {
        // While ticks run, nulled (the step compacts); otherwise erased, so the list never grows
        // (also while the time scale is 0).
        if (stepping) std::replace(ticks.begin(), ticks.end(), &w, static_cast<Widget*>(nullptr));
        else std::erase(ticks, &w);
        v->ticking = false;
        v->tickSleep = v->tickSlept = 0;
    }
    if (v->animTargets == 0) return;
    for (std::size_t s = 0; s < slots.size(); ++s) {
        Instance& in = *slots[s];
        if (in.state == State::Free) continue;
        if (in.origin == &w) in.origin = nullptr;  // not orphaned: its targets may live on
        if (in.trigger == &w) in.trigger = nullptr;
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

// ---- Triggers ----

AnimOwner AnimatorCore::startTrigger(Widget& w, std::shared_ptr<const Animation> animation, bool exit) {
    const AnimationHandle h = start(w, std::move(animation), {});
    Instance* in = find(h.slot_, h.generation_);
    if (!in) return {};
    in->exit = exit;
    if (!in->trigger && writable(&w)) {
        in->trigger = &w;  // counted among the instance's targets (or its origin): widgetGone nulls it
        ++w.visual().triggerInstances;
    }
    return {h.slot_, h.generation_};
}

void AnimatorCore::runStyleTriggers() {
    if (restarts.empty() && triggerStarts.empty()) return;
    Context::DispatchGuard guard(ctx);
    // Entries queued meanwhile (by setters) wait for the next style phase; after a throw the
    // rest stay queued.
    const std::size_t nRestarts = restarts.size();
    std::size_t i = 0;
    try {
        for (; i < nRestarts; ++i)
            if (Widget* w = restarts[i]) restart(*w);
    } catch (...) {
        restarts.erase(restarts.begin(), restarts.begin() + static_cast<std::ptrdiff_t>(i + 1));
        throw;
    }
    restarts.erase(restarts.begin(), restarts.begin() + static_cast<std::ptrdiff_t>(nRestarts));
    const std::size_t nStarts = triggerStarts.size();
    i = 0;
    try {
        for (; i < nStarts; ++i) {
            TriggerStart& t = triggerStarts[i];
            Widget* w = t.widget;
            auto a = std::move(t.animation);
            // A hidden widget or a ghost plays no enter or leave.
            if (w && w->shownInWindow() && !ctx.removalPending(*w)) startTrigger(*w, std::move(a), false);
        }
    } catch (...) {
        triggerStarts.erase(triggerStarts.begin(), triggerStarts.begin() + static_cast<std::ptrdiff_t>(i + 1));
        throw;
    }
    triggerStarts.erase(triggerStarts.begin(), triggerStarts.begin() + static_cast<std::ptrdiff_t>(nStarts));
    settleExits();  // an exit a restart stopped
}

void AnimatorCore::restart(Widget& w) {
    WidgetVisual* v = w.visual_.get();
    if (!v || v->triggerInstances == 0 || !writable(&w)) return;
    const std::size_t n = slots.size();
    for (std::size_t s = 0; s < n && writable(&w); ++s) {
        Instance& in = *slots[s];
        if (in.state != State::Running || in.trigger != &w) continue;
        const std::shared_ptr<const Animation> now = in.animation;
        // Looked up each time: a setter run by the previous restart may have changed the theme.
        std::shared_ptr<const Animation> next = now->name.empty() ? nullptr : w.theme().animation(now->name);
        if (next == now) continue;
        if (!next) {
            // Still named by the widget's style (a code theme's unnamed animation): it runs on.
            const AnimationTriggers& t = w.style().triggers;
            if (t.appear == now || t.disappear == now || t.enter == now || t.leave == now) continue;
        }
        const auto slot = static_cast<std::uint32_t>(s);
        const std::uint32_t generation = in.generation;
        const double elapsed = in.elapsed;
        const bool exit = in.exit;
        // Restores the values from before it started, so the replacement starts from them.
        end(slot, AnimationEnd::Stopped, true);
        if (!next || !writable(&w)) continue;
        const AnimOwner o = startTrigger(w, std::move(next), exit);
        if (o.generation == 0) continue;
        seek(o.slot, o.generation, elapsed);
        if (exit && v->exiting && sameOwner(v->exit, slot, generation)) v->exit = o;
    }
}

void AnimatorCore::runAppears() {
    if (appears.empty()) return;
    Context::DispatchGuard guard(ctx);
    const std::size_t n = appears.size();
    // A queued widget inside another queued subtree is covered by that subtree's walk. Its flag
    // is cleared at once; the roots keep theirs until they are taken.
    for (std::size_t i = 0; i < n; ++i) {
        Widget* w = appears[i];
        if (!w) continue;
        for (const Widget* x = w->parent_; x; x = x->parent_)
            if (x->appearQueued_) {
                w->appearQueued_ = false;
                appears[i] = nullptr;
                break;
            }
    }
    appearing.clear();
    auto collect = [&](auto& self, Widget& w) -> void {
        if (w.style().triggers.appear) appearing.push_back(&w);  // capacity kept between updates
        for (const auto& c : w.children_)
            if (c->visible_) self(self, *c);
    };
    for (std::size_t i = 0; i < n; ++i) {
        Widget* w = appears[i];
        if (!w) continue;
        w->appearQueued_ = false;
        appears[i] = nullptr;
        if (w->shownInWindow() && !ctx.removalPending(*w)) collect(collect, *w);
    }
    appears.erase(appears.begin(), appears.begin() + static_cast<std::ptrdiff_t>(n));
    // Starting runs setters (user code): removals wait for this scope, so every widget collected
    // stays alive; one a setter hid or removed meanwhile is skipped. A throw drops the rest.
    struct Clear {
        std::vector<Widget*>& v;
        ~Clear() { v.clear(); }
    } clear{appearing};
    for (std::size_t i = 0; i < appearing.size(); ++i) {
        Widget* w = appearing[i];
        if (!w || !w->shownInWindow() || ctx.removalPending(*w)) continue;
        if (auto a = w->style().triggers.appear) startTrigger(*w, std::move(a), false);
    }
}

void AnimatorCore::settleExits() {
    if (exits.empty()) return;
    Context::DispatchGuard guard(ctx);  // the removals below happen when it ends
    for (std::size_t i = 0; i < exits.size(); ++i) {
        Widget* w = exits[i];
        if (!w) continue;
        WidgetVisual& v = *w->visual_;
        if (v.exiting && find(v.exit.slot, v.exit.generation)) continue;
        exits[i] = nullptr;
        const bool removes = v.exitRemoves;
        v.exiting = v.exitRemoves = false;
        v.exit = {};
        ctx.requestRedraw();  // the ghost goes
        if (removes) w->remove(RemoveMode::Immediate);
    }
    std::erase(exits, nullptr);
}

void AnimatorCore::cancelExit(Widget& w) {
    WidgetVisual* v = w.visual_.get();
    if (!v || !v->exiting) return;
    const AnimOwner o = v->exit;
    v->exiting = v->exitRemoves = false;
    v->exit = {};
    std::replace(exits.begin(), exits.end(), &w, static_cast<Widget*>(nullptr));
    ctx.requestRedraw();
    if (!find(o.slot, o.generation)) return;
    Context::DispatchGuard guard(ctx);
    end(o.slot, AnimationEnd::Stopped, true);
}

std::optional<double> AnimatorCore::nextWork() const {
    if (!due.empty()) return 0.0;
    if (!(timeScale > 0)) return std::nullopt;
    std::optional<double> best;
    for (Widget* w : ticks) {
        if (!w) continue;
        const double sleep = w->visual_->tickSleep;
        if (!(sleep > 0)) return 0.0;
        const double wait = sleep / static_cast<double>(timeScale);
        if (!best || wait < *best) best = wait;
    }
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
        if (in.origin != &target && std::find(in.targets.begin(), in.targets.end(), &target) == in.targets.end())
            continue;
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

namespace {
// Stops h; an exception a host setter throws while reverting is stored for the next update.
void stopDeferring(const std::weak_ptr<detail::AnimatorCore>& core, std::uint32_t slot,
                   std::uint32_t generation) noexcept {
    const auto c = core.lock();
    if (!c) return;
    try {
        c->stop(slot, generation);
    } catch (...) {
        c->deferError(std::current_exception());
    }
}
}  // namespace

ScopedAnimation& ScopedAnimation::operator=(ScopedAnimation&& o) noexcept {
    if (this != &o) {
        AnimationHandle old = std::exchange(handle_, std::exchange(o.handle_, {}));
        stopDeferring(old.core_, old.slot_, old.generation_);
    }
    return *this;
}
ScopedAnimation::~ScopedAnimation() { stopDeferring(handle_.core_, handle_.slot_, handle_.generation_); }

// ---- Widget ticks ----

void Widget::startTicking() {
    Context* c = context();
    if (!c || dying_ || c->tearingDown_) return;
    detail::WidgetVisual& v = visual();
    if (v.ticking) {
        v.tickSleep = 0;  // wakes a sleeper: its next tick's dt includes the time slept
        return;
    }
    v.ticking = true;
    v.tickSleep = v.tickSlept = 0;
    c->animator().core().addTick(*this);
}

float Widget::wakeTicking() {
    if (!visual_ || !visual_->ticking || !(visual_->tickSleep > 0)) return 0;
    const auto slept = static_cast<float>(visual_->tickSlept);
    visual_->tickSleep = visual_->tickSlept = 0;
    return slept;
}

void Widget::sleepTicking(float seconds) {
    if (!visual_ || !visual_->ticking || !(seconds > 0)) return;
    visual_->tickSleep = std::min(static_cast<double>(seconds), detail::AnimatorCore::kMaxStepSeconds);
}

}  // namespace wb
