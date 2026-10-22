#include <algorithm>

#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

void Widget::paint(Painter& p) {
    const Style& s = style();
    Rect r = bounds();
    if (s.shadow && s.shadow->color.a > 0)
        p.shadow(r, s.radius, s.shadow->blur, s.shadow->offset, s.shadow->color);
    if (s.skin)
        p.nineSlice(s.skin->texture, r, s.skin->slice, s.skin->textureSize);
    else if (s.background.a > 0)
        p.fillRoundedRect(r, s.radius, s.background);
    if (s.borderWidth > 0 && s.border.a > 0) p.strokeRoundedRect(r, s.radius, s.borderWidth, s.border);
    paintContent(p);
    // The ring only shows for keyboard/gamepad focus (Window::focusVisible).
    if ((state() & Focused) && window() && window()->focusVisible()) {
        Rect ring{r.x - 2, r.y - 2, r.w + 4, r.h + 4};
        p.strokeRoundedRect(ring, s.radius + 2, 2, theme().tokens().palette.focusRing);
    }
}

void Widget::paintTree(Widget& w, Painter& p, Rect clip) {
    if (!w.visible() || w.bounds().intersect(clip).empty()) return;
    w.paint(p);
    paintChildren(w, p, clip);
}

void Widget::paintChildren(Widget& w, Painter& p, Rect clip) {
    bool clipped = w.clipsChildren();
    if (clipped) {
        p.pushClip(w.bounds());
        clip = clip.intersect(w.bounds());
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
            Painter p(dl, w.dpiScale() * userScale(), view);
            if (w.clearBackground_) p.fillRect(view, w.rootPtr_->theme().tokens().palette.background);
            Widget::paintTree(*w.rootPtr_, p, view);
        }
    }
    rethrowDeferred();
    return dl;
}

}  // namespace wb
