#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <type_traits>
#include <variant>

#include "animation_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace detail {
void WidgetVisualDeleter::operator()(WidgetVisual* v) const noexcept { delete v; }
namespace {
// Relaxed: a count for tests, and Contexts may live on different threads.
std::atomic<std::uint64_t> inversions{0};
}  // namespace

std::optional<Affine2> invertCounted(const Affine2& m) {
    inversions.fetch_add(1, std::memory_order_relaxed);
    return m.inverted();
}

std::uint64_t transformInversions() { return inversions.load(std::memory_order_relaxed); }

std::size_t hostPropertyEntries(const Widget& w) {
    const WidgetVisual* v = AnimatorCore::visualOf(w);
    return v ? v->hostProperties.size() : 0;
}

bool chainTransformed(const Widget& w) {
    for (const Widget* x = &w; x; x = x->parent())
        if (!x->renderTransform().isIdentity()) return true;
    return false;
}

bool handleInFrame(Widget& w, const Event& e) {
    return std::visit(
        [&](const auto& ev) -> bool {
            using T = std::decay_t<decltype(ev)>;
            if constexpr (std::is_same_v<T, PointerEvent> || std::is_same_v<T, ScrollEvent>) {
                if (!chainTransformed(w)) return w.handleEvent(e);  // bit-identical
                const std::optional<Vec2> p = w.mapFromWindow(ev.pos);
                if (!p) return false;  // nothing reaches a widget through a singular transform
                T local = ev;
                local.pos = *p;
                return w.handleEvent(Event{local});
            } else {
                return w.handleEvent(e);
            }
        },
        e);
}
}  // namespace detail

namespace {

bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

// The widget's own matrix, or nullopt when it has no transform (the identity).
std::optional<Affine2> ownMatrix(const detail::WidgetVisual* v, Rect bounds) {
    if (!v || v->transform.isIdentity()) return std::nullopt;
    return v->transform.matrix(bounds);
}

}  // namespace

detail::WidgetVisual& Widget::visual() {
    if (!visual_) visual_.reset(new detail::WidgetVisual);
    return *visual_;
}

bool Widget::drawn(bool ownTransform) const {
    if (!window_) return false;
    for (const Widget* w = this; w; w = w->parent_) {
        if (w->dying_) return false;
        const detail::WidgetVisual* v = w->visual_.get();
        if (!w->visible_ && !(v && v->exiting)) return false;
        if (w == this && !ownTransform) continue;
        if (auto own = ownMatrix(v, w->bounds_); own && !own->inverted()) return false;
    }
    return true;
}

void Widget::setInputExcluded(bool on) {
    if (inputExcluded_ == on) return;
    inputExcluded_ = on;
    if (!window_) return;
    if (on) window_->scopesDirty_ = true;
    else window_->scopesMayGain(*this);
    window_->hoverDirty_ = true;  // what is under a resting pointer may change
    // A pointer pressed inside before it was excluded cannot finish its gesture there (a finger
    // held on a popped screen's button must not click it during the exit).
    if (on) {
        window_->dropCapturesIn(*this);
        window_->dropTouchScrollsIn(*this);
    }
}

bool Widget::layoutAwaited() const { return window_ && window_->layoutDirty_; }

void Widget::setRenderTransform(const RenderTransform& t) {
    if (!finite(t.translate) || !finite(t.scale) || !std::isfinite(t.rotate) || !finite(t.origin))
        return;
    if (visual_ ? visual_->transform == t : t == RenderTransform{}) return;
    // A redraw only when it was drawn before or is drawn now (a change that makes the chain
    // singular still erases it).
    const bool was = drawn();
    visual().transform = t;
    if (was || drawn()) invalidatePaint();
    if (window_) window_->hoverDirty_ = true;  // what is under a resting pointer may change
}

RenderTransform Widget::renderTransform() const { return visual_ ? visual_->transform : RenderTransform{}; }

void Widget::setOpacity(float alpha) {
    if (std::isnan(alpha)) return;
    const float a = std::clamp(alpha, 0.f, 1.f);
    if (a == opacity()) return;
    visual().opacity = a;
    if (drawn()) invalidatePaint();  // opacity does not change hit-testing: the hover stays
}

float Widget::opacity() const { return visual_ ? visual_->opacity : 1.f; }

Widget& Widget::setEffects(std::optional<Effects> e) {
    if (e) detail::sanitize(*e);
    if (visual_ ? visual_->effectsOverride == e : !e) return *this;
    visual().effectsOverride = std::move(e);
    if (drawn()) {
        invalidatePaint();
        startEffectTick();
    }
    return *this;
}

const Effects& Widget::effects() const {
    detail::WidgetVisual* v = visual_.get();
    const Effects& resolved = v && v->effectsOverride ? *v->effectsOverride : style().effects;
    if (!v || v->effectAnimated == 0) return resolved;
    // Animated values replace their fields of the slots that are set, then everything is
    // sanitised again (an overshooting easing stays in range). No allocation: Effects is flat.
    Effects& e = v->animatedEffects;
    e = resolved;
    const auto animated = [&](std::size_t field) { return (v->effectAnimated & (1u << field)) != 0; };
    const auto& f = v->effectValues;
    if (e.color) {
        if (animated(0)) e.color->amount = f[0];
        if (animated(detail::kEffectColorField)) e.color->color = v->effectColor;
    }
    if (e.spread) {
        if (animated(1)) e.spread->radius = f[1];
        if (animated(2)) e.spread->strength = f[2];
    }
    if (e.deform) {
        if (animated(3)) e.deform->amplitude = f[3];
        if (animated(4)) e.deform->phase = f[4];
    }
    if (e.backdrop && animated(5)) e.backdrop->radius = f[5];
    if (e.shader)
        for (std::size_t i = 0; i < detail::kShaderParams; ++i)
            if (animated(detail::kShaderParamField + i)) e.shader->params[i] = f[detail::kShaderParamField + i];
    detail::sanitize(e);
    return e;
}

bool Widget::effectsTimeDriven() const { return effects().timeDriven() || partEffectsTimeDriven(); }

bool Widget::partEffectsTimeDriven() const {
    const std::size_t n = styleParts().size();
    for (std::size_t i = 0; i < n; ++i)
        if (partStyle(i).effects.timeDriven()) return true;
    return false;
}

// ---- Code skins ----

Widget& Widget::setSkin(std::string_view part, WidgetStates states, std::optional<PartSkin> s) {
    detail::PartSlot slot = 0;
    if (!part.empty()) {
        const auto names = styleParts();
        const auto it = std::ranges::find(names, part);
        // A slot is a byte: parts past the 255th cannot be skinned (no widget has that many).
        if (it == names.end() || it - names.begin() >= 255) return *this;
        slot = static_cast<detail::PartSlot>(it - names.begin() + 1);
    }
    if (!s && !visual_) return *this;
    auto& entries = visual().skins;
    const auto at = std::ranges::find_if(
        entries, [&](const detail::CodeSkin& e) { return e.slot == slot && e.states == states; });
    if (!s) {
        if (at == entries.end()) return *this;
        entries.erase(at);
    } else if (at != entries.end()) {
        if (at->skin == *s) return *this;
        at->skin = std::move(*s);
    } else {
        entries.push_back({slot, states, std::move(*s)});
    }
    skinsChanged();
    return *this;
}

Widget& Widget::clearSkins() {
    if (!visual_ || visual_->skins.empty()) return *this;
    visual_->skins.clear();
    skinsChanged();
    return *this;
}

// ---- Style patches ----

namespace {
// Whether the patch sets a field a measure() reads (the relayout rule of setStylePatch).
bool setsLayout(const StylePatch& p) {
    return p.padding.has_value() || p.borderWidth.has_value() || p.fontSize.has_value() || p.fontFamily.has_value() ||
           p.fontWeight.has_value() || p.fontItalic.has_value() || p.lineHeight.has_value() ||
           p.letterSpacing.has_value();
}
}  // namespace

Widget& Widget::setStylePatch(std::string_view part, WidgetStates states, std::optional<StylePatch> p) {
    detail::PartSlot slot = 0;
    if (!part.empty()) {
        const auto names = styleParts();
        const auto it = std::ranges::find(names, part);
        // A slot is a byte, as for setSkin.
        if (it == names.end() || it - names.begin() >= 255) return *this;
        slot = static_cast<detail::PartSlot>(it - names.begin() + 1);
    }
    if (!p && !visual_) return *this;
    auto& entries = visual().patches;
    const auto at = std::ranges::find_if(
        entries, [&](const detail::CodeStylePatch& e) { return e.slot == slot && e.states == states; });
    bool layout = false;
    if (!p) {
        if (at == entries.end()) return *this;
        layout = setsLayout(at->patch);
        entries.erase(at);
    } else if (at != entries.end()) {
        layout = setsLayout(at->patch) || setsLayout(*p);
        at->patch = std::move(*p);
    } else {
        layout = setsLayout(*p);
        entries.push_back({slot, states, std::move(*p)});
    }
    stylePatchesChanged(layout);
    return *this;
}

Widget& Widget::clearStylePatches() {
    if (!visual_ || visual_->patches.empty()) return *this;
    const bool layout = std::ranges::any_of(visual_->patches,
                                            [](const detail::CodeStylePatch& e) { return setsLayout(e.patch); });
    visual_->patches.clear();
    stylePatchesChanged(layout);
    return *this;
}

void Widget::stylePatchesChanged(bool layout) {
    skinsChanged();
    if (layout) invalidateLayout();
}

std::uint64_t Widget::codeSkinVersion() const { return visual_ ? visual_->skinVersion : 0; }

void Widget::skinsChanged() {
    ++visual_->skinVersion;  // every caller has the visual block
    // A lazily resolved style picks the entries up when it is first read.
    reresolveSkins();
    if (drawn()) {
        invalidatePaint();  // skins never relayout
        startEffectTick();  // a part's effects may now be time-driven
    }
}

std::uint64_t Widget::nextSerial() {
    // Relaxed: only uniqueness matters, and Contexts may live on different threads.
    static std::atomic<std::uint64_t> counter{1};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

float Widget::effectiveOpacity() const {
    float o = 1;
    for (const Widget* w = this; w; w = w->parent_) o *= w->opacity();
    return o;
}

Affine2 Widget::windowTransform() const {
    Affine2 m{};
    for (const Widget* w = this; w; w = w->parent_)
        if (auto own = ownMatrix(w->visual_.get(), w->bounds_)) m = *own * m;
    return m;
}

// One level at a time, root first, so that a widget is unreachable exactly when one level of its
// chain is singular: the rule paintTree and hit-testing use. An identity chain returns the point
// untouched.
std::optional<Vec2> Widget::mapFromWindow(Vec2 windowPoint) const {
    struct Walk {
        static bool into(const Widget& w, Vec2& p) {
            if (w.parent_ && !into(*w.parent_, p)) return false;
            if (auto own = ownMatrix(w.visual_.get(), w.bounds_)) {
                const std::optional<Affine2> inv = detail::invertCounted(*own);
                if (!inv) return false;
                p = inv->map(p);
            }
            return true;
        }
    };
    Vec2 p = windowPoint;
    if (!Walk::into(*this, p)) return std::nullopt;
    return p;
}

Vec2 Widget::mapToWindow(Vec2 p) const {
    const Affine2 m = windowTransform();
    return m.isIdentity() ? p : m.map(p);
}

bool Widget::visibleAt(Vec2 windowPoint) const {
    if (window_) {
        const Size s = window_->layoutSize();
        if (!Rect{0, 0, s.w, s.h}.contains(windowPoint)) return false;
    }
    // The point goes down the chain root first; each clipping ancestor tests it in its own frame,
    // so a rotated clip is exact (visibleBounds() only has its bounding box).
    struct Walk {
        static bool into(const Widget& w, Vec2& p) {
            if (!w.visible_) return false;
            if (const Widget* up = w.parent_) {
                if (!into(*up, p)) return false;
                if (up->clipsChildren() && !up->childClipRect().contains(p)) return false;
            }
            if (auto own = ownMatrix(w.visual_.get(), w.bounds_)) {
                const std::optional<Affine2> inv = detail::invertCounted(*own);
                if (!inv) return false;
                p = inv->map(p);
            }
            return true;
        }
    };
    Vec2 p = windowPoint;
    return Walk::into(*this, p) && bounds_.contains(p);
}

// visibleBounds() through a transformed chain (widget.cpp keeps the untransformed path): the
// window's rect and each clipping ancestor's childClipRect(), mapped down level by level as
// bounding boxes into this widget's frame.
Rect Widget::visibleBoundsTransformed() const {
    struct Walk {
        // False when w or an ancestor is hidden or a level is singular. clip: nullopt is unbounded.
        static bool clipIn(const Widget& w, std::optional<Rect>& clip) {
            if (!w.visible_) return false;
            if (const Widget* up = w.parent_) {
                if (!clipIn(*up, clip)) return false;
                if (up->clipsChildren())
                    clip = clip ? clip->intersect(up->childClipRect()) : up->childClipRect();
            } else if (w.window_) {
                const Size s = w.window_->layoutSize();
                clip = Rect{0, 0, s.w, s.h};
            }
            if (auto own = ownMatrix(w.visual_.get(), w.bounds_)) {
                const std::optional<Affine2> inv = detail::invertCounted(*own);
                if (!inv) return false;
                if (clip) clip = inv->mapBounds(*clip);
            }
            return true;
        }
    };
    std::optional<Rect> clip;
    if (!Walk::clipIn(*this, clip)) return {bounds_.x, bounds_.y, 0, 0};
    return clip ? bounds_.intersect(*clip) : bounds_;
}

Rect Widget::mapRectToWindow(Rect r) const {
    const Affine2 m = windowTransform();
    return m.isIdentity() ? r : m.mapBounds(r);
}

// ---- Host properties ----

void Widget::setAnimatableProperty(std::string name, std::function<void(float)> set, std::function<float()> get) {
    auto& props = visual().hostProperties;
    auto it = std::find_if(props.begin(), props.end(), [&](const detail::HostProperty& h) { return h.name == name; });
    if (!set) {
        // Kept as an entry (running tracks hold its index); the callables go. The old ones may
        // be running (a setter removing its own property): their shared_ptr copy keeps them.
        if (it != props.end()) {
            it->set.reset();
            it->get.reset();
        }
        return;
    }
    auto s = std::make_shared<std::function<void(float)>>(std::move(set));
    auto g = get ? std::make_shared<std::function<float()>>(std::move(get)) : nullptr;
    if (it == props.end()) {
        // Reuse a removed entry no instance drives (a live track always owns its entry), so a
        // widget that registers and removes many names keeps a bounded list.
        it = std::find_if(props.begin(), props.end(),
                          [](const detail::HostProperty& h) { return !h.set && h.owner.generation == 0; });
        if (it != props.end()) it->name = std::move(name);
    }
    if (it != props.end()) {
        it->set = std::move(s);
        it->get = std::move(g);
    } else {
        props.push_back({.name = std::move(name), .set = std::move(s), .get = std::move(g)});
    }
}

// ---- Animated style values ----

namespace {

// Fields 0, 1, 2 and kSkinTintField are colours; kSkinFrameField replaces no Style field.
bool colorField(std::size_t field) { return field < 3 || field == detail::kSkinTintField; }

Color& styleColor(Style& s, std::size_t field) {
    return field == 0 ? s.background : field == 1 ? s.foreground : field == 2 ? s.border : s.skinTint;
}

}  // namespace

void Widget::applyStyleOverrides() const {
    detail::WidgetVisual* v = visual_.get();
    if (!v || v->styleApplied || v->styleOverrides == 0 || !style_.resolved) return;
    Style& cur = style_.self.current;
    for (std::size_t i = 0; i < detail::kStyleFields; ++i) {
        if (!colorField(i) || !(v->styleOverrides & (1u << i))) continue;
        Color& c = styleColor(cur, i);
        v->themeColors[i] = c;
        c = v->overrideColors[i];
    }
    if (v->styleOverrides & (1u << 3)) {
        v->themeRadius = cur.radius;
        cur.radius = v->overrideRadius;
    }
    v->styleApplied = true;
}

void Widget::unapplyStyleOverrides() const {
    detail::WidgetVisual* v = visual_.get();
    if (!v || !v->styleApplied) return;
    Style& cur = style_.self.current;
    for (std::size_t i = 0; i < detail::kStyleFields; ++i)
        if (colorField(i) && (v->styleOverrides & (1u << i))) styleColor(cur, i) = v->themeColors[i];
    if (v->styleOverrides & (1u << 3)) cur.radius = v->themeRadius;
    v->styleApplied = false;
}

bool Widget::hasStyleOverride(std::uint8_t field) const {
    return visual_ && field < detail::kStyleFields && (visual_->styleOverrides & (1u << field));
}

void Widget::setStyleOverride(std::uint8_t field, Color c, float r) {
    if (field >= detail::kStyleFields) return;
    (void)style();  // resolved, with the existing overrides applied
    detail::WidgetVisual& v = visual();
    if (v.styleOverrides == 0) v.styleApplied = true;  // nothing was applied: now this one is
    else applyStyleOverrides();                        // (already applied after style())
    Style& cur = style_.self.current;
    const auto bit = static_cast<std::uint8_t>(1u << field);
    const bool fresh = !(v.styleOverrides & bit);
    if (colorField(field)) {
        Color& slot = styleColor(cur, field);
        if (fresh) v.themeColors[field] = slot;
        else if (v.overrideColors[field] == c) return;
        v.overrideColors[field] = c;
        slot = c;
    } else if (field == detail::kSkinFrameField) {
        if (!fresh && v.overrideSkinFrame == r) return;
        v.overrideSkinFrame = r;
    } else {
        if (fresh) v.themeRadius = cur.radius;
        else if (v.overrideRadius == r) return;
        v.overrideRadius = r;
        cur.radius = r;
    }
    v.styleOverrides = static_cast<std::uint8_t>(v.styleOverrides | bit);
    if (drawn()) invalidatePaint();  // style values never relayout
}

void Widget::clearStyleOverride(std::uint8_t field) {
    if (!hasStyleOverride(field)) return;
    detail::WidgetVisual& v = *visual_;
    if (v.styleApplied) {
        Style& cur = style_.self.current;
        if (colorField(field)) styleColor(cur, field) = v.themeColors[field];
        else if (field == 3) cur.radius = v.themeRadius;
    }
    v.styleOverrides = static_cast<std::uint8_t>(v.styleOverrides & ~(1u << field));
    if (v.styleOverrides == 0) v.styleApplied = false;
    if (drawn()) invalidatePaint();
}

void Widget::clearAnimatedStyle() {
    for (std::uint8_t i = 0; i < detail::kStyleFields; ++i) clearStyleOverride(i);
    if (visual_ && visual_->effectAnimated != 0) {
        visual_->effectAnimated = 0;
        if (drawn()) invalidatePaint();
    }
}

}  // namespace wb
