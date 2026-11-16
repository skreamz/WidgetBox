#pragma once

#include <cstdint>
#include <utility>

#include "widgetbox/geometry.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

// The skin paint helpers every widget draws its parts through (internal). A part is a PartSlot:
// 0 is the widget itself, i + 1 is styleParts()[i]; its style is Widget::slotStyle(slot).
//
// Images: a NineSlice whose `name` is set resolves through the widget's Context
// (Context::lookupTexture). The resolved texture, its size and base region replace the skin's
// texture and size, a set `region` is taken relative to the base region's origin, the densities
// multiply, and the result is sanitised again (sanitize skips the texture-size clamps while a
// name is set). A name that does not resolve (or a widget outside a Context) draws nothing at
// all, not the fallback, so a missing asset is visible as missing.
//
// Cross-fades (Style::skinMix, markMix below 1, written by lerp): the old look (skinFrom, or the
// fallback when there is none) is drawn at full opacity, then the new look (skin, or the
// fallback) over it at the mix.
//
// None of the helpers allocates.
namespace wb::detail {

// The layer key of a part's effects: the slot in the top byte over the widget's serial.
constexpr std::uint64_t partLayerKey(std::uint64_t serial, PartSlot slot) {
    return (std::uint64_t{slot} << 56) | serial;
}

// Draws the part's skin (with the cross-fade, tinted by s.skinTint, sampled with s.imageFilter),
// or else fillRoundedRect(span or box, radius, s.background) when the background is visible.
// A non-empty `span` is a fill's extent: SkinFit::Stretch lays the skin over the span, Reveal
// lays it over `box` and clips to the span. Shadows and borders stay with the caller. Returns
// whether it drew anything.
bool paintSkinOrFill(Painter& p, const Widget& w, PartSlot slot, Rect box, const Style& s, float radius,
                     Rect span = {});

// Draws `n` stretched over `dst` (a mark: s.markTint) at `alpha` times the tint's alpha.
// Returns whether it drew. Internal to paintMark.
bool paintMarkImage(Painter& p, const Widget& w, PartSlot slot, const NineSlice& n, Rect dst, const Style& s,
                    float alpha);

// Draws s.mark stretched over `markBox` in s.markTint, or else calls shape(). It cross-fades by
// the same rule as the skin (the shape at the mix goes through Painter::pushOpacity).
template <class Shape>
void paintMark(Painter& p, const Widget& w, PartSlot slot, Rect markBox, const Style& s, Shape&& shape) {
    const bool fading = s.markMix < 1.f && (s.mark || s.markFrom);
    if (fading) {
        if (s.markFrom) paintMarkImage(p, w, slot, *s.markFrom, markBox, s, 1.f);
        else shape();
    }
    const float mix = fading ? s.markMix : 1.f;
    if (s.mark) {
        paintMarkImage(p, w, slot, *s.mark, markBox, s, mix);
    } else if (mix >= 1.f) {
        std::forward<Shape>(shape)();
    } else if (mix > 0.f) {
        p.pushOpacity(mix);
        std::forward<Shape>(shape)();
        p.popOpacity();
    }
}

// The smallest square holding `shapeBounds`, with the same centre.
Rect markBox(Rect shapeBounds);

// Draws s.focusRingSkin as a nine-slice over `bounds` outset by s.focusRing.offset + width, or
// else the stroke: strokeRoundedRect(that rect, radius + offset + width, width, colour). The
// caller decides whether the ring shows.
void paintFocusRing(Painter& p, const Widget& w, PartSlot slot, Rect bounds, float radius, const Style& s);

// Around one part's drawing (RAII): a backdrop under it and a layer keyed
// partLayerKey(w.serial(), slot) around it, when the part style's effects need them (the corner
// of the backdrop is its cornerRadius, or s.radius when negative). Slot 0 does nothing: the
// widget's own effects are drawn by the paint walk.
class PartEffects {
public:
    PartEffects(Painter& p, const Widget& w, PartSlot slot, Rect box, const Style& s);
    ~PartEffects();
    PartEffects(const PartEffects&) = delete;
    PartEffects& operator=(const PartEffects&) = delete;

private:
    Painter& painter_;
    bool layered_ = false;
};

}  // namespace wb::detail
