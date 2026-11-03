#include <algorithm>
#include <cmath>
#include <optional>

#include "animation_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

Rect outset(Rect r, float by) { return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by}; }

Rect unite(Rect a, Rect b) {
    const float x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.x + a.w, b.x + b.w), y1 = std::max(a.y + a.h, b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

bool drawsShadow(const Style& s) {
    return s.shadow && s.shadow->color.a > 0 && std::isfinite(s.shadow->blur) &&
           std::isfinite(s.shadow->offset.x) && std::isfinite(s.shadow->offset.y);
}

}  // namespace

// The ring only shows for keyboard/gamepad focus (Window::focusVisible).
bool Widget::focusRingShows() const {
    const FocusRing& fr = style().focusRing;
    return (state() & Focused) && window() && window()->focusVisible() && fr.color.a > 0 &&
           fr.width > 0.f && std::isfinite(fr.width) && std::isfinite(fr.offset);
}

Rect Widget::inkBounds() const {
    const Style& s = style();
    Rect ink = bounds();
    if (drawsShadow(s)) {
        // Painter::shadow's quad: offset, then expanded by 1.5 * blur on every side.
        const Rect r{ink.x + s.shadow->offset.x, ink.y + s.shadow->offset.y, ink.w, ink.h};
        ink = unite(ink, outset(r, 1.5f * std::max(s.shadow->blur, 0.f)));
    }
    if (focusRingShows()) ink = unite(ink, outset(bounds(), s.focusRing.offset + s.focusRing.width));
    // Effects draw the ink through a layer: a deform moves it, and a spread reaches past it.
    const Effects& fx = effects();
    float grow = 0;
    if (fx.deform) {
        const float amplitude = std::abs(fx.deform->amplitude);
        grow += fx.deform->kind == DeformKind::ScalePulse ? 0.5f * std::hypot(ink.w, ink.h) * amplitude / 100.f
                                                          : amplitude;
    }
    if (fx.spread) {
        // A blur's sigma is radius / 2: a 1.5-radius tail, doubled for safety.
        const SpreadEffect& sp = *fx.spread;
        grow += sp.kind == SpreadKind::Outline ? sp.radius
                                               : sp.radius * 3 + std::hypot(sp.offset.x, sp.offset.y);
    }
    if (grow > 0) ink = outset(ink, grow);
    return ink;
}

void Widget::paint(Painter& p) {
    const Style& s = style();
    Rect r = bounds();
    if (drawsShadow(s))
        p.shadow(r, s.radius, s.shadow->blur, s.shadow->offset, s.shadow->color);
    if (s.skin)
        p.nineSlice(s.skin->texture, r, s.skin->slice, s.skin->textureSize, s.skin->region);
    else if (s.background.a > 0)
        p.fillRoundedRect(r, s.radius, s.background);
    if (s.borderWidth > 0 && s.border.a > 0) p.strokeRoundedRect(r, s.radius, s.borderWidth, s.border);
    paintContent(p);
    // The ring's inner edge sits `offset` outside the bounds and it is stroked `width` wide
    // (inside the outset rect).
    if (focusRingShows()) {
        const FocusRing& fr = s.focusRing;
        const float out = fr.offset + fr.width;
        p.strokeRoundedRect(outset(r, out), s.radius + out, fr.width, fr.color);
    }
}

// A culled widget takes its subtree with it: children are expected inside their parent's ink.
// `clip` is in the frame of w's parent. A transformed widget is culled against the clip mapped
// into its own frame (the bounding box of the inverse-mapped clip), and its subtree is painted
// in that frame with the transform pushed; a singular transform culls the subtree. An effective
// opacity of 0 culls it too. An exiting widget (a ghost) is painted although it is hidden.
void Widget::paintTree(Widget& w, Painter& p, Rect clip) {
    const detail::WidgetVisual* v = w.visual_.get();
    // A ghost (an exit playing) is painted at its last bounds although it is hidden.
    if (!w.visible() && !(v && v->exiting)) return;
    // A time-driven effect ticks while drawn: painting starts it again (after a hide, say).
    if (!(v && v->effectTick) && w.effects().timeDriven()) w.startEffectTick();
    const bool transformed = v && !v->transform.isIdentity();
    const bool translucent = v && v->opacity < 1;
    if (!transformed && !translucent) {
        if (w.inkBounds().intersect(clip).empty()) return;
        w.paint(p);
        paintChildren(w, p, clip);
        w.paintOverChildren(p);
        return;
    }
    if (translucent && p.opacity() * v->opacity <= 0) return;
    Affine2 m{};
    if (transformed) {
        m = v->transform.matrix(w.bounds());
        const std::optional<Affine2> inverse = m.inverted();
        if (!inverse) return;
        clip = inverse->mapBounds(clip);
    }
    if (w.inkBounds().intersect(clip).empty()) return;
    if (transformed) p.pushTransform(m);
    if (translucent) p.pushOpacity(v->opacity);
    w.paint(p);
    paintChildren(w, p, clip);
    w.paintOverChildren(p);
    if (translucent) p.popOpacity();
    if (transformed) p.popTransform();
}

void Widget::paintChildren(Widget& w, Painter& p, Rect clip) {
    bool clipped = w.clipsChildren();
    if (clipped) {
        const Rect c = w.childClipRect();
        p.pushClip(c);
        clip = clip.intersect(c);
    }
    for (auto& c : w.children_) paintTree(*c, p, clip);
    if (clipped) p.popClip();
}

const DrawList& Context::paintWindow(Window& w) {
    DrawList& dl = w.drawList_;
    {
        DispatchGuard guard(*this);  // removals requested by paint overrides apply after painting
        dl.clear();
        Size sz = w.layoutSize();
        if (sz.w > 0.f && sz.h > 0.f) {
            Rect view{0, 0, sz.w, sz.h};
            Painter p(dl, w.dpiScale() * userScale(), view, *w.painterScratch_);
            if (w.clearBackground_) p.fillRect(view, w.rootPtr_->theme().tokens().palette.background);
            Widget::paintTree(*w.rootPtr_, p, view);
            Widget::paintTree(*w.overlayPtr_, p, view);  // the view is the overlay's only clip
        }
    }
    rethrowDeferred();
    return dl;
}

}  // namespace wb
