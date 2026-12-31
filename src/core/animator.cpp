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

// Background, Foreground, BorderColor, Radius, SkinTint, SkinFrame: Widget's style override
// fields 0..5 (by name, so the enumerators' order does not matter).
constexpr std::uint8_t kNoStyleField = 0xFF;
std::uint8_t styleField(AnimProperty p) {
    switch (p) {
    case AnimProperty::Background: return 0;
    case AnimProperty::Foreground: return 1;
    case AnimProperty::BorderColor: return 2;
    case AnimProperty::Radius: return 3;
    case AnimProperty::SkinTint: return detail::kSkinTintField;
    case AnimProperty::SkinFrame: return detail::kSkinFrameField;
    default: return kNoStyleField;
    }
}
bool isStyle(AnimProperty p) { return styleField(p) != kNoStyleField; }

// The effect values: their field of WidgetVisual::effectValues (ShaderParam: param 0's; the
// run's `custom` holds the index), by name.
constexpr std::uint8_t kNoEffectField = 0xFF;
std::uint8_t effectField(AnimProperty p) {
    switch (p) {
    case AnimProperty::EffectAmount: return 0;
    case AnimProperty::SpreadRadius: return 1;
    case AnimProperty::SpreadStrength: return 2;
    case AnimProperty::DeformAmplitude: return 3;
    case AnimProperty::DeformPhase: return 4;
    case AnimProperty::BackdropRadius: return 5;
    case AnimProperty::EffectColor: return detail::kEffectColorField;
    case AnimProperty::ShaderParam: return detail::kShaderParamField;
    default: return kNoEffectField;
    }
}
bool isEffect(AnimProperty p) { return effectField(p) != kNoEffectField; }
std::uint8_t effectField(AnimProperty p, std::uint32_t custom) {
    return static_cast<std::uint8_t>(effectField(p) + (p == AnimProperty::ShaderParam ? custom : 0));
}
bool isColor(AnimProperty p) {
    return (isStyle(p) && p != AnimProperty::Radius && p != AnimProperty::SkinFrame) || p == AnimProperty::EffectColor;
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
    case AnimProperty::SkinFrame: {
        // The held value; the frame clock's frame is not a value (0 then).
        const detail::WidgetVisual* v = detail::AnimatorCore::visualOf(w);
        return v && (v->styleOverrides & (1u << detail::kSkinFrameField)) ? v->overrideSkinFrame : 0.f;
    }
    case AnimProperty::EffectAmount: return w.effects().color ? w.effects().color->amount : 0.f;
    case AnimProperty::SpreadRadius: return w.effects().spread ? w.effects().spread->radius : 0.f;
    case AnimProperty::SpreadStrength: return w.effects().spread ? w.effects().spread->strength : 0.f;
    case AnimProperty::DeformAmplitude: return w.effects().deform ? w.effects().deform->amplitude : 0.f;
    case AnimProperty::DeformPhase: return w.effects().deform ? w.effects().deform->phase : 0.f;
    case AnimProperty::BackdropRadius: return w.effects().backdrop ? w.effects().backdrop->radius : 0.f;
    case AnimProperty::ShaderParam:
        return w.effects().shader && custom < detail::kShaderParams ? w.effects().shader->params[custom] : 0.f;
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
    if (p == AnimProperty::EffectColor) return w.effects().color ? w.effects().color->color : Color{};
    const Style& s = w.style();
    if (p == AnimProperty::SkinTint) return s.skinTint;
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
    if (p == AnimProperty::Radius || p == AnimProperty::SkinFrame) {
        detail::AnimatorCore::setStyleValue(w, styleField(p), {}, v);
        return;
    }
    if (isEffect(p)) {
        detail::AnimatorCore::setEffectValue(w, effectField(p, r.custom), v, {});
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

// Writes a colour property.
void writeColor(Widget& w, AnimProperty p, Color c) {
    if (p == AnimProperty::EffectColor) detail::AnimatorCore::setEffectValue(w, detail::kEffectColorField, 0, c);
    else detail::AnimatorCore::setStyleValue(w, styleField(p), c, 0);
}

// The run's underlying value (Revert, exits): from before its instance started, or from before
// the instances it displaced started.
void restore(Widget& w, const Run& r) {
    if (isEffect(r.property) && !r.hadOverride) {
        detail::AnimatorCore::clearEffectValue(w, effectField(r.property, r.custom));
    } else if (isStyle(r.property) && !r.hadOverride) {
        detail::AnimatorCore::clearStyleValue(w, styleField(r.property));
    } else if (isColor(r.property)) {
        writeColor(w, r.property, r.baseColor);
    } else if (r.baseKnown) {
        write(w, r, r.base);
    }
}

// A fromCurrent key at offset 0 continues from the value at the start; one later returns to the
// underlying value (Run::base).
bool startsKey(const AnimationKey& k) { return !(k.at > 0); }

float keyValue(const AnimationKey& k, const Run& r, const Widget& w) {
    if (k.fromCurrent) return startsKey(k) ? r.before : r.base;
    if (k.ofSize) {
        if (r.property == AnimProperty::TranslateX) return k.value * w.bounds().w;
        if (r.property == AnimProperty::TranslateY) return k.value * w.bounds().h;
    }
    return k.value;
}

Color keyColor(const AnimationKey& k, const Run& r) {
    if (!k.fromCurrent) return k.color;
    return startsKey(k) ? r.beforeColor : r.baseColor;
}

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

// detail::animatorSlotVisits (tests). Single-threaded UI; a plain counter.
std::uint64_t slotVisits = 0;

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

bool AnimatorCore::skinClockRuns(const Widget& w) {
    const WidgetVisual* v = w.visual_.get();
    return v && std::isfinite(v->skinNextFrame) && w.window_ && v->paintedAt == w.window_->paintCount() &&
           w.drawn();
}
void AnimatorCore::setStyleValue(Widget& w, std::uint8_t field, Color c, float r) { w.setStyleOverride(field, c, r); }
void AnimatorCore::clearStyleValue(Widget& w, std::uint8_t field) { w.clearStyleOverride(field); }

bool AnimatorCore::hasEffectValue(const Widget& w, std::uint8_t field) {
    return w.visual_ && field < kEffectFields && (w.visual_->effectAnimated & (1u << field));
}

void AnimatorCore::setEffectValue(Widget& w, std::uint8_t field, float v, Color c) {
    if (field >= kEffectFields) return;
    WidgetVisual& vis = w.visual();
    const std::uint32_t bit = 1u << field;
    if (vis.effectAnimated & bit) {
        if (field == kEffectColorField ? vis.effectColor == c : vis.effectValues[field] == v) return;
    }
    if (field == kEffectColorField) vis.effectColor = c;
    else vis.effectValues[field] = v;
    vis.effectAnimated |= bit;
    if (w.drawn()) w.invalidatePaint();  // effect values never relayout
}

void AnimatorCore::clearEffectValue(Widget& w, std::uint8_t field) {
    if (!hasEffectValue(w, field)) return;
    w.visual_->effectAnimated &= ~(1u << field);
    if (w.drawn()) w.invalidatePaint();
}
void AnimatorCore::deferError(std::exception_ptr e) { ctx.deferError(std::move(e)); }

AnimOwner* AnimatorCore::ownerOf(const Widget& w, const Run& r) {
    WidgetVisual* v = w.visual_.get();
    if (!v) return nullptr;
    if (r.property == AnimProperty::Custom)
        return r.custom < v->hostProperties.size() ? &v->hostProperties[r.custom].owner : nullptr;
    std::size_t i = ownedIndex(r.property);
    if (r.property == AnimProperty::ShaderParam) i += r.custom;  // one owner per param
    return i < kOwnerSlots ? &v->owners[i] : nullptr;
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
        if (w) unlistInstance(*w, slot);
    if (Widget* o = in.origin) unlistInstance(*o, slot);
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
    in.paused = in.fresh = in.orphaned = in.relayoutQueued = in.essential = in.frozen = false;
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
        // A size-relative key read bounds that the coming layout may change: evaluated again
        // after it, before anything paints (the list keeps its capacity).
        if (r.ofSize && !in.relayoutQueued && w->layoutAwaited()) {
            in.relayoutQueued = true;
            relayouts.push_back({slot, generation});
        }
        if (isColor(r.property)) {
            const Color c = sampleColor(tr, u, r);
            if (writable(w)) writeColor(*w, r.property, c);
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
    begin(in.share);
    in.lived = 0;
    in.orphaned = false;
    in.end = AnimationEnd::Completed;
    in.elapsed = 0;
    in.animation = std::move(animation);
    in.onFinish = std::move(options.onFinish);
    in.essential = options.essential;
    in.frozen = false;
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
        in.origin = &target;  // stopAll(target) finds it; listed like a target
        listInstance(target, slot);
    } else {
        in.targets.push_back(&target);
    }
    const std::size_t base = in.targets.size();  // extra target 1
    for (Widget* x : options.extraTargets)
        in.targets.push_back(x && x->context() == &ctx && !x->dying_ ? x : nullptr);
    for (Widget* w : in.targets)
        if (w) listInstance(*w, slot);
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
        run.ofSize = (p == AnimProperty::TranslateX || p == AnimProperty::TranslateY) &&
                     std::any_of(tr.keys.begin(), tr.keys.end(), [](const AnimationKey& k) { return k.ofSize; });
        if (p == AnimProperty::ShaderParam || p == AnimProperty::Custom) {
            const std::optional<std::uint32_t> i =
                p == AnimProperty::Custom ? findHostProperty(w, tr.custom) : shaderParamIndex(tr.custom);
            if (!i) return;  // no such property, or not "0" to "15": the track is dropped
            run.custom = *i;
        }
        // It starts from where the one that drives the property is by now (setters: user code).
        if (rest() > 0) {
            if (const AnimOwner* o = ownerOf(w, run); o && !sameOwner(*o, slot, in.generation)) catchUp(*o);
            if (!alive() || !in.targets[index]) return;
        }
        if (p == AnimProperty::Custom) {
            // The getter is user code: called only when a key or a revert needs the value.
            const bool needed = a.fill == AnimFill::Revert || startingExit ||
                                std::any_of(tr.keys.begin(), tr.keys.end(), [](const AnimationKey& k) { return k.fromCurrent; });
            run.baseKnown = needed;
            if (needed) {
                run.before = read(w, p, run.custom);
                if (!alive() || !in.targets[index]) return;
            }
        } else if (isColor(p)) {
            run.beforeColor = readColor(w, p);
        } else {
            run.before = read(w, p, run.custom);
        }
        run.base = run.before;
        run.baseColor = run.beforeColor;
        if (isStyle(p)) run.hadOverride = w.hasStyleOverride(styleField(p));
        if (isEffect(p)) run.hadOverride = hasEffectValue(w, effectField(p, run.custom));
        // The newest instance wins the property: a running instance that drove it drops its
        // run here and passes on its underlying value.
        w.visual();  // the owner slots live in the visual block
        AnimOwner* own = ownerOf(w, run);
        if (!own) return;
        const AnimOwner o = *own;
        Instance* old = o.generation != 0 && !sameOwner(o, slot, in.generation) ? find(o.slot, o.generation) : nullptr;
        if (old) {
            bool left = false;
            for (Run& r : old->runs) {
                // custom: the host property (Custom), the param (ShaderParam), else 0.
                if (r.live && r.property == p && old->targets[r.target] == &w && r.custom == run.custom) {
                    r.live = false;
                    if (r.baseKnown) {
                        run.base = r.base;
                        run.baseColor = r.baseColor;
                        run.hadOverride = r.hadOverride;
                        run.baseKnown = true;
                    }
                }
                left |= r.live;
            }
            in.runs.push_back(run);  // reserved by an earlier start, or grows once
            *own = {slot, in.generation};
            if (!left) end(o.slot, AnimationEnd::Stopped, false);
            return;
        }
        in.runs.push_back(run);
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
        // Reduced motion: an endless instance holds the first values it just applied (a finite
        // one, and an exit, end in the next update's step, calling back there).
        if (alive() && !startingExit && ctx.reducedMotion() && reducible(in) && !std::isfinite(total(in)))
            in.frozen = true;
    }
    bury();  // displaced instances' callables, now that this one is complete
    return handle;
}

double AnimatorCore::beginTime() const { return ctx.time() + (ahead && !ctx.draining_ ? rest() : 0); }

void AnimatorCore::advance(std::uint32_t slot, double seconds, bool& animating) {
    Instance& in = *slots[slot];
    in.elapsed += seconds;
    if (in.elapsed >= in.delay) {  // delayed instances hold their first values
        if (!evaluate(slot, false)) return;
        // Only what is drawn needs a redraw: an instance on hidden widgets (or under a
        // transform that draws nothing) advances quietly.
        if (!animating && drawsAny(in)) animating = true;
    }
    // An exit ends by kMaxExitSeconds of animation time (an endless one included).
    if (in.state == State::Running &&
        (in.elapsed >= total(in) || (in.exit && in.elapsed >= static_cast<double>(Animator::kMaxExitSeconds))))
        end(slot, AnimationEnd::Completed, in.animation->fill == AnimFill::Revert);
}

void AnimatorCore::catchUp(const AnimOwner& o) {
    const std::uint32_t slot = o.slot;
    Instance* in = o.generation != 0 ? find(slot, o.generation) : nullptr;
    if (!in) return;
    keepRest(*in);
    const double seconds = std::min(std::exchange(in->lived, 0), kMaxStepSeconds);
    if (!(seconds > 0)) return;
    bool animating = false;
    advance(slot, seconds, animating);
    if (animating) ctx.requestRedraw();
}

void AnimatorCore::keepRest(Instance& in) {
    if (in.state != State::Running || in.paused || in.frozen) return;
    in.lived += std::min(takeRest(in.share) * static_cast<double>(timeScale) * ownerScale(in), kMaxStepSeconds);
}

void AnimatorCore::keepRest(Widget& w) {
    WidgetVisual& v = *w.visual_;
    const double scale = static_cast<double>(timeScale) * static_cast<double>(w.subtreeTimeScale());
    const double seconds = std::min(takeRest(v.tickShare) * scale, kMaxStepSeconds);
    v.tickSlept += seconds;
    if (v.tickSleep > 0 && !((v.tickSleep -= seconds) > kWakeSlack)) v.tickSleep = 0;
}

void AnimatorCore::hold(const Widget* root, bool on) {
    if (on && !(timeScale > 0)) return;
    const auto moves = [root](const Widget* w) {
        return w && w->subtreeTimeScale() > 0 && (!root || w == root || root->isAncestorOf(*w));
    };
    for (Widget* w : ticks) {
        if (!moves(w) || !w->visual_->ownTick) continue;
        if (on) {
            keepRest(*w);
            w->visual_->tickHeld = true;
        } else {
            begin(w->visual_->tickShare);
        }
    }
    for (const auto& in : slots) {
        if (in->state != State::Running || !moves(ownerWidget(*in))) continue;
        if (on) keepRest(*in);
        else begin(in->share);
    }
}

void AnimatorCore::step(double dt) {
    ++stats.updates;
    // Animation time: dt * timeScale, times each widget's subtree scale (Widget::setTimeScale)
    // for its ticks and for the instances that belong to it.
    const double real = cleanTime(dt), frame = std::min(real, kFrameSeconds);
    auto scaled = [scale = static_cast<double>(timeScale)](double seconds, double subtree) {
        return std::min(seconds * scale * subtree, kMaxStepSeconds);
    };
    // Real seconds of dt still to come for what has `share` of the round: one frame at least.
    auto left = [&](const RoundShare& share) {
        return share.round == round ? std::max(real - share.given, frame) : real;
    };
    Context::DispatchGuard guard(ctx);
    bool animating = false;
    for (auto& in : slots) in->fresh = false;  // what the previous step started joins now
    {
        struct Reset {
            AnimatorCore& core;
            ~Reset() { core.stepping = false; }
        } reset{*this};
        stepping = true;
        // Widget ticks, over the list as it was when the step began. A widget a tick adds to the
        // list (startTicking, startEffectTick) is appended past nTicks and first ticks at the next
        // update; one already in the list (asleep, or ticking an effect) that a tick starts or
        // wakes ticks in this step if its entry comes later. Skins run on the frame clock
        // (Context::time()), so their part runs whatever the time scale; the rest only when
        // animation time passes.
        const double now = ctx.time();
        const std::size_t nTicks = ticks.size();
        for (std::size_t i = 0; i < nTicks; ++i) {
            Widget* w = ticks[i];
            if (!w) continue;
            WidgetVisual& v = *w->visual_;
            const auto subtree = static_cast<double>(w->subtreeTimeScale());
            const bool moves = scaled(real, subtree) > 0;
            // The visual tick. A time-driven effect: a redraw while it stays time-driven, drawn,
            // and painted since the last step (past the ink and clip cull; paintTree starts it
            // again otherwise). An animated skin: a redraw once time() reaches its next frame
            // change, while it is drawn and was painted in its window's last paint.
            if (v.effectTick) {
                const bool skin = skinClockRuns(*w);
                if (skin && now >= v.skinNextFrame) animating = true;
                bool fx;
                if (moves) {
                    fx = v.effectPainted && w->effectsTimeDriven() && w->drawn();
                    if (fx) animating = true;
                    v.effectPainted = false;
                } else {
                    fx = w->effectsTimeDriven();  // no animation time: kept, no redraw
                }
                if (!fx && !skin) v.effectTick = false;
            }
            const bool held = std::exchange(v.tickHeld, false) && v.tickSlept > 0;
            if (v.ownTick && (moves || held)) {
                const double wFrame = scaled(frame, subtree), passed = scaled(left(v.tickShare), subtree);
                v.tickSlept += passed;
                // Of what comes late for a rest that was taken, the new course has no more than a frame.
                if (v.tickShare.round == round) v.tickTaken += passed - wFrame;
                begin(v.tickShare);  // it has had this update
                bool awake = true;
                if (v.tickSleep > 0) {
                    v.tickSleep -= passed;
                    // Asleep: no tick, no redraw. A float wake time rounds within kWakeSlack.
                    if (v.tickSleep > kWakeSlack)
                        awake = false;
                    else
                        v.tickSleep = 0;
                }
                if (awake) {
                    // Asked before the tick: one that shows its widget asks for the redraw itself.
                    if (w->ticksWhenHidden() || w->drawn()) animating = true;
                    // The tick has all of the time; dueOf leaves out what takeRest gave ahead.
                    struct Shares {
                        WidgetVisual& v;
                        ~Shares() {
                            v.tickDt = 0;
                            v.tickFresh = v.tickDue = 1;
                            v.tickGiven = false;
                        }
                    } shares{v};
                    v.tickDt = std::min(v.tickSlept, AnimatorCore::kMaxStepSeconds);
                    v.tickFresh = wFrame / v.tickSlept;
                    if (v.tickTaken > 0) v.tickDue = std::max(0.0, 1 - v.tickTaken / v.tickSlept);
                    v.tickSlept = v.tickTaken = 0;
                    const bool more = w->tick(static_cast<float>(v.tickDt));
                    if (!more && ticks[i] == w) {
                        v.ownTick = false;
                        v.tickSleep = v.tickSlept = v.tickTaken = 0;
                    }
                }
            }
            if (!v.ownTick && !v.effectTick && ticks[i] == w) {
                ticks[i] = nullptr;
                ++tickHoles;
                v.ticking = false;
            }
        }
        if (ctx.reducedMotion()) reduceMotion(animating);
        // Instances. Slots added meanwhile are fresh.
        const std::size_t nSlots = slots.size();
        for (std::size_t i = 0; i < nSlots; ++i) {
            const auto slot = static_cast<std::uint32_t>(i);
            Instance& in = *slots[i];
            if (in.state != State::Running || in.fresh || in.frozen) continue;
            const double seconds = std::exchange(in.lived, 0) + (in.paused ? 0 : scaled(left(in.share), ownerScale(in)));
            begin(in.share);  // it has had this update, whatever its setters and later callbacks do
            if (!(seconds > 0)) continue;  // paused, or its subtree is frozen
            advance(slot, std::min(seconds, kMaxStepSeconds), animating);
        }
    }
    compactTicks();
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
    owed = 0;  // the styles are next, with a dt of their own
}

bool AnimatorCore::reducible(const Instance& in) const {
    return in.state == State::Running && !in.essential && !in.frozen && !in.paused;
}

void AnimatorCore::reduceMotion(bool& animating) {
    // Instances started meanwhile (by a setter or a host getter) are fresh: the next step.
    const std::size_t n = slots.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto slot = static_cast<std::uint32_t>(i);
        Instance& in = *slots[i];
        if (in.fresh || !reducible(in)) continue;
        if (in.exit || std::isfinite(total(in))) {
            // As finish(): the final values (a Revert fill, and an exit, restore instead).
            const bool revert = in.exit || in.animation->fill == AnimFill::Revert;
            if (!revert && !evaluate(slot, true)) continue;
            if (!animating && drawsAny(in)) animating = true;
            end(slot, AnimationEnd::Completed, revert);
        } else {
            // Endless: back to its first values (those it showed when it started), and held.
            const bool moved = in.elapsed != 0;
            in.elapsed = in.lived = 0;
            in.frozen = true;
            if (moved && evaluate(slot, false) && !animating && drawsAny(in)) animating = true;
        }
    }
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
        // Nulled at its index (the step, or the next addTick, compacts).
        if (v->tickIndex < ticks.size() && ticks[v->tickIndex] == &w) {
            ticks[v->tickIndex] = nullptr;
            ++tickHoles;
        }
        v->ticking = v->ownTick = v->effectTick = false;
        v->tickSleep = v->tickSlept = v->tickTaken = 0;
    }
    // Only the instances that list w. None is freed below while w is still among its targets,
    // origin or trigger, so w's own list does not change during the walk.
    for (std::size_t k = 0; k < v->instances.size(); ++k) {
        ++slotVisits;
        const std::uint32_t s = v->instances[k];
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
            freeSlot(s);
    }
    v->instances.clear();
}

void AnimatorCore::addTick(Widget& w) {
    // Holes left by destroyed or finished tickers are compacted before the list grows past
    // twice its live entries (not while the step walks it), so it never grows without bound.
    if (!stepping && tickHoles > 0 && tickHoles * 2 >= ticks.size()) compactTicks();
    w.visual_->tickIndex = static_cast<std::uint32_t>(ticks.size());
    ticks.push_back(&w);
}

void AnimatorCore::compactTicks() {
    if (tickHoles == 0) return;
    std::size_t n = 0;
    for (Widget* w : ticks) {
        if (!w) continue;
        w->visual_->tickIndex = static_cast<std::uint32_t>(n);
        ticks[n++] = w;
    }
    ticks.resize(n);
    tickHoles = 0;
}

void AnimatorCore::listInstance(Widget& w, std::uint32_t slot) { w.visual().instances.push_back(slot); }

void AnimatorCore::unlistInstance(Widget& w, std::uint32_t slot) {
    if (!w.visual_) return;
    auto& list = w.visual_->instances;
    // Most recent first: an instance that ends soon after its start is near the back.
    for (std::size_t k = list.size(); k-- > 0;) {
        if (list[k] != slot) continue;
        list[k] = list.back();
        list.pop_back();
        return;
    }
}

bool AnimatorCore::drawsAny(const Instance& in) const {
    // One check per distinct target (usually one).
    const Widget* last = nullptr;
    for (const Run& r : in.runs) {
        if (!r.live) continue;
        const Widget* w = in.targets[r.target];
        if (!w || w == last) continue;
        // Its own transform is left out: the instance may be driving it out of scale 0 (a
        // pop-in from nothing, a hold at 0); a hidden or scaled-away ancestor still counts.
        if (w->drawn(false)) return true;
        last = w;
    }
    return false;
}

// ---- Triggers ----

AnimOwner AnimatorCore::startTrigger(Widget& w, std::shared_ptr<const Animation> animation, bool exit) {
    AnimationHandle h;
    {
        struct Reset {
            bool& f;
            bool was;
            ~Reset() { f = was; }
        } reset{startingExit, startingExit};
        startingExit = exit;  // a host getter reads the value its revert restores
        h = start(w, std::move(animation), {});
    }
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
            if (!w) continue;
            // A left enter's loop stops (after the leave queued before it took what it animates).
            if (t.stop) stopEnter(*w, a.get());
            // A hidden widget or a ghost plays no enter or leave.
            else if (w->shownInWindow() && !ctx.removalPending(*w)) startTrigger(*w, std::move(a), false);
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
    // w's own instances, from the back: an instance ended below leaves the list (its place
    // taken by the last entry, already visited), and the replacements it starts are appended
    // after the cursor, so each entry present at the start is visited once at most.
    for (std::size_t k = v->instances.size(); k-- > 0 && writable(&w);) {
        if (k >= v->instances.size()) {
            k = v->instances.size();
            continue;
        }
        ++slotVisits;
        const std::uint32_t s = v->instances[k];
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
        const std::uint32_t slot = s;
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
        if (removes) w->remove(Transition::Immediate);
    }
    std::erase(exits, nullptr);
}

float AnimatorCore::exitProgress(const Widget& w) const {
    const WidgetVisual* v = w.visual_.get();
    if (!v || !v->exiting) return 0.f;
    const Instance* in = find(v->exit.slot, v->exit.generation);
    if (!in) return 1.f;
    const double length = std::min(total(*in), static_cast<double>(Animator::kMaxExitSeconds));
    if (!(length > 0)) return 1.f;
    return static_cast<float>(std::clamp(in->elapsed / length, 0.0, 1.0));
}

bool overlayExit(const Widget& w) {
    if (!w.style().triggers.disappear) return false;
    // The widget's own code style patches apply over the theme: one that sets on-disappear (to
    // the animation the style now has, as it is not null) is the widget's own.
    if (const WidgetVisual* v = AnimatorCore::visualOf(w)) {
        const WidgetStates st = w.state();
        for (const CodeStylePatch& e : v->patches)
            if (e.slot == 0 && st.hasAll(e.states) && e.patch.onDisappear) return true;
    }
    // Else the theme's winning rule decides: it must name the type or a tag, not every widget.
    return disappearNamesWidget(w.theme(), w.typeName(), w.tag(), w.state());
}

bool AnimatorCore::mayMove(const Widget& w) const {
    if (!(timeScale > 0)) return false;
    for (const auto& p : slots) {
        const Instance& in = *p;
        if (in.state != State::Running || in.paused || in.frozen || !(ownerScale(in) > 0)) continue;
        for (const Run& r : in.runs) {
            const Widget* const t = in.targets[r.target];
            if (!r.live || !t || in.elapsed < in.delay + static_cast<double>(r.offset)) continue;
            switch (r.property) {
            case AnimProperty::TranslateX:
            case AnimProperty::TranslateY:
            case AnimProperty::ScaleX:
            case AnimProperty::ScaleY:
            case AnimProperty::Rotate:
            case AnimProperty::OriginX:
            case AnimProperty::OriginY:
                if (t == &w || t->isAncestorOf(w)) return true;
                break;
            case AnimProperty::Custom:
                if (t->window() == w.window() && std::isfinite(total(in))) return true;
                break;
            default: break;
            }
        }
    }
    return false;
}

bool mayMove(const Widget& w) {
    const Context* c = w.context();
    return c && c->animator().core().mayMove(w);
}

// How far w's exit has played, 0 to 1, against its length capped by kMaxExitSeconds (a Dialog's
// scrim fades by it). 0 when w is not exiting (or not in a Context), 1 once its instance ended.
float exitProgress(const Widget& w) {
    const Context* c = w.context();
    return c ? c->animator().core().exitProgress(w) : 0.f;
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

const Widget* AnimatorCore::ownerWidget(const Instance& in) {
    const Widget* w = in.origin;
    for (std::size_t i = 0; !w && i < in.targets.size(); ++i) w = in.targets[i];
    return w;
}

double AnimatorCore::ownerScale(const Instance& in) {
    const Widget* w = ownerWidget(in);
    return w ? static_cast<double>(w->subtreeTimeScale()) : 1.0;
}

std::optional<double> AnimatorCore::nextWork() const {
    if (!due.empty()) return 0.0;
    std::optional<double> best;
    // Animated skins, on the frame clock whatever the time scale: the earliest next frame change.
    const double now = ctx.time();
    for (Widget* w : ticks) {
        if (!w || !w->visual_->effectTick || !skinClockRuns(*w)) continue;
        const double wait = std::max(0.0, w->visual_->skinNextFrame - now);
        if (!best || wait < *best) best = wait;
    }
    // Reduced motion finishes or freezes instances whatever the time scale.
    if (ctx.reducedMotion())
        for (const auto& p : slots)
            if (reducible(*p)) return 0.0;
    if (!(timeScale > 0)) return best;
    for (Widget* w : ticks) {
        if (!w) continue;
        // A frozen subtree (Widget::setTimeScale(0)) has no animation work.
        const double scale = static_cast<double>(timeScale) * static_cast<double>(w->subtreeTimeScale());
        if (!(scale > 0)) continue;
        const WidgetVisual& v = *w->visual_;
        if (v.effectTick && w->effectsTimeDriven()) return 0.0;
        if (!v.ownTick || (!w->ticksWhenHidden() && !w->drawn())) continue;
        const double sleep = v.tickSleep;
        if (!(sleep > 0)) return 0.0;
        const double wait = sleep / scale;
        if (!best || wait < *best) best = wait;
    }
    for (const auto& p : slots) {
        const Instance& in = *p;
        if (in.state != State::Running || in.paused || in.frozen) continue;
        const double scale = static_cast<double>(timeScale) * ownerScale(in);
        if (!(scale > 0)) continue;
        double until;  // animation seconds until this instance next needs an update
        if (in.elapsed < in.delay) {
            until = in.delay - in.elapsed;
        } else if (drawsAny(in)) {
            return 0.0;
        } else {
            // Nothing of it is drawn: it needs an update only to end (its callback, an exit's
            // removal); an endless one on hidden widgets lets the app sleep.
            double end = total(in);
            if (in.exit) end = std::min(end, static_cast<double>(Animator::kMaxExitSeconds));
            if (!std::isfinite(end)) continue;
            until = std::max(end - in.elapsed, 0.0);
        }
        const double wait = until / scale;
        if (!best || wait < *best) best = wait;
    }
    return best;
}

void AnimatorCore::stopAll(Widget& target) {
    if (!target.visual_ || target.visual_->instances.empty()) return;
    Context::DispatchGuard guard(ctx);
    // The instances that list target, from the back (see restart). Ending one keeps it listed
    // while its callback is due; one already ended is skipped.
    auto& list = target.visual_->instances;
    std::exception_ptr error;  // the first a setter throws, once all have ended
    for (std::size_t k = list.size(); k-- > 0;) {
        if (k >= list.size()) {
            k = list.size();
            continue;
        }
        ++slotVisits;
        const std::uint32_t s = list[k];
        if (slots[s]->state != State::Running) continue;
        try {
            stop(s, slots[s]->generation);
        } catch (...) {
            if (!error) error = std::current_exception();
        }
    }
    if (error) std::rethrow_exception(error);
}

void AnimatorCore::stopEnter(Widget& w, const Animation* animation) {
    WidgetVisual* v = w.visual_.get();
    if (!v || v->triggerInstances == 0 || !animation || !writable(&w)) return;
    for (std::size_t k = v->instances.size(); k-- > 0 && writable(&w);) {
        if (k >= v->instances.size()) {
            k = v->instances.size();
            continue;
        }
        ++slotVisits;
        const std::uint32_t s = v->instances[k];
        Instance& in = *slots[s];
        if (in.state != State::Running || in.trigger != &w || in.exit || in.repeat == 0 ||
            in.animation.get() != animation)
            continue;
        end(s, AnimationEnd::Stopped, true);
    }
}

void AnimatorCore::runRelayouts() {
    if (relayouts.empty()) return;
    Context::DispatchGuard guard(ctx);  // setters are user code
    // Entries queued meanwhile (a setter that relayouts) wait for the next update; after a
    // throw the rest stay queued.
    const std::size_t n = relayouts.size();
    std::size_t i = 0;
    try {
        for (; i < n; ++i) {
            const AnimOwner o = relayouts[i];
            Instance* in = find(o.slot, o.generation);
            if (!in || !in->relayoutQueued) continue;
            in->relayoutQueued = false;
            evaluate(o.slot, false);
        }
    } catch (...) {
        relayouts.erase(relayouts.begin(), relayouts.begin() + static_cast<std::ptrdiff_t>(i + 1));
        throw;
    }
    relayouts.erase(relayouts.begin(), relayouts.begin() + static_cast<std::ptrdiff_t>(n));
}

std::size_t AnimatorCore::runningCount() const {
    return static_cast<std::size_t>(std::count_if(
        slots.begin(), slots.end(), [](const auto& p) { return p->state == State::Running; }));
}

void AnimatorCore::pause(std::uint32_t slot, std::uint32_t generation, bool on) {
    Instance* in = find(slot, generation);
    if (!in || in->paused == on) return;
    if (on) keepRest(*in);
    else begin(in->share);
    in->paused = on;
}

void AnimatorCore::stop(std::uint32_t slot, std::uint32_t generation, bool late) {
    if (!find(slot, generation)) return;
    Context::DispatchGuard guard(ctx);
    std::exception_ptr error;
    try {
        if (late) catchUp({slot, generation});
    } catch (...) {
        error = std::current_exception();  // a setter's: it ends all the same
    }
    if (const Instance* in = find(slot, generation)) end(slot, AnimationEnd::Stopped, in->animation->fill == AnimFill::Revert);
    if (error) std::rethrow_exception(error);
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
    in->lived = 0;
    begin(in->share);
    Context::DispatchGuard guard(ctx);
    evaluate(slot, false);
}

std::uint64_t animatorSlotVisits() { return slotVisits; }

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
    if (!std::isfinite(s) || s < 0) return;
    const float before = core_->timeScale;
    if (s == 0) core_->hold(nullptr, true);  // nothing moves when it was 0 already
    core_->timeScale = s;
    if (before == 0) core_->hold(nullptr, false);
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
    return in ? static_cast<float>(in->lived > 0 ? std::min(in->elapsed + in->lived, c->total(*in)) : in->elapsed) : 0.f;
}
void AnimationHandle::seek(float seconds) {
    if (const auto c = core_.lock()) c->seek(slot_, generation_, seconds);
}

namespace {
// Stops it where the last update left it: catching up (AnimationHandle::stop) would call setters
// for an owner that is half destroyed. An exception one throws while reverting is stored for the
// next update.
void stopDeferring(const std::weak_ptr<detail::AnimatorCore>& core, std::uint32_t slot,
                   std::uint32_t generation) noexcept {
    const auto c = core.lock();
    if (!c) return;
    try {
        c->stop(slot, generation, false);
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
    if (v.ownTick) {
        v.tickSleep = 0;  // wakes a sleeper: its next tick's dt includes the time slept
        return;
    }
    detail::AnimatorCore& core = c->animator().core();
    v.ownTick = true;
    v.tickSleep = v.tickSlept = v.tickTaken = 0;
    core.begin(v.tickShare);
    if (!v.ticking) {
        v.ticking = true;
        core.addTick(*this);
    }
}

void Widget::startEffectTick() {
    Context* c = context();
    if (!c || dying_ || c->tearingDown_) return;
    if (visual_ && visual_->effectTick) return;
    // An animated skin's next frame change (paintTree, after the skin paint helpers ran) needs
    // no redraw now: the step asks for one at that time.
    const bool fx = effectsTimeDriven();
    const bool skin = visual_ && std::isfinite(visual_->skinNextFrame);
    if ((!fx && !skin) || !drawn()) return;
    detail::WidgetVisual& v = visual();
    v.effectTick = true;
    v.effectPainted = true;  // the next step requests a redraw, which paints it (or not)
    if (!v.ticking) {
        v.ticking = true;
        c->animator().core().addTick(*this);
    }
    if (fx) c->requestRedraw();
}

Widget& Widget::onTick(std::function<bool(float dt)> fn) {
    if (!fn) {
        if (visual_) {
            visual_->tickFn.reset();
            visual_->tickFnPending = false;
        }
        return *this;  // the next tick finds no handler and stops (a subclass's own tick runs on)
    }
    if (dying_) return *this;
    detail::WidgetVisual& v = visual();
    v.tickFn = std::make_shared<std::function<bool(float)>>(std::move(fn));
    const Context* c = context();
    v.tickFnPending = c == nullptr;
    v.tickFnSet = c ? c->animator().core().round : 0;
    startTicking();  // nothing outside a window: setWindow starts it then
    return *this;
}

bool Widget::tick(float dt) {
    if (!visual_ || !visual_->tickFn) return false;
    const auto fn = visual_->tickFn;  // alive while it runs, whatever it does to the handler
    // Set in this update on a widget that ticked already: it was not there for the rest of the time
    // (frozen since, for none of it: its first call comes after the thaw).
    if (const Context* c = context(); c && visual_->tickFnSet == c->animator().core().round && visual_->tickFresh != 1) {
        if (visual_->tickFresh == 0) return true;
        dt = static_cast<float>(static_cast<double>(dt) * visual_->tickFresh);
    }
    if ((*fn)(dt)) return true;
    // Done: removed, unless it set another handler (onTick from inside it), which ticks on.
    if (visual_->tickFn == fn) {
        visual_->tickFn.reset();
        return false;
    }
    return visual_->tickFn != nullptr;
}

bool Widget::hasTickHandler() const { return visual_ && visual_->tickFn; }

float Widget::takeRest() {
    const Context* c = context();
    if (!c || !visual_ || !visual_->ownTick) return 0;
    detail::WidgetVisual& v = *visual_;
    if (v.tickDt > 0) {  // from inside its own tick
        const double left = v.tickGiven ? 0 : (v.tickDue - v.tickFresh) * v.tickDt;
        v.tickDue = std::min(v.tickDue, v.tickFresh);
        return left > 0 ? static_cast<float>(left) : 0.f;
    }
    c->animator().core().keepRest(*this);
    const double past = v.tickSlept - v.tickTaken;  // with what it slept in earlier updates
    v.tickTaken = v.tickSlept;
    v.tickSleep = 0;
    return static_cast<float>(std::min(past, detail::AnimatorCore::kMaxStepSeconds));
}

float Widget::dueOf(float dt) {
    if (!visual_) return dt;
    visual_->tickGiven = visual_->tickDt > 0;
    return visual_->tickDue == 1 ? dt : static_cast<float>(static_cast<double>(dt) * visual_->tickDue);
}

double Widget::beginTime() const {
    const Context* c = context();
    return c ? c->animator().core().beginTime() : 0.0;
}

bool Widget::isTicking() const { return visual_ && visual_->ticking; }

namespace {
// A time scale as stored and multiplied: NaN, negative and infinite count as 0, and a product
// too large for a float is FLT_MAX.
float cleanScale(float s) { return std::isfinite(s) && s > 0 ? s : 0.f; }
float clampProduct(float p) { return std::isfinite(p) ? p : std::numeric_limits<float>::max(); }
}  // namespace

Widget& Widget::setTimeScale(float s) {
    const float clean = cleanScale(s);
    if (clean == timeScale_) return *this;
    Context* const c = context();
    const bool holds = clean == 0, releases = timeScale_ == 0;
    if (c && holds) {
        c->animator().core().hold(this, true);
        holdStyles(true);
    }
    timeScale_ = clean;
    invalidateTimeScale();
    if (c && releases) {
        c->animator().core().hold(this, false);
        holdStyles(false);
    }
    if (c) c->requestRedraw();  // a thawed subtree runs in the next update
    return *this;
}

float Widget::subtreeTimeScale() const {
    if (timeScaleStale_) {
        const float above = parent_ ? parent_->subtreeTimeScale() : 1.f;
        subtreeTimeScale_ = clampProduct(above * timeScale_);
        timeScaleStale_ = false;
    }
    return subtreeTimeScale_;
}

void Widget::invalidateTimeScale() {
    if (timeScaleStale_) return;  // its descendants are stale already
    timeScaleStale_ = true;
    for (auto& c : children_) c->invalidateTimeScale();
}

float Widget::effectiveTimeScale() const {
    const Context* c = context();
    const float global = c ? c->animator().timeScale() : 1.f;
    return clampProduct(subtreeTimeScale() * global);
}

float Widget::wakeTicking() {
    if (!visual_ || !visual_->ownTick || !(visual_->tickSleep > 0)) return 0;
    const auto slept = static_cast<float>(visual_->tickSlept);
    visual_->tickSleep = visual_->tickSlept = visual_->tickTaken = 0;
    return slept;
}

void Widget::sleepTicking(float seconds) {
    if (!visual_ || !visual_->ownTick || !(seconds > 0)) return;
    visual_->tickSleep = std::min(static_cast<double>(seconds), detail::AnimatorCore::kMaxStepSeconds);
}

}  // namespace wb
