#include "widgetbox/theme.hpp"

#include <algorithm>
#include <cmath>

namespace wb {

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
    if (fontSize) s.fontSize = *fontSize;
    if (transitionSeconds) s.transitionSeconds = *transitionSeconds;
}

namespace {
float clamp01(float t) { return std::isfinite(t) ? std::clamp(t, 0.f, 1.f) : 0.f; }
float mix(float a, float b, float t) { return a + (b - a) * t; }
}  // namespace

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
    r.skin = snap.skin;
    r.fontSize = mix(a.fontSize, b.fontSize, t);
    r.transitionSeconds = mix(a.transitionSeconds, b.transitionSeconds, t);
    return r;
}

Theme& Theme::rule(Selector sel, StylePatch patch) {
    rules_.push_back({std::move(sel), std::move(patch)});
    return *this;
}

Style Theme::resolve(std::string_view type, std::string_view tag, std::uint8_t state) const {
    Style s;
    s.foreground = tokens_.palette.text;
    s.border = tokens_.palette.border;
    s.fontSize = tokens_.fontSize;

    std::vector<const Rule*> matched;
    for (const Rule& r : rules_)
        if (r.selector.matches(type, tag, state)) matched.push_back(&r);
    std::stable_sort(matched.begin(), matched.end(), [](const Rule* a, const Rule* b) {
        return a->selector.specificity() < b->selector.specificity();
    });
    for (const Rule* r : matched) r->patch.applyTo(s);
    return s;
}

}  // namespace wb
