#include "skin_paint.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

#include "animation_detail.hpp"
#include "widgetbox/context.hpp"

namespace wb::detail {

namespace {

Rect outset(Rect r, float by) { return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by}; }

bool hasArea(Rect r) { return r.w > 0 && r.h > 0; }

// The colour with its alpha multiplied by `alpha` (in [0, 1]).
Color timesAlpha(Color c, float alpha) {
    if (alpha >= 1.f) return c;
    const float a = std::clamp(alpha, 0.f, 1.f) * static_cast<float>(c.a);
    c.a = static_cast<std::uint8_t>(std::lround(a));
    return c;
}

// `r` clamped to `bounds`; empty when they do not overlap.
Rect clampTo(Rect r, Rect bounds) {
    const float x0 = std::clamp(r.x, bounds.x, bounds.x + bounds.w);
    const float y0 = std::clamp(r.y, bounds.y, bounds.y + bounds.h);
    const float x1 = std::clamp(r.x + r.w, bounds.x, bounds.x + bounds.w);
    const float y1 = std::clamp(r.y + r.h, bounds.y, bounds.y + bounds.h);
    return x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
}

using Image = SkinClocks::Image;

// Added to an image's clock time before the frame is picked: the time() the helpers report for a
// frame change is this much early, so the paint a redraw at that time() makes lands on the new
// frame even when time() summed from many dt values sits a rounding error below it.
constexpr double kFrameSlack = 1e-10;

// Which frame of which image: the part and the image (for its clock).
struct FrameOf {
    PartSlot slot = 0;
    Image image = Image::Skin;
};

// A Painter draw and the seconds to the next frame change of what it draws (infinite: none).
struct ImageDraw {
    NineSliceDraw draw;
    double nextIn = std::numeric_limits<double>::infinity();
};

// The Painter draw of image `n`, or nullopt when it draws nothing (a name that does not
// resolve). A named image takes the resolved texture, size and base region (a set region is
// relative to the base region's origin and clamped to it, an empty clamp giving the base region;
// the densities multiply), and is sanitised again: with a known texture size, the region, frames
// and slices are clamped to the texture now. The frames are then cut to those inside the base
// region, so neither the region nor a frame samples an atlas neighbour.
// The frame comes from the image's clock (FrameOf), or from a held SkinFrame value for the
// widget's own skin.
std::optional<ImageDraw> drawOf(const Widget& w, const NineSlice& n, Color tint, TextureFilter filter, FrameOf of) {
    NineSlice e = n;
    if (n.name != TextureName::Invalid) {
        const Context* c = w.context();
        const TextureRef* ref = c ? c->lookupTexture(n.name) : nullptr;
        if (!ref) return std::nullopt;
        const Rect base = hasArea(ref->region) ? ref->region : Rect{0, 0, ref->textureSize.w, ref->textureSize.h};
        e.texture = ref->texture;
        e.textureSize = ref->textureSize;
        Rect region = base;
        if (hasArea(n.region)) {
            region = clampTo({base.x + n.region.x, base.y + n.region.y, n.region.w, n.region.h}, base);
            if (!hasArea(region)) region = base;
        }
        e.region = region;
        e.density = n.density * ref->density;
        e.name = TextureName::Invalid;
        sanitize(e);
        // The frames inside the base region (frame 0 is: sanitize keeps it inside the texture,
        // and the region was clamped to the base region).
        const float right = base.x + base.w, bottom = base.y + base.h;
        std::uint16_t fit = 1;
        while (fit < e.frames.count) {
            const Rect r = frameRegion(e, fit);
            if (r.x + r.w > right || r.y + r.h > bottom) break;
            ++fit;
        }
        if (fit < e.frames.count) {
            e.frames.count = fit;
            if (e.frames.columns > fit) e.frames.columns = fit;
        }
    } else {
        sanitize(e);
    }
    ImageDraw out;
    std::uint16_t frame = 0;
    const std::optional<float> held =
        of.slot == 0 && of.image == Image::Skin ? SkinClocks::heldFrame(w) : std::nullopt;
    if (held) {
        // Floored and clamped to the frames; a held value asks for no clock redraws.
        const float last = static_cast<float>(e.frames.count - 1);
        frame = static_cast<std::uint16_t>(std::clamp(std::floor(*held), 0.f, last));
    } else if (e.frames.count > 1) {
        const SkinFrameAt at = skinFrame(e.frames, SkinClocks::elapsed(w, of.slot, of.image) + kFrameSlack);
        frame = at.index;
        // An outgoing image holds its frame.
        if (of.image != Image::SkinFrom && of.image != Image::MarkFrom) out.nextIn = at.nextIn;
    }
    NineSliceDraw& d = out.draw;
    d.texture = e.texture;
    d.textureSize = e.textureSize;
    d.regionPx = frameRegion(e, frame);
    d.slicePx = e.slice;
    d.density = e.density;
    d.tint = tint;
    d.filter = filter;
    return out;
}

// Draws image `n` over `dst` at `alpha` times the tint's alpha, and reports its next frame
// change. Returns whether it drew.
bool drawImage(Painter& p, const Widget& w, const NineSlice& n, Rect dst, Color tint, TextureFilter filter,
               float alpha, FrameOf of) {
    if (!(alpha > 0.f)) return false;
    const std::optional<ImageDraw> d = drawOf(w, n, timesAlpha(tint, alpha), filter, of);
    if (!d) return false;
    p.nineSlice(dst, d->draw);
    if (std::isfinite(d->nextIn)) {
        if (const Context* c = w.context()) SkinClocks::noteFrameChange(w, c->time() + d->nextIn);
    }
    return true;
}

}  // namespace

double SkinClocks::elapsed(const Widget& w, PartSlot slot, Image image) {
    const Context* c = w.context();
    if (!c) return 0;
    const Widget::StyleState& st = w.style_;
    const Widget::StyleTrack* t = nullptr;
    if (slot == 0) t = &st.self;
    else if (slot - 1u < st.parts.size()) t = &st.parts[slot - 1u];
    if (!t) return 0;
    switch (image) {
    case Image::Skin: return c->time() - t->skinSince;
    case Image::SkinFrom: return t->skinFromAt;
    case Image::Mark: return c->time() - t->markSince;
    case Image::MarkFrom: return t->markFromAt;
    case Image::Ring: return c->time() - t->ringSince;
    }
    return 0;
}

std::optional<float> SkinClocks::heldFrame(const Widget& w) {
    const WidgetVisual* v = w.visual_.get();
    if (!v || !(v->styleOverrides & (1u << kSkinFrameField))) return std::nullopt;
    return v->overrideSkinFrame;
}

WidgetStates SkinClocks::transitionFrom(const Widget& w) { return w.style_.fromState; }

float SkinClocks::transitionProgress(const Widget& w, PartSlot slot) {
    const Widget::StyleState& st = w.style_;
    const Widget::StyleTrack* t = nullptr;
    if (slot == 0) t = &st.self;
    else if (slot - 1u < st.parts.size()) t = &st.parts[slot - 1u];
    if (!t || !t->animating) return 1.f;
    if (const Context* c = w.context(); c && c->reducedMotion()) return 1.f;
    // As Widget::updateStyle advances the track.
    const bool themed = st.themeSeconds > 0.f;
    const float duration = themed ? st.themeSeconds : t->to.transitionSeconds;
    if (!(duration > 0.f) || st.elapsed >= duration) return 1.f;
    const Easing ease = themed ? Easing{Ease::OutCubic} : t->to.transitionEase;
    return std::clamp(ease(st.elapsed / duration), 0.f, 1.f);
}

void SkinClocks::noteFrameChange(const Widget& w, double at) {
    // A widget is never a const object: the helpers see it const only through paint.
    WidgetVisual& v = const_cast<Widget&>(w).visual();
    v.skinNextFrame = std::min(v.skinNextFrame, at);
}

bool paintSkinOrFill(Painter& p, const Widget& w, PartSlot slot, Rect box, const Style& s, float radius,
                     Rect span) {
    const bool spanned = hasArea(span);
    const bool reveal = spanned && s.skinFit == SkinFit::Reveal;
    const Rect fillRect = spanned ? span : box;
    const Rect skinRect = spanned && !reveal ? span : box;
    // One look: the image, or the fill without one.
    auto look = [&](const std::optional<NineSlice>& image, float alpha, Image which) {
        if (image) {
            if (reveal) p.pushClip(span);
            const bool drew = drawImage(p, w, *image, skinRect, s.skinTint, s.imageFilter, alpha, {slot, which});
            if (reveal) p.popClip();
            return drew;
        }
        if (s.background.a == 0 || !(alpha > 0.f)) return false;
        p.fillRoundedRect(fillRect, radius, timesAlpha(s.background, alpha));
        return true;
    };
    // The cross-fade: the old look at full opacity, then the new one over it at the mix; or,
    // when the new look draws nothing (no skin over an invisible fill), the old one fading out.
    const bool fading = s.skinMix < 1.f && (s.skin || s.skinFrom);
    if (fading && !s.skin && s.background.a == 0) return look(s.skinFrom, 1.f - s.skinMix, Image::SkinFrom);
    bool drew = false;
    if (fading) drew = look(s.skinFrom, 1.f, Image::SkinFrom);
    drew |= look(s.skin, fading ? s.skinMix : 1.f, Image::Skin);
    return drew;
}

bool paintSkinImage(Painter& p, const Widget& w, PartSlot slot, const NineSlice& n, Rect dst, const Style& s,
                    float alpha, bool outgoing) {
    return drawImage(p, w, n, dst, s.skinTint, s.imageFilter, alpha,
                     {slot, outgoing ? Image::SkinFrom : Image::Skin});
}

bool paintMarkImage(Painter& p, const Widget& w, PartSlot slot, const NineSlice& n, Rect dst, const Style& s,
                    float alpha, bool outgoing) {
    return drawImage(p, w, n, dst, s.markTint, s.imageFilter, alpha,
                     {slot, outgoing ? Image::MarkFrom : Image::Mark});
}

Rect markBox(Rect shapeBounds) {
    const float side = std::max(shapeBounds.w, shapeBounds.h);
    const float cx = shapeBounds.x + 0.5f * shapeBounds.w, cy = shapeBounds.y + 0.5f * shapeBounds.h;
    return {cx - 0.5f * side, cy - 0.5f * side, side, side};
}

void paintFocusRing(Painter& p, const Widget& w, PartSlot slot, Rect bounds, float radius, const Style& s) {
    // The ring's inner edge sits `offset` outside the bounds and it is stroked `width` wide
    // (inside the outset rect); a ring skin covers that whole outset rect.
    const FocusRing& fr = s.focusRing;
    const float out = fr.offset + fr.width;
    const Rect ring = outset(bounds, out);
    if (s.focusRingSkin) {
        drawImage(p, w, *s.focusRingSkin, ring, Color{255, 255, 255, 255}, s.imageFilter, 1.f, {slot, Image::Ring});
        return;
    }
    p.strokeRoundedRect(ring, radius + out, fr.width, fr.color);
}

PartEffects::PartEffects(Painter& p, const Widget& w, PartSlot slot, Rect box, const Style& s) : painter_(p) {
    if (slot == 0) return;  // the paint walk draws the widget's own effects
    const Effects& fx = s.effects;
    if (fx.backdrop) {
        const float corner = fx.backdrop->cornerRadius < 0 ? s.radius : fx.backdrop->cornerRadius;
        p.backdrop(*fx.backdrop, box, corner);
    }
    if (fx.needsLayer()) {
        p.beginLayer(fx, box, partLayerKey(w.serial(), slot));
        layered_ = true;
    }
}

PartEffects::~PartEffects() {
    if (layered_) painter_.endLayer();
}

}  // namespace wb::detail
