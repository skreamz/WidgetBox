#pragma once

#include <cstdint>
#include <optional>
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
// Frames (Decisions "Animated skins"): an image shows the frame of its part's clock, the
// Context::time() since it became the resolved image (Widget::StyleTrack), on the frame clock
// (never the Animator's scaled time). The outgoing image of a cross-fade holds the frame it
// showed when the transition began. A held AnimProperty::SkinFrame value replaces the clock's
// frame of the widget's own skin (slot 0). Each helper lowers the widget's
// WidgetVisual::skinNextFrame to the time() of the next frame change of what it drew (a held
// frame, a finished one-shot and a single frame have none), which drives the redraws.
//
// None of the helpers allocates, except the widget's visual block on the first paint of an
// animated image.
namespace wb::detail {

// The helpers' access to a widget's frame clocks (a friend of Widget).
struct SkinClocks {
    // Which image of a part: its skin, the outgoing skin of a cross-fade, its mark, the outgoing
    // mark, or its focus ring skin.
    enum class Image : std::uint8_t { Skin, SkinFrom, Mark, MarkFrom, Ring };
    // The image's frame time in seconds: the time on its clock, or for an outgoing image the
    // time its clock showed when the transition began. 0 for a slot the widget does not have,
    // or outside a Context.
    static double elapsed(const Widget& w, PartSlot slot, Image image);
    // The held SkinFrame value (the widget's own skin), or nullopt.
    static std::optional<float> heldFrame(const Widget& w);
    // Lowers the widget's skinNextFrame to `at` (allocating its visual block if it has none).
    static void noteFrameChange(const Widget& w, double at);
};

// The layer key of a part's effects: the slot in the top byte over the widget's serial.
constexpr std::uint64_t partLayerKey(std::uint64_t serial, PartSlot slot) {
    return (std::uint64_t{slot} << 56) | serial;
}

// Whether paintSkinOrFill draws anything for `s` (a skin, an outgoing skin, or a visible
// background): for a caller that gathers rects only when they will show.
inline bool boxShows(const Style& s) { return s.background.a > 0 || s.skin || s.skinFrom; }

// Draws the part's skin (with the cross-fade, tinted by s.skinTint, sampled with s.imageFilter),
// or else fillRoundedRect(span or box, radius, s.background) when the background is visible.
// A non-empty `span` is a fill's extent: SkinFit::Stretch lays the skin over the span, Reveal
// lays it over `box` and clips to the span. Shadows and borders stay with the caller. Returns
// whether it drew anything.
bool paintSkinOrFill(Painter& p, const Widget& w, PartSlot slot, Rect box, const Style& s, float radius,
                     Rect span = {});

// Draws `n` stretched over `dst` (a mark: s.markTint) at `alpha` times the tint's alpha, at the
// frame of the part's mark clock, or held at the outgoing mark's frame when `outgoing`.
// Returns whether it drew. Internal to paintMark.
bool paintMarkImage(Painter& p, const Widget& w, PartSlot slot, const NineSlice& n, Rect dst, const Style& s,
                    float alpha, bool outgoing);

// Draws s.mark stretched over `markBox` in s.markTint, or else calls shape(). It cross-fades by
// the same rule as the skin (the shape at the mix goes through Painter::pushOpacity).
template <class Shape>
void paintMark(Painter& p, const Widget& w, PartSlot slot, Rect markBox, const Style& s, Shape&& shape) {
    const bool fading = s.markMix < 1.f && (s.mark || s.markFrom);
    if (fading) {
        if (s.markFrom) paintMarkImage(p, w, slot, *s.markFrom, markBox, s, 1.f, true);
        else shape();
    }
    const float mix = fading ? s.markMix : 1.f;
    if (s.mark) {
        paintMarkImage(p, w, slot, *s.mark, markBox, s, mix, false);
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
