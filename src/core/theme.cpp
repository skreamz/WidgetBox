#include "widgetbox/theme.hpp"
#include "widgetbox/font.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>
#include <vector>

#include "widgetbox/animation.hpp"

namespace wb {

namespace {
// The one clamp for mix amounts and lerp factors (as Color's lerp): NaN is 0, infinities clamp.
float clamp01(float t) { return std::isnan(t) ? 0.f : std::clamp(t, 0.f, 1.f); }
float mix(float a, float b, float t) { return a + (b - a) * t; }
Color applyMix(Color c, const std::optional<ColorMix>& m) {
    return m ? lerp(c, m->toward, clamp01(m->amount)) : c;
}

// The text decorations of Style's lerp: two set ones interpolate their colours and the shadow's
// offset; the outline width and the shadow blur snap at t >= 0.5, as the other non-animated
// fields do (each distinct width or blur is a glyph variant rasterized into the atlas, so they
// never animate). A decoration on one side only snaps at t >= 0.5, as the other optionals do.
std::optional<TextOutline> lerpOutline(const std::optional<TextOutline>& a, const std::optional<TextOutline>& b,
                                       float t) {
    if (!a || !b) return t >= 0.5f ? b : a;
    return TextOutline{t >= 0.5f ? b->width : a->width, lerp(a->color, b->color, t)};
}
std::optional<TextShadow> lerpTextShadow(const std::optional<TextShadow>& a, const std::optional<TextShadow>& b,
                                         float t) {
    if (!a || !b) return t >= 0.5f ? b : a;
    return TextShadow{{mix(a->offset.x, b->offset.x, t), mix(a->offset.y, b->offset.y, t)},
                      t >= 0.5f ? b->blur : a->blur, lerp(a->color, b->color, t)};
}

// The image rule of Style's lerp: an unchanged image stays; a changed one (to or from none
// included) cross-fades from a's to b's by t, finished at t >= 1.
void crossFade(const std::optional<NineSlice>& a, const std::optional<NineSlice>& b, float t,
               std::optional<NineSlice>& to, std::optional<NineSlice>& from, float& amount) {
    to = b;
    if (a == b || t >= 1) {
        from.reset();
        amount = 1;
    } else {
        from = a;
        amount = t;
    }
}

void sanitize(std::optional<NineSlice>& n) {
    if (n) detail::sanitize(*n);
}

std::uint64_t nextGeneration() {
    static std::atomic<std::uint64_t> counter{1};
    return counter.fetch_add(1, std::memory_order_relaxed);
}
}  // namespace

void StylePatch::applyTo(Style& s) const {
    if (background) s.background = *background;
    if (foreground) s.foreground = *foreground;
    if (border) s.border = *border;
    if (borderWidth) s.borderWidth = *borderWidth;
    if (radius) s.radius = *radius;
    if (padding) s.padding = *padding;
    if (shadow) s.shadow = shadow;
    if (clearShadow) s.shadow.reset();
    if (skin) s.skin = skin;
    if (clearSkin) s.skin.reset();
    if (mark) s.mark = mark;
    if (clearMark) s.mark.reset();
    if (focusRingSkin) s.focusRingSkin = focusRingSkin;
    if (clearFocusRingSkin) s.focusRingSkin.reset();
    if (skinTint) s.skinTint = *skinTint;
    if (markTint) s.markTint = *markTint;
    if (imageFilter) s.imageFilter = *imageFilter;
    if (skinFit) s.skinFit = *skinFit;
    if (overscroll) s.overscroll = *overscroll;
    if (fontSize) s.fontSize = *fontSize;
    if (transitionSeconds) s.transitionSeconds = *transitionSeconds;
    if (transitionEase) s.transitionEase = *transitionEase;
    if (focusRing) s.focusRing = *focusRing;
    if (fontFamily) s.fontFamily = *fontFamily;
    if (onAppear) s.triggers.appear = *onAppear;
    if (onDisappear) s.triggers.disappear = *onDisappear;
    if (onEnter) s.triggers.enter = *onEnter;
    if (onLeave) s.triggers.leave = *onLeave;
    if (clearEffects) s.effects = {};
    if (spread) s.effects.spread = spread;
    if (colorEffect) s.effects.color = colorEffect;
    if (deform) s.effects.deform = deform;
    if (backdrop) s.effects.backdrop = backdrop;
    if (shader) s.effects.shader = shader;
    if (isolate) s.effects.isolate = *isolate;
    if (clearSpread) s.effects.spread.reset();
    if (clearColorEffect) s.effects.color.reset();
    if (clearDeform) s.effects.deform.reset();
    if (clearBackdrop) s.effects.backdrop.reset();
    if (clearShader) s.effects.shader.reset();
    if (fontWeight) s.fontWeight = *fontWeight;
    if (fontItalic) s.fontItalic = *fontItalic;
    if (lineHeight) s.lineHeight = *lineHeight;
    if (letterSpacing) s.letterSpacing = std::clamp(*letterSpacing, -kMaxLetterSpacing, kMaxLetterSpacing);
    if (textOutline) s.textOutline = textOutline;
    if (clearTextOutline) s.textOutline.reset();
    if (textShadow) s.textShadow = textShadow;
    if (clearTextShadow) s.textShadow.reset();
    // Relative: after every absolute field.
    s.background = applyMix(s.background, backgroundMix);
    s.foreground = applyMix(s.foreground, foregroundMix);
    s.border = applyMix(s.border, borderMix);
}

Style lerp(const Style& a, const Style& b, float t) {
    t = clamp01(t);
    const Style& snap = t >= 0.5f ? b : a;
    Style r;
    r.background = lerp(a.background, b.background, t);
    r.foreground = lerp(a.foreground, b.foreground, t);
    r.border = lerp(a.border, b.border, t);
    r.borderWidth = mix(a.borderWidth, b.borderWidth, t);
    r.radius = mix(a.radius, b.radius, t);
    r.padding = {mix(a.padding.left, b.padding.left, t), mix(a.padding.top, b.padding.top, t),
                 mix(a.padding.right, b.padding.right, t), mix(a.padding.bottom, b.padding.bottom, t)};
    r.shadow = snap.shadow;
    crossFade(a.skin, b.skin, t, r.skin, r.skinFrom, r.skinMix);
    crossFade(a.mark, b.mark, t, r.mark, r.markFrom, r.markMix);
    r.focusRingSkin = snap.focusRingSkin;
    r.skinTint = lerp(a.skinTint, b.skinTint, t);
    r.markTint = lerp(a.markTint, b.markTint, t);
    r.imageFilter = snap.imageFilter;
    r.skinFit = snap.skinFit;
    r.overscroll = snap.overscroll;
    r.fontSize = mix(a.fontSize, b.fontSize, t);
    r.transitionSeconds = mix(a.transitionSeconds, b.transitionSeconds, t);
    r.transitionEase = snap.transitionEase;
    r.focusRing = {lerp(a.focusRing.color, b.focusRing.color, t), mix(a.focusRing.width, b.focusRing.width, t),
                   mix(a.focusRing.offset, b.focusRing.offset, t)};
    r.fontFamily = snap.fontFamily;
    r.triggers = snap.triggers;
    r.effects = lerp(a.effects, b.effects, t);
    r.fontWeight = snap.fontWeight;
    r.fontItalic = snap.fontItalic;
    // 0 (or a negative or NaN value) is "the font's own", not a multiplier of 0: between it and a
    // multiplier the line height snaps half-way, as the other fields that cannot animate do.
    const auto setsLineHeight = [](float v) { return std::isfinite(v) && v > 0; };
    r.lineHeight = setsLineHeight(a.lineHeight) && setsLineHeight(b.lineHeight) ? mix(a.lineHeight, b.lineHeight, t)
                                                                                : snap.lineHeight;
    r.letterSpacing = mix(a.letterSpacing, b.letterSpacing, t);
    r.textOutline = lerpOutline(a.textOutline, b.textOutline, t);
    r.textShadow = lerpTextShadow(a.textShadow, b.textShadow, t);
    return r;
}

Theme::Theme(ThemeTokens tokens) : tokens_(std::move(tokens)), generation_(nextGeneration()) {}

Theme::Theme(const Theme& other)
    : tokens_(other.tokens_), rules_(other.rules_), animations_(other.animations_),
      buttonIcons_(other.buttonIcons_), keyIcons_(other.keyIcons_), generation_(nextGeneration()) {}

Theme& Theme::operator=(const Theme& other) {
    assign(other);
    return *this;
}

void Theme::assign(const Theme& other) {
    if (this != &other) {
        tokens_ = other.tokens_;
        rules_ = other.rules_;
        animations_ = other.animations_;
        buttonIcons_ = other.buttonIcons_;
        keyIcons_ = other.keyIcons_;
    }
    generation_ = nextGeneration();
}

Theme& Theme::rule(Selector sel, StylePatch patch) {
    rules_.push_back({std::move(sel), std::move(patch)});
    generation_ = nextGeneration();
    return *this;
}

void Theme::setTokens(ThemeTokens tokens) {
    tokens_ = std::move(tokens);
    generation_ = nextGeneration();
}

std::vector<Selector> Theme::selectors() const {
    std::vector<Selector> out;
    out.reserve(rules_.size());
    for (const Rule& r : rules_) out.push_back(r.selector);
    return out;
}

Theme& Theme::setAnimation(std::shared_ptr<const Animation> a) {
    if (!a || a->name.empty()) return *this;
    const std::string name = a->name;
    animations_.insert_or_assign(name, std::move(a));
    generation_ = nextGeneration();
    return *this;
}

std::shared_ptr<const Animation> Theme::animation(std::string_view name) const {
    const auto it = animations_.find(name);
    return it == animations_.end() ? nullptr : it->second;
}

std::vector<std::string> Theme::animationNames() const {
    std::vector<std::string> out;
    out.reserve(animations_.size());
    for (const auto& [name, a] : animations_) out.push_back(name);
    return out;
}

namespace {
std::uint32_t iconKey(InputFamily f, GamepadButton b) {
    return static_cast<std::uint32_t>(f) * 256u + static_cast<std::uint32_t>(b);
}
}  // namespace

Theme& Theme::setPromptIcon(InputFamily f, GamepadButton b, NineSlice icon) {
    detail::sanitize(icon);
    buttonIcons_.insert_or_assign(iconKey(f, b), std::move(icon));
    generation_ = nextGeneration();
    return *this;
}

Theme& Theme::setPromptIcon(Key k, NineSlice icon) {
    detail::sanitize(icon);
    keyIcons_.insert_or_assign(k, std::move(icon));
    generation_ = nextGeneration();
    return *this;
}

const NineSlice* Theme::promptIcon(InputFamily f, GamepadButton b) const {
    const auto it = buttonIcons_.find(iconKey(f, b));
    return it == buttonIcons_.end() ? nullptr : &it->second;
}

const NineSlice* Theme::promptIcon(Key k) const {
    const auto it = keyIcons_.find(k);
    return it == keyIcons_.end() ? nullptr : &it->second;
}

void Theme::clearRules() {
    rules_.clear();
    generation_ = nextGeneration();
}

namespace detail {
// Whether the rule that wins the on-disappear cascade for (type, tag, state) of the widget itself
// (no part) names a type or a tag, and sets an animation (not an engaged null). Decided by the rule,
// not by the animation's identity: a theme file hands out one object per @animation name.
bool disappearNamesWidget(const Theme& t, std::string_view type, std::string_view tag, WidgetStates state) {
    const Theme::Rule* winner = nullptr;
    int winnerSpec = -1;
    for (const Theme::Rule& r : t.rules_) {
        if (!r.patch.onDisappear || !r.selector.matches(type, tag, state)) continue;
        // Ascending specificity, ties by insertion order: a later rule of equal or higher
        // specificity wins.
        const int spec = r.selector.specificity();
        if (spec >= winnerSpec) {
            winner = &r;
            winnerSpec = spec;
        }
    }
    return winner && *winner->patch.onDisappear &&
           (!winner->selector.type.empty() || !winner->selector.tag.empty());
}
}  // namespace detail

Style Theme::resolve(std::string_view type, std::string_view tag, WidgetStates state,
                     std::string_view part) const {
    Style s;
    s.foreground = tokens_.palette.text;
    s.border = tokens_.palette.border;
    s.fontSize = tokens_.fontSize;
    s.fontFamily = tokens_.fontFamily;
    s.focusRing = {tokens_.palette.focusRing, 2, 0};

    // The matches, in a per-thread scratch that keeps its capacity (no user code runs here, so
    // it is never re-entered), stably insertion-sorted by specificity (std::stable_sort may take
    // a temporary buffer): a steady-state re-resolve, such as a hover toggle, allocates nothing.
    thread_local std::vector<const Rule*> matched;
    matched.clear();
    for (const Rule& r : rules_) {
        if (!r.selector.matches(type, tag, state, part)) continue;
        const int spec = r.selector.specificity();
        std::size_t at = matched.size();
        matched.push_back(&r);
        while (at > 0 && matched[at - 1]->selector.specificity() > spec) {
            matched[at] = matched[at - 1];
            --at;
        }
        matched[at] = &r;
    }
    for (const Rule* r : matched) r->patch.applyTo(s);
    detail::sanitize(s.effects);
    sanitize(s.skin);
    sanitize(s.mark);
    sanitize(s.focusRingSkin);
    return s;
}

}  // namespace wb
