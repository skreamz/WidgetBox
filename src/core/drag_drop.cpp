// Drag and drop: DragData, the widget hooks, the preview and the Context's drag session.
#include "widgetbox/drag_drop.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "animation_detail.hpp"
#include "gesture_arena.hpp"
#include "icon_paint.hpp"
#include "mirror.hpp"
#include "tree_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"

namespace wb {

// ---- DragData ----

DragData::Entry& DragData::entry(std::string format) {
    for (Entry& e : entries_)
        if (e.format == format) return e;
    entries_.push_back({std::move(format), std::nullopt, {}});
    return entries_.back();
}

const DragData::Entry* DragData::find(std::string_view format) const {
    for (const Entry& e : entries_)
        if (e.format == format) return &e;
    return nullptr;
}

DragData& DragData::setText(std::string format, std::string text) {
    entry(std::move(format)).text = std::move(text);
    return *this;
}

std::optional<std::string_view> DragData::text(std::string_view format) const {
    const Entry* e = find(format);
    if (!e || !e->text) return std::nullopt;
    return std::string_view{*e->text};
}

DragData& DragData::addFile(std::string path) {
    files_.push_back(std::move(path));
    entry(std::string(kFilesFormat));
    return *this;
}

std::vector<std::string> DragData::formats() const {
    std::vector<std::string> out;
    out.reserve(entries_.size());
    for (const Entry& e : entries_) out.push_back(e.format);
    return out;
}

// ---- Widget hooks ----

namespace detail {

struct DragHooks {
    std::function<bool(DragData&, DragOptions&)> prepare;
    DropHandler handler;
    bool empty() const { return !prepare && !handler.over && !handler.leave && !handler.drop; }
};

void DragHooksDeleter::operator()(DragHooks* h) const noexcept { delete h; }

// The drag's preview: the options' icon and label on a raised card, 12 beside the pointer (right of
// it, or left of it in a right-to-left layout) and 16 below it, in the window's overlay. Never
// hit-test visible. Tagged "refused" while nothing accepts the drag. In a preview window
// (`inWindow`) it fills the window's root instead, tagged "window" for good (outside every window
// nothing accepts).
class DragPreview final : public Widget {
public:
    static constexpr float kOffsetX = 12, kOffsetY = 16, kIconGap = 6;

    DragPreview(std::string text, std::optional<Icon> icon, bool inWindow = false)
        : text_(std::move(text)), icon_(icon), inWindow_(inWindow) {
        setHitTestVisible(false);
        setLabel(text_);
        if (inWindow_) setTag("window");
    }
    std::string_view typeName() const override { return "DragPreview"; }

    // Laid out as the drag's source is; without one, as the Context is.
    void layOutAs(const Widget* source) {
        std::optional<LayoutDirection> d;
        if (const Context* c = context(); c && source && source->layoutDirection() != c->layoutDirection())
            d = source->layoutDirection();
        setLayoutDirection(d);
    }
    // Where the left edge of a preview w wide goes for a pointer at x, `unit` to a layout unit.
    static float besidePointer(float x, float w, bool turn, float unit = 1) {
        return turn ? x - (kOffsetX + w) * unit : x + kOffsetX * unit;
    }

    void follow(Vec2 pointer) {
        if (pointer.x == pointer_.x && pointer.y == pointer_.y) return;
        pointer_ = pointer;
        invalidateLayout();
    }
    void setRefused(bool refused) {
        if (!inWindow_) setTag(refused ? "refused" : "");
    }

    Size measure(Size) override {
        const Insets pad = style().padding;
        const Size t = text_.empty() ? Size{0, 0} : detail::measureText(*this, text_, {});
        const Size i = icon_ ? icon_->size : Size{0, 0};
        const float gap = icon_ && !text_.empty() ? kIconGap : 0.f;
        return {pad.left + i.w + gap + t.w + pad.right, pad.top + std::max(i.h, t.h) + pad.bottom};
    }
    // The overlay places it like a Canvas child (the measured size); the position is the
    // pointer's.
    // In a preview window the root gives it the whole window.
    void arrange(Rect r) override {
        if (inWindow_) Widget::arrange(r);
        else Widget::arrange({besidePointer(pointer_.x, r.w, rtl(*this)), pointer_.y + kOffsetY, r.w, r.h});
    }

protected:
    void paintContent(Painter& p) override {
        const Style& s = style();
        Rect in = bounds().inset(s.padding);  // left to right, and each part turned as it is drawn
        const auto turned = [&, turn = rtl(*this)](Rect r) { return mirrorIf(turn, bounds(), r); };
        if (icon_) {
            const Rect dst{in.x, in.y + (in.h - icon_->size.h) * 0.5f, icon_->size.w, icon_->size.h};
            paintIcon(p, *this, *icon_, turned(dst), s.foreground);
            const float used = icon_->size.w + kIconGap;
            in.x += used;
            in.w = std::max(0.f, in.w - used);
        }
        if (!text_.empty()) paintText(p, *this, text_, turned(in), s.foreground, {});
    }

private:
    std::string text_;
    std::optional<Icon> icon_;
    bool inWindow_ = false;
    Vec2 pointer_{};
};

}  // namespace detail

Widget& Widget::setDragSource(std::function<bool(DragData&, DragOptions&)> prepare) {
    if (!prepare && !dragHooks_) return *this;
    if (!dragHooks_) dragHooks_.reset(new detail::DragHooks);
    dragHooks_->prepare = std::move(prepare);
    if (dragHooks_->empty()) dragHooks_.reset();
    return *this;
}

Widget& Widget::setDropHandler(DropHandler handler) {
    const bool none = !handler.over && !handler.leave && !handler.drop;
    if (none && !dragHooks_) return *this;
    if (!dragHooks_) dragHooks_.reset(new detail::DragHooks);
    dragHooks_->handler = std::move(handler);
    if (dragHooks_->empty()) dragHooks_.reset();
    return *this;
}

bool Widget::isDragSource() const { return dragHooks_ && dragHooks_->prepare; }

bool Widget::hasDropHandler() const {
    return dragHooks_ && (dragHooks_->handler.over || dragHooks_->handler.leave || dragHooks_->handler.drop);
}

// The callbacks are copied before they run, so one may replace the handler.
DropAction Widget::dragOver(const DragEvent& e) {
    if (!dragHooks_ || !dragHooks_->handler.over) return DropAction::Ignore;
    auto over = dragHooks_->handler.over;
    return over(e);
}

void Widget::dragLeave() {
    if (!dragHooks_ || !dragHooks_->handler.leave) return;
    auto leave = dragHooks_->handler.leave;
    leave();
}

bool Widget::drop(const DragEvent& e, DropAction action) {
    if (!dragHooks_ || !dragHooks_->handler.drop) return false;
    auto fn = dragHooks_->handler.drop;
    return fn(e, action);
}

bool Widget::startDrag(const PointerEvent& e, DragData data, DragOptions options) {
    Context* c = context();
    if (!c || !window_ || dying_ || c->dragActive() || window_->pointerRouting_ == 0 || c->removalPending(*this) ||
        !captureWithin(e))
        return false;
    // e is in this widget's frame (handleEvent's); the session works in window units.
    PointerEvent windowEvent = e;
    windowEvent.pos = mapToWindow(e.pos);
    return c->beginDrag(*window_, *this, this, windowEvent, std::move(data), std::move(options));
}

bool Widget::startDrag(const PointerEvent& e, DragData data) { return startDrag(e, std::move(data), DragOptions{}); }

// ---- The session ----

struct Context::DragPress {
    Window* window = nullptr;
    PointerType type = PointerType::Mouse;
    std::uint64_t id = 0;
    Vec2 pos;         // the Down's
    double time = 0;  // the Down's Context::time()
    Widget* source = nullptr;
    ScopedConnection sourceGone;
};

struct Context::DragSession {
    Window* origin = nullptr;   // the pointer's capture is here (an OS drag's window)
    Window* current = nullptr;  // under the pointer: hit-tested, holds the preview
    bool fromOs = false;        // an OS drag: no source, no capture, no cursor
    bool osPlaced = false;      // an OS drag had a Move (File and Text positions are then unused)
    PointerType type = PointerType::Mouse;
    std::uint64_t id = 0;
    std::uint32_t buttons = 0;  // the capture's buttons at the start: their Up drops
    Widget* source = nullptr;
    ScopedConnection sourceGone;
    DragData data;
    DragOptions options;
    Widget* target = nullptr;
    ScopedConnection targetGone;
    DropAction action = DropAction::Ignore;  // what the target answered
    detail::DragPreview* preview = nullptr;
    ScopedConnection previewGone;
    Vec2 downPos;
    double downTime = 0;
    Vec2 pos;  // the last position (in `current`) and modifiers the targets were asked with
    Modifiers mods;
    Vec2 originPos;  // the pointer in origin's coordinates, for when `current` closes
    TimerId timer = TimerId::Invalid;  // auto-scroll
    double lastStep = 0;
    bool ending = false;  // inside endDrag: cancelDrag is a no-op
    bool sticky = false;  // Context::startStickyDrag: no pointer held, the next press drops
    bool osLeft = false;  // an OS drag that left the window, nothing dropped
    bool byPointer = false;  // the pointer's press or release ended it, not a key, a pad or code
    bool placed = true;   // pos is the pointer's (a sticky drag: since its last Move)
    bool captured = false;  // PlatformBackend::setPointerCapture(origin, true) answered true
    bool cursorSet = false;  // the session set the platform cursor (given back at the end)
    // The preview window outside every window, and its DragPreview; ghostFailed: creating one
    // failed, so this drag shows none.
    Window* ghost = nullptr;
    detail::DragPreview* ghostPreview = nullptr;
    ScopedConnection ghostPreviewGone;
    bool ghostFailed = false;
};

DragData* Widget::sourceDragData() {
    Context* c = context();
    if (!c || !c->drag_) return nullptr;
    Context::DragSession& s = *c->drag_;
    return !s.fromOs && !s.ending && s.source == this ? &s.data : nullptr;
}

namespace {

bool sameMods(Modifiers a, Modifiers b) {
    return a.shift == b.shift && a.ctrl == b.ctrl && a.alt == b.alt && a.super == b.super;
}

// Copy with Ctrl, Link with Ctrl+Shift; on Apple, Copy with Option, Link with Option+Cmd.
DropAction propose(std::uint8_t allowed, Modifiers m, bool apple) {
    const bool copy = apple ? m.alt : m.ctrl;
    const bool link = copy && (apple ? m.super : m.shift);
    DropAction want = link && allowsAction(allowed, DropAction::Link) ? DropAction::Link
                      : copy                                         ? DropAction::Copy
                                                                     : DropAction::Move;
    if (allowsAction(allowed, want)) return want;
    for (DropAction a : {DropAction::Move, DropAction::Copy, DropAction::Link})
        if (allowsAction(allowed, a)) return a;
    return DropAction::Ignore;
}

// Whether p lies inside a and within its auto-scroll margin (ScrollArea::nearAutoScrollEdge).
bool nearScrollEdge(const ScrollArea& a, Vec2 p) { return a.bounds().contains(p) && a.nearAutoScrollEdge(p); }

// A window's place in the platform's global desktop space (backend.hpp): its content's
// origin, and that space's units per layout unit (the window's scale times the user scale).
struct Placement {
    Vec2 origin;
    float k;
    Vec2 toDesktop(Vec2 local) const { return {origin.x + local.x * k, origin.y + local.y * k}; }
    Vec2 toLocal(Vec2 desktop) const { return {(desktop.x - origin.x) / k, (desktop.y - origin.y) / k}; }
};

// nullopt when the platform cannot tell; a throw, a non-finite origin or a scale that is not
// finite and positive read as nullopt too.
std::optional<Placement> placementOf(PlatformBackend& p, WindowId id, float userScale) {
    try {
        const std::optional<Vec2> o = p.windowOrigin(id);
        if (!o || !std::isfinite(o->x) || !std::isfinite(o->y)) return std::nullopt;
        const float k = p.windowScale(id) * userScale;
        if (!std::isfinite(k) || !(k > 0)) return std::nullopt;
        return Placement{*o, k};
    } catch (...) {
        return std::nullopt;
    }
}

// The platform's capabilities; a throw reads as none.
PlatformCapabilities capabilitiesOf(const PlatformBackend& p) {
    try {
        return p.capabilities();
    } catch (...) {
        return {};
    }
}

bool multipleWindows(const PlatformBackend& p) {
    try {
        return p.supportsMultipleWindows();
    } catch (...) {
        return false;
    }
}

}  // namespace

bool Context::dragTargetable(const Widget& x, const Window* w, bool shown) const {
    if (x.dying_ || x.window_ != w || !x.enabled() || removalPending(x)) return false;
    if (shown)
        for (const Widget* y = &x; y; y = y->parent_)
            if (!y->visible_) return false;
    return true;
}

void Context::dragPressed(Window& w, Widget& capturer, const Widget* consumer, const PointerEvent& e) {
    if (e.button != 0 || drag_) return;
    Widget* source = nullptr;
    for (Widget* x = &capturer; x && !source; x = x->parent_)
        if (x->isDragSource()) source = x;
    // A descendant of the source consumed the Down: the gesture is its own.
    if (source && consumer && consumer != source && detail::within(consumer, *source)) source = nullptr;
    // A drag-enabled item view between the capturer and the source, pressed on a row, drags
    // the row itself (a touch Down it leaves unconsumed, so enclosing scroll areas still pan).
    for (const Widget* x = &capturer; source && x && x != source; x = x->parent_)
        if (auto* v = dynamic_cast<const ItemView*>(x); v && v->dragEnabled()) {
            const std::optional<Vec2> at = v->mapFromWindow(e.pos);  // indexAt takes the view's frame
            if (at && v->indexAt(*at)) source = nullptr;
        }
    if (!source) {
        if (dragPress_ && dragPress_->window == &w && dragPress_->type == e.type && dragPress_->id == e.pointerId)
            dragPress_.reset();
        return;
    }
    auto p = std::make_shared<DragPress>();
    p->window = &w;
    p->type = e.type;
    p->id = e.pointerId;
    p->pos = e.pos;
    p->time = time_;
    p->source = source;
    p->sourceGone = source->destroyed.connect([raw = p.get()] { raw->source = nullptr; });
    dragPress_ = std::move(p);
}

void Context::dragPressEnded(const Window& w, const PointerEvent& e) {
    if (dragPress_ && dragPress_->window == &w && dragPress_->type == e.type && dragPress_->id == e.pointerId)
        dragPress_.reset();
}

Context::DragPressStep Context::dragPressStep(const Window& w, const PointerEvent& e) const {
    const DragPress* p = dragPress_.get();
    if (!p || p->window != &w || p->type != e.type || p->id != e.pointerId) return DragPressStep::Ignore;
    if (drag_) return DragPressStep::Drop;
    const float dist = std::hypot(e.pos.x - p->pos.x, e.pos.y - p->pos.y);
    if (!std::isfinite(dist)) return DragPressStep::Wait;
    if (e.type == PointerType::Touch) {
        if (!(dist > kLongPressSlop)) return DragPressStep::Wait;
        // A quick swipe: left to the widgets (a pan).
        if (time_ - p->time < gestureSettings_.longPressSeconds) return DragPressStep::Drop;
    } else if (!(dist > kDragThreshold)) {
        return DragPressStep::Wait;
    }
    return DragPressStep::Start;
}

bool Context::dragPressReady(const Window& w, const Widget* src, const PointerEvent& e) const {
    return src && !src->dying_ && src->window_ == &w && src->isDragSource() && src->enabled() &&
           !removalPending(*src) && src->captureWithin(e);
}

bool Context::dragPressWouldStart(const Window& w, const PointerEvent& e) const {
    return dragPressStep(w, e) == DragPressStep::Start && dragPressReady(w, dragPress_->source, e);
}

const Widget* Context::dragPressSource(const Window& w, PointerType type, std::uint64_t id) const {
    const DragPress* p = dragPress_.get();
    if (!p || drag_ || p->window != &w || p->type != type || p->id != id) return nullptr;
    return p->source;
}

bool Context::dragPressMoved(Window& w, const PointerEvent& e) {
    const std::shared_ptr<DragPress> p = dragPress_;
    switch (dragPressStep(w, e)) {
    case DragPressStep::Ignore:
    case DragPressStep::Wait: return false;
    case DragPressStep::Drop: dragPress_.reset(); return false;
    case DragPressStep::Start: break;
    }
    dragPress_.reset();
    Widget* src = p->source;
    if (!dragPressReady(w, src, e)) return false;
    DispatchGuard guard(*this);
    auto prepare = src->dragHooks_->prepare;  // a copy: prepare may replace it
    DragData data;
    DragOptions options;
    if (!prepare(data, options)) return drag_ != nullptr;  // prepare may have started one itself
    // prepare is user code. Removals are deferred, so src is alive; it must still hold the press.
    if (drag_) return true;  // prepare called startDrag: the session has the pointer
    if (src->window_ != &w || removalPending(*src) || !src->captureWithin(e)) return false;
    return beginDrag(w, *src, nullptr, e, std::move(data), std::move(options));
}

bool Context::beginDrag(Window& w, Widget& source, const Widget* caller, const PointerEvent& e, DragData data,
                        DragOptions options) {
    if (drag_ || tearingDown_ || w.tearingDown_) return false;
    if (e.action != PointerAction::Down && e.action != PointerAction::Move) return false;
    const Window::PointerKey key{e.type, e.pointerId};
    auto cap = w.findCapture(key);
    if (cap == w.captures_.end() || !cap->widget) return false;
    DispatchGuard guard(*this);
    dragPress_.reset();
    if (e.type == PointerType::Touch) w.disarmTouchHold(e.pointerId);  // the drag claims the finger
    auto s = std::make_shared<DragSession>();
    s->origin = s->current = &w;
    s->type = e.type;
    s->id = e.pointerId;
    s->buttons = cap->buttons;
    s->source = &source;
    s->sourceGone = source.destroyed.connect([raw = s.get()] { raw->source = nullptr; });
    s->data = std::move(data);
    s->options = std::move(options);
    s->downPos = s->pos = s->originPos = e.pos;
    s->downTime = time_;
    s->mods = e.mods;
    // The session owns the pointer: the capture entry stays, dropped, so nothing else hears it
    // (hover refresh skips it) until the drag ends.
    Widget* const old = std::exchange(cap->widget, nullptr);
    cap->primary = false;
    w.refreshPressed(*old);
    detail::GestureArena::forgetPresses(*old, e.type, e.pointerId);
    drag_ = s;
    if (e.type == PointerType::Touch) haptic(HapticFeedback::Medium);
    // The platform keeps reporting the pointer to the origin outside it (released at the end).
    if (platform_ && e.type != PointerType::Touch && capabilitiesOf(*platform_).pointerCapture) {
        try {
            s->captured = platform_->setPointerCapture(w.id(), true);
        } catch (...) {
            s->captured = false;
        }
    }
    for (Window* x : windowPtrs_) x->dragStartedForTooltip();
    if (!w.hoverOwner_ || *w.hoverOwner_ == key) w.setHover(nullptr, key);
    dragShowPreview(*s);
    // The drag claims the pointer: its recognisers fail (a begun one is Cancelled).
    if (w.gestureArena_ && !w.gestureMuted_) {
        w.gestureArena_->claimed(e.pointerId, e.type);
        if (drag_ != s) return true;
    }
    if (old != caller) {
        PointerEvent cancel = e;
        cancel.action = PointerAction::Cancel;
        detail::handleInFrame(*old, cancel);  // the old capturer only: no bubbling
        if (drag_ != s) return true;
    }
    dragRetarget({&w, e.pos}, e.mods);
    return true;
}

bool Context::startStickyDrag(Widget& source, DragData data, DragOptions options) {
    Window* const w = source.window_;
    if (drag_ || tearingDown_ || !w || w->tearingDown_ || w->kind_ == WindowKind::Preview || source.dying_ ||
        removalPending(source) ||
        std::find(windowPtrs_.begin(), windowPtrs_.end(), w) == windowPtrs_.end())
        return false;
    DispatchGuard guard(*this);
    dragPress_.reset();
    auto s = std::make_shared<DragSession>();
    s->origin = s->current = w;
    s->sticky = true;
    s->placed = false;  // no target and no preview until the first Move
    s->type = PointerType::Mouse;
    s->source = &source;
    // A sticky drag has no pointer held to end it: its source's destruction cancels it, at the
    // next update() (no user code from inside a destruction).
    s->sourceGone = source.destroyed.connect([this, weak = std::weak_ptr<DragSession>(s)] {
        const std::shared_ptr<DragSession> d = weak.lock();
        if (!d) return;
        d->source = nullptr;
        if (d->ending) return;
        addTimer(0, [this, weak] {
            const std::shared_ptr<DragSession> live = weak.lock();
            if (live && drag_ == live && !live->source) cancelDrag();
        });
    });
    s->data = std::move(data);
    s->options = std::move(options);
    // Until a Move, the last place the mouse was seen in the source's window (for a cancel's
    // DragResult).
    if (w->hoverPos_ && w->hoverPos_->key.type != PointerType::Touch) s->pos = w->hoverPos_->pos;
    s->downPos = s->originPos = s->pos;
    s->downTime = time_;
    drag_ = s;
    // Hover and tooltips are suppressed while it runs (a held press keeps its own hover).
    for (Window* x : windowPtrs_) {
        x->dragStartedForTooltip();
        if (x->hoverOwner_ && x->hoverOwner_->type != PointerType::Touch && x->mayHover(*x->hoverOwner_))
            x->setHover(nullptr, *x->hoverOwner_);
    }
    if (platform_) {
        s->cursorSet = true;
        try {
            platform_->setCursor(PlatformBackend::Cursor::NotAllowed);
        } catch (...) {
            // Cosmetic: never propagates.
        }
    }
    return true;
}

bool Context::dragSticky() const { return drag_ && drag_->sticky; }

bool Context::dragShowsCursor() const { return drag_ && !drag_->fromOs && drag_->type != PointerType::Touch; }

bool Context::dragOwns(const Window& w, const PointerEvent& e) const {
    if (drag_ && drag_->sticky) {
        // Any window's mouse and pen events, and a touch's Down (a tap), except those of a
        // pointer whose press the window still holds (it finishes as usual).
        if (drag_->ending || w.tearingDown_ || w.kind_ == WindowKind::Preview ||
            std::find(windowPtrs_.begin(), windowPtrs_.end(), &w) == windowPtrs_.end())
            return false;
        const Window::PointerKey key{e.type, e.pointerId};
        if (std::any_of(w.captures_.begin(), w.captures_.end(),
                        [&](const Window::PointerCapture& c) { return c.pointer == key; }))
            return false;
        return e.type != PointerType::Touch || e.action == PointerAction::Down;
    }
    if (!drag_ || drag_->fromOs || drag_->type != e.type || drag_->id != e.pointerId) return false;
    // Platforms that capture the held pointer (SDL's mouse auto-capture, on by default) report it
    // to the origin window, also outside it; dragLocate maps that into the window under it.
    if (drag_->origin == &w) return true;
    if (std::find(windowPtrs_.begin(), windowPtrs_.end(), &w) == windowPtrs_.end()) return false;
    // A platform that does not capture the pointer may report it to the window under it: with
    // window positions every event, without them its end (dragPointer cancels the drag there).
    if (e.action == PointerAction::Up || e.action == PointerAction::Cancel) return true;
    return platform_ && placementOf(*platform_, w.id(), userScale()).has_value();
}

std::optional<Vec2> Context::dragDesktop(const Window& w, Vec2 pos) const {
    if (!platform_) return std::nullopt;
    const std::optional<Placement> a = placementOf(*platform_, w.id(), userScale());
    if (!a) return std::nullopt;
    return a->toDesktop(pos);
}

Context::DragSpot Context::dragLocate(Window& from, Vec2 pos) const {
    const DragSpot here{&from, pos};
    if (!platform_ || (drag_ && drag_->fromOs)) return here;
    const std::optional<Vec2> desktop = dragDesktop(from, pos);
    if (!desktop) return here;
    std::optional<WindowId> id;
    try {
        id = platform_->windowAt(*desktop);
    } catch (...) {
        return here;
    }
    if (!id || *id == from.id()) return here;
    const auto it = std::find_if(windowPtrs_.begin(), windowPtrs_.end(), [&](Window* x) { return x->id() == *id; });
    // A Preview window (a drag's ghost) is never a target, even from a platform that answers it:
    // the pointer stays in the origin window (its targets below, or none outside it).
    if (it == windowPtrs_.end() || (*it)->tearingDown_ || (*it)->kind_ == WindowKind::Preview) return here;
    const std::optional<Placement> b = placementOf(*platform_, *id, userScale());
    if (!b) return here;
    return {*it, b->toLocal(*desktop)};
}

void Context::dragShowPreview(DragSession& s) {
    if (s.options.label.empty() && !s.options.icon) return;  // the cursor alone shows the drag
    if (s.preview || s.ghost || !s.placed) return;
    auto& preview = s.current->overlayPtr_->add<detail::DragPreview>(s.options.label, s.options.icon);
    s.preview = &preview;
    s.previewGone = preview.destroyed.connect([raw = &s] { raw->preview = nullptr; });
    preview.layOutAs(s.source);
    preview.follow(s.pos);
    preview.setRefused(!s.target);
}

void Context::dragMoveTo(DragSession& s, DragSpot spot) {
    if (spot.window != s.current) {
        // Into another window: the preview goes with the pointer (the target is left by the
        // caller's hit test).
        if (detail::DragPreview* pv = std::exchange(s.preview, nullptr)) {
            s.previewGone.disconnect();
            pv->remove(Transition::Immediate);
        }
        s.current = spot.window;
    }
    s.pos = spot.pos;
    s.placed = true;
    dragPlaceGhost(s);
}

void Context::dragPlaceGhost(DragSession& s) {
    // Where the preview window goes: outside every window (the spot outside its window's area,
    // where dragLocate found no other window), with window positions, on a platform that can
    // show and move one.
    std::optional<Vec2> at;
    // The preview window's size in layout units: the options', else the overlay preview's measured size.
    const auto layoutSize = [&s] {
        constexpr float kAny = std::numeric_limits<float>::infinity();
        if (s.options.previewSize) return *s.options.previewSize;
        if (s.ghost) return s.ghost->layoutSize();
        return s.preview ? s.preview->measure({kAny, kAny}) : Size{0, 0};
    };
    if (!s.sticky && !s.fromOs && !s.ghostFailed && s.placed && platform_ &&
        (!s.options.label.empty() || s.options.icon)) {
        const Size ls = s.current->layoutSize();
        const bool inside = s.pos.x >= 0 && s.pos.y >= 0 && s.pos.x < ls.w && s.pos.y < ls.h;
        if (!inside) {
            const PlatformCapabilities caps = capabilitiesOf(*platform_);
            if (caps.previewWindows && caps.moveWindows && multipleWindows(*platform_))
                if (const auto pl = placementOf(*platform_, s.current->id(), userScale())) {
                    const Vec2 d = pl->toDesktop(s.pos);
                    const bool turn = s.source ? detail::rtl(*s.source) : layoutDirection_ == LayoutDirection::RightToLeft;
                    at = Vec2{detail::DragPreview::besidePointer(d.x, turn ? layoutSize().w : 0, turn, pl->k),
                              d.y + detail::DragPreview::kOffsetY * pl->k};
                }
        }
    }
    if (!at) {
        dragDropGhost(s);
        dragShowPreview(s);  // the overlay preview returns
        return;
    }
    if (s.ghost) {
        // Its answer is not read: SDL's offscreen driver moves a window and answers false.
        try {
            platform_->moveWindow(s.ghost->id(), *at);
        } catch (...) {
            // Cosmetic: never propagates.
        }
        return;
    }
    Size size = layoutSize();
    size = {size.w * userScale(), size.h * userScale()};
    if (!std::isfinite(size.w) || !std::isfinite(size.h) || !(size.w > 0) || !(size.h > 0)) return;
    Window* g = nullptr;
    try {
        g = &createWindow(WindowDesc{.title = s.options.label,
                                     .size = size,
                                     .detached = true,
                                     .kind = WindowKind::Preview,
                                     .desktopPos = *at});
    } catch (...) {
        s.ghostFailed = true;  // no OS preview for the rest of this drag
        return;
    }
    if (!g->platformWindow_) {  // floating in-window: not an OS preview
        s.ghostFailed = true;
        destroyWindow(*g);
        return;
    }
    s.ghost = g;
    auto& pv = g->root().add<detail::DragPreview>(s.options.label, s.options.icon, true);
    s.ghostPreview = &pv;
    s.ghostPreviewGone = pv.destroyed.connect([raw = &s] { raw->ghostPreview = nullptr; });
    pv.layOutAs(s.source);
    // The overlay preview gives way to the window.
    if (detail::DragPreview* old = std::exchange(s.preview, nullptr)) {
        s.previewGone.disconnect();
        old->remove(Transition::Immediate);
    }
}

void Context::dragDropGhost(DragSession& s) {
    s.ghostPreviewGone.disconnect();
    s.ghostPreview = nullptr;
    if (Window* g = std::exchange(s.ghost, nullptr)) destroyWindow(*g);  // deferred while dispatching
}

void Context::dragReleaseCapture(DragSession& s) {
    if (!std::exchange(s.captured, false) || !platform_) return;
    try {
        platform_->setPointerCapture(s.origin->id(), false);
    } catch (...) {
        // Treated as unsupported: never propagates.
    }
}

void Context::dragPlatformChanged(PlatformBackend* old) {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s) return;
    // The old platform's capture is released there; the new one is not asked.
    if (std::exchange(s->captured, false) && old) {
        try {
            old->setPointerCapture(s->origin->id(), false);
        } catch (...) {
            // Treated as unsupported.
        }
    }
    if (!s->ghost) return;
    DispatchGuard guard(*this);
    const bool keeps = platform_ && s->ghost->platformWindow_ && multipleWindows(*platform_) &&
                       capabilitiesOf(*platform_).previewWindows && capabilitiesOf(*platform_).moveWindows;
    if (keeps) return;
    dragDropGhost(*s);
    dragShowPreview(*s);
}

void Context::dragRetarget(DragSpot spot, Modifiers mods) {
    const std::shared_ptr<DragSession> s = drag_;  // keeps data alive while user code runs
    if (!s) return;
    DispatchGuard guard(*this);
    dragMoveTo(*s, spot);
    s->mods = mods;
    const Vec2 pos = s->pos;
    Window& w = *s->current;
    DragEvent ev{pos, s->data, s->source, s->options.allowed, propose(s->options.allowed, mods, appleModifiers_),
                 s->type, mods, s->fromOs};
    Widget* found = nullptr;
    DropAction act = DropAction::Ignore;
    for (Widget* x = w.hitTest(pos, s->type); x; x = x->parent_) {
        if (!dragTargetable(*x, &w, false)) continue;
        // Each target is asked in its own frame (a hit widget's chain is never singular).
        const std::optional<Vec2> local = x->mapFromWindow(pos);
        if (!local) continue;
        ev.pos = *local;
        ev.source = s->source;
        const DropAction a = x->dragOver(ev);
        if (drag_ != s) return;  // the hook ended the drag
        if (allowsAction(s->options.allowed, a)) {
            found = x;
            act = a;
            break;
        }
    }
    s->action = act;
    if (found != s->target) {
        Widget* const old = std::exchange(s->target, found);
        s->targetGone = found ? ScopedConnection(found->destroyed.connect([raw = s.get()] {
                                    raw->target = nullptr;
                                    raw->action = DropAction::Ignore;
                                }))
                              : ScopedConnection{};
        if (old) {
            old->dragLeave();
            if (drag_ != s) return;
        }
    }
    if (s->preview) {
        s->preview->layOutAs(s->source);
        s->preview->follow(pos);
        s->preview->setRefused(!s->target);
    }
    if (s->ghostPreview) s->ghostPreview->setRefused(!s->target);  // keeps its "window" tag
    if (!s->fromOs && s->type != PointerType::Touch && platform_) {
        s->cursorSet = true;
        try {
            platform_->setCursor(s->target ? PlatformBackend::Cursor::Arrow : PlatformBackend::Cursor::NotAllowed);
        } catch (...) {
            // Cosmetic: never propagates.
        }
    }
}

void Context::askRestingDrag(const Widget& target, const std::function<void(const DragEvent&)>& ask) const {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s || s->ending || s->target != &target || s->action == DropAction::Ignore) return;
    const std::optional<Vec2> local = target.mapFromWindow(s->pos);
    if (!local) return;
    ask(DragEvent{*local, s->data, s->source, s->options.allowed,
                  propose(s->options.allowed, s->mods, appleModifiers_), s->type, s->mods, s->fromOs});
}

void Context::askDragAgain(std::string_view format) {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s || s->ending || !s->placed || !s->current || !s->data.has(format)) return;
    dragRetarget({s->current, s->pos}, s->mods);
}

void Context::dragPointer(Window& from, const PointerEvent& e) {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s) return;
    if (s->sticky) {
        dragStickyPointer(from, e);
        return;
    }
    DispatchGuard guard(*this);
    // Where the pointer is in the origin window's coordinates (kept for when the window under
    // it closes).
    auto trackOrigin = [&] {
        if (&from == s->origin) {
            s->originPos = e.pos;
        } else if (const std::optional<Vec2> d = dragDesktop(from, e.pos)) {
            if (const auto b = placementOf(*platform_, s->origin->id(), userScale())) s->originPos = b->toLocal(*d);
        }
    };
    // Without window positions another window's events can only end the drag (dragOwns): an
    // Up or Cancel there cancels it (the origin cannot tell where that release is).
    if (&from != s->origin && !dragDesktop(from, e.pos)) {
        const std::uint32_t bit = std::uint32_t{1} << (e.button < 0 ? 0 : e.button > 31 ? 31 : e.button);
        if (e.action == PointerAction::Cancel || (e.action == PointerAction::Up && (s->buttons & bit)))
            endDrag(false, true, {&from, e.pos}, e.mods);
        return;
    }
    switch (e.action) {
    case PointerAction::Move: {
        trackOrigin();
        dragRetarget(dragLocate(from, e.pos), e.mods);
        if (drag_ == s) dragStartAutoScroll(*s);
        return;
    }
    case PointerAction::Up: {
        const std::uint32_t bit = std::uint32_t{1} << (e.button < 0 ? 0 : e.button > 31 ? 31 : e.button);
        if (s->buttons & bit) {
            trackOrigin();
            s->byPointer = true;
            endDrag(true, true, dragLocate(from, e.pos), e.mods);
        }
        return;
    }
    case PointerAction::Cancel: endDrag(false, true, {s->current, s->pos}, e.mods); return;
    case PointerAction::Down:  // another button of the same pointer: ignored
    case PointerAction::Leave: return;
    }
}

void Context::dragStickyPointer(Window& from, const PointerEvent& e) {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s) return;
    DispatchGuard guard(*this);
    switch (e.action) {
    case PointerAction::Move:
        // A hover Move: the pointer is inside the window reporting it.
        s->type = e.type;
        s->id = e.pointerId;
        if (&from == s->origin) s->originPos = e.pos;
        dragRetarget({&from, e.pos}, e.mods);
        if (drag_ == s) dragStartAutoScroll(*s);
        return;
    case PointerAction::Down: {
        // The press drops (button 0, or a touch tap) or cancels (another button) where it is;
        // it and its release are the session's (dragSwallows).
        dragSwallow_ = DragSwallow{e.type, e.pointerId, e.type == PointerType::Touch ? 0 : e.button};
        s->type = e.type;
        s->id = e.pointerId;
        if (&from == s->origin) s->originPos = e.pos;
        s->byPointer = true;
        // The source is gone (its cancel's timer has not run yet): the press cancels.
        const bool dropIt = s->source && (e.button == 0 || e.type == PointerType::Touch);
        endDrag(dropIt, false, {&from, e.pos}, e.mods);
        return;
    }
    case PointerAction::Up: return;  // the release of a press from before the drag
    case PointerAction::Cancel: endDrag(false, false, {s->current, s->pos}, e.mods); return;
    case PointerAction::Leave: {
        if (&from != s->current) return;
        // Off the window it was over: no target, no preview and no auto-scroll until the next
        // Move.
        s->placed = false;
        if (s->timer != TimerId::Invalid) cancelTimer(std::exchange(s->timer, TimerId::Invalid));
        if (detail::DragPreview* pv = std::exchange(s->preview, nullptr)) {
            s->previewGone.disconnect();
            pv->remove(Transition::Immediate);
        }
        s->action = DropAction::Ignore;
        if (Widget* const t = std::exchange(s->target, nullptr)) {
            s->targetGone.disconnect();
            t->dragLeave();
        }
        return;
    }
    }
}

bool Context::dragSwallows(const PointerEvent& e) {
    if (!dragSwallow_ || dragSwallow_->type != e.type || dragSwallow_->id != e.pointerId) return false;
    // A mouse or pen's other buttons are the widgets' (a chord while the dropping one is held).
    const bool sameButton = e.type == PointerType::Touch || e.button == dragSwallow_->button;
    switch (e.action) {
    case PointerAction::Down:
        if (sameButton) dragSwallow_.reset();  // its release was lost
        return false;
    case PointerAction::Up:
        if (!sameButton) return false;
        dragSwallow_.reset();
        return true;
    case PointerAction::Cancel: dragSwallow_.reset(); return true;
    case PointerAction::Move: return e.type == PointerType::Touch;  // the tapping finger's
    case PointerAction::Leave: return false;
    }
    return false;
}

// Starts the auto-scroll steps while the pointer rests near a ScrollArea's edge (pointer and OS
// drags alike).
void Context::dragStartAutoScroll(DragSession& s) {
    if (s.timer != TimerId::Invalid) return;
    bool near = false;
    for (Widget* x = s.current->hitTest(s.pos, s.type); x && !near; x = x->parent_)
        if (auto* a = dynamic_cast<ScrollArea*>(x))
            if (const std::optional<Vec2> at = a->mapFromWindow(s.pos)) near = nearScrollEdge(*a, *at);
    if (!near) return;
    s.lastStep = time_;
    s.timer = addTimer(ScrollArea::kAutoScrollFrame, [this] { dragAutoScrollStep(); });
}

void Context::dragAutoScrollStep() {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s) return;
    s->timer = TimerId::Invalid;  // fired
    if (!s->placed) return;  // a sticky drag that left its window: until its next Move
    const double dt = std::clamp(time_ - s->lastStep, 0.0, ScrollArea::kAutoScrollMaxStep);
    s->lastStep = time_;
    bool moved = false;
    for (Widget* x = s->current->hitTest(s->pos, s->type); x && !moved; x = x->parent_)
        if (auto* a = dynamic_cast<ScrollArea*>(x)) {
            const std::optional<Vec2> at = a->mapFromWindow(s->pos);  // the area's own frame
            if (at && nearScrollEdge(*a, *at)) moved = a->autoScroll(*at, static_cast<float>(dt));
        }
    if (!moved) return;  // at the content's end, or the pointer left the edge: the steps stop
    dragRetarget({s->current, s->pos}, s->mods);  // the content moved under the pointer
    if (drag_ != s || s->timer != TimerId::Invalid) return;
    s->timer = addTimer(ScrollArea::kAutoScrollFrame, [this] { dragAutoScrollStep(); });
}

bool Context::dragKey(const Event& e) {
    const std::shared_ptr<DragSession> s = drag_;
    // The OS owns an OS drag: its keys are not the app's to read.
    if (!s || s->ending || s->fromOs) return false;
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down || g->repeat || g->button != GamepadButton::B) return false;
        cancelDrag();
        return true;
    }
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k) return false;
    if (k->down && !k->repeat && (k->key == Key::Escape || k->key == Key::Back)) {
        cancelDrag();
        return true;
    }
    if (!sameMods(k->mods, s->mods)) {
        if (s->placed) dragRetarget({s->current, s->pos}, k->mods);
        else s->mods = k->mods;
    }
    return false;
}

void Context::cancelDrag() {
    if (!drag_ || drag_->ending) return;
    endDrag(false, false, {drag_->current, drag_->pos}, drag_->mods);
}

// Pointer Cancel and cancelDrag share the cancel path; a pointer Up (dropIt) drops. After a
// cancel by key or code the pointer's dropped capture stays, so the rest of its gesture is
// ignored; a pointer that ended (Up or Cancel) leaves no entry.
void Context::endDrag(bool dropIt, bool pointerEnded, DragSpot spot, Modifiers mods) {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s || s->ending) return;
    DispatchGuard guard(*this);
    std::exception_ptr err;
    DropAction result = DropAction::Ignore;
    if (dropIt) {
        // Asked again where the release is, or when the target can no longer take it (hidden,
        // disabled or awaiting removal since the last Move). An OS drop always is: its data was
        // only filled in since.
        if (s->fromOs || spot.window != s->current || spot.pos.x != s->pos.x || spot.pos.y != s->pos.y ||
            !sameMods(mods, s->mods) || (s->target && !dragTargetable(*s->target, s->current, true))) {
            try {
                dragRetarget(spot, mods);
            } catch (...) {
                err = std::current_exception();
            }
            if (drag_ != s) {
                if (err) std::rethrow_exception(err);
                return;
            }
        }
        s->ending = true;
        if (err) {
            // The release's re-ask threw: the target chosen so far is left, not dropped on.
            if (Widget* const t = std::exchange(s->target, nullptr)) {
                s->targetGone.disconnect();
                try {
                    t->dragLeave();
                } catch (...) {
                    // The first error wins.
                }
            }
        } else if (s->target && s->action != DropAction::Ignore) {
            Widget* const t = s->target;
            // In the target's own frame; through a singular chain (scaled to 0 since the last
            // Move) it is left instead of dropped on.
            const std::optional<Vec2> local = t->mapFromWindow(s->pos);
            const DragEvent ev{local.value_or(s->pos), s->data, s->source, s->options.allowed,
                               propose(s->options.allowed, s->mods, appleModifiers_),
                               s->type, s->mods, s->fromOs};
            try {
                if (!local) {
                    s->target = nullptr;
                    s->targetGone.disconnect();
                    t->dragLeave();
                } else if (t->drop(ev, s->action)) {
                    result = s->action;
                }
            } catch (...) {
                err = std::current_exception();
            }
        }
    } else {
        s->ending = true;
        if (Widget* const t = std::exchange(s->target, nullptr)) {
            s->targetGone.disconnect();
            try {
                t->dragLeave();
            } catch (...) {
                err = std::current_exception();
            }
        }
    }

    // Clean up: no user code.
    drag_.reset();
    if (s->timer != TimerId::Invalid) cancelTimer(std::exchange(s->timer, TimerId::Invalid));
    s->targetGone.disconnect();
    s->target = nullptr;
    if (detail::DragPreview* pv = std::exchange(s->preview, nullptr)) {
        s->previewGone.disconnect();
        pv->remove(Transition::Immediate);
    }
    dragDropGhost(*s);
    dragReleaseCapture(*s);
    // An OS drag has no capture, hover or cursor of ours to restore.
    const Window::PointerKey key{s->type, s->id};
    if (Window& o = *s->origin; !s->fromOs) {
        if (auto cap = o.findCapture(key); cap != o.captures_.end() && !cap->widget) {
            if (pointerEnded) o.captures_.erase(cap);
            else if (s->type != PointerType::Touch) o.rehoverOnRelease_ = key;
        }
    }
    dragPlacePointer(*s, spot);
    if (!s->fromOs && s->type != PointerType::Touch) {
        // The hover goes to what is under the pointer, in the window it is over.
        Window& w = *spot.window;
        if ((s->placed || s->byPointer) && w.mayHover(key)) w.hoverHit(w.hitTest(spot.pos, s->type), key);
        w.applyCursor();  // the hover's, or a capturer's (another pointer's)
    } else if (s->cursorSet) {
        s->current->applyCursor();  // a sticky drag dropped by a touch tap set the mouse's
    }
    // The next update() has every window's hover looked up again, after the layout that the drop may
    // cause, and then the focused widgets' tooltips. Windows the drag had no part in are owed none.
    for (Window* x : windowPtrs_)
        x->dragEndedForTooltip(s->sticky && (x == s->origin || x == spot.window), s->byPointer || s->fromOs);
    requestRedraw();
    dragEnded_.emit();  // internal slots only (detail::DragEndHook): no user code
    Widget* const src = s->source;
    s->sourceGone.disconnect();
    auto finished = std::move(s->options.finished);
    if (src && finished) {
        // Where it ended: the window whose area holds the spot (a capturing platform reports a
        // release outside every window to the origin, outside its area), and the desktop point.
        DragResult r{result, nullptr, std::nullopt, !dropIt, s->originPos};
        if (Window* const w = spot.window; w && !w->tearingDown_ &&
            std::find(windowPtrs_.begin(), windowPtrs_.end(), w) != windowPtrs_.end()) {
            const Size ls = w->layoutSize();
            if (spot.pos.x >= 0 && spot.pos.y >= 0 && spot.pos.x < ls.w && spot.pos.y < ls.h) r.window = w;
            r.desktopPos = dragDesktop(*w, spot.pos);
            // pos: in the window's units when it holds the point, else the origin's (P22).
            if (r.window || w == s->origin) r.pos = spot.pos;
        }
        try {
            finished(r);
        } catch (...) {
            if (!err) err = std::current_exception();
        }
    }
    if (err) std::rethrow_exception(err);
}

void Context::pointerNowIn(Window* in, std::uint64_t id, PointerType type, Vec2 pos) {
    const Window::PointerKey key{type, id};
    for (Window* x : windowPtrs_) {
        if (x == in) continue;
        // A live press keeps its own hover.
        if (const auto cap = x->findCapture(key); cap != x->captures_.end() && cap->widget) continue;
        if (x->hoverPos_ && x->hoverPos_->key == key) x->hoverPos_.reset();
        x->pointerLeft(key);
    }
    // A window that is being destroyed (its going ended the drag) is not remembered.
    if (in && std::find(windowPtrs_.begin(), windowPtrs_.end(), in) == windowPtrs_.end()) {
        pointerSeen_.reset();
        return;
    }
    if (in) in->hoverPos_ = Window::HoverPos{key, pos};
    pointerSeen_ = PointerSeen{in, type, id};
}

void Context::dragPlacePointer(const DragSession& s, DragSpot spot) {
    if (s.fromOs) {
        // The drag had the mouse, if a window knew of one: it is where the drag ended, or outside.
        const auto known = std::find_if(windowPtrs_.begin(), windowPtrs_.end(), [](const Window* x) {
            return x->hoverPos_ && x->hoverPos_->key.type == PointerType::Mouse;
        });
        if (known == windowPtrs_.end() || (!s.osLeft && !s.osPlaced)) return;
        pointerNowIn(s.osLeft ? nullptr : spot.window, (*known)->hoverPos_->key.id, PointerType::Mouse, spot.pos);
        return;
    }
    if (s.type != PointerType::Touch && (s.placed || s.byPointer)) {
        pointerNowIn(spot.window, s.id, s.type, spot.pos);
        return;
    }
    // The drag says nothing about the mouse: the window it was last seen in, if it has not left that.
    if (!pointerSeen_) return;
    const PointerSeen seen = *pointerSeen_;
    const std::optional<Window::HoverPos> at = seen.window ? seen.window->hoverPos_ : std::nullopt;
    const bool rests = at && at->key == Window::PointerKey{seen.type, seen.id};
    pointerNowIn(rests ? seen.window : nullptr, seen.id, seen.type, rests ? at->pos : Vec2{});
}

// An OS drag (drag_drop.hpp): Begin starts a session with no source and no pointer capture
// (Copy only, empty data), Move asks the targets, File and Text fill the data, Complete asks
// again with it and drops, or cancels when nothing was dropped (the drag left the window).
// Events of another window than the session's, and every OS event during an in-app drag, are
// ignored; a Begin in another window replaces an OS drag that never completed.
void Context::dragOs(Window& w, const OsDropEvent& e) {
    const std::shared_ptr<DragSession> cur = drag_;
    if (e.action == OsDropAction::Begin) {
        if (cur && (!cur->fromOs || cur->origin == &w || cur->ending)) return;
        if (tearingDown_ || w.tearingDown_) return;
        DispatchGuard guard(*this);
        if (cur) {
            cur->osLeft = true;
            endDrag(false, false, {cur->current, cur->pos}, cur->mods);
            if (drag_) return;  // a hook started another drag
        }
        auto s = std::make_shared<DragSession>();
        s->origin = s->current = &w;
        s->fromOs = true;
        s->options.allowed = static_cast<std::uint8_t>(DropAction::Copy);
        s->downPos = s->pos = s->originPos = e.pos;  // not asked until a Move: Begin's position is unknown
        s->downTime = time_;
        drag_ = std::move(s);
        for (Window* x : windowPtrs_) x->dragStartedForTooltip();
        return;
    }
    if (!cur || !cur->fromOs || cur->origin != &w || cur->ending) return;
    DispatchGuard guard(*this);
    switch (e.action) {
    case OsDropAction::Begin: return;
    case OsDropAction::Move:
        cur->osPlaced = true;
        dragRetarget({&w, e.pos}, cur->mods);
        if (drag_ == cur) dragStartAutoScroll(*cur);
        return;
    case OsDropAction::File:
    case OsDropAction::Text:
        // A File or Text before any Move gives the position (a host may send no Moves).
        if (!cur->osPlaced) cur->pos = e.pos;
        if (e.action == OsDropAction::File) {
            cur->data.addFile(e.data);
        } else {
            // Several texts in one drop are joined, one per line.
            const auto had = cur->data.text(kTextFormat);
            cur->data.setText(std::string(kTextFormat), had ? std::string(*had) + "\n" + e.data : e.data);
        }
        return;
    case OsDropAction::Complete:
        cur->osLeft = cur->data.formats().empty();
        if (cur->osLeft) endDrag(false, false, {cur->current, cur->pos}, cur->mods);
        else endDrag(true, false, {cur->current, cur->pos}, cur->mods);
        return;
    }
}

void Context::dropDragSilently() {
    dragPress_.reset();
    const std::shared_ptr<DragSession> s = std::move(drag_);
    if (!s) return;
    if (s->timer != TimerId::Invalid) cancelTimer(s->timer);
    s->sourceGone.disconnect();
    s->targetGone.disconnect();
    s->previewGone.disconnect();
    // No platform call (the 1c teardown rule): the preview window goes with the Context's
    // windows, and the capture with the platform's.
    s->ghostPreviewGone.disconnect();
    s->ghost = nullptr;
    s->ghostPreview = nullptr;
    s->captured = false;
    dragSwallow_.reset();
}

void Context::dragWindowBlocked(Window& w) {
    if (dragPress_ && dragPress_->window == &w) dragPress_.reset();
    if (drag_ && (drag_->origin == &w || drag_->current == &w)) cancelDrag();
}

void Context::dragWindowGone(Window& w) {
    if (pointerSeen_ && pointerSeen_->window == &w) pointerSeen_.reset();
    if (dragPress_ && dragPress_->window == &w) dragPress_.reset();
    const std::shared_ptr<DragSession> s = drag_;
    if (s && s->ghost == &w) {  // its preview window, destroyed by someone else
        s->ghostPreviewGone.disconnect();
        s->ghostPreview = nullptr;
        s->ghost = nullptr;
    }
    if (!s || (s->origin != &w && s->current != &w)) return;
    if (tearingDown_) {
        dropDragSilently();
    } else if (s->origin == &w) {
        endDrag(false, true, {s->current, s->pos}, s->mods);
    } else if (s->sticky) {
        // The window under a sticky drag: its target and preview die with it, and nothing is
        // targeted until the next Move.
        s->targetGone.disconnect();
        s->target = nullptr;
        s->action = DropAction::Ignore;
        if (std::exchange(s->preview, nullptr)) s->previewGone.disconnect();
        if (s->timer != TimerId::Invalid) cancelTimer(std::exchange(s->timer, TimerId::Invalid));
        s->current = s->origin;
        s->pos = s->originPos;
        s->placed = false;
    } else {
        // Only the window under the pointer closes: its target is forgotten (it dies with the
        // window, so it is not told) and the drag goes on from its own window.
        s->targetGone.disconnect();
        s->target = nullptr;
        s->action = DropAction::Ignore;
        dragRetarget({s->origin, s->originPos}, s->mods);
    }
}

void Context::dragForget(const Widget& w) {
    if (dragPress_ && dragPress_->source == &w) dragPress_.reset();
    if (!drag_) return;
    DragSession& s = *drag_;
    if (s.source == &w) s.source = nullptr;
    if (s.target == &w) {
        s.target = nullptr;
        s.action = DropAction::Ignore;
    }
    if (s.preview == &w) s.preview = nullptr;
    if (s.ghostPreview == &w) s.ghostPreview = nullptr;
}

}  // namespace wb
