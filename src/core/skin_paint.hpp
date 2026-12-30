#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

#include "mirror.hpp"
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
// fallback) over it at the mix. When the new look draws nothing (no image, and a fallback that
// does not show: an invisible fill, an unchecked box's mark), the old look fades out instead,
// at 1 - mix.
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
    // The widget state its latest style transition left (its resolved state before any ran):
    // while a cross-fade runs, whether a mark showed in the outgoing look.
    static WidgetStates transitionFrom(const Widget& w);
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

// Draws `n` stretched over `dst` (a skin: s.skinTint) at `alpha` times the tint's alpha, at the
// frame of the part's skin clock, or held at the outgoing skin's frame when `outgoing`.
// Returns whether it drew. Internal to paintSkinOr.
bool paintSkinImage(Painter& p, const Widget& w, PartSlot slot, const NineSlice& n, Rect dst, const Style& s,
                    float alpha, bool outgoing);

// One look of a cross-fade at `alpha`: drawImage(image, alpha) when there is an image, else
// shape() when it shows (through Painter::pushOpacity below 1). Internal.
template <class DrawImage, class Shape>
void paintLook(Painter& p, const std::optional<NineSlice>& image, bool shapeShows, float alpha,
               DrawImage&& drawImage, Shape& shape) {
    if (!(alpha > 0.f)) return;
    if (image) {
        drawImage(*image, alpha);
    } else if (shapeShows) {
        if (alpha < 1.f) p.pushOpacity(alpha);
        shape();
        if (alpha < 1.f) p.popOpacity();
    }
}

// Whether a part's mark (its image, or else its shape) shows in the look a cross-fade leaves
// (`from`) and in the one it goes to (`to`): a checkbox's tick shows only while it is checked.
struct MarkShown {
    bool from = true, to = true;
};

// Draws s.mark stretched over `markBox` in s.markTint, or else calls shape(), when shown.to. It
// cross-fades by the same rule as the skin, the old look showing only when shown.from (the
// shape at a mix goes through Painter::pushOpacity).
template <class Shape>
void paintMark(Painter& p, const Widget& w, PartSlot slot, Rect markBox, const Style& s, MarkShown shown,
               Shape&& shape) {
    auto image = [&](bool outgoing) {
        return [&p, &w, slot, markBox, &s, outgoing](const NineSlice& n, float alpha) {
            paintMarkImage(p, w, slot, n, markBox, s, alpha, outgoing);
        };
    };
    const bool fading = s.markMix < 1.f && (s.mark || s.markFrom);
    if (!fading) {
        if (shown.to) paintLook(p, s.mark, true, 1.f, image(false), shape);
    } else if (!shown.to) {
        if (shown.from) paintLook(p, s.markFrom, true, 1.f - s.markMix, image(true), shape);
    } else {
        if (shown.from) paintLook(p, s.markFrom, true, 1.f, image(true), shape);
        paintLook(p, s.mark, true, s.markMix, image(false), shape);
    }
}

// paintMark for a mark that shows in every state.
template <class Shape>
void paintMark(Painter& p, const Widget& w, PartSlot slot, Rect markBox, const Style& s, Shape&& shape) {
    paintMark(p, w, slot, markBox, s, MarkShown{}, shape);
}

// paintMark for an arrow that points to the layout's end. `markBox` is where it goes on the screen;
// shape() draws it there pointing right, as an image does. Both are turned round for a widget laid out
// right to left. The box's sides are put on whole pixels first: an image has them there anyway, and
// turned round between two pixels it would be blurred.
template <class Shape>
void paintEndArrow(Painter& p, const Widget& w, PartSlot slot, Rect markBox, const Style& s, Shape&& shape) {
    if (!rtl(w)) {
        paintMark(p, w, slot, markBox, s, shape);
        return;
    }
    const float px = p.scale();
    const float x0 = std::round(markBox.x * px) / px, x1 = std::round((markBox.x + markBox.w) * px) / px;
    p.pushTransform({-1, 0, 0, 1, x0 + x1, 0});
    paintMark(p, w, slot, {x0, markBox.y, x1 - x0, markBox.h}, s, [&] {
        // A shape is not put on whole pixels: it stays about the middle of the box as given.
        p.pushTransform({1, 0, 0, 1, x0 + x1 - 2 * markBox.x - markBox.w, 0});
        shape();
        p.popTransform();
    });
    p.popTransform();
}

// Draws the part's skin over `box` (with the cross-fade, tinted by s.skinTint, sampled with
// s.imageFilter), or else fallback() when `fallbackShows`: a fill the caller draws itself (the
// fallback at a mix goes through Painter::pushOpacity).
template <class Fallback>
void paintSkinOr(Painter& p, const Widget& w, PartSlot slot, Rect box, const Style& s, bool fallbackShows,
                 Fallback&& fallback) {
    auto image = [&](bool outgoing) {
        return [&p, &w, slot, box, &s, outgoing](const NineSlice& n, float alpha) {
            paintSkinImage(p, w, slot, n, box, s, alpha, outgoing);
        };
    };
    const bool fading = s.skinMix < 1.f && (s.skin || s.skinFrom);
    if (!fading) {
        paintLook(p, s.skin, fallbackShows, 1.f, image(false), fallback);
    } else if (!s.skin && !fallbackShows) {
        paintLook(p, s.skinFrom, fallbackShows, 1.f - s.skinMix, image(true), fallback);
    } else {
        paintLook(p, s.skinFrom, fallbackShows, 1.f, image(true), fallback);
        paintLook(p, s.skin, fallbackShows, s.skinMix, image(false), fallback);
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
