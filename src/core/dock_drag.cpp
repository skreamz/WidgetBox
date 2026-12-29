// Drag to dock: the dock drag a stack starts, the drop spots of a DockArea (zones and markers),
// the drop itself and the DockDropOverlay showing the preview.
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "animation_detail.hpp"
#include "dock_detail.hpp"
#include "mirror.hpp"
#include "skin_paint.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr std::size_t kNpos = static_cast<std::size_t>(-1);

// r cut to the share f on that side of the screen (Center: r).
Rect cut(Rect r, DockSide side, float f) {
    switch (side) {
    case DockSide::Left: return {r.x, r.y, r.w * f, r.h};
    case DockSide::Right: return {r.x + r.w * (1 - f), r.y, r.w * f, r.h};
    case DockSide::Top: return {r.x, r.y, r.w, r.h * f};
    case DockSide::Bottom: return {r.x, r.y + r.h * (1 - f), r.w, r.h * f};
    case DockSide::Center: break;
    }
    return r;
}

// The stored side whose distance is the smallest (ties: Left, Right, Top, Bottom) and that distance, from
// the distances to the sides of the screen.
std::pair<DockSide, float> nearestSide(float l, float r, float t, float b, bool fromRight) {
    std::pair<DockSide, float> best{DockSide::Left, fromRight ? r : l};
    if (const float after = fromRight ? l : r; after < best.second) best = {DockSide::Right, after};
    if (t < best.second) best = {DockSide::Top, t};
    if (b < best.second) best = {DockSide::Bottom, b};
    return best;
}

// A stack's content: its bounds below its (visible) tab bar.
Rect contentOf(const DockStack& s) {
    const Rect b = s.bounds();
    const TabBar& bar = s.bar();
    if (!bar.visible()) return b;
    const float top = std::clamp(bar.bounds().y + bar.bounds().h, b.y, b.y + b.h);
    return {b.x, top, b.w, b.y + b.h - top};
}

const DockNode* findIn(const DockNode& n, DockNodeId id) {
    if (n.id == id) return &n;
    for (const auto& c : n.children)
        if (const DockNode* f = findIn(c, id)) return f;
    return nullptr;
}

bool holds(const std::vector<std::string>& v, std::string_view id) {
    return std::find(v.begin(), v.end(), id) != v.end();
}

}  // namespace

// ---- DockStack: starting a dock drag.

void DockStack::tabDragStarting(std::size_t index, DragData& data, DragOptions& options) {
    DockPanel* p = panelAt(index);
    if (!space_ || !p || p->dockSpace() != space_) return;
    std::vector<std::string> ids{p->id()};
    data.setValue(std::string(kDockPanelFormat), DockDragData{space_, ids, false});
    options.allowed = static_cast<std::uint8_t>(DropAction::Move);
    // The bar prefilled the label and icon from the tab: the panel's title and icon. Outside
    // every window the preview is the size the panel would float at.
    const Rect at = space_->floatRectAt(ids, {});
    options.previewSize = Size{at.w, at.h};
    // A release over no target floats the panel. finished runs while the bar lives, which may
    // have left this stack (a host moving it out): it holds the space's handle, never `this`.
    std::optional<WindowId> origin;
    if (const Window* w = window()) origin = w->id();
    options.finished = [alive = space_->alive_, ids, origin](const DragResult& r) {
        if (DockSpace* sp = *alive) sp->dockDragFinished(ids, ids.front(), r, std::nullopt, origin);
    };
    space_->dockDragStarted(std::move(ids));
}

DockFrame* DockStack::frame() const {
    for (Widget* w = parent(); w; w = w->parent())
        if (auto* f = dynamic_cast<DockFrame*>(w)) return f;
    return nullptr;
}

bool DockStack::prepareStackDrag(DragData& data, DragOptions& options) {
    // Inside a frame the strip moves the frame instead (DockFrame, P25).
    if (!space_ || !stripPress_ || pageCount() == 0 || frame()) return false;
    const DockNode* n = findDockNode(space_->dockLayout(), node_);
    if (!n || n->kind != DockNode::Kind::Tabs || n->panels.empty()) return false;
    std::vector<std::string> ids = n->panels;  // placeholders go with their stack
    data.setValue(std::string(kDockPanelFormat), DockDragData{space_, ids, true});
    options.allowed = static_cast<std::uint8_t>(DropAction::Move);
    if (const DockPanel* cur = currentPanel()) {
        options.label = cur->title();
        options.icon = cur->icon();
    }
    const std::string current = holds(ids, n->current) ? n->current : ids.front();
    // A whole stack floats at the stack's size (P25), taken now: the stack may be gone at the end.
    const Size size{bounds().w, bounds().h};
    options.previewSize = size;
    std::optional<WindowId> origin;
    if (const Window* w = window()) origin = w->id();
    options.finished = [alive = space_->alive_, ids, current, size, origin](const DragResult& r) {
        if (DockSpace* sp = *alive) sp->dockDragFinished(ids, current, r, size, origin);
    };
    space_->dockDragStarted(std::move(ids));
    return true;
}

bool DockStack::handleEvent(const Event& e) {
    // An unconsumed primary press reaches the stack (a tab's press is the bar's): whether it is on
    // the empty tab-strip area decides the whole-stack drag (prepareStackDrag).
    if (const auto* p = std::get_if<PointerEvent>(&e); p && p->action == PointerAction::Down && p->button == 0) {
        const TabBar& b = bar();
        stripPress_ = b.visible() && b.stripRect().contains(p->pos) && !b.tabAt(p->pos);
    }
    return TabView::handleEvent(e);
}

// ---- DockArea: drop spots.

DockNodeId DockArea::rootNode() const {
    if (!space_) return 0;
    const DockLayout& l = space_->layout_;
    if (static_cast<const DockArea*>(space_) == this) return l.main.id;
    // A floating area: the float holding its first stack.
    const std::vector<DockStack*> st = stacks();
    if (st.empty()) return 0;
    for (const DockFloatState& f : l.floats)
        if (findIn(f.root, st.front()->node())) return f.root.id;
    return 0;
}

DockArea::DropScan DockArea::scanDrop(Vec2 p, const DockDragData& data, PointerType type,
                                      std::optional<std::size_t> frameFloat) const {
    DropScan out;
    const DockSpace* sp = space_;
    if (!sp || data.space != sp || data.panels.empty() || !window() || !visible()) return out;
    const Rect a = bounds();
    if (!a.contains(p)) return out;
    const DockLayout& l = sp->layout_;
    // Every dragged panel must still be in a tree (a removed or closed one refuses the drag).
    for (const auto& id : data.panels)
        if (!findDockPanel(l, id)) return out;
    // An OS window takes only detachable panels (tear-off is opt-in per panel).
    if (floating_ && sp->osFloatOf(*this))
        for (const auto& id : data.panels)
            if (const DockPanel* q = sp->panel(id); q && !q->detachable()) return out;
    const auto own = findDockPanel(l, data.panels.front());
    const DockNodeId ownStack = own->stack;
    std::string current = data.panels.front();
    if (data.wholeStack)
        if (const DockNode* n = findDockNode(l, ownStack); n && holds(data.panels, n->current)) current = n->current;
    // A spot is accepted when the model would take it (a trial on a copy: no user code). Zones
    // repeat the markers' spots: one trial per (target, side, tab index, fraction) per scan.
    struct Trial {
        DockNodeId target;
        DockSide side;
        std::size_t tabIndex;
        float fraction;
        bool ok;
    };
    std::vector<Trial> trials;
    auto accepts = [&](const DockDropSpot& s) {
        for (const Trial& t : trials)
            if (t.target == s.target && t.side == s.side && t.tabIndex == s.tabIndex && t.fraction == s.fraction)
                return t.ok;
        DockLayout trial = l;
        const bool ok = frameFloat ? dockFloatAt(trial, *frameFloat, s.target, s.side, s.fraction)
                                   : dockPanelsAt(trial, data.panels, s.target, s.side, s.tabIndex, s.fraction, current);
        trials.push_back({s.target, s.side, s.tabIndex, s.fraction, ok});
        return ok;
    };
    const DockNodeId root = rootNode();
    DockStack* hovered = stackAt(p);
    const float m = type == PointerType::Touch ? DockSpace::kTouchMarkerSize : DockSpace::kMarkerSize;
    const float g = DockSpace::kMarkerGap;
    // A spot's side is the stored one. What is shown of it is at the side of the screen: seen().
    const bool right = fromRight();
    const auto seen = [right](DockSide s) { return detail::turnedSide(s, right); };
    const auto towardsEnd = [right](float dx) { return right ? -dx : dx; };
    std::vector<DockDropSpot> spots;
    auto marker = [&](Vec2 c, DockDropSpot s) {
        if (!accepts(s)) return;
        out.markers.push_back({c.x - m * 0.5f, c.y - m * 0.5f, m, m});
        out.sides.push_back(seen(s.side));
        spots.push_back(s);
    };

    // The markers: five around the hovered stack's content centre, four at the area's edges.
    Rect cr{}, sb{};
    if (hovered) {
        cr = contentOf(*hovered);
        sb = hovered->bounds();
        const Vec2 c{cr.x + cr.w * 0.5f, cr.y + cr.h * 0.5f};
        const float step = m + g;
        const DockNodeId t = hovered->node();
        constexpr float f = DockSpace::kSplitFraction;
        if (t != ownStack)  // Center onto its own stack's content is refused (P20)
            marker(c, {t, DockSide::Center, kNpos, f, false, true, cr});
        for (const DockSide s : {DockSide::Left, DockSide::Right})
            marker({c.x + towardsEnd(s == DockSide::Left ? -step : step), c.y},
                   {t, s, kNpos, f, false, true, cut(sb, seen(s), f)});
        marker({c.x, c.y - step}, {t, DockSide::Top, kNpos, f, false, true, cut(sb, DockSide::Top, f)});
        marker({c.x, c.y + step}, {t, DockSide::Bottom, kNpos, f, false, true, cut(sb, DockSide::Bottom, f)});
    }
    if (root != 0) {
        constexpr float f = DockSpace::kEdgeFraction;
        const float cx = a.x + a.w * 0.5f, cy = a.y + a.h * 0.5f, in = g + m * 0.5f;
        for (const DockSide s : {DockSide::Left, DockSide::Right})
            marker({seen(s) == DockSide::Left ? a.x + in : a.x + a.w - in, cy},
                   {root, s, kNpos, f, true, true, cut(a, seen(s), f)});
        marker({cx, a.y + in}, {root, DockSide::Top, kNpos, f, true, true, cut(a, DockSide::Top, f)});
        marker({cx, a.y + a.h - in}, {root, DockSide::Bottom, kNpos, f, true, true, cut(a, DockSide::Bottom, f)});
    }
    // 1. A marker under the pointer.
    for (std::size_t i = 0; i < out.markers.size(); ++i)
        if (out.markers[i].contains(p)) {
            out.hot = i;
            out.spot = spots[i];
            return out;
        }
    if (frameFloat) return out;  // a frame move docks on markers only
    // 2. A tab bar: Center at the pointer's insertion index (its own stack's bar reorders). Tab
    // bars win over the area's edge zone, so the top row's bars are reachable all over.
    const DockNodeId t = hovered ? hovered->node() : 0;
    if (TabBar* bar = hovered ? &hovered->bar() : nullptr; bar && bar->visible() && bar->visibleBounds().contains(p)) {
        const std::size_t at = bar->insertionIndexAt(p);
        // The bar shows the registered panels; the model also counts placeholders.
        std::size_t index = kNpos;
        const DockNode* n = findDockNode(l, t);
        if (const DockPanel* before = hovered->panelAt(at); before && n) {
            const auto it = std::find(n->panels.begin(), n->panels.end(), before->id());
            if (it != n->panels.end()) index = static_cast<std::size_t>(it - n->panels.begin());
        }
        const DockDropSpot s{t, DockSide::Center, index, DockSpace::kSplitFraction, false, false, cr};
        if (accepts(s)) {
            out.spot = s;
            out.bar = bar;
            out.insert = at;
        }
        return out;
    }
    // 3. The area's edge (when the area holds more than the dragged panels: the model decides).
    if (root != 0) {
        const auto [side, d] = nearestSide(p.x - a.x, a.x + a.w - p.x, p.y - a.y, a.y + a.h - p.y, right);
        if (d < DockSpace::kEdgeZone) {
            const DockDropSpot s{root, side, kNpos, DockSpace::kEdgeFraction, true, false,
                                 cut(a, seen(side), DockSpace::kEdgeFraction)};
            if (accepts(s)) {
                out.spot = s;
                return out;
            }
        }
    }
    if (!hovered) return out;
    // 4. The content: a side zone, else Center.
    if (!(cr.w > 0) || !(cr.h > 0) || !cr.contains(p)) return out;
    const auto [side, d] = nearestSide((p.x - cr.x) / cr.w, (cr.x + cr.w - p.x) / cr.w, (p.y - cr.y) / cr.h,
                                       (cr.y + cr.h - p.y) / cr.h, right);
    DockDropSpot s{t, DockSide::Center, kNpos, DockSpace::kSplitFraction, false, false, cr};
    if (d < DockSpace::kSideZone) {
        s.side = side;
        s.preview = cut(sb, seen(side), DockSpace::kSplitFraction);
    } else if (t == ownStack) {
        return out;  // P20
    }
    if (accepts(s)) out.spot = s;
    return out;
}

std::optional<DockDropSpot> DockArea::dropSpotAt(Vec2 windowPoint, const DockDragData& data, PointerType type) const {
    return scanDrop(windowPoint, data, type).spot;
}

void DockArea::hideDrop() {
    if (Window* w = window())
        if (detail::DockDropOverlay* o = detail::DockDropOverlay::of(*w)) o->clear(this);
}

DropAction DockArea::dragOver(const DragEvent& e) {
    const DockDragData* data = e.fromOs ? nullptr : e.data.value<DockDragData>(kDockPanelFormat);
    if (!data) {
        // Not a dock drag: the DropHandler's, if any.
        hideDrop();
        const DropAction a = Widget::dragOver(e);
        handlerTarget_ = a != DropAction::Ignore;
        return a;
    }
    if (std::exchange(handlerTarget_, false)) Widget::dragLeave();
    Window* const w = window();
    if (!w || !space_ || data->space != space_) {
        hideDrop();
        return DropAction::Ignore;
    }
    // The window's overlay exists from the first dock dragOver there, accepted or not, until the
    // drag ends (P21): refused positions only empty it.
    detail::DockDropOverlay* o = detail::DockDropOverlay::of(*w, space_);
    DropScan scan;
    if (allowsAction(e.allowed, DropAction::Move)) scan = scanDrop(e.pos, *data, e.pointerType);
    space_->dockDragOver(*this, scan.spot.has_value());  // resting here raises the window
    if (!scan.spot) {
        o->clear(this);
        return DropAction::Ignore;
    }
    o->show(*this, scan.spot->preview, std::move(scan.markers), std::move(scan.sides), scan.hot, scan.bar,
            scan.insert);
    return DropAction::Move;
}

void DockArea::dragLeave() {
    hideDrop();
    if (space_) space_->dockDragLeft(*this);
    if (std::exchange(handlerTarget_, false)) Widget::dragLeave();
}

bool DockArea::drop(const DragEvent& e, DropAction action) {
    hideDrop();
    const DockDragData* data = e.fromOs ? nullptr : e.data.value<DockDragData>(kDockPanelFormat);
    if (!data) return std::exchange(handlerTarget_, false) ? Widget::drop(e, action) : false;
    if (action != DropAction::Move || !space_) return false;
    const std::optional<DockDropSpot> spot = dropSpotAt(e.pos, *data, e.pointerType);
    return spot && space_->dropPanels(*data, *spot);
}

void DockArea::windowChanged(Window* old) {
    if (!old) return;
    if (detail::DockDropOverlay* o = detail::DockDropOverlay::of(*old)) o->clear(this);
}

// ---- DockSpace: the drop.

void DockSpace::noteAreaMoved() {
    const Context* c = context();
    const bool frameHeld = std::any_of(frames_.begin(), frames_.end(), [](const DockFrame* f) {
        return f->gesture_ && f->gesture_->edges == 0;
    });
    if (!frameHeld && !(c && c->dragActive())) return;
    dropPlacesMoved_ = true;
    requestAfterLayout();
}

void DockSpace::renewDropPlaces() {
    if (!dropPlacesMoved_) return;
    if (const Window* w = window(); w && w->layoutDirty_) {
        requestAfterLayout();  // the areas change once more
        return;
    }
    dropPlacesMoved_ = false;
    for (DockFrame* f : frames_)
        if (f->gesture_ && f->gesture_->edges == 0) f->moveFeedback(f->gesture_->last);
    if (Context* c = context()) c->askDragAgain(kDockPanelFormat);  // last: user code
}

void DockSpace::dockDragStarted(std::vector<std::string> ids) {
    dragging_ = std::move(ids);
    // Forgotten when that drag ends, by any path (no user code).
    if (Context* c = context(); c && !dragEnd_.connected())
        dragEnd_ = detail::DragEndHook::of(*c).connect([this] {
            dragging_.clear();
            forgetRaise();
        });
}

bool DockSpace::dropPanels(const DockDragData& data, const DockDropSpot& spot) {
    if (data.space != this || data.panels.empty()) return false;
    std::string current = data.panels.front();
    if (data.wholeStack)
        if (const auto loc = findDockPanel(layout_, current))
            if (const DockNode* n = findDockNode(layout_, loc->stack); n && holds(data.panels, n->current))
                current = n->current;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    DockLayout before = layout_;
    const DockNodeId maxStack = maximizedStack();
    if (!dockPanelsAt(layout_, data.panels, spot.target, spot.side, spot.tabIndex, spot.fraction, current))
        return false;
    unmaximizeFor(data.panels, maxStack);
    if (serializeDockLayout(layout_) == serializeDockLayout(before)) {
        // Nothing moved (a tab dropped on its own slot): the old layout (its node ids) stays and
        // no layoutChanged follows; the drop is still taken.
        layout_ = std::move(before);
        return true;
    }
    for (const auto& id : data.panels) places_.erase(id);
    // A widget of the panels holding focus is focused again where they land, that window raised
    // when it is another (a re-dock from an OS float).
    carryFocusOf(data.panels, true);
    if (const auto loc = findDockPanel(layout_, current); loc && panel(current)) {
        activeStack_ = loc->stack;
        activeId_ = current;
    }
    changed();
    return true;
}

// ---- DockDropOverlay.

namespace detail {

namespace {
constexpr std::array<std::string_view, 3> kOverlayParts{"preview", "marker", "markerHot"};
constexpr float kGlyphInset = 8;
}  // namespace

DockDropOverlay::DockDropOverlay() {
    setHitTestVisible(false);
    layout().anchors = {0, 0, 1, 1};
}

DockDropOverlay::~DockDropOverlay() { setBar(nullptr, std::nullopt); }

std::span<const std::string_view> DockDropOverlay::styleParts() const { return kOverlayParts; }

DockDropOverlay* DockDropOverlay::of(Window& w, DockSpace* space) {
    Widget& layer = w.overlay();
    std::size_t at = 0;
    const auto& kids = layer.children();
    for (std::size_t i = 0; i < kids.size(); ++i) {
        // removalPendingFor: o (or an ancestor) awaits a deferred removal: it is going.
        if (auto* o = dynamic_cast<DockDropOverlay*>(kids[i].get());
            o && !o->forMove_ && !o->ended_ && !o->removalPendingFor(*o))
            return o;
        if (kids[i]->typeName() == "DockFrame") at = i + 1;
    }
    if (!space) return nullptr;
    auto& o = layer.insert<DockDropOverlay>(at);
    auto end = [raw = &o] {
        raw->ended_ = true;
        raw->clear();
        raw->requestAfterLayout();
    };
    o.dragEnd_ = DragEndHook::of(w.context()).connect(end);
    o.spaceGone_ = space->destroyed.connect(end);  // the DockSpace's teardown
    return &o;
}

void DockDropOverlay::setBar(TabBar* bar, std::optional<std::size_t> insert) {
    if (bar_ != bar) {
        if (bar_) bar_->setInsertIndicator(std::nullopt);
        barGone_.disconnect();
        bar_ = bar;
        if (bar_) barGone_ = bar_->destroyed.connect([this] { bar_ = nullptr; });
    }
    if (bar_ && bar_->insertIndicator() != insert) bar_->setInsertIndicator(insert);
}

void DockDropOverlay::show(DockArea& area, Rect preview, std::vector<Rect> markers, std::vector<DockSide> sides,
                           std::optional<std::size_t> hot, TabBar* bar, std::optional<std::size_t> insert) {
    if (area_ != &area) {
        areaGone_.disconnect();
        area_ = &area;
        areaGone_ = area.destroyed.connect([this] {
            area_ = nullptr;
            setBar(nullptr, std::nullopt);
            preview_ = {};
            markers_.clear();
            sides_.clear();
            hot_.reset();
            invalidatePaint();
        });
    }
    setBar(bar, insert);
    if (preview != preview_ || markers != markers_ || hot != hot_) invalidatePaint();
    preview_ = preview;
    markers_ = std::move(markers);
    sides_ = std::move(sides);
    hot_ = hot;
}

void DockDropOverlay::clear(const DockArea* area) {
    if (area && area != area_) return;
    if (!area_ && !bar_ && markers_.empty() && preview_ == Rect{}) return;
    areaGone_.disconnect();
    area_ = nullptr;
    setBar(nullptr, std::nullopt);
    preview_ = {};
    markers_.clear();
    sides_.clear();
    hot_.reset();
    invalidatePaint();
    requestAfterLayout();  // it stays while its drag runs (afterLayout decides)
}

DockDropOverlay& DockDropOverlay::createForMove(Window& w, Widget& frame) {
    Widget& layer = w.overlay();
    std::size_t at = 0;
    const auto& kids = layer.children();
    for (std::size_t i = 0; i < kids.size(); ++i)
        if (kids[i]->typeName() == "DockFrame") at = i + 1;
    auto& o = layer.insert<DockDropOverlay>(at);
    o.forMove_ = true;
    o.mover_ = &frame;
    o.moverGone_ = frame.destroyed.connect([raw = &o] {
        raw->mover_ = nullptr;
        raw->clear();
        raw->requestAfterLayout();  // removed there
    });
    return o;
}

void DockDropOverlay::releaseMover() {
    moverGone_.disconnect();
    mover_ = nullptr;
    clear();
    requestAfterLayout();  // removed there
}

void DockDropOverlay::afterLayout() {
    if (forMove_) {
        if (mover_) return;  // its frame removes it at the move's end
        clear();
        remove(Transition::Immediate);
        return;
    }
    Context* c = context();
    if (!ended_ && c && c->dragActive()) return;
    clear();
    remove(Transition::Immediate);
}

void DockDropOverlay::windowChanged(Window*) {
    // Moved with a DockSpace's overlay children (not expected): it belongs to its old window's drag.
    ended_ = true;
    requestAfterLayout();
}

void DockDropOverlay::paintContent(Painter& p) {
    // The rects are in the area's frame (where scanDrop hit-tests them): drawn through the area's
    // render transforms, relative to this overlay's own, so they show where they are hit.
    std::optional<Affine2> frame;
    if (area_ && (chainTransformed(*area_) || chainTransformed(*this))) {
        const std::optional<Affine2> own = windowTransform().inverted();
        if (!own) return;
        frame = *own * area_->windowTransform();
    }
    if (frame) p.pushTransform(*frame);
    paintFeedback(p);
    if (frame) p.popTransform();
}

void DockDropOverlay::paintFeedback(Painter& p) {
    // The parts' slots: preview 1, marker 2, markerHot 3.
    if (preview_.w > 0 && preview_.h > 0) {
        const Style& s = partStyle(0);
        {
            PartEffects fx(p, *this, 1, preview_, s);
            paintSkinOrFill(p, *this, 1, preview_, s, s.radius);
        }
        if (s.borderWidth > 0 && s.border.a > 0) p.strokeRoundedRect(preview_, s.radius, s.borderWidth, s.border);
    }
    for (std::size_t i = 0; i < markers_.size(); ++i) {
        const Rect r = markers_[i];
        const std::size_t part = hot_ == i ? 2 : 1;
        const auto slot = static_cast<PartSlot>(part + 1);
        const Style& s = partStyle(part);
        if (s.shadow && s.shadow->color.a > 0)
            p.shadow(r, s.radius, s.shadow->blur, s.shadow->offset, s.shadow->color);
        {
            PartEffects fx(p, *this, slot, r, s);
            paintSkinOrFill(p, *this, slot, r, s, s.radius);
        }
        if (s.borderWidth > 0 && s.border.a > 0) p.strokeRoundedRect(r, s.radius, s.borderWidth, s.border);
        // The glyph: a frame with the side the panels take filled, or the part's mark over it.
        const Rect g = r.inset({kGlyphInset, kGlyphInset, kGlyphInset, kGlyphInset});
        if (!(g.w > 0) || !(g.h > 0)) continue;
        paintMark(p, *this, slot, g, s, [&] {
            if (s.foreground.a == 0) return;
            p.strokeRoundedRect(g, 1, 1, s.foreground);
            const DockSide side = i < sides_.size() ? sides_[i] : DockSide::Center;
            p.fillRect(side == DockSide::Center ? g.inset({3, 3, 3, 3}) : cut(g, side, 0.5f), s.foreground);
        });
    }
}

}  // namespace detail

}  // namespace wb
