// Toasts: notifications in a stack in the window's overlay, placed by the window's ToastPlacement
// (bottom right by default).
#include "widgetbox/toast.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <utility>
#include <variant>

#include "animation_detail.hpp"
#include "mirror.hpp"
#include "skin_paint.hpp"
#include "toast_detail.hpp"
#include "tree_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {

constexpr float kWidth = 360;       // a toast's width, when the stack is that wide
constexpr float kGap = 8;           // between toasts, and between a toast's pieces
constexpr float kAccentWidth = 3;
constexpr float kCloseSize = 16;
constexpr std::size_t kMaxShown = 4;
constexpr float kInf = std::numeric_limits<float>::infinity();

float clean(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }
Insets cleanInsets(Insets i) { return {clean(i.left), clean(i.top), clean(i.right), clean(i.bottom)}; }

std::string_view kindTag(ToastKind k) {
    switch (k) {
    case ToastKind::Success: return "success";
    case ToastKind::Warning: return "warning";
    case ToastKind::Error: return "error";
    case ToastKind::Info: break;
    }
    return "info";
}

bool showing(const Widget& w) {
    for (const Widget* x = &w; x; x = x->parent())
        if (!x->visible()) return false;
    return true;
}

}  // namespace

// Toast's private state, for the stack and the action button.
class ToastAccess {
public:
    static bool waiting(const Toast& t) { return t.waiting_; }
    static bool closed(const Toast& t) { return t.closed_; }
    static void setWaiting(Toast& t) {
        t.waiting_ = true;
        t.pauseTimer();
        t.setVisible(false, Transition::Immediate);
    }
    static void show(Toast& t) {
        t.waiting_ = false;
        t.setVisible(true);
        t.startTimer();
    }
    static void resume(Toast& t) { t.startTimer(); }
    static void unavailable(Toast& t) {
        if (showing(t)) return;
        t.pauseTimer();
        t.invalidateLayout();  // the stack's next arrange (once it shows) resumes the timer
    }
    static void runAction(Toast& t) { t.runAction(); }
};

namespace {

// The action button: a Button (typeName and styling unchanged) that never takes focus.
class ToastAction final : public Button {
public:
    explicit ToastAction(std::string text) : Button(std::move(text)) { setTag("toast-action"); }
    bool focusable() const override { return false; }
    // A click activates it, so it has Activate though it never takes focus.
    void describeAccessibility(AccessInfo& out) const override {
        Button::describeAccessibility(out);
        if (enabled()) out.actions.add(AccessAction::Activate);
    }

protected:
    void activate() override {
        Button::activate();
        if (auto* t = dynamic_cast<Toast*>(parent())) ToastAccess::runAction(*t);
    }
};

Widget* actionOf(const Toast& t) {
    for (const auto& c : t.children())
        if (dynamic_cast<ToastAction*>(c.get()) && c->visible()) return c.get();
    return nullptr;
}

// The overlay child holding the toasts: it fills the overlay inset by its placement's cleaned
// inset (layout anchors and offsets), is not hit-test visible, and places its visible children at
// the placement's anchor, stacking away from the anchored edge.
class ToastStack final : public Widget {
public:
    ToastStack() {
        setHitTestVisible(false);
        layout().anchors = {0, 0, 1, 1};
        setPlacement({});
    }
    const ToastPlacement& placement() const { return placement_; }
    void setPlacement(ToastPlacement p) {
        placement_ = p;
        const Insets i = cleanInsets(p.inset);
        layout().offsets = {i.left, i.top, -i.right, -i.bottom};
        invalidateLayout();
    }
    std::string_view typeName() const override { return "ToastStack"; }

    // w's stack: the first overlay child that is one and is not awaiting removal.
    static ToastStack* find(Window& w) {
        for (const auto& c : w.overlay().children())
            if (auto* s = dynamic_cast<ToastStack*>(c.get()); s && !s->removalPendingFor(*s)) return s;
        return nullptr;
    }
    // Window::overlay() has no const overload; the search changes nothing.
    static const ToastStack* find(const Window& w) { return find(const_cast<Window&>(w)); }

    // Toasts holding a place: neither waiting nor closed.
    std::size_t placed() const {
        std::size_t n = 0;
        for (const auto& c : children())
            if (auto* t = dynamic_cast<Toast*>(c.get()); t && !ToastAccess::waiting(*t) && !ToastAccess::closed(*t)) ++n;
        return n;
    }

    // Shows waiting toasts, oldest first, while fewer than kMaxShown hold a place.
    void promote() {
        std::size_t n = placed();
        for (const auto& c : children()) {
            if (n >= kMaxShown) return;
            if (auto* t = dynamic_cast<Toast*>(c.get()); t && ToastAccess::waiting(*t)) {
                ToastAccess::show(*t);
                ++n;
            }
        }
    }

    Size measure(Size /*available*/) override { return {0, 0}; }

    void arrange(Rect r) override {
        Widget::arrange(r);
        const Rect b = bounds();
        const float w = std::min(kWidth, b.w);
        const Align across = placement_.horizontal == Align::Fill ? Align::End : placement_.horizontal;
        const Align side = detail::sided(across, detail::rtl(*this));
        const float x = side == Align::Start    ? b.x
                        : side == Align::Center ? b.x + (b.w - w) * 0.5f
                                                : b.x + b.w - w;
        bool waiting = false;
        const auto kids = children();
        for (const auto& c : kids)
            if (auto* t = dynamic_cast<Toast*>(c.get()); t && ToastAccess::waiting(*t)) waiting = true;
        const auto place = [&](Widget& c, float y, float h) {
            c.arrangeCached({x, y, w, h});
            if (auto* t = dynamic_cast<Toast*>(&c)) ToastAccess::resume(*t);  // shown again after a hide (no user code)
        };
        switch (placement_.vertical) {
        case Align::Start: {  // newest first, downward from the top
            float top = b.y;
            for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
                Widget& c = **it;
                if (!c.visible()) continue;
                const float h = clean(c.measureCached({w, kInf}).h);
                place(c, top, h);
                top += h + kGap;
            }
            break;
        }
        case Align::Center: {  // one block, centred, in child order: newest at its bottom
            float total = 0;
            std::size_t n = 0;
            for (const auto& c : kids) {
                if (!c->visible()) continue;
                total += clean(c->measureCached({w, kInf}).h);
                ++n;
            }
            if (n > 1) total += kGap * static_cast<float>(n - 1);
            float top = b.y + (b.h - total) * 0.5f;
            for (const auto& c : kids) {
                if (!c->visible()) continue;
                const float h = clean(c->measureCached({w, kInf}).h);
                place(*c, top, h);
                top += h + kGap;
            }
            break;
        }
        case Align::End:
        case Align::Fill: {  // newest first, upward from the bottom
            float bottom = b.y + b.h;
            for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
                Widget& c = **it;
                if (!c.visible()) continue;
                const float h = clean(c.measureCached({w, kInf}).h);
                bottom -= h;
                place(c, bottom, h);
                bottom -= kGap;
            }
            break;
        }
        }
        // A shown toast was removed without closing: show the next ones after this layout.
        if (waiting && placed() < kMaxShown) requestAfterLayout();
    }

protected:
    void afterLayout() override { promote(); }

private:
    ToastPlacement placement_{};
};

}  // namespace

// --- Toast ------------------------------------------------------------------------------------

Toast::Toast(Passkey, std::string text, ToastOptions o)
    : text_(std::move(text)), closable_(o.closable),
      left_(std::isfinite(o.seconds) && o.seconds > 0 ? o.seconds : std::numeric_limits<double>::infinity()) {
    setTag(std::string(kindTag(o.kind)));
    setLabel(text_);
    if (!o.actionText.empty() && o.action) {
        action_ = std::move(o.action);
        add<ToastAction>(std::move(o.actionText));
    }
}

// Removal, the window's teardown and ~Context all end here: a pending timer never outlives the
// toast.
Toast::~Toast() {
    if (timer_ != TimerId::Invalid)
        if (Context* c = context()) c->cancelTimer(timer_);
}

std::span<const std::string_view> Toast::styleParts() const {
    static constexpr std::string_view kParts[] = {"accent", "close"};
    return kParts;
}

void Toast::startTimer() {
    if (timer_ != TimerId::Invalid || closed_ || waiting_ || hovered_ || !std::isfinite(left_)) return;
    Context* c = context();
    if (!c || !showing(*this)) return;
    due_ = c->comingTime() + left_;
    // Cancelled by pauseTimer, close and ~Toast, so `this` is alive whenever it fires.
    timer_ = c->addTimer(left_, [this] {
        timer_ = TimerId::Invalid;
        left_ = 0;
        close();
    });
}

void Toast::pauseTimer() {
    if (timer_ == TimerId::Invalid) return;
    if (Context* c = context()) {
        left_ = std::max(0.0, due_ - c->comingTime());
        c->cancelTimer(timer_);
    }
    timer_ = TimerId::Invalid;
}

void Toast::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::Status;
    if (out.name.empty()) out.name = text_;
    out.live = AccessLive::Polite;
    if (closable_ && !closed_ && enabled()) out.actions.add(AccessAction::Dismiss);
}

// Dismiss is the close part's click: close().
bool Toast::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Dismiss) return Widget::performAccessibilityAction(action, args);
    if (!closable_ || closed_ || !enabled()) return false;
    close();
    return true;
}

void Toast::close() {
    if (closed_) return;
    closed_ = true;
    pauseTimer();
    Context* c = context();
    if (!c) {  // not in a window (unreachable through notify): nothing to defer to
        remove(Transition::Immediate);
        return;
    }
    Context::DispatchGuard guard(*c);  // the toast stays alive until the handlers have run
    closed.emit();
    Widget* p = parent();
    // Deferred by the guard. With its own on-disappear (detail::overlayExit) it is hidden now (the
    // stack restacks without it) and removed when its ghost's exit ends.
    remove(detail::overlayExit(*this) ? Transition::Animated : Transition::Immediate);
    if (auto* s = dynamic_cast<ToastStack*>(p); s && parent() == s) s->promote();
}

void Toast::runAction() {
    if (closed_) return;
    Context* c = context();
    std::optional<Context::DispatchGuard> guard;
    if (c) guard.emplace(*c);
    const std::function<void()> fn = action_;  // a copy: it runs intact whatever it changes
    if (fn) fn();
    close();
}

void Toast::hoverWithinChanged(bool inside) {
    hovered_ = inside;
    if (inside) pauseTimer();
    else startTimer();
}

void Toast::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (type == pressType_ && pointerId == pressId_) pressClose_ = false;
}

Rect Toast::closeRect() const {
    if (!closable_) return {};
    const Rect b = bounds();
    return {b.x + close_.x, b.y + close_.y, close_.w, close_.h};
}

bool Toast::handleEvent(const Event& e) {
    const auto* p = std::get_if<PointerEvent>(&e);
    if (!p) return false;
    switch (p->action) {
    case PointerAction::Down:
        if (p->button == 0) {
            pressClose_ = closable_ && closeRect().contains(p->pos);
            pressType_ = p->type;
            pressId_ = p->pointerId;
        }
        break;
    case PointerAction::Up:
        if (p->button == 0) {
            const bool hit = pressClose_ && holdsCapture(*p) && closeRect().contains(p->pos);
            pressClose_ = false;
            if (hit) close();
        }
        break;
    case PointerAction::Cancel:
        pressClose_ = false;
        break;
    default:
        break;
    }
    return true;  // pointer input on a toast goes no further
}

Size Toast::measure(Size available) {
    const Insets pad = cleanInsets(style().padding);
    const float w = std::isfinite(available.w) ? clean(available.w) : kWidth;
    Size act{0, 0};
    if (Widget* a = actionOf(*this)) act = a->measureCached({kInf, kInf});
    const float used = pad.left + pad.right + kAccentWidth + kGap + (closable_ ? kCloseSize + kGap : 0.f) +
                       (act.w > 0 ? clean(act.w) + kGap : 0.f);
    const Size text = detail::measureText(
        *this, text_, detail::multiLineOptions(style(), {.maxWidth = std::max(0.f, w - used), .wrap = true}));
    const float h = std::max({text.h, clean(act.h), closable_ ? kCloseSize : 0.f});
    return {w, h + pad.top + pad.bottom};
}

void Toast::arrange(Rect r) {
    Widget::arrange(r);
    const Rect b = bounds();
    const Insets pad = cleanInsets(style().padding);
    const float contentH = std::max(0.f, b.h - pad.top - pad.bottom);
    // Worked out left to right, then reflected in the toast.
    const auto placed = [turn = detail::rtl(*this), w = b.w](Rect at) { return detail::mirrorIf(turn, {0, 0, w, 0}, at); };
    accent_ = placed({pad.left, pad.top, kAccentWidth, contentH});
    close_ = closable_ ? placed({b.w - pad.right - kCloseSize, pad.top, kCloseSize, kCloseSize}) : Rect{};
    float right = b.w - pad.right - (closable_ ? kCloseSize + kGap : 0.f);
    if (Widget* a = actionOf(*this)) {
        const Size act = a->measureCached({kInf, kInf});
        const float aw = clean(act.w), ah = std::min(clean(act.h), contentH);
        a->arrangeCached(mirrored({b.x + right - aw, b.y + pad.top + (contentH - ah) * 0.5f, aw, ah}));
        right -= aw + kGap;
    }
    const float left = pad.left + kAccentWidth + kGap;
    textBox_ = placed({left, pad.top, std::max(0.f, right - left), contentH});
}

void Toast::paintContent(Painter& p) {
    const Rect b = bounds();
    const Style& a = partStyle(0);
    const Rect accent{b.x + accent_.x, b.y + accent_.y, accent_.w, accent_.h};
    {
        detail::PartEffects fx(p, *this, 1, accent, a);
        detail::paintSkinOrFill(p, *this, 1, accent, a, a.radius > 0 ? a.radius : 0.f);
    }
    const Style& s = style();
    if (detail::drawsText(s, s.foreground) && !text_.empty()) {
        const Rect box{b.x + textBox_.x, b.y + textBox_.y, textBox_.w, textBox_.h};
        detail::paintText(p, *this, text_, box, s.foreground, detail::multiLineOptions(s, {.maxWidth = box.w, .wrap = true}),
                          Align::Start, b);
    }
    if (!closable_) return;
    // The x is part "close"'s mark, over the square around it.
    const Style& cs = partStyle(1);
    const Color xc = cs.foreground;
    const Rect c = closeRect();
    constexpr float kInset = 4;
    const Vec2 a1[] = {{c.x + kInset, c.y + kInset}, {c.x + c.w - kInset, c.y + c.h - kInset}};
    const Vec2 a2[] = {{c.x + c.w - kInset, c.y + kInset}, {c.x + kInset, c.y + c.h - kInset}};
    const Rect shape{c.x + kInset, c.y + kInset, c.w - 2 * kInset, c.h - 2 * kInset};
    detail::paintMark(p, *this, 2, detail::markBox(shape), cs, [&] {
        if (xc.a == 0) return;
        p.strokePolyline(a1, 1.5f, xc);
        p.strokePolyline(a2, 1.5f, xc);
    });
}

// --- notify and the internal hooks ------------------------------------------------------------

Toast& notify(Window& w, std::string text, ToastOptions o) {
    ToastStack* s = ToastStack::find(w);
    if (!s) s = &w.overlay().add<ToastStack>();
    Toast& t = s->add<Toast>(Toast::Passkey{}, std::move(text), std::move(o));
    detail::raiseToasts(w);
    // It waits behind any waiting toast, then shows when a place is free.
    ToastAccess::setWaiting(t);
    s->promote();
    return t;
}

void setToastPlacement(Window& w, ToastPlacement p) {
    ToastStack* s = ToastStack::find(w);
    if (!s) s = &w.overlay().add<ToastStack>();
    s->setPlacement(p);
}

ToastPlacement toastPlacement(const Window& w) {
    const ToastStack* s = ToastStack::find(w);
    return s ? s->placement() : ToastPlacement{};
}

namespace detail {

bool isToastStack(const Widget& w) { return dynamic_cast<const ToastStack*>(&w) != nullptr; }

void raiseToasts(Window& w) {
    ToastStack* s = ToastStack::find(w);
    if (!s) return;
    const auto kids = w.overlay().children();
    if (!kids.empty() && kids.back().get() != s) s->moveTo(w.overlay());
}

void toastsUnavailable(Window& w, const Widget& gone) {
    for (const auto& c : w.overlay().children()) {
        if (!dynamic_cast<ToastStack*>(c.get())) continue;
        for (const auto& k : c->children())
            if (auto* t = dynamic_cast<Toast*>(k.get()); t && within(t, gone)) ToastAccess::unavailable(*t);
    }
}

}  // namespace detail

}  // namespace wb
