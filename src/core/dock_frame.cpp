// Floating in a window: DockFrame (move, resize, raise, dock on a marker), the DockSpace's frames
// (built from the layout's floats), floating and docking back, and the tab context menu.
#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "dock_detail.hpp"
#include "hold_hook.hpp"
#include "menu_detail.hpp"
#include "mirror.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/splitter.hpp"

namespace wb {

namespace {

constexpr std::size_t kNpos = static_cast<std::size_t>(-1);

float finiteOr(float v, float d) { return std::isfinite(v) ? v : d; }

const DockNode* findIn(const DockNode& n, DockNodeId id) {
    if (n.id == id) return &n;
    for (const auto& c : n.children)
        if (const DockNode* f = findIn(c, id)) return f;
    return nullptr;
}

const DockNode* firstStack(const DockNode& n) {
    if (n.kind == DockNode::Kind::Tabs) return &n;
    for (const auto& c : n.children)
        if (const DockNode* s = firstStack(c)) return s;
    return nullptr;
}

void panelsIn(const DockNode& n, std::vector<std::string>& out) {
    for (const auto& id : n.panels) out.push_back(id);
    for (const auto& c : n.children) panelsIn(c, out);
}

// The content minimum of a dock widget: a stack's layout minimum; a splitter's panes' along its
// axis plus its handles, their largest across it.
Size minimumOf(const Widget& w) {
    if (const auto* sp = dynamic_cast<const Splitter*>(&w)) {
        const bool h = sp->orientation() == Orientation::Horizontal;
        Size out{};
        std::size_t n = 0;
        for (const auto& c : sp->children()) {
            if (!c->visible()) continue;
            const Size m = minimumOf(*c);
            if (h) out = {out.w + m.w, std::max(out.h, m.h)};
            else out = {std::max(out.w, m.w), out.h + m.h};
            ++n;
        }
        if (n > 1) (h ? out.w : out.h) += sp->handleThickness() * static_cast<float>(n - 1);
        return out;
    }
    return w.layout().minSize;
}

// Whether a visible DockArea of w's subtree holds the window point p.
bool dockAreaAt(const Widget& w, Vec2 p) {
    if (!w.visible()) return false;
    if (dynamic_cast<const DockArea*>(&w)) return w.visibleAt(p);
    for (const auto& c : w.children())
        if (dockAreaAt(*c, p)) return true;
    return false;
}

using detail::originOf;
using detail::scaleOf;

bool holdsWidget(const Widget& outer, const Widget* w) {
    for (; w; w = w->parent())
        if (w == &outer) return true;
    return false;
}

// The index of the last DockFrame among the overlay's children other than `skip` (npos: none).
std::size_t lastFrameIndex(const Widget& layer, const Widget* skip) {
    std::size_t last = kNpos;
    const auto& kids = layer.children();
    for (std::size_t i = 0; i < kids.size(); ++i)
        if (kids[i].get() != skip && kids[i]->typeName() == "DockFrame") last = i;
    return last;
}

}  // namespace

// ---- DockFrame.

DockFrame::DockFrame(Passkey) {
    area_ = &add<DockArea>(DockArea::Passkey{});
    area_->floating_ = true;
}

DockFrame::~DockFrame() {
    if (space_) std::erase(space_->frames_, this);
}

const Widget* DockFrame::directionSource() const { return space_; }

DockFrame& DockFrame::setFrameRect(Rect r) {
    const Rect c = window() ? window()->contentRect() : Rect{0, 0, std::numeric_limits<float>::infinity(),
                                                              std::numeric_limits<float>::infinity()};
    place(clampRect(r, c, minimum()));
    if (space_) space_->frameRectChanged(*this);
    return *this;
}

Rect DockFrame::clampRect(Rect r, Rect c, Size min) {
    const float w = std::max(finiteOr(r.w, min.w), min.w);
    const float h = std::max(finiteOr(r.h, min.h), min.h);
    const float y = std::max(c.y, std::min(finiteOr(r.y, c.y), c.y + c.h - kKeepVisible));
    const float x = std::max(c.x - w + kKeepVisible, std::min(finiteOr(r.x, c.x), c.x + c.w - kKeepVisible));
    return {x, y, w, h};
}

Size DockFrame::minimum() const {
    Size c{};
    for (const auto& k : area_->children())
        if (k->visible()) {
            const Size m = minimumOf(*k);
            c = {std::max(c.w, m.w), std::max(c.h, m.h)};
        }
    const float b = 2 * std::max(0.f, finiteOr(style().borderWidth, 0));
    return {std::max(c.w + b, kKeepVisible), std::max(c.h + b, kKeepVisible)};
}

void DockFrame::place(Rect r) {
    rect_ = r;
    const Rect c = window() ? window()->contentRect() : Rect{};
    // Spanning offsets from the top-left anchors: the frame gets exactly its size, also when it
    // hangs off the left or top.
    // No preferred size: the overlay then measures the frame with its own size, so a window
    // resize reaches measure (which runs no user code) even when the frame's rect stays.
    const Insets o{r.x - c.x, r.y - c.y, r.x - c.x + r.w, r.y - c.y + r.h};
    if (static_cast<const Widget&>(*this).layout().offsets != o) layout().offsets = o;
}

void DockFrame::noteWindow() {
    if (Window* w = window(); w && w->contentRect() != seen_) {
        resized_ = seen_ != Rect{};  // not a new frame's first layout
        seen_ = w->contentRect();
        requestAfterLayout();  // the clamp runs there (P23)
    }
}

Size DockFrame::measure(Size available) {
    noteWindow();
    const float b = 2 * std::max(0.f, finiteOr(style().borderWidth, 0));
    const Size s = area_->measureCached(available);
    return {s.w + b, s.h + b};
}

void DockFrame::arrange(Rect r) {
    Widget::arrange(r);
    const float b = std::max(0.f, finiteOr(style().borderWidth, 0));
    area_->arrangeCached(r.inset({b, b, b, b}));
    noteWindow();
}

void DockFrame::afterLayout() {
    Window* w = window();
    if (!w || gesture_) return;
    const Rect was = rect_;
    place(clampRect(rect_, w->contentRect(), minimum()));  // also when only the origin moved
    // Moved by the window, maybe from under a drag.
    if (std::exchange(resized_, false) && rect_ != was && space_) space_->noteAreaMoved();
    if (space_) space_->frameRectChanged(*this);           // the layout follows a clamp
}

int DockFrame::edgesAt(Vec2 p, PointerType type) const {
    const float z = type == PointerType::Touch ? kTouchResizeZone : kResizeZone;
    const Rect b = bounds();
    if (!b.contains(p)) return 0;
    int e = 0;
    if (p.x < b.x + z) e |= kLeft;
    else if (p.x >= b.x + b.w - z) e |= kRight;
    if (p.y < b.y + z) e |= kTop;
    else if (p.y >= b.y + b.h - z) e |= kBottom;
    return e;
}

bool DockFrame::claimsPointerAt(Vec2 p, PointerType type) const { return edgesAt(p, type) != 0; }

PlatformBackend::Cursor DockFrame::cursor() const {
    using C = PlatformBackend::Cursor;
    const int e = gesture_ ? gesture_->edges : hoverEdges_;
    const bool h = (e & (kLeft | kRight)) != 0, v = (e & (kTop | kBottom)) != 0;
    if (h && v) return ((e & kLeft) != 0) == ((e & kTop) != 0) ? C::ResizeNWSE : C::ResizeNESW;
    if (h) return C::ResizeH;
    if (v) return C::ResizeV;
    return C::Arrow;
}

bool DockFrame::handleEvent(const Event& e) {
    const auto* pe = std::get_if<PointerEvent>(&e);
    if (!pe) return false;
    const bool ours = gesture_ && gesture_->type == pe->type && gesture_->id == pe->pointerId;
    switch (pe->action) {
    case PointerAction::Down: {
        if (gesture_ || pe->button != 0) return false;
        const int edges = edgesAt(pe->pos, pe->type);
        if (edges == 0) {
            // A stack's empty tab-strip area moves the frame (P25).
            DockStack* s = area_->stackAt(pe->pos);
            if (!s) return false;
            const TabBar& bar = s->bar();
            if (!bar.visible() || !bar.stripRect().contains(pe->pos) || bar.tabAt(pe->pos)) return false;
        }
        if (!capturePointer(*pe)) return false;
        // An edge resize held still then dragged keeps resizing.
        if (edges != 0) detail::HoldHook::continuousDrag(*this);
        gesture_ = Gesture{pe->type, pe->pointerId, edges, pe->pos, rect_, pe->pos};
        // A move shows its markers in its own drop overlay, for the move's whole length.
        if (edges == 0)
            if (Window* w = window()) {
                moveOverlay_ = &detail::DockDropOverlay::createForMove(*w, *this);
                moveOverlayGone_ = moveOverlay_->destroyed.connect([this] { moveOverlay_ = nullptr; });
            }
        refreshCursor();
        return true;
    }
    case PointerAction::Move: {
        if (!gesture_) {
            if (pe->type != PointerType::Touch) {
                const int edges = edgesAt(pe->pos, pe->type);
                if (edges != hoverEdges_) {
                    hoverEdges_ = edges;
                    refreshCursor();
                }
            }
            return false;
        }
        if (!ours) return false;
        Window* w = window();
        if (!w) return true;
        const Rect c = w->contentRect();
        gesture_->last = pe->pos;
        const Gesture& g = *gesture_;
        const Vec2 d{pe->pos.x - g.start.x, pe->pos.y - g.start.y};
        const Size mn = minimum();
        if (g.edges == 0) {
            place(clampRect({g.startRect.x + d.x, g.startRect.y + d.y, g.startRect.w, g.startRect.h}, c, mn));
            moveFeedback(pe->pos);
            return true;
        }
        // A dragged edge stops at the window's edge (where it started, when it started outside)
        // and where the frame would leave the window's reach or go below its minimum; the
        // opposite edge never moves.
        const Rect s = g.startRect;
        float x0 = s.x, y0 = s.y, x1 = s.x + s.w, y1 = s.y + s.h;
        if (g.edges & kLeft) {
            x0 = std::max(s.x + d.x, std::min(s.x, c.x));
            x0 = std::min(x0, std::min(x1 - mn.w, c.x + c.w - kKeepVisible));
        }
        if (g.edges & kRight) {
            x1 = std::min(x1 + d.x, std::max(s.x + s.w, c.x + c.w));
            x1 = std::max(x1, std::max(x0 + mn.w, c.x + kKeepVisible));
        }
        if (g.edges & kTop) {
            y0 = std::max(s.y + d.y, std::min(s.y, c.y));
            y0 = std::min(y0, std::min(y1 - mn.h, c.y + c.h - kKeepVisible));
        }
        if (g.edges & kBottom) {
            y1 = std::min(y1 + d.y, std::max(s.y + s.h, c.y + c.h));
            y1 = std::max(y1, y0 + mn.h);
        }
        place(clampRect({x0, y0, x1 - x0, y1 - y0}, c, mn));
        return true;
    }
    case PointerAction::Up:
    case PointerAction::Cancel: {
        if (!ours) return false;
        if (pe->action == PointerAction::Cancel) {
            endGesture(true);
            return true;
        }
        const Gesture g = *gesture_;
        // A move released on a marker docks the whole frame there.
        std::optional<DockDropSpot> spot;
        if (g.edges == 0) {
            moveFeedback(pe->pos);
            spot = movedSpot_;
        }
        endGesture(false);
        if (!space_) return true;
        if (spot && space_->dockFrameAt(*this, *spot)) return true;
        if (rect_ != g.startRect) space_->frameRectChanged(*this);
        return true;
    }
    case PointerAction::Leave: return false;
    }
    return false;
}

bool DockFrame::cancelPointerGesture() {
    if (!gesture_) return false;
    endGesture(true);
    return true;
}

void DockFrame::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (!gesture_ || gesture_->type != type || gesture_->id != pointerId) return;
    // Runs inside pushModal, setVisible or moveTo: nothing is removed here (the overlay goes at
    // its afterLayout) and no user code runs (the layout records the rect at afterLayout).
    gesture_.reset();
    movedSpot_.reset();
    moveOverlayGone_.disconnect();
    if (detail::DockDropOverlay* o = std::exchange(moveOverlay_, nullptr)) o->releaseMover();
    hoverEdges_ = 0;
    refreshCursor();
    requestAfterLayout();  // the clamp and frameRectChanged
}

void DockFrame::endGesture(bool restore) {
    if (!gesture_) return;
    if (restore) place(gesture_->startRect);
    gesture_.reset();
    endFeedback();
    refreshCursor();
    requestAfterLayout();  // the clamp, against the window as it is now
}

void DockFrame::hoverWithinChanged(bool inside) {
    if (!inside) hoverEdges_ = 0;  // the pointer left (or the window lost it)
}

void DockFrame::moveFeedback(Vec2 p) {
    movedSpot_.reset();
    Window* w = window();
    detail::DockDropOverlay* o = moveOverlay_;
    if (!w || !space_ || !gesture_ || !o) return;
    const std::size_t fi = space_->floatIndexOf(*this);
    // The dock area of this space actually under the pointer (this frame skipped): nothing when
    // another frame, another space's area, a dialog or a popup covers the point.
    // p is in this frame's frame (handleEvent's): the hit-test takes the window point.
    const Vec2 wp = mapToWindow(p);
    DockArea* a = nullptr;
    if (fi != kNpos)
        for (Widget* x = detail::DockHitTest::at(*w, wp, gesture_->type, this); x && !a; x = x->parent())
            if (auto* da = dynamic_cast<DockArea*>(x)) {
                if (da->space() != space_) break;
                a = da;
            }
    if (!a) {
        o->clear();
        return;
    }
    DockDragData data{space_, {}, false};
    panelsIn(space_->layout_.floats[fi].root, data.panels);
    const std::optional<Vec2> inArea = a->mapFromWindow(wp);  // scanDrop works in the area's frame
    if (!inArea) {
        o->clear();
        return;
    }
    DockArea::DropScan scan = a->scanDrop(*inArea, data, gesture_->type, fi);
    if (scan.markers.empty()) {
        o->clear();
        return;
    }
    movedSpot_ = scan.spot;
    o->show(*a, scan.spot ? scan.spot->preview : Rect{}, std::move(scan.markers), std::move(scan.sides), scan.hot,
            nullptr, std::nullopt);
}

void DockFrame::endFeedback() {
    movedSpot_.reset();
    moveOverlayGone_.disconnect();
    if (detail::DockDropOverlay* o = std::exchange(moveOverlay_, nullptr)) {
        o->clear();
        o->remove(Transition::Immediate);
    }
}

void DockFrame::raise() {
    if (space_) space_->raiseFrame(*this);
}

namespace detail {

void raiseDockFrameOf(Widget& target) {
    for (Widget* w = &target; w; w = w->parent())
        if (auto* f = dynamic_cast<DockFrame*>(w)) {
            f->raise();
            return;
        }
}

}  // namespace detail

// ---- DockSpace: frames.

std::vector<DockFrame*> DockSpace::frames() const { return frames_; }

std::size_t DockSpace::floatIndexOf(const DockFrame& f) const {
    for (std::size_t i = 0; i < layout_.floats.size(); ++i)
        if (layout_.floats[i].root.id == f.root_) return i;
    return kNpos;
}

DockFrame* DockSpace::frameOfPanel(const DockPanel& p) const {
    for (Widget* w = p.parent(); w; w = w->parent())
        if (auto* f = dynamic_cast<DockFrame*>(w)) return f->space_ == this ? f : nullptr;
    return nullptr;
}

void DockSpace::raiseFrame(DockFrame& f) {
    const std::size_t i = floatIndexOf(f);
    if (i == kNpos) return;
    if (i + 1 != layout_.floats.size()) {
        std::rotate(layout_.floats.begin() + static_cast<std::ptrdiff_t>(i),
                    layout_.floats.begin() + static_cast<std::ptrdiff_t>(i) + 1, layout_.floats.end());
        dirty_ = true;
        requestAfterLayout();
    }
    if (const auto it = std::find(frames_.begin(), frames_.end(), &f); it != frames_.end()) {
        frames_.erase(it);
        frames_.push_back(&f);
    }
    Widget* layer = f.parent();
    if (!layer || removalPendingFor(f)) return;
    const std::size_t last = lastFrameIndex(*layer, &f);
    if (last != kNpos && last > layer->indexOf(f)) f.moveTo(*layer, last);
}

void DockSpace::frameRectChanged(DockFrame& f) {
    const std::size_t i = floatIndexOf(f);
    if (i == kNpos) return;
    DockFloatState& fl = layout_.floats[i];
    std::vector<std::string> ids;
    panelsIn(fl.root, ids);
    for (const auto& id : ids) floatSizes_[id] = {f.rect_.w, f.rect_.h};
    if (fl.rect == f.rect_) return;
    fl.rect = f.rect_;  // only the rect: osWindow and desktopPos stay (P27)
    dirty_ = true;
    requestAfterLayout();
}

bool DockSpace::dockFrameAt(DockFrame& f, const DockDropSpot& spot) {
    const std::size_t i = floatIndexOf(f);
    if (i == kNpos) return false;
    std::string current;
    if (const DockNode* s = firstStack(layout_.floats[i].root)) current = s->current;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    std::vector<std::string> ids;
    panelsIn(layout_.floats[i].root, ids);
    const DockNodeId maxStack = maximizedStack();
    if (!dockFloatAt(layout_, i, spot.target, spot.side, spot.fraction)) return false;
    unmaximizeFor(ids, maxStack);
    if (const auto loc = findDockPanel(layout_, current); loc && panel(current)) {
        activeStack_ = loc->stack;
        activeId_ = current;
    }
    changed();
    return true;
}

// ---- DockSpace: floating and docking back.

DockSpace& DockSpace::setFloatingAllowed(bool on) {
    floatingAllowed_ = on;
    return *this;
}

Rect DockSpace::floatRectAt(const std::vector<std::string>& ids, Vec2 at) const {
    Size size = DockFrame::kDefaultSize;
    bool remembered = false;
    for (const auto& id : ids)
        if (const auto it = floatSizes_.find(id); it != floatSizes_.end()) {
            size = it->second;
            remembered = true;
            break;
        }
    if (!remembered)
        for (const auto& id : ids)
            if (DockPanel* p = panel(id)) {
                const float inf = std::numeric_limits<float>::infinity();
                Size m = p->measureCached({inf, inf});
                if (const auto* s = dynamic_cast<const DockStack*>(p->parent())) m.h += s->bar().bounds().h;
                size = {std::max(size.w, finiteOr(m.w, 0)), std::max(size.h, finiteOr(m.h, 0))};
                break;
            }
    return floatRect(size, at);
}

Rect DockSpace::floatRect(Size size, Vec2 at) const {
    constexpr Vec2 grab = DockFrame::kGrabOffset;
    return {detail::rtl(*this) ? at.x + grab.x - size.w : at.x - grab.x, at.y - grab.y, size.w, size.h};
}

void DockSpace::growFromRight(const std::string& id) {
    if (!detail::rtl(*this)) return;
    const DockPanel* p = panel(id);
    DockFrame* f = p ? frameOfPanel(*p) : nullptr;
    if (!f) return;
    const Rect r = f->frameRect();
    if (const float w = f->minimum().w; w > r.w) f->setFrameRect({r.x + r.w - w, r.y, w, r.h});
}

bool DockSpace::multipleWindows() const {
    Context* c = context();
    PlatformBackend* pl = c ? c->platform() : nullptr;
    if (!pl) return false;
    try {
        return pl->supportsMultipleWindows();
    } catch (...) {
        return false;
    }
}

bool DockSpace::floatsInOsWindow(const std::vector<std::string>& ids) const {
    bool any = false;
    for (const auto& id : ids)
        if (const DockPanel* p = panel(id)) {
            if (!p->detachable()) return false;
            any = true;
        }
    return any && multipleWindows();
}

bool DockSpace::floatPanels(const std::vector<std::string>& ids, std::string_view current, Rect rect, bool os,
                            std::optional<Vec2> desktop) {
    if (Window* w = window(); w && !os)
        rect = DockFrame::clampRect(rect, w->contentRect(), {DockFrame::kKeepVisible, DockFrame::kKeepVisible});
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (!floatDockPanels(layout_, ids, rect, os, current)) return false;
    if (os) {
        layout_.floats.back().desktopPos = desktop;
        freshOs_.push_back(layout_.floats.back().root.id);  // a failed window makes it a frame
        // A widget of the panels holding focus is focused again in the new window once the
        // reconcile moved it there (a move to another window drops focus); createOsFloat raises it.
        carryFocusOf(ids, false);
    }
    for (const auto& id : ids) {
        places_.erase(id);
        floatSizes_[id] = {rect.w, rect.h};
    }
    if (const auto loc = findDockPanel(layout_, current); loc && panel(current)) {
        activeStack_ = loc->stack;
        activeId_ = std::string(current);
    }
    changed();
    return true;
}

bool DockSpace::floatPanel(DockPanel& p, Rect windowRect) {
    if (panel(p.id()) != &p || !p.floatable()) return false;
    const bool wasClosed = std::find(layout_.closed.begin(), layout_.closed.end(), p.id()) != layout_.closed.end();
    std::optional<Context::DispatchGuard> guard;
    Context* c = context();
    if (c) guard.emplace(*c);
    const bool os = floatsInOsWindow({p.id()});
    // An OS window at the rect: the main window's origin plus the rect's top-left in desktop
    // units, when that origin is known (F10).
    std::optional<Vec2> desktop;
    if (Window* w = window(); os && w && c && c->platform())
        if (const std::optional<Vec2> o = originOf(*c->platform(), w->id())) {
            const float k = scaleOf(*c->platform(), w->id()) * c->userScale();
            desktop = Vec2{o->x + windowRect.x * k, o->y + windowRect.y * k};
        }
    if (!floatPanels({p.id()}, p.id(), windowRect, os, desktop)) return false;
    if (wasClosed) p.opened.emit();
    return true;
}

void DockSpace::floatInPlace(std::string id) {
    DockPanel* p = panel(id);
    const auto* s = p ? dynamic_cast<const DockStack*>(p->parent()) : nullptr;
    if (!s) return;
    Rect r = s->bounds();
    if (const auto it = floatSizes_.find(id); it != floatSizes_.end()) {
        if (detail::rtl(*this)) r.x += r.w - it->second.w;  // the corner where its tabs start stays
        r.w = it->second.w;
        r.h = it->second.h;
    }
    if (floatPanel(*p, r)) growFromRight(id);
}

void DockSpace::carryFocusOf(const std::vector<std::string>& ids, bool raise) {
    // Only the panels holding focus replace an earlier carry (several dockBacks before a reconcile).
    for (const auto& id : ids) {
        DockPanel* p = panel(id);
        Window* pw = p ? p->window() : nullptr;
        Widget* f = pw ? pw->focusedWidget() : nullptr;
        if (f && holdsWidget(*p, f)) {
            carryFocusGone_.disconnect();
            carryFocus_ = f;
            carryFrom_ = pw->id();
            carryRaise_ = raise;
            carryFocusGone_ = f->destroyed.connect([this] { carryFocus_ = nullptr; });
            return;
        }
    }
}

bool DockSpace::moveWholeFloat(Window& from, const std::vector<std::string>& ids, Rect rect, Vec2 desktop) {
    const OsFloat* o = nullptr;
    for (const auto& x : osFloats_)
        if (x->window == &from) o = x.get();
    if (!o) return false;
    DockFloatState* fl = nullptr;
    for (auto& f : layout_.floats)
        if (f.root.id == o->root) fl = &f;
    if (!fl) return false;
    std::vector<std::string> held, dragged = ids;
    panelsIn(fl->root, held);
    std::sort(held.begin(), held.end());
    std::sort(dragged.begin(), dragged.end());
    if (held != dragged) return false;
    PlatformBackend* pl = from.context().platform();
    if (!pl) return false;
    if (detail::rtl(*this)) {
        // By its right corner, at the width it has now.
        const float us = from.context().userScale();
        const float more = (from.layoutSize().w - rect.w) * scaleOf(*pl, from.id()) * us;
        desktop.x -= more;
        if (const Window* w = window()) rect.x -= more / (scaleOf(*pl, w->id()) * us);
    }
    try {
        if (!pl->capabilities().moveWindows) return false;
        pl->moveWindow(from.id(), desktop);  // its answer is not read (a false one still moved the model)
    } catch (...) {
        return false;  // unsupported: as without moveWindows
    }
    fl->rect.x = rect.x;
    fl->rect.y = rect.y;
    fl->desktopPos = desktop;
    dirty_ = true;
    requestAfterLayout();
    return true;
}

bool DockSpace::beginDockTo(DockPanel& p) {
    if (panel(p.id()) != &p || !findDockPanel(layout_, p.id())) return false;
    return startPick({p.id()}, false, p);
}

bool DockSpace::startPick(std::vector<std::string> ids, bool wholeStack, DockPanel& source) {
    Context* c = context();
    if (!c || c->dragActive() || ids.empty()) return false;
    DragData data;
    data.setValue(std::string(kDockPanelFormat), DockDragData{this, ids, wholeStack});
    DragOptions o;
    o.allowed = static_cast<std::uint8_t>(DropAction::Move);
    o.label = source.title();
    o.icon = source.icon();
    // No finished: the drop (DockArea::drop) docks; any other end (Escape, a click on no target,
    // a cancel) leaves the layout as it was, never floating anything (P19).
    if (!c->startStickyDrag(source, std::move(data), std::move(o))) return false;
    dockDragStarted(std::move(ids));
    return true;
}

void DockSpace::dockDragFinished(const std::vector<std::string>& ids, std::string_view current,
                                 const DragResult& r, std::optional<Size> size, std::optional<WindowId> origin) {
    // Only a release over no target (not a drop, not a cancel; a release another window reports
    // without positions is a cancel).
    if (r.action != DropAction::Ignore || r.cancelled || ids.empty()) return;
    for (const auto& id : ids)
        if (!findDockPanel(layout_, id)) return;
    Window* w = window();
    Context* c = context();
    if (!w || !c) return;
    Window* from = nullptr;
    if (origin)
        for (Window* x : c->windows())
            if (x->id() == *origin) from = x;
    PlatformBackend* const pl = c->platform();
    // Without window positions, released outside the OS float it started in (where another of
    // our windows may be under the pointer): the pick mode takes over (Tear-off on Wayland).
    if (from && from != w && !r.window && pl && !originOf(*pl, from->id())) {
        bool fromFloat = false;
        for (const auto& o : osFloats_) fromFloat = fromFloat || o->window == from;
        if (!fromFloat) return;
        DockPanel* src = panel(current);
        for (std::size_t i = 0; !src && i < ids.size(); ++i) src = panel(ids[i]);
        if (src) startPick(ids, size.has_value(), *src);
        return;
    }
    if (!floatingAllowed_) return;
    for (const auto& id : ids)
        if (const DockPanel* p = panel(id); p && !p->floatable()) return;
    // Over a dock area (this space's or another's) that refused it, a release changes nothing.
    if (r.window && (dockAreaAt(r.window->overlay(), r.pos) || dockAreaAt(r.window->root(), r.pos))) return;
    // The end point in this window's layout units (P9): through the desktop point when both
    // positions are known; else r.pos when it is in this window's units (released over it, or
    // outside every window from a drag that started in it).
    std::optional<Vec2> at;
    if (r.desktopPos && pl)
        if (const std::optional<Vec2> o = originOf(*pl, w->id())) {
            const float k = scaleOf(*pl, w->id()) * c->userScale();
            at = Vec2{(r.desktopPos->x - o->x) / k, (r.desktopPos->y - o->y) / k};
        }
    if (!at && (r.window == w || (!r.window && (!origin || from == w)))) at = r.pos;
    // An end point that cannot be mapped here (a drag whose origin window is gone): nothing floats.
    if (!at || !std::isfinite(at->x) || !std::isfinite(at->y)) return;
    Rect rect = floatRectAt(ids, *at);
    if (size) rect = floatRect(*size, *at);
    const std::string id(current);  // a copy: the reconcile runs focus handlers
    if (floatsInOsWindow(ids)) {
        // The window's top-left, from the release's desktop point as floatRect has it from a point
        // in the window, in the desktop units of the window the drag started in (F3); none without
        // positions.
        std::optional<Vec2> desktop;
        if (r.desktopPos && pl) {
            const Window* by = from ? from : r.window ? r.window : w;
            const float k = scaleOf(*pl, by->id()) * c->userScale();
            constexpr Vec2 grab = DockFrame::kGrabOffset;
            const float left = detail::rtl(*this) ? rect.w - grab.x : grab.x;  // of the pointer
            desktop = Vec2{r.desktopPos->x - left * k, r.desktopPos->y - grab.y * k};
        }
        // The whole OS float it started in (its only tab, or its tab strip): that window moves
        // there instead (with moveWindows); without, the reconcile keeps the window where it is.
        if (desktop && from && moveWholeFloat(*from, ids, rect, *desktop)) return;
        // A window that cannot be made leaves a frame.
        if (floatPanels(ids, id, rect, true, desktop)) growFromRight(id);
        return;
    }
    if (floatPanels(ids, id, rect)) growFromRight(id);
}

// ---- DockSpace: OS windows.

Window* DockArea::osWindow() const {
    if (!floating_ || !space_) return nullptr;
    const auto* o = space_->osFloatOf(*this);
    return o ? o->window : nullptr;
}

std::vector<Window*> DockSpace::floatWindows() const {
    std::vector<Window*> out;
    for (const auto& o : osFloats_)
        if (o->window) out.push_back(o->window);
    return out;
}

DockSpace& DockSpace::setFloatCloseAction(FloatClose action) {
    floatClose_ = action;
    return *this;
}

DockSpace::OsFloat* DockSpace::osFloatOf(const DockArea& area) const {
    for (const auto& o : osFloats_)
        if (o->area == &area) return o.get();
    return nullptr;
}

DockSpace::OsFloat* DockSpace::osFloatOfPanel(const DockPanel& p) const {
    for (const Widget* w = p.parent(); w; w = w->parent())
        if (const auto* a = dynamic_cast<const DockArea*>(w)) return a->isFloating() ? osFloatOf(*a) : nullptr;
    return nullptr;
}

std::unique_ptr<DockSpace::OsFloat> DockSpace::createOsFloat(const DockFloatState& fl) {
    Context* c = context();
    if (!c) return nullptr;
    std::string title;
    if (const DockNode* s = firstStack(fl.root)) {
        if (const DockPanel* p = snapPanel(s->current)) title = p->title();
        for (std::size_t i = 0; title.empty() && i < s->panels.size(); ++i)
            if (const DockPanel* p = snapPanel(s->panels[i])) title = p->title();
    }
    const float us = c->userScale();
    // The desktop point only where the platform places windows there (moveWindows); else it
    // places the window itself.
    std::optional<Vec2> at;
    if (PlatformBackend* pl = c->platform(); pl && fl.desktopPos) try {
            if (pl->capabilities().moveWindows) at = fl.desktopPos;
        } catch (...) {
            // Unsupported.
        }
    Window* w = nullptr;
    try {
        w = &c->createWindow(WindowDesc{.title = title,
                                        .size = {fl.rect.w * us, fl.rect.h * us},
                                        .detached = true,
                                        .desktopPos = at});
    } catch (...) {
        return nullptr;  // a frame instead (F11)
    }
    if (w->isFallbackFloating()) {  // not an OS window
        c->destroyWindow(*w);
        return nullptr;
    }
    auto o = std::make_unique<OsFloat>();
    o->window = w;
    o->root = fl.root.id;
    o->serial = nextOsSerial_++;
    DockArea& a = w->root().add<DockArea>(DockArea::Passkey{});
    a.space_ = this;
    a.floating_ = true;
    a.ownWindow_ = true;
    o->area = &a;
    OsFloat* raw = o.get();
    // The window torn down by someone else (Context::destroyWindow, ~Context): its panels die
    // with it; the next reconcile forgets this entry.
    o->areaGone = a.destroyed.connect([this, raw] {
        raw->area = nullptr;
        raw->window = nullptr;
        raw->menu = nullptr;
        requestAfterLayout();
    });
    w->setCloseHandler([alive = alive_, serial = o->serial] {
        if (DockSpace* sp = *alive) sp->closeOsFloat(serial);
    });
    raiseOsWindow(*o);
    return o;
}

void DockSpace::dropOsFloat(OsFloat& o) {
    o.areaGone.disconnect();
    o.menuGone.disconnect();
    o.menuOpen.disconnect();
    if (o.area) o.area->space_ = nullptr;
    o.area = nullptr;
    o.menu = nullptr;
    if (Window* w = std::exchange(o.window, nullptr)) {
        w->setCloseHandler({});
        Context& c = w->context();
        // Deferred to the end of the dispatch scope; a failing platform call is kept for
        // rethrowDeferred, never thrown from here (this also runs in ~DockSpace).
        Context::DispatchGuard guard(c);
        c.destroyWindow(*w);
    }
}

void DockSpace::raiseOsWindow(const OsFloat& o) {
    if (o.window) raiseWindowOf(*o.window);
}

void DockSpace::raiseWindowOf(Window& w) {
    PlatformBackend* pl = w.context().platform();
    if (!pl) return;
    try {
        if (pl->capabilities().raiseWindows) pl->raiseWindow(w.id());
    } catch (...) {
        // Unsupported.
    }
}

void DockSpace::dockDragOver(const DockArea& a, bool accepted) {
    Window* w = a.window();
    if (!w) return;
    raiseArea_ = &a;
    raiseRefused_ = !accepted;
    if (raiseWin_ == w->id()) return;
    forgetRaise();
    raiseArea_ = &a;
    raiseRefused_ = !accepted;
    raiseWin_ = w->id();
    raiseTimer_ = w->context().addTimer(kDockRaiseDelay, [alive = alive_, id = w->id()] {
        if (DockSpace* sp = *alive) sp->raiseRested(id);
    });
}

void DockSpace::dockDragLeft(const DockArea& a) {
    // A leave right after the area refused the same position keeps the rest (still over it).
    if (raiseArea_ == &a && !raiseRefused_) forgetRaise();
}

void DockSpace::forgetRaise() {
    if (raiseTimer_ != TimerId::Invalid)
        if (Context* c = context()) c->cancelTimer(raiseTimer_);
    raiseTimer_ = TimerId::Invalid;
    raiseWin_.reset();
    raiseArea_ = nullptr;
    raiseRefused_ = false;
}

void DockSpace::raiseRested(WindowId id) {
    raiseTimer_ = TimerId::Invalid;
    Context* c = context();
    if (!c || !c->dragActive() || raiseWin_ != id) return;
    // raiseWin_ stays: raised once while the drag rests there. A lone window has nothing above it.
    Window* target = nullptr;
    std::size_t normal = 0;
    for (Window* x : c->windows()) {
        if (x->kind() == WindowKind::Preview) continue;
        ++normal;
        if (x->id() == id) target = x;
    }
    if (target && normal > 1) raiseWindowOf(*target);
}

void DockSpace::refreshOsTitles() {
    for (const auto& o : osFloats_) {
        if (!o->window) continue;
        const DockFloatState* fl = nullptr;
        for (const auto& f : layout_.floats)
            if (f.root.id == o->root) fl = &f;
        const DockNode* s = fl ? firstStack(fl->root) : nullptr;
        if (!s) continue;
        const DockPanel* p = panel(s->current);
        for (std::size_t i = 0; !p && i < s->panels.size(); ++i) p = panel(s->panels[i]);
        if (!p || o->window->title() == p->title()) continue;
        try {
            o->window->setTitle(p->title());
        } catch (...) {
            // Cosmetic: the platform's title call never propagates out of the dock.
        }
    }
}

void DockSpace::closeOsFloat(std::uint64_t serial) {
    OsFloat* o = nullptr;
    for (const auto& x : osFloats_)
        if (x->serial == serial) o = x.get();
    if (!o || !o->window || !o->area) return;
    Window* const w = o->window;  // destroyed only when the outermost dispatch scope ends
    std::vector<std::string> ids;
    for (const DockStack* s : o->area->stacks())
        for (std::size_t k = 0; k < s->pageCount(); ++k)
            if (const DockPanel* p = s->panelAt(k)) ids.push_back(p->id());
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const FloatClose action = floatClose_;
    for (const auto& id : ids) {
        if (removalPendingFor(*this)) return;  // a closed handler removed this space
        DockPanel* p = panel(id);
        if (!p || p->window() != w) continue;  // user code moved it meanwhile
        if (action == FloatClose::DockBack || !p->closable()) {
            dockBack(*p);  // a panel the user may not close docks back
            continue;
        }
        if (closePanel(*p)) continue;
        // Its canClose refused (user code: look it up again): it docks back, so the window goes.
        if (removalPendingFor(*this)) return;
        p = panel(id);
        if (p && p->window() == w) dockBack(*p);
    }
}

void DockSpace::osWindowGoing(Window& w) {
    OsFloat* o = nullptr;
    for (const auto& x : osFloats_)
        if (x->window == &w) o = x.get();
    if (!o) return;  // not ours, or one this space destroys itself (dropOsFloat forgot it first)
    std::vector<DockPanel*> ps;
    if (o->area)
        for (const DockStack* st : o->area->stacks())
            for (std::size_t k = 0; k < st->pageCount(); ++k)
                if (DockPanel* p = st->panelAt(k); p && panel(p->id()) == p) ps.push_back(p);
    // The window is forgotten (the next reconcile drops the entry) and its panels are closed in
    // the model, as closePanel would without asking canClose: the window is going regardless.
    o->areaGone.disconnect();
    o->menuGone.disconnect();
    o->menuOpen.disconnect();
    if (o->area) o->area->space_ = nullptr;
    o->area = nullptr;
    o->menu = nullptr;
    o->window = nullptr;
    w.setCloseHandler({});
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    for (DockPanel* p : ps) {
        parkClosed(p->id());
        owedClosed_.push_back(p->id());
    }
    // Into the parking before the window's widgets die (our own moves: not unregistered). A
    // cross-window move runs the leaving window's handlers (blurred, popups closed); the first
    // error is rethrown after every panel moved.
    std::exception_ptr err;
    {
        const bool was = std::exchange(reconciling_, true);
        struct Restore {
            bool& f;
            bool v;
            ~Restore() { f = v; }
        } restore{reconciling_, was};
        for (DockPanel* p : ps) {
            if (panel(p->id()) != p || p->window() != &w) continue;  // a handler moved or removed it
            try {
                p->moveTo(*parking_);
            } catch (...) {
                if (!err) err = std::current_exception();
            }
        }
        changed();  // marks: the reconcile runs at afterLayout
    }
    needsReconcile_ = true;
    if (err) std::rethrow_exception(err);
}

void DockSpace::hookPlatform() {
    Context* c = context();
    if (!c) return;
    if (!windowGoing_.connected())
        windowGoing_ = detail::WindowGoingHook::of(*c).connect([this](Window& w) { osWindowGoing(w); });
    if (platformChanged_.connected()) return;
    // A platform about to be swapped (Context::setPlatform; the old one still current): the
    // layout takes the OS floats as their windows are now, and the floats follow the new
    // platform at the next afterLayout (frames without multiple windows, OS windows with).
    // No user code.
    platformChanged_ = detail::PlatformChangeHook::of(*c).connect([this] {
        if (Context* cx = context(); cx && cx->platform() && readOsFloats(layout_, *cx->platform(), false))
            dirty_ = true;
        // The windows it keeps (re-created on a platform with multiple windows, with no desktop
        // point) go back where they were, as a restore's do (fitKeptOsFloats).
        for (const auto& o : osFloats_)
            if (o->window && std::find(keptOsFloats_.begin(), keptOsFloats_.end(), o->window->id()) == keptOsFloats_.end())
                keptOsFloats_.push_back(o->window->id());
        osFailed_.clear();  // the new platform may create them
        needsReconcile_ = true;
        requestAfterLayout();
    });
}

// ---- DockSpace: OS floats in saved layouts.

bool DockSpace::allDetachable(const DockNode& root) const {
    std::vector<std::string> ids;
    panelsIn(root, ids);
    return std::all_of(ids.begin(), ids.end(), [this](const std::string& id) {
        const DockPanel* p = snapPanel(id);
        return !p || p->detachable();
    });
}

bool DockSpace::readOsFloats(DockLayout& l, PlatformBackend& pl, bool saving) const {
    Context* c = context();
    if (!c) return false;
    const float us = c->userScale();
    std::optional<Vec2> mainOrigin;
    float mk = us;  // desktop units per main-window layout unit
    if (Window* mw = window()) {
        mainOrigin = originOf(pl, mw->id());
        mk = scaleOf(pl, mw->id()) * us;
    }
    bool changedAny = false;
    for (const auto& o : osFloats_) {
        if (!o->window) continue;
        for (DockFloatState& f : l.floats) {
            if (f.root.id != o->root || !f.osWindow) continue;
            const DockFloatState was = f;
            const Size s = o->window->size();
            if (std::isfinite(s.w) && std::isfinite(s.h) && s.w > 0 && s.h > 0) {
                f.rect.w = s.w / us;
                f.rect.h = s.h / us;
            }
            if (const std::optional<Vec2> at = originOf(pl, o->window->id())) {
                f.desktopPos = at;
                if (mainOrigin) {
                    f.rect.x = (at->x - mainOrigin->x) / mk;
                    f.rect.y = (at->y - mainOrigin->y) / mk;
                }
            } else if (saving) {
                // Positions unknown: the platform places it again.
                f.rect.x = 0;
                f.rect.y = 0;
                f.desktopPos.reset();
            }
            changedAny = changedAny || f.rect != was.rect || f.desktopPos != was.desktopPos;
        }
    }
    return changedAny;
}

void DockSpace::placeRestoredFloats(DockLayout& l) const {
    Context* c = context();
    PlatformBackend* const pl = c ? c->platform() : nullptr;
    if (!pl || !multipleWindows()) return;
    std::vector<Rect> shown;
    try {
        if (!pl->capabilities().displays) return;
        shown = pl->displays();
    } catch (...) {
        return;  // unsupported: as saved
    }
    std::erase_if(shown, [](const Rect& d) {
        return !std::isfinite(d.x) || !std::isfinite(d.y) || !std::isfinite(d.w) || !std::isfinite(d.h) ||
               d.w <= 0 || d.h <= 0;
    });
    if (shown.empty()) return;
    // Layout units to desktop units with the main window's scale (the float's own is unknown
    // before its window exists).
    Window* const mw = window();
    const float k = (mw ? scaleOf(*pl, mw->id()) : 1.f) * c->userScale();
    const std::optional<Vec2> mainOrigin = mw ? originOf(*pl, mw->id()) : std::nullopt;
    const float inset = kRestoreInset * k;
    auto meets = [](const Rect& a, const Rect& b) {
        return std::min(a.x + a.w, b.x + b.w) > std::max(a.x, b.x) &&
               std::min(a.y + a.h, b.y + b.h) > std::max(a.y, b.y);
    };
    for (DockFloatState& f : l.floats) {
        if (!f.osWindow || !f.desktopPos || !allDetachable(f.root)) continue;  // else a frame
        const Vec2 d = *f.desktopPos;
        // Its top strip (where its tab strip is) on some display: it stays.
        const Rect strip{d.x, d.y, f.rect.w * k, inset};
        if (std::any_of(shown.begin(), shown.end(), [&](const Rect& r) { return meets(strip, r); })) continue;
        const Vec2 mid{d.x + f.rect.w * k * 0.5f, d.y + f.rect.h * k * 0.5f};
        const Rect* best = nullptr;
        float bestD = 0;
        for (const Rect& r : shown) {
            const float dx = r.x + r.w * 0.5f - mid.x, dy = r.y + r.h * 0.5f - mid.y;
            const float dd = dx * dx + dy * dy;
            if (!best || dd < bestD) {
                best = &r;
                bestD = dd;
            }
        }
        const Vec2 to{best->x + inset, best->y + inset};
        f.desktopPos = to;
        // x, y follow it (the main window's units), so a frame of it lands there too.
        if (mainOrigin) {
            f.rect.x = (to.x - mainOrigin->x) / k;
            f.rect.y = (to.y - mainOrigin->y) / k;
        }
        f.rect.w = std::min(f.rect.w, std::max(1.f, (best->w - 2 * inset) / k));
        f.rect.h = std::min(f.rect.h, std::max(1.f, (best->h - 2 * inset) / k));
    }
}

void DockSpace::fitKeptOsFloats() {
    const std::vector<WindowId> kept = std::exchange(keptOsFloats_, {});
    Context* c = context();
    PlatformBackend* const pl = c ? c->platform() : nullptr;
    if (!pl || kept.empty()) return;
    bool moves = false;
    try {
        moves = pl->capabilities().moveWindows;
    } catch (...) {
        // Unsupported.
    }
    const float us = c->userScale();
    auto same = [](Vec2 a, Vec2 b) {  // platforms report whole units (M3)
        return std::lround(a.x) == std::lround(b.x) && std::lround(a.y) == std::lround(b.y);
    };
    for (const auto& o : osFloats_) {
        Window* const fw = o->window;
        if (!fw || std::find(kept.begin(), kept.end(), fw->id()) == kept.end()) continue;
        const DockFloatState* fl = nullptr;
        for (const auto& f : layout_.floats)
            if (f.root.id == o->root) fl = &f;
        if (!fl) continue;
        const std::optional<Vec2> live = originOf(*pl, fw->id());
        // Where it goes: the restored point (with moveWindows), else where it is.
        const std::optional<Vec2> to = moves && fl->desktopPos ? fl->desktopPos : live;
        const Size size{fl->rect.w * us, fl->rect.h * us};
        const Size now = fw->size();
        const bool resize = std::isfinite(size.w) && std::isfinite(size.h) && size.w > 0 && size.h > 0 &&
                            (std::lround(now.w) != std::lround(size.w) || std::lround(now.h) != std::lround(size.h));
        if (resize && to) {
            // Window::setScreenRect (PlatformBackend::setWindowRect) takes the point in the
            // window's screen logical units: desktop / windowScale.
            const float ws = scaleOf(*pl, fw->id());
            try {
                fw->setScreenRect({to->x / ws, to->y / ws, size.w, size.h});
            } catch (...) {
                // Unsupported: it keeps its size.
            }
            continue;
        }
        if (!moves || !fl->desktopPos || (live && same(*live, *fl->desktopPos))) continue;
        try {
            pl->moveWindow(fw->id(), *fl->desktopPos);
        } catch (...) {
            // Unsupported: it stays where it is.
        }
    }
}

void DockSpace::recordDocked() {
    auto walk = [this](auto& self, const DockNode& n) -> void {
        if (n.kind == DockNode::Kind::Tabs) {
            for (std::size_t i = 0; i < n.panels.size(); ++i) {
                Place pl;
                pl.stack = n.id;
                pl.index = i;
                for (const auto& o : n.panels)
                    if (o != n.panels[i]) pl.neighbours.push_back(o);
                docked_[n.panels[i]] = std::move(pl);
            }
            return;
        }
        for (const auto& c : n.children) self(self, c);
    };
    walk(walk, layout_.main);
}

bool DockSpace::dockBack(DockPanel& p) {
    if (panel(p.id()) != &p) return false;
    const auto loc = findDockPanel(layout_, p.id());
    if (!loc || !loc->floatIndex) return false;
    const std::string id = p.id();
    const DockNodeId maxStack = maximizedStack();
    bool done = false;
    if (const auto it = docked_.find(id); it != docked_.end()) {
        const Place& pl = it->second;
        const DockNode* n = findIn(layout_.main, pl.stack);
        if (n && n->kind == DockNode::Kind::Tabs)
            done = dockPanelAt(layout_, id, pl.stack, DockSide::Center, pl.index);
        for (std::size_t i = 0; !done && i < pl.neighbours.size(); ++i)
            if (const auto nl = findDockPanel(layout_, pl.neighbours[i]); nl && !nl->floatIndex)
                done = dockPanelAt(layout_, id, nl->stack, DockSide::Center);
    }
    if (!done) {
        const DockNode* s = firstStack(layout_.main);
        done = dockPanelAt(layout_, id, s ? s->id : layout_.main.id, DockSide::Center);
    }
    if (!done) return false;
    unmaximizeFor({id}, maxStack);
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    carryFocusOf({id}, true);
    if (const auto nl = findDockPanel(layout_, id)) {
        activeStack_ = nl->stack;
        activeId_ = id;
    }
    changed();
    return true;
}

// ---- DockSpace: moving to another window.

void DockSpace::windowChanged(Window* old) {
    DockArea::windowChanged(old);
    Window* w = window();
    if (!w) return;
    hookPlatform();
    for (DockFrame* f : std::vector<DockFrame*>(frames_)) {
        if (f->window() == w) continue;
        const std::size_t last = lastFrameIndex(w->overlay(), f);
        if (!f->moveTo(w->overlay(), last == kNpos ? 0 : last + 1)) {
            // Being removed: its panels go with it.
            std::erase(frames_, f);
            f->space_ = nullptr;
            f->area_->space_ = nullptr;
            f->remove(Transition::Immediate);
        }
    }
    if (tabMenu_ && tabMenu_->window() != w && !tabMenu_->moveTo(w->overlay())) {
        tabMenuGone_.disconnect();
        tabMenuOpen_.disconnect();
        std::exchange(tabMenu_, nullptr)->remove(Transition::Immediate);
        refreshTabMenu();
    }
}

// ---- DockSpace: the tab menu.

DockSpace& DockSpace::setTabMenuBuilder(std::function<void(Menu&, DockPanel&)> fn) {
    tabMenuBuilder_ = std::move(fn);
    return *this;
}

void DockSpace::refreshTabMenu() {
    Window* w = window();
    if (!w) return;
    if (!tabMenu_) {
        tabMenu_ = &w->overlay().add<Menu>();
        tabMenuGone_ = tabMenu_->destroyed.connect([this] { tabMenu_ = nullptr; });
        tabMenuOpen_ = tabMenu_->aboutToOpen.connect([this](Widget& target, Vec2 point) {
            if (tabMenu_) fillTabMenu(*tabMenu_, target, point);
        });
    }
    // Each OS window has its own (a context menu opens only in its own window, P7).
    for (const auto& o : osFloats_) {
        if (!o->window || o->menu) continue;
        Menu& m = o->window->overlay().add<Menu>();
        o->menu = &m;
        OsFloat* raw = o.get();
        o->menuGone = m.destroyed.connect([raw] { raw->menu = nullptr; });
        o->menuOpen = m.aboutToOpen.connect([this, raw](Widget& target, Vec2 point) {
            if (raw->menu) fillTabMenu(*raw->menu, target, point);
        });
    }
    for (const auto& [id, s] : stacks_) {
        Menu* want = tabMenu_;
        if (const Window* sw = s->window(); sw && sw != w)
            for (const auto& o : osFloats_)
                if (o->window == sw) want = o->menu;
        if (want && s->bar().contextMenu() != want) s->bar().setContextMenu(want);
    }
}

void DockSpace::fillTabMenu(Menu& menu, Widget& target, Vec2 point) {
    Menu* m = &menu;
    m->clear();
    auto* bar = dynamic_cast<TabBar*>(&target);
    auto* s = bar ? dynamic_cast<DockStack*>(bar->parent()) : nullptr;
    if (!s || s->space_ != this) return;
    std::optional<std::size_t> i = bar->tabAt(point);
    if (!i) i = bar->current();  // the Menu key (and the strip's empty area): the current tab
    DockPanel* p = i ? s->panelAt(*i) : nullptr;
    if (!p) return;
    if (tabMenuBuilder_) {
        tabMenuBuilder_(*m, *p);
        return;
    }
    const std::string id = p->id();
    const bool floating = p->isFloating();
    using Own = detail::OwnMenuItem;
    Own::add(*m, maximized() == p ? StringId::DockMenuRestore : StringId::DockMenuMaximize, [this, id] {
         if (DockPanel* q = panel(id)) setMaximized(maximized() == q ? nullptr : q);
     }).setEnabled(!floating);
    Own::add(*m, StringId::DockMenuFloat, [this, id] { floatInPlace(id); }).setEnabled(p->floatable() && !floating);
    Own::add(*m, StringId::DockMenuDockBack, [this, id] {
         if (DockPanel* q = panel(id)) dockBack(*q);
     }).setEnabled(floating);
    Own::add(*m, StringId::DockMenuDockTo, [this, id] {
        if (DockPanel* q = panel(id)) beginDockTo(*q);
    });
    Own::add(*m, StringId::DockMenuClose, [this, id] {
         if (DockPanel* q = panel(id)) closePanel(*q);
     }).setEnabled(p->closable());
}

}  // namespace wb
