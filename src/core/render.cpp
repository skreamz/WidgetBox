#include <algorithm>
#include <cmath>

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
void Widget::paintTree(Widget& w, Painter& p, Rect clip) {
    if (!w.visible() || w.inkBounds().intersect(clip).empty()) return;
    w.paint(p);
    paintChildren(w, p, clip);
    w.paintOverChildren(p);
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
