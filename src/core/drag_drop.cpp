// Drag and drop: DragData, the widget hooks, the preview and the Context's drag session.
#include "widgetbox/drag_drop.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tree_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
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

// The drag's preview: the options' icon and label on a raised card, 12 right of and 16 below the
// pointer, in the window's overlay. Never hit-test visible. Tagged "refused" while nothing
// accepts the drag.
class DragPreview final : public Widget {
public:
    static constexpr float kOffsetX = 12, kOffsetY = 16, kIconGap = 6;

    DragPreview(std::string text, std::optional<Icon> icon) : text_(std::move(text)), icon_(icon) {
        setHitTestVisible(false);
        setLabel(text_);
    }
    std::string_view typeName() const override { return "DragPreview"; }

    void follow(Vec2 pointer) {
        if (pointer.x == pointer_.x && pointer.y == pointer_.y) return;
        pointer_ = pointer;
        invalidateLayout();
    }
    void setRefused(bool refused) { setTag(refused ? "refused" : ""); }

    Size measure(Size) override {
        const Insets pad = style().padding;
        const Size t = text_.empty() ? Size{0, 0} : measureText(*this, text_, {});
        const Size i = icon_ ? icon_->size : Size{0, 0};
        const float gap = icon_ && !text_.empty() ? kIconGap : 0.f;
        return {pad.left + i.w + gap + t.w + pad.right, pad.top + std::max(i.h, t.h) + pad.bottom};
    }
    // The overlay places it like a Canvas child (the measured size); the position is the
    // pointer's.
    void arrange(Rect r) override { Widget::arrange({pointer_.x + kOffsetX, pointer_.y + kOffsetY, r.w, r.h}); }

protected:
    void paintContent(Painter& p) override {
        const Style& s = style();
        Rect in = bounds().inset(s.padding);
        if (icon_) {
            const Rect dst{in.x, in.y + (in.h - icon_->size.h) * 0.5f, icon_->size.w, icon_->size.h};
            p.image(icon_->texture, dst, icon_->uv, icon_->monochrome ? s.foreground : Color{255, 255, 255, 255});
            const float used = icon_->size.w + kIconGap;
            in.x += used;
            in.w = std::max(0.f, in.w - used);
        }
        if (!text_.empty()) paintText(p, *this, text_, in, s.foreground, {});
    }

private:
    std::string text_;
    std::optional<Icon> icon_;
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
    return c->beginDrag(*window_, *this, this, e, std::move(data), std::move(options));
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
    Window* window = nullptr;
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
    Vec2 pos;  // the last position and modifiers the targets were asked with
    Modifiers mods;
    TimerId timer = TimerId::Invalid;  // auto-scroll
    double lastStep = 0;
    bool ending = false;  // inside endDrag: cancelDrag is a no-op
};

namespace {

constexpr double kAutoScrollFrame = 1.0 / 60, kMaxAutoScrollStep = 0.1;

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

// Whether p lies within the auto-scroll margin of a's viewport edge, along an axis it scrolls.
bool nearScrollEdge(const ScrollArea& a, Vec2 p) {
    const Rect b = a.bounds();
    if (!b.contains(p)) return false;
    constexpr float m = ScrollArea::kAutoScrollMargin;
    return (a.scrollsVertically() && (p.y < b.y + m || p.y > b.y + b.h - m)) ||
           (a.scrollsHorizontally() && (p.x < b.x + m || p.x > b.x + b.w - m));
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

bool Context::dragPressMoved(Window& w, const PointerEvent& e) {
    const std::shared_ptr<DragPress> p = dragPress_;
    if (!p || p->window != &w || p->type != e.type || p->id != e.pointerId) return false;
    if (drag_) {
        dragPress_.reset();
        return false;
    }
    const float dist = std::hypot(e.pos.x - p->pos.x, e.pos.y - p->pos.y);
    if (!std::isfinite(dist)) return false;
    if (e.type == PointerType::Touch) {
        if (!(dist > kLongPressSlop)) return false;
        if (time_ - p->time < kLongPressSeconds) {  // a quick swipe: left to the widgets (a pan)
            dragPress_.reset();
            return false;
        }
    } else if (!(dist > kDragThreshold)) {
        return false;
    }
    dragPress_.reset();
    Widget* src = p->source;
    if (!src || src->dying_ || src->window_ != &w || !src->isDragSource() || !src->enabled() || removalPending(*src) ||
        !src->captureWithin(e))
        return false;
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
    auto s = std::make_shared<DragSession>();
    s->window = &w;
    s->type = e.type;
    s->id = e.pointerId;
    s->buttons = cap->buttons;
    s->source = &source;
    s->sourceGone = source.destroyed.connect([raw = s.get()] { raw->source = nullptr; });
    s->data = std::move(data);
    s->options = std::move(options);
    s->downPos = s->pos = e.pos;
    s->downTime = time_;
    s->mods = e.mods;
    // The session owns the pointer: the capture entry stays, dropped, so nothing else hears it
    // (hover refresh skips it) until the drag ends.
    Widget* const old = std::exchange(cap->widget, nullptr);
    cap->primary = false;
    w.refreshPressed(*old);
    drag_ = s;
    w.hideTooltip();
    if (!w.hoverOwner_ || *w.hoverOwner_ == key) w.setHover(nullptr, key);
    if (!s->options.label.empty() || s->options.icon) {  // else the cursor alone shows the drag
        auto& preview = w.overlayPtr_->add<detail::DragPreview>(s->options.label, s->options.icon);
        s->preview = &preview;
        s->previewGone = preview.destroyed.connect([raw = s.get()] { raw->preview = nullptr; });
        preview.follow(e.pos);
    }
    if (old != caller) {
        PointerEvent cancel = e;
        cancel.action = PointerAction::Cancel;
        old->handleEvent(cancel);  // the old capturer only: no bubbling
        if (drag_ != s) return true;
    }
    dragRetarget(e.pos, e.mods);
    return true;
}

bool Context::dragOwns(const Window& w, PointerType type, std::uint64_t id) const {
    return drag_ && drag_->window == &w && drag_->type == type && drag_->id == id;
}

void Context::dragRetarget(Vec2 pos, Modifiers mods) {
    const std::shared_ptr<DragSession> s = drag_;  // keeps data alive while user code runs
    if (!s) return;
    DispatchGuard guard(*this);
    s->pos = pos;
    s->mods = mods;
    Window& w = *s->window;
    DragEvent ev{pos, s->data, s->source, s->options.allowed, propose(s->options.allowed, mods, appleModifiers_),
                 s->type, mods, false};
    Widget* found = nullptr;
    DropAction act = DropAction::Ignore;
    for (Widget* x = w.hitTest(pos, s->type); x; x = x->parent_) {
        if (!dragTargetable(*x, &w, false)) continue;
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
        s->preview->follow(pos);
        s->preview->setRefused(!s->target);
    }
    if (s->type != PointerType::Touch && platform_) {
        try {
            platform_->setCursor(s->target ? PlatformBackend::Cursor::Arrow : PlatformBackend::Cursor::NotAllowed);
        } catch (...) {
            // Cosmetic: never propagates.
        }
    }
}

void Context::dragPointer(const PointerEvent& e) {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s) return;
    DispatchGuard guard(*this);
    switch (e.action) {
    case PointerAction::Move: {
        dragRetarget(e.pos, e.mods);
        if (drag_ != s || s->timer != TimerId::Invalid) return;
        // Auto-scroll while the pointer rests near a ScrollArea's edge.
        bool near = false;
        for (Widget* x = s->window->hitTest(s->pos, s->type); x && !near; x = x->parent_)
            if (auto* a = dynamic_cast<ScrollArea*>(x)) near = nearScrollEdge(*a, s->pos);
        if (!near) return;
        s->lastStep = time_;
        s->timer = addTimer(kAutoScrollFrame, [this] { dragAutoScrollStep(); });
        return;
    }
    case PointerAction::Up: {
        const std::uint32_t bit = std::uint32_t{1} << (e.button < 0 ? 0 : e.button > 31 ? 31 : e.button);
        if (s->buttons & bit) endDrag(true, true, e.pos, e.mods);
        return;
    }
    case PointerAction::Cancel: endDrag(false, true, e.pos, e.mods); return;
    case PointerAction::Down:  // another button of the same pointer: ignored
    case PointerAction::Leave: return;
    }
}

void Context::dragAutoScrollStep() {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s) return;
    s->timer = TimerId::Invalid;  // fired
    const double dt = std::clamp(time_ - s->lastStep, 0.0, kMaxAutoScrollStep);
    s->lastStep = time_;
    bool moved = false;
    for (Widget* x = s->window->hitTest(s->pos, s->type); x && !moved; x = x->parent_)
        if (auto* a = dynamic_cast<ScrollArea*>(x); a && nearScrollEdge(*a, s->pos))
            moved = a->autoScroll(s->pos, static_cast<float>(dt));
    if (!moved) return;  // at the content's end, or the pointer left the edge: the steps stop
    dragRetarget(s->pos, s->mods);  // the content moved under the pointer
    if (drag_ != s || s->timer != TimerId::Invalid) return;
    s->timer = addTimer(kAutoScrollFrame, [this] { dragAutoScrollStep(); });
}

bool Context::dragKey(const KeyEvent& k) {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s || s->ending) return false;
    if (k.down && !k.repeat && k.key == Key::Escape) {
        cancelDrag();
        return true;
    }
    if (!sameMods(k.mods, s->mods)) dragRetarget(s->pos, k.mods);
    return false;
}

void Context::cancelDrag() {
    if (!drag_ || drag_->ending) return;
    endDrag(false, false, drag_->pos, drag_->mods);
}

// Pointer Cancel and cancelDrag share the cancel path; a pointer Up (dropIt) drops. After a
// cancel by key or code the pointer's dropped capture stays, so the rest of its gesture is
// ignored; a pointer that ended (Up or Cancel) leaves no entry.
void Context::endDrag(bool dropIt, bool pointerEnded, Vec2 pos, Modifiers mods) {
    const std::shared_ptr<DragSession> s = drag_;
    if (!s || s->ending) return;
    DispatchGuard guard(*this);
    std::exception_ptr err;
    DropAction result = DropAction::Ignore;
    if (dropIt) {
        // Asked again where the release is, or when the target can no longer take it (hidden,
        // disabled or awaiting removal since the last Move).
        if (pos.x != s->pos.x || pos.y != s->pos.y || !sameMods(mods, s->mods) ||
            (s->target && !dragTargetable(*s->target, s->window, true))) {
            try {
                dragRetarget(pos, mods);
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
            const DragEvent ev{s->pos, s->data, s->source, s->options.allowed,
                               propose(s->options.allowed, s->mods, appleModifiers_), s->type, s->mods, false};
            try {
                if (t->drop(ev, s->action)) result = s->action;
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
        pv->remove();
    }
    Window& w = *s->window;
    const Window::PointerKey key{s->type, s->id};
    if (auto cap = w.findCapture(key); cap != w.captures_.end() && !cap->widget) {
        if (pointerEnded) w.captures_.erase(cap);
        else if (s->type != PointerType::Touch) w.rehoverOnRelease_ = key;
    }
    if (s->type != PointerType::Touch) {
        if (w.mayHover(key)) {
            Widget* h = w.hitTest(s->pos, s->type);
            w.setHover(h && h->enabled() ? h : nullptr, key);
        }
        if (platform_) {
            try {
                platform_->setCursor(w.hover_ ? w.hover_->cursor() : PlatformBackend::Cursor::Arrow);
            } catch (...) {
                // Cosmetic: never propagates.
            }
        }
    }
    Widget* const src = s->source;
    s->sourceGone.disconnect();
    auto finished = std::move(s->options.finished);
    if (src && finished) {
        try {
            finished(result);
        } catch (...) {
            if (!err) err = std::current_exception();
        }
    }
    if (err) std::rethrow_exception(err);
}

void Context::dropDragSilently() {
    dragPress_.reset();
    const std::shared_ptr<DragSession> s = std::move(drag_);
    if (!s) return;
    if (s->timer != TimerId::Invalid) cancelTimer(s->timer);
    s->sourceGone.disconnect();
    s->targetGone.disconnect();
    s->previewGone.disconnect();
}

void Context::dragWindowGone(Window& w) {
    if (dragPress_ && dragPress_->window == &w) dragPress_.reset();
    if (!drag_ || drag_->window != &w) return;
    if (tearingDown_) dropDragSilently();
    else endDrag(false, true, drag_->pos, drag_->mods);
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
}

}  // namespace wb
