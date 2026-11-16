#include "skin_paint.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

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

// The Painter draw of image `n`, or nullopt when it draws nothing (a name that does not
// resolve). A named image takes the resolved texture, size and base region (a set region is
// relative to the base region's origin and clamped to it, an empty clamp giving the base region;
// the densities multiply), and is sanitised again: with a known texture size, the region, frames
// and slices are clamped to the texture now. The frames are then cut to those inside the base
// region, so neither the region nor a frame samples an atlas neighbour.
std::optional<NineSliceDraw> drawOf(const Widget& w, const NineSlice& n, Color tint, TextureFilter filter,
                                    std::uint16_t frame) {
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
    NineSliceDraw d;
    d.texture = e.texture;
    d.textureSize = e.textureSize;
    d.regionPx = frameRegion(e, frame);
    d.slicePx = e.slice;
    d.density = e.density;
    d.tint = tint;
    d.filter = filter;
    return d;
}

// Draws image `n` over `dst` at `alpha` times the tint's alpha. Returns whether it drew.
bool drawImage(Painter& p, const Widget& w, const NineSlice& n, Rect dst, Color tint, TextureFilter filter,
               float alpha) {
    if (!(alpha > 0.f)) return false;
    const std::optional<NineSliceDraw> d = drawOf(w, n, timesAlpha(tint, alpha), filter, 0);
    if (!d) return false;
    p.nineSlice(dst, *d);
    return true;
}

}  // namespace

bool paintSkinOrFill(Painter& p, const Widget& w, PartSlot /*slot*/, Rect box, const Style& s, float radius,
                     Rect span) {
    const bool spanned = hasArea(span);
    const bool reveal = spanned && s.skinFit == SkinFit::Reveal;
    const Rect fillRect = spanned ? span : box;
    const Rect skinRect = spanned && !reveal ? span : box;
    // One look: the image, or the fill without one.
    auto look = [&](const std::optional<NineSlice>& image, float alpha) {
        if (image) {
            if (reveal) p.pushClip(span);
            const bool drew = drawImage(p, w, *image, skinRect, s.skinTint, s.imageFilter, alpha);
            if (reveal) p.popClip();
            return drew;
        }
        if (s.background.a == 0 || !(alpha > 0.f)) return false;
        p.fillRoundedRect(fillRect, radius, timesAlpha(s.background, alpha));
        return true;
    };
    // The cross-fade: the old look at full opacity, then the new one over it at the mix.
    const bool fading = s.skinMix < 1.f && (s.skin || s.skinFrom);
    bool drew = false;
    if (fading) drew = look(s.skinFrom, 1.f);
    drew |= look(s.skin, fading ? s.skinMix : 1.f);
    return drew;
}

bool paintMarkImage(Painter& p, const Widget& w, PartSlot /*slot*/, const NineSlice& n, Rect dst, const Style& s,
                    float alpha) {
    return drawImage(p, w, n, dst, s.markTint, s.imageFilter, alpha);
}

Rect markBox(Rect shapeBounds) {
    const float side = std::max(shapeBounds.w, shapeBounds.h);
    const float cx = shapeBounds.x + 0.5f * shapeBounds.w, cy = shapeBounds.y + 0.5f * shapeBounds.h;
    return {cx - 0.5f * side, cy - 0.5f * side, side, side};
}

void paintFocusRing(Painter& p, const Widget& w, PartSlot /*slot*/, Rect bounds, float radius, const Style& s) {
    // The ring's inner edge sits `offset` outside the bounds and it is stroked `width` wide
    // (inside the outset rect); a ring skin covers that whole outset rect.
    const FocusRing& fr = s.focusRing;
    const float out = fr.offset + fr.width;
    const Rect ring = outset(bounds, out);
    if (s.focusRingSkin) {
        drawImage(p, w, *s.focusRingSkin, ring, Color{255, 255, 255, 255}, s.imageFilter, 1.f);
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
