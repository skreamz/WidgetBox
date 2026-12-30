#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#include "animation_detail.hpp"
#include "skin_paint.hpp"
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

// The ring only shows for keyboard/gamepad focus (Window::focusVisible). A ring skin shows
// whatever the stroke's colour.
bool Widget::focusRingShows() const {
    const Style& s = style();
    const FocusRing& fr = s.focusRing;
    return state().has(WidgetState::Focused) && window() && window()->focusVisible() && (fr.color.a > 0 || s.focusRingSkin) &&
           fr.width > 0.f && std::isfinite(fr.width) && std::isfinite(fr.offset);
}

namespace {
// How far effects drawn through a layer reach past the ink `ink`: the spread's reach plus the
// deform's.
float effectsReach(const Effects& fx, Rect ink) {
    const float spread = fx.spread ? detail::spreadReach(*fx.spread) : 0.f;
    float grow = spread;
    if (fx.deform) grow += detail::deformReach(*fx.deform, 0.5f * std::hypot(ink.w, ink.h), spread);
    return grow;
}

// The rect the window's root is arranged in, which a bleeding edge must lie on: contentRect()
// moved up by the keyboard lift.
Rect arrangedRect(const Window& w) { return w.rootRect(); }
}  // namespace

Widget& Widget::setSafeAreaBleed(SafeAreaBleed b) {
    if (b == safeAreaBleed_) return *this;
    safeAreaBleed_ = b;
    if (window_) window_->context().requestRedraw();
    return *this;
}

Rect Widget::backgroundRect() const {
    const SafeAreaBleed b = safeAreaBleed_;
    Rect r = bounds();
    if (!window_ || !(b.left || b.top || b.right || b.bottom)) return r;
    if (!windowTransform().isIdentity()) return r;
    constexpr float eps = 0.5f;
    const Rect c = arrangedRect(*window_);
    const Size ws = window_->layoutSize();
    float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    // A bleed only grows the box: an edge lifted past the window's (keyboard lift) stays put.
    if (b.left && std::abs(x0 - c.x) <= eps) x0 = std::min(x0, 0.f);
    if (b.top && std::abs(y0 - c.y) <= eps) y0 = std::min(y0, 0.f);
    if (b.right && std::abs(x1 - (c.x + c.w)) <= eps) x1 = std::max(x1, ws.w);
    if (b.bottom && std::abs(y1 - (c.y + c.h)) <= eps) y1 = std::max(y1, ws.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

Rect Widget::inkBounds() const {
    const Style& s = style();
    Rect ink = unite(bounds(), backgroundRect());
    if (drawsShadow(s)) {
        // Painter::shadow's quad: offset, then expanded by 1.5 * blur on every side.
        const Rect r{ink.x + s.shadow->offset.x, ink.y + s.shadow->offset.y, ink.w, ink.h};
        ink = unite(ink, outset(r, 1.5f * std::max(s.shadow->blur, 0.f)));
    }
    if (focusRingShows()) ink = unite(ink, outset(bounds(), s.focusRing.offset + s.focusRing.width));
    // The parts' effects draw parts through their own layers, inside the widget's: the ink grows
    // by the largest reach among them (conservative: the parts' rects are not known here).
    float parts = 0;
    const std::size_t n = styleParts().size();
    for (std::size_t i = 0; i < n; ++i) parts = std::max(parts, effectsReach(partStyle(i).effects, ink));
    if (parts > 0) ink = outset(ink, parts);
    // Effects draw the ink through a layer: a spread reaches past it, and a deform moves the
    // whole composite (the spread included).
    const float grow = effectsReach(effects(), ink);
    if (grow > 0) ink = outset(ink, grow);
    return ink;
}

void Widget::paint(Painter& p) {
    const Style& s = style();
    Rect r = backgroundRect();
    if (drawsShadow(s))
        p.shadow(r, s.radius, s.shadow->blur, s.shadow->offset, s.shadow->color);
    detail::paintSkinOrFill(p, *this, 0, r, s, s.radius);
    if (s.borderWidth > 0 && s.border.a > 0) p.strokeRoundedRect(r, s.radius, s.borderWidth, s.border);
    paintContent(p);
    if (focusRingShows()) detail::paintFocusRing(p, *this, 0, bounds(), s.radius, s);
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
    const bool transformed = v && !v->transform.isIdentity();
    const bool translucent = v && v->opacity < 1;
    const Effects& fx = w.effects();
    const bool layered = fx.needsLayer();
    // A time-driven effect (the widget's or a part's) ticks while painted (past the cull):
    // painting starts it again (after a hide or a scroll back into view) and marks it painted
    // for the next step.
    auto ticks = [&w, &fx, v] {
        if (!fx.timeDriven() && !w.partEffectsTimeDriven()) return;
        if (!(v && v->effectTick)) w.startEffectTick();
        if (detail::WidgetVisual* painted = w.visual_.get()) painted->effectPainted = true;
    };
    // Animated skins: the helpers lower skinNextFrame while the widget paints (from +inf); the
    // paint is recorded against the window's paintCount, and an image still animating starts
    // the visual tick (which asks for a redraw at that time).
    auto skinsBefore = [&w] {
        if (detail::WidgetVisual* sv = w.visual_.get()) sv->skinNextFrame = std::numeric_limits<double>::infinity();
    };
    auto skinsAfter = [&w] {
        detail::WidgetVisual* sv = w.visual_.get();
        if (!sv) return;
        sv->paintedAt = w.window_ ? w.window_->paintCount() : 0;
        if (std::isfinite(sv->skinNextFrame) && !sv->effectTick) w.startEffectTick();
    };
    if (!transformed && !translucent && !layered && !fx.backdrop) {
        if (w.inkBounds().intersect(clip).empty()) return;
        ticks();
        skinsBefore();
        w.paint(p);
        paintChildren(w, p, clip);
        w.paintOverChildren(p);
        skinsAfter();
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
    ticks();
    if (transformed) p.pushTransform(m);
    if (translucent) p.pushOpacity(v->opacity);
    // A backdrop goes under the widget, in the enclosing layer. A layer then takes the opacity in
    // effect here (ancestors times the widget's own) to its composite, and its content renders
    // at opacity 1 relative to it (Painter::beginLayer): group opacity, applied once.
    if (fx.backdrop) {
        const float corner = fx.backdrop->cornerRadius < 0 ? w.style().radius : fx.backdrop->cornerRadius;
        p.backdrop(*fx.backdrop, w.bounds(), corner);
    }
    // beginLayer copies what it needs: paint() may change the effects.
    if (layered) p.beginLayer(fx, w.bounds(), w.serial());
    skinsBefore();
    w.paint(p);
    paintChildren(w, p, clip);
    w.paintOverChildren(p);
    skinsAfter();
    if (layered) p.endLayer();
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
    // The children's paint transform: the cull clip is mapped into their frame, as paintTree
    // does for a transformed widget.
    const std::optional<Affine2> m = w.childrenPaintTransform();
    if (m) {
        const std::optional<Affine2> inverse = m->inverted();
        if (!inverse) {
            if (clipped) p.popClip();
            return;
        }
        clip = inverse->mapBounds(clip);
        p.pushTransform(*m);
    }
    for (auto& c : w.children_) paintTree(*c, p, clip);
    if (m) p.popTransform();
    if (clipped) p.popClip();
}

const DrawList& Context::paintWindow(Window& w) {
    DrawList& dl = w.drawList_;
    ++w.paintCount_;
    {
        DispatchGuard guard(*this);  // removals requested by paint overrides apply after painting
        dl.clear();
        Size sz = w.layoutSize();
        if (sz.w > 0.f && sz.h > 0.f) {
            Rect view{0, 0, sz.w, sz.h};
            Painter p(dl, w.dpiScale() * userScale(), view, *w.painterScratch_);
            p.time_ = static_cast<float>(time());
            // A scene under the window (a game's) takes the background's place.
            if (w.clearBackground_ && !(renderer_ && renderer_->hasScene(w.id())))
                p.fillRect(view, w.rootPtr_->theme().tokens().palette.background);
            Widget::paintTree(*w.rootPtr_, p, view);
            Widget::paintTree(*w.overlayPtr_, p, view);  // the view is the overlay's only clip
        }
    }
    rethrowDeferred();
    return dl;
}

}  // namespace wb
