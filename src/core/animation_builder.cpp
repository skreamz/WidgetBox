#include <algorithm>
#include <cmath>
#include <exception>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "animation_detail.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace {

float cleanTime(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

AnimationKey key(float at, float value, Easing e = {}) { return {.at = at, .value = value, .easing = e}; }

}  // namespace

struct AnimationBuilder::Impl {
    // Track targets: index 0 is the started widget, the others its extra targets.
    std::vector<Widget*> targets;
    // Where the next tracks go: a target index and its stagger offset.
    struct Slot {
        std::uint16_t target = 0;
        float offset = 0;
    };
    std::vector<Slot> current;
    Animation anim;
    float dur = 0.25f;
    Easing easing{Ease::OutCubic};
    float delay = 0;
    float stepStart = 0;
    std::size_t stepFirstTrack = 0;  // anim.tracks before this index belong to earlier steps
    std::function<void(AnimationEnd)> onFinish;
    bool done = false;  // build() or start() ran
    int uncaught = std::uncaught_exceptions();

    // The track of an earlier step for (target, p, custom) that ends last (ties: the later
    // one); null when there is none. Tracks of the current step may overlap the new one, so
    // they are not continued from.
    const AnimationTrack* previous(std::uint16_t target, AnimProperty p, const std::string& custom) const {
        const AnimationTrack* best = nullptr;
        for (std::size_t i = 0; i < stepFirstTrack; ++i) {
            const AnimationTrack& t = anim.tracks[i];
            if (t.target != target || t.property != p || t.custom != custom || t.keys.empty()) continue;
            if (!best || t.start + t.duration >= best->start + best->duration) best = &t;
        }
        return best;
    }

    // Adds a track with `keys` (the first key eased by the builder's easing unless the caller
    // set one) for every current target. A first key that starts from the current value
    // continues from where an earlier track of the same property ends, when there is one.
    void add(AnimProperty p, std::string custom, std::vector<AnimationKey> keys, float duration) {
        if (keys.empty()) return;
        for (const Slot& s : current) {
            AnimationTrack t{.property = p, .custom = custom, .target = s.target,
                             .start = stepStart + delay + s.offset, .duration = duration, .keys = keys};
            if (t.keys.front().fromCurrent) {
                if (const AnimationTrack* prev = previous(s.target, p, custom)) {
                    AnimationKey first = prev->keys.back();
                    first.at = t.keys.front().at;
                    first.easing = t.keys.front().easing;
                    t.keys.front() = first;
                }
            }
            anim.tracks.push_back(std::move(t));
        }
    }
    void fromTo(AnimProperty p, float from, float to) {
        add(p, {}, {key(0, from, easing), key(1, to)}, dur);
    }
    void toValue(AnimProperty p, float to) {
        add(p, {}, {{.at = 0, .fromCurrent = true, .easing = easing}, key(1, to)}, dur);
    }
};

AnimationBuilder animate(Widget& target) {
    auto impl = std::make_unique<AnimationBuilder::Impl>();
    impl->targets.push_back(&target);
    impl->current.push_back({});
    return AnimationBuilder(std::move(impl));
}

AnimationBuilder animate(std::span<Widget* const> targets, float stagger) {
    auto impl = std::make_unique<AnimationBuilder::Impl>();
    const float step = cleanTime(stagger);
    for (Widget* w : targets) {
        if (!w || impl->targets.size() > 0xFFFF) continue;
        const auto index = static_cast<std::uint16_t>(impl->targets.size());
        impl->current.push_back({index, step * static_cast<float>(index)});
        impl->targets.push_back(w);
    }
    return AnimationBuilder(std::move(impl));
}

AnimationBuilder::AnimationBuilder(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AnimationBuilder::AnimationBuilder(AnimationBuilder&& o) noexcept : impl_(std::move(o.impl_)) {}

AnimationBuilder::~AnimationBuilder() {
    if (!impl_ || impl_->done || std::uncaught_exceptions() > impl_->uncaught) return;
    Widget* first = impl_->targets.empty() ? nullptr : impl_->targets.front();
    Context* ctx = first ? first->context() : nullptr;
    if (!ctx) return;  // inert, as start() would be
    // Hold the core: a setter may destroy the Context's widgets, not the Context itself, but the
    // reference must outlive the exception path below.
    const std::shared_ptr<detail::AnimatorCore> core = ctx->animator().core_;
    try {
        start();
    } catch (...) {
        core->deferError(std::current_exception());  // rethrown by the next update()
    }
}

AnimationBuilder& AnimationBuilder::duration(float seconds) {
    if (!impl_) return *this;  // moved from: inert
    impl_->dur = cleanTime(seconds);
    return *this;
}
AnimationBuilder& AnimationBuilder::ease(Easing e) {
    if (!impl_) return *this;  // moved from: inert
    impl_->easing = e;
    return *this;
}
AnimationBuilder& AnimationBuilder::delay(float seconds) {
    if (!impl_) return *this;  // moved from: inert
    impl_->delay = cleanTime(seconds);
    return *this;
}
AnimationBuilder& AnimationBuilder::translate(Vec2 from, Vec2 to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::TranslateX, from.x, to.x);
    impl_->fromTo(AnimProperty::TranslateY, from.y, to.y);
    return *this;
}
AnimationBuilder& AnimationBuilder::translateTo(Vec2 to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->toValue(AnimProperty::TranslateX, to.x);
    impl_->toValue(AnimProperty::TranslateY, to.y);
    return *this;
}

namespace {
bool horizontal(Edge e) { return e == Edge::Left || e == Edge::Right; }
float edgeSign(Edge e) { return e == Edge::Left || e == Edge::Top ? -1.f : 1.f; }
}  // namespace

AnimationBuilder& AnimationBuilder::slideFrom(Edge edge) {
    if (!impl_) return *this;  // moved from: inert
    const AnimProperty p = horizontal(edge) ? AnimProperty::TranslateX : AnimProperty::TranslateY;
    AnimationKey from = key(0, edgeSign(edge), impl_->easing);
    from.ofSize = true;
    impl_->add(p, {}, {from, key(1, 0)}, impl_->dur);
    return *this;
}
AnimationBuilder& AnimationBuilder::slideFrom(Edge edge, float distance) {
    if (!impl_) return *this;  // moved from: inert
    const AnimProperty p = horizontal(edge) ? AnimProperty::TranslateX : AnimProperty::TranslateY;
    impl_->fromTo(p, edgeSign(edge) * distance, 0);
    return *this;
}
AnimationBuilder& AnimationBuilder::slideTo(Edge edge) {
    if (!impl_) return *this;  // moved from: inert
    const AnimProperty p = horizontal(edge) ? AnimProperty::TranslateX : AnimProperty::TranslateY;
    AnimationKey to = key(1, edgeSign(edge));
    to.ofSize = true;
    impl_->add(p, {}, {{.at = 0, .fromCurrent = true, .easing = impl_->easing}, to}, impl_->dur);
    return *this;
}
AnimationBuilder& AnimationBuilder::fade(float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::Opacity, from, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::fadeTo(float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->toValue(AnimProperty::Opacity, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::scale(float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::ScaleX, from, to);
    impl_->fromTo(AnimProperty::ScaleY, from, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::scaleTo(float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->toValue(AnimProperty::ScaleX, to);
    impl_->toValue(AnimProperty::ScaleY, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::rotate(float fromDegrees, float toDegrees) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::Rotate, fromDegrees, toDegrees);
    return *this;
}
AnimationBuilder& AnimationBuilder::rotateTo(float degrees) {
    if (!impl_) return *this;  // moved from: inert
    impl_->toValue(AnimProperty::Rotate, degrees);
    return *this;
}
AnimationBuilder& AnimationBuilder::origin(Vec2 fraction) {
    if (!impl_) return *this;  // moved from: inert
    impl_->add(AnimProperty::OriginX, {}, {key(0, fraction.x)}, 0);
    impl_->add(AnimProperty::OriginY, {}, {key(0, fraction.y)}, 0);
    return *this;
}

namespace {
bool colorProperty(AnimProperty p) {
    return p == AnimProperty::Background || p == AnimProperty::Foreground || p == AnimProperty::BorderColor ||
           p == AnimProperty::EffectColor || p == AnimProperty::SkinTint;
}
}  // namespace

AnimationBuilder& AnimationBuilder::color(AnimProperty p, Color from, Color to) {
    if (!impl_) return *this;  // moved from: inert
    if (!colorProperty(p)) return *this;
    impl_->add(p, {}, {{.at = 0, .color = from, .easing = impl_->easing}, {.at = 1, .color = to}}, impl_->dur);
    return *this;
}
AnimationBuilder& AnimationBuilder::colorTo(AnimProperty p, Color to) {
    if (!impl_) return *this;  // moved from: inert
    if (!colorProperty(p)) return *this;
    impl_->add(p, {}, {{.at = 0, .fromCurrent = true, .easing = impl_->easing}, {.at = 1, .color = to}}, impl_->dur);
    return *this;
}
AnimationBuilder& AnimationBuilder::radius(float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::Radius, from, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::radiusTo(float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->toValue(AnimProperty::Radius, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::skinTint(Color from, Color to) { return color(AnimProperty::SkinTint, from, to); }
AnimationBuilder& AnimationBuilder::skinFrame(float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::SkinFrame, from, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::effectAmount(float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::EffectAmount, from, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::spreadRadius(float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::SpreadRadius, from, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::deformAmplitude(float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->fromTo(AnimProperty::DeformAmplitude, from, to);
    return *this;
}
AnimationBuilder& AnimationBuilder::shaderParam(int index, float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->add(AnimProperty::ShaderParam, std::to_string(index), {key(0, from, impl_->easing), key(1, to)}, impl_->dur);
    return *this;
}
AnimationBuilder& AnimationBuilder::propertyTo(std::string name, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->add(AnimProperty::Custom, std::move(name), {{.at = 0, .fromCurrent = true, .easing = impl_->easing}, key(1, to)},
               impl_->dur);
    return *this;
}
AnimationBuilder& AnimationBuilder::property(std::string name, float from, float to) {
    if (!impl_) return *this;  // moved from: inert
    impl_->add(AnimProperty::Custom, std::move(name), {key(0, from, impl_->easing), key(1, to)}, impl_->dur);
    return *this;
}
AnimationBuilder& AnimationBuilder::keys(AnimProperty p, std::vector<AnimationKey> ks) {
    if (!impl_) return *this;  // moved from: inert
    impl_->add(p, {}, std::move(ks), impl_->dur);
    return *this;
}
AnimationBuilder& AnimationBuilder::then() {
    if (!impl_) return *this;  // moved from: inert
    impl_->stepStart = impl_->anim.iterationSeconds();
    impl_->stepFirstTrack = impl_->anim.tracks.size();
    impl_->delay = 0;  // a delay offsets tracks within its step only
    return *this;
}
AnimationBuilder& AnimationBuilder::with(Widget& other) {
    if (!impl_) return *this;  // moved from: inert
    auto& ts = impl_->targets;
    auto it = std::find(ts.begin(), ts.end(), &other);
    if (it == ts.end()) {
        if (ts.size() > 0xFFFF) return *this;  // no target index left: the tracks go where they went
        ts.push_back(&other);
        it = ts.end() - 1;
    }
    impl_->current.assign(1, {static_cast<std::uint16_t>(it - ts.begin()), 0});
    return *this;
}
AnimationBuilder& AnimationBuilder::repeat(int count) {
    if (!impl_) return *this;  // moved from: inert
    impl_->anim.repeat = count;
    return *this;
}
AnimationBuilder& AnimationBuilder::yoyo(bool on) {
    if (!impl_) return *this;  // moved from: inert
    impl_->anim.yoyo = on;
    return *this;
}
AnimationBuilder& AnimationBuilder::fill(AnimFill f) {
    if (!impl_) return *this;  // moved from: inert
    impl_->anim.fill = f;
    return *this;
}
AnimationBuilder& AnimationBuilder::startDelay(float seconds) {
    if (!impl_) return *this;  // moved from: inert
    impl_->anim.delay = cleanTime(seconds);
    return *this;
}
AnimationBuilder& AnimationBuilder::onFinish(std::function<void(AnimationEnd)> fn) {
    if (!impl_) return *this;  // moved from: inert
    impl_->onFinish = std::move(fn);
    return *this;
}

Animation AnimationBuilder::build() {
    if (!impl_) return {};
    impl_->done = true;
    return impl_->anim;
}

AnimationHandle AnimationBuilder::start() {
    if (!impl_) return {};
    impl_->done = true;
    Widget* first = impl_->targets.empty() ? nullptr : impl_->targets.front();
    Context* ctx = first ? first->context() : nullptr;
    if (!ctx) return {};
    Animator::StartOptions options;
    options.extraTargets.assign(impl_->targets.begin() + 1, impl_->targets.end());
    options.onFinish = impl_->onFinish;  // every start gets its own copy
    return ctx->animator().start(*first, std::make_shared<const Animation>(impl_->anim), std::move(options));
}

}  // namespace wb
