#include "widgetbox/accessibility.hpp"
#include "widgetbox/touch_controls.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include "hold_hook.hpp"
#include "layout_detail.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "touch_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

// The Context's list (touch_detail.hpp).

void detail::TouchHook::add(Context& c, TouchHeld& h) {
    if (std::find(c.touchHeld_.begin(), c.touchHeld_.end(), &h) == c.touchHeld_.end()) c.touchHeld_.push_back(&h);
}

void detail::TouchHook::remove(Context& c, TouchHeld& h) { std::erase(c.touchHeld_, &h); }

bool detail::TouchHook::tearingDown(const Context& c) { return c.tearingDown_; }

bool detail::TouchHook::dyingSilently(const Widget& w) {
    const Window* win = w.window();
    return !win || win->tearingDown_ || win->ctx_->tearingDown_;
}

Widget* detail::TouchHook::hitTest(const Window& w, Vec2 windowPoint, PointerType type) {
    return w.hitTest(windowPoint, type);
}

bool detail::TouchHook::moveCapture(Window& w, Widget& to, const PointerEvent& windowEvent) {
    return w.moveCapture(to, windowEvent);
}

bool detail::TouchHook::removalPending(const Context& c, const Widget& w) { return c.removalPending(w); }

bool Context::pollTouch() {
    if (touchHeld_.empty()) return false;
    // A handler may press, release or destroy controls: walk a copy, and skip what left the list.
    touchPolling_.assign(touchHeld_.begin(), touchHeld_.end());
    struct Clear {
        std::vector<detail::TouchHeld*>& v;
        ~Clear() { v.clear(); }
    } clear{touchPolling_};
    DispatchGuard guard(*this);
    for (detail::TouchHeld* h : touchPolling_)
        if (std::find(touchHeld_.begin(), touchHeld_.end(), h) != touchHeld_.end()) h->touchPoll(time_);
    return true;
}

void Context::releaseTouch() {
    if (touchHeld_.empty()) return;
    DispatchGuard guard(*this);
    // Each release delists its control; the bound stops a handler that keeps pressing others.
    for (std::size_t n = touchHeld_.size(); n > 0 && !touchHeld_.empty(); --n) touchHeld_.back()->touchRelease();
}

namespace {

constexpr float kKnobScale = 0.4f;  // the knob's radius over the stick's
constexpr double kMinRepeatInterval = 1.0 / 240.0;
// The pointer id of an accessibility Activate's tap (released before anything can read it).
constexpr std::uint64_t kAccessibilityTapPointer = ~std::uint64_t{0};

bool accepts(const PointerEvent& e, bool mouse) {
    if (e.type == PointerType::Mouse && !mouse) return false;
    return e.button == 0;
}

const std::array<std::string_view, 2> kStickParts{"base", "knob"};

// The nearest TouchControls ancestor of w, else null.
const TouchControls* controlsOf(const Widget& w) {
    for (const Widget* p = w.parent(); p; p = p->parent())
        if (const auto* c = dynamic_cast<const TouchControls*>(p)) return c;
    return nullptr;
}

// A part's circle: its skin over the circle's square, else a circle in the part's background
// when the theme gives it one, else `fallback`.
void paintCircle(Painter& p, const Widget& w, detail::PartSlot slot, const Style& s, Vec2 centre, float radius,
                 Color fallback) {
    const Rect box{centre.x - radius, centre.y - radius, radius * 2, radius * 2};
    const Color c = s.background.a > 0 ? s.background : fallback;
    detail::PartEffects fx(p, w, slot, box, s);
    detail::paintSkinOr(p, w, slot, box, s, c.a > 0, [&] { p.fillRoundedRect(box, radius, c); });
}

}  // namespace

// ---- VirtualStick ----------------------------------------------------------------------------

struct VirtualStick::Impl final : detail::TouchHeld {
    explicit Impl(VirtualStick& s) : self(s) {}
    ~Impl() {
        if (ctx) detail::TouchHook::remove(*ctx, *this);
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    VirtualStick& self;
    Mode mode = Mode::Floating;
    float radius = 64;
    float dead = 0.15f;
    StickAxes axes = StickAxes::Both;
    std::optional<GamepadStick> stick;
    bool mouse = false;

    bool active = false;
    bool owed = false;  // a release the capture's drop owes (paid by the poll or the removal)
    PointerType type = PointerType::Touch;
    std::uint64_t id = 0;
    Context* ctx = nullptr;  // where this stick is listed (null: not listed)
    WindowId window{};       // where its virtual axes go
    Vec2 base{};             // the base's centre while active
    Vec2 knob{};             // the finger's offset over the radius, inside the unit disc
    Vec2 value{};
    Vec2 reported{};  // the value moved last reported (and the virtual axes carry)

    bool owns(const PointerEvent& e) const { return active && e.type == type && e.pointerId == id; }

    // The base for a press at p: under it (Floating, clamped inside the bounds), else centred.
    Vec2 baseFor(Vec2 p) const {
        const Rect b = self.bounds();
        const Vec2 c = b.center();
        if (mode == Mode::Fixed) return c;
        auto axis = [this](float v, float lo, float len, float mid) {
            if (len < radius * 2) return mid;
            return std::clamp(v, lo + radius, lo + len - radius);
        };
        return {axis(p.x, b.x, b.w, c.x), axis(p.y, b.y, b.h, c.y)};
    }

    void follow(Vec2 p) {
        Vec2 off = (p - base) * (1.0f / radius);
        if (axes != StickAxes::Both) {
            // One axis: the other reads 0, and the free one is kept in [-1, 1] on its own.
            const bool h = axes == StickAxes::Horizontal;
            float a = h ? off.x : off.y;
            a = std::isfinite(a) ? std::clamp(a, -1.f, 1.f) : 0.f;
            const float m = std::fabs(a);
            const float v = m > dead ? std::copysign((m - dead) / (1 - dead), a) : 0.f;
            knob = h ? Vec2{a, 0} : Vec2{0, a};
            value = h ? Vec2{v, 0} : Vec2{0, v};
            self.invalidatePaint();
            return;
        }
        float m = std::sqrt(off.x * off.x + off.y * off.y);
        if (!std::isfinite(m)) {
            off = {};
            m = 0;
        }
        if (m > 1) {
            off = off * (1.0f / m);
            m = 1;
        }
        knob = off;
        value = m > dead ? off * ((m - dead) / (1 - dead) / m) : Vec2{};
        self.invalidatePaint();
    }

    void queueAxes(Vec2 v) {
        if (!stick || !ctx || detail::TouchHook::tearingDown(*ctx)) return;
        const bool left = *stick == GamepadStick::Left;
        ctx->queueEvent(window, GamepadAxisEvent{left ? GamepadAxis::LeftX : GamepadAxis::RightX, v.x, kVirtualGamepadId});
        ctx->queueEvent(window, GamepadAxisEvent{left ? GamepadAxis::LeftY : GamepadAxis::RightY, v.y, kVirtualGamepadId});
    }

    // The caller holds a dispatch scope: a handler's removal waits for it.
    void press(const PointerEvent& e) {
        if (owed) {  // a release still owed comes first
            finish();
            // Its handler may have hidden, disabled or removed the stick: the new press is gone too,
            // and no release would end it.
            if (self.removalPendingFor(self) || !self.holdsCapture(e)) return;
        }
        Context* c = self.context();
        if (!c) return;
        if (ctx && ctx != c) detail::TouchHook::remove(*ctx, *this);
        ctx = c;
        detail::TouchHook::add(*c, *this);
        active = true;
        owed = false;
        type = e.type;
        id = e.pointerId;
        window = self.window()->id();
        base = baseFor(e.pos);
        follow(e.pos);
    }

    // Lets go: 0, moved(0), released. User code.
    void finish() {
        if (!active && !owed) return;
        std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for the end
        if (Context* c = self.context()) guard.emplace(*c);
        active = false;
        owed = false;
        value = reported = knob = {};
        queueAxes({});
        if (ctx) detail::TouchHook::remove(*ctx, *this);
        ctx = nullptr;
        self.invalidatePaint();
        self.moved.emit(Vec2{});
        self.released.emit();
    }

    // Drops the press with no signal and no event (the window or Context is going).
    void forget() {
        active = owed = false;
        value = reported = knob = {};
        if (ctx) detail::TouchHook::remove(*ctx, *this);
        ctx = nullptr;
    }

    void touchPoll(double /*now*/) override {
        if (owed) {
            finish();
            return;
        }
        if (!active || value == reported) return;
        reported = value;
        queueAxes(value);
        self.moved.emit(value);
    }

    void touchRelease() override {
        if (active || owed) {
            finish();
        } else if (ctx) {
            detail::TouchHook::remove(*ctx, *this);
            ctx = nullptr;
        }
    }
};

VirtualStick::VirtualStick() : impl_(std::make_unique<Impl>(*this)) {
    // The removal drops the capture (captureDropped: no user code) and then fires destroyed,
    // where the owed release runs; when the window or the Context is going, it is dropped.
    gone_ = destroyed.connect([this] {
        if (detail::TouchHook::dyingSilently(*this)) impl_->forget();
        else if (impl_->owed) impl_->finish();
    });
}

VirtualStick::~VirtualStick() = default;

VirtualStick& VirtualStick::setMode(Mode m) {
    impl_->mode = m;
    invalidatePaint();
    return *this;
}
VirtualStick::Mode VirtualStick::mode() const { return impl_->mode; }

VirtualStick& VirtualStick::setRadius(float r) {
    if (std::isnan(r)) return *this;
    impl_->radius = std::clamp(r, 8.f, 512.f);
    invalidateLayout();
    invalidatePaint();
    return *this;
}
float VirtualStick::radius() const { return impl_->radius; }

VirtualStick& VirtualStick::setDeadZone(float d) {
    if (std::isnan(d)) return *this;
    impl_->dead = std::clamp(d, 0.f, 0.9f);
    return *this;
}
float VirtualStick::deadZone() const { return impl_->dead; }

VirtualStick& VirtualStick::setAxes(StickAxes a) {
    impl_->axes = a;
    return *this;
}
StickAxes VirtualStick::axes() const { return impl_->axes; }

VirtualStick& VirtualStick::setGamepadStick(std::optional<GamepadStick> s) {
    impl_->stick = s;
    return *this;
}
std::optional<GamepadStick> VirtualStick::gamepadStick() const { return impl_->stick; }

VirtualStick& VirtualStick::setAcceptsMouse(bool on) {
    impl_->mouse = on;
    return *this;
}
bool VirtualStick::acceptsMouse() const { return impl_->mouse; }

Vec2 VirtualStick::value() const { return impl_->value; }
bool VirtualStick::active() const { return impl_->active; }
Vec2 VirtualStick::baseCenter() const { return impl_->active ? impl_->base : bounds().center(); }

Size VirtualStick::measure(Size /*available*/) { return {impl_->radius * 2, impl_->radius * 2}; }

bool VirtualStick::handleEvent(const Event& e) {
    const auto* pe = std::get_if<PointerEvent>(&e);
    if (!pe) return false;
    // A host may send the event itself, and the handlers may remove this control.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    Impl& s = *impl_;
    switch (pe->action) {
    case PointerAction::Down:
        if (!accepts(*pe, s.mouse)) return false;
        if (s.active) return true;  // a second pointer is ignored
        s.press(*pe);
        detail::HoldHook::continuousDrag(*this);  // a held control is never a context-menu hold
        return true;
    case PointerAction::Move:
        if (!s.owns(*pe)) return s.active;
        s.follow(pe->pos);
        return true;
    case PointerAction::Up:
    case PointerAction::Cancel:
        if (!s.owns(*pe)) return s.active;
        s.finish();
        return true;
    case PointerAction::Leave:
        break;
    }
    return false;
}

void VirtualStick::captureDropped(PointerType type, std::uint64_t pointerId) {
    Impl& s = *impl_;
    if (!s.active || s.type != type || s.id != pointerId) return;
    // No user code here: the release follows at the next poll (or in destroyed, on removal).
    s.active = false;
    s.owed = true;
    s.value = s.knob = {};
    invalidatePaint();
}

std::span<const std::string_view> VirtualStick::styleParts() const { return kStickParts; }

void VirtualStick::paintContent(Painter& p) {
    const auto& pal = theme().tokens().palette;
    Color baseColor = pal.surface;
    baseColor.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(baseColor.a) * 0.6f));
    const float r = impl_->radius;
    const Vec2 c = baseCenter();
    paintCircle(p, *this, 1, slotStyle(1), c, r, baseColor);
    paintCircle(p, *this, 2, slotStyle(2), c + impl_->knob * r, r * kKnobScale, pal.primary);
}

// ---- TouchButton -----------------------------------------------------------------------------

struct TouchButton::Impl final : detail::TouchHeld {
    explicit Impl(TouchButton& b, std::string t) : self(b), text(std::move(t)) {}
    ~Impl() {
        if (ctx) detail::TouchHook::remove(*ctx, *this);
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    TouchButton& self;
    std::string text;
    std::optional<GamepadButton> pad;
    double hold = 0.5;
    double repeatDelay = 0;  // <= 0: no repeat
    double repeatInterval = 0.1;
    bool mouse = false;
    Slide slide = Slide::Keep;
    std::optional<Analog> analog;
    std::optional<GamepadAxis> axis;
    float value = 0;

    bool down = false;
    bool owed = false;
    bool heldFired = false;
    PointerType type = PointerType::Touch;
    std::uint64_t id = 0;
    Context* ctx = nullptr;
    WindowId window{};
    std::optional<GamepadButton> padDown;  // the virtual button the press queued down
    std::optional<GamepadAxis> axisDown;   // the virtual axis the press drives
    float reported = 0;                    // the value valueChanged last reported (and the axis carries)
    double downAt = 0;
    double nextRepeat = 0;

    bool owns(const PointerEvent& e) const { return down && e.type == type && e.pointerId == id; }

    // The caller holds a dispatch scope: a handler's removal waits for it.
    void press(const PointerEvent& e) {
        if (owed) {  // a release still owed comes first
            finish();
            // As VirtualStick's. A screen reader's tap captures nothing, and is let go at once.
            const bool tap = e.pointerId == kAccessibilityTapPointer;
            if (self.removalPendingFor(self) || (tap ? !self.enabled() : !self.holdsCapture(e))) return;
        }
        Context* c = self.context();
        if (!c) return;
        if (ctx && ctx != c) detail::TouchHook::remove(*ctx, *this);
        ctx = c;
        detail::TouchHook::add(*c, *this);
        down = true;
        owed = false;
        heldFired = false;
        type = e.type;
        id = e.pointerId;
        window = self.window()->id();
        downAt = c->time();
        nextRepeat = repeatDelay > 0 ? downAt + repeatDelay : std::numeric_limits<double>::infinity();
        padDown = pad;
        axisDown = axis;
        value = analog ? 0.f : 1.f;
        follow(e.pos);
        if (padDown) c->queueEvent(window, GamepadEvent{*padDown, true, kVirtualGamepadId});
        self.pressed.emit();
    }

    // The analog value for a finger at p (the bounds' frame); a non-finite p, or bounds empty
    // along the axis, keep the last value.
    void follow(Vec2 p) {
        if (!analog || !down) return;
        const Rect b = self.bounds();
        const bool vertical = analog->axis == Orientation::Vertical;
        const float len = vertical ? b.h : b.w;
        const float at = vertical ? p.y - b.y : p.x - b.x;
        if (!(len > 0) || !std::isfinite(at)) return;
        float v = std::clamp(at / len, 0.f, 1.f);
        if (analog->invert) v = 1 - v;
        const float d = analog->deadZone;
        value = v > d ? (v - d) / (1 - d) : 0.f;
    }

    void queueAxis(float v) {
        if (axisDown && ctx && !detail::TouchHook::tearingDown(*ctx))
            ctx->queueEvent(window, GamepadAxisEvent{*axisDown, v, kVirtualGamepadId});
    }

    void finish() {
        if (!down && !owed) return;
        std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for the end
        if (Context* c = self.context()) guard.emplace(*c);
        down = false;
        owed = false;
        const bool zero = reported != 0;
        value = reported = 0;
        if (padDown && ctx && !detail::TouchHook::tearingDown(*ctx))
            ctx->queueEvent(window, GamepadEvent{*padDown, false, kVirtualGamepadId});
        if (zero) queueAxis(0);
        padDown.reset();
        axisDown.reset();
        if (ctx) detail::TouchHook::remove(*ctx, *this);
        ctx = nullptr;
        if (zero) self.valueChanged.emit(0.f);
        self.released.emit();
    }

    void forget() {
        down = owed = false;
        value = reported = 0;
        padDown.reset();
        axisDown.reset();
        if (ctx) detail::TouchHook::remove(*ctx, *this);
        ctx = nullptr;
    }

    // Whether p (the bounds' frame) is on the button: its bounds grown by its hit slop.
    bool inside(Vec2 p) const {
        const Rect b = self.bounds();
        const Insets s = self.hitSlop();
        return Rect{b.x - s.left, b.y - s.top, b.w + s.left + s.right, b.h + s.top + s.bottom}.contains(p);
    }

    // The button that may take this press at a window point (Slide::Transfer, see the class
    // description), else null. No user code.
    TouchButton* transferTarget(const PointerEvent& e, Vec2 windowPos) const {
        const Window* win = self.window();
        const TouchControls* home = controlsOf(self);
        if (!win || !home) return nullptr;
        auto* t = dynamic_cast<TouchButton*>(detail::TouchHook::hitTest(*win, windowPos, e.type));
        if (!t || t == &self || !t->enabled()) return nullptr;
        const Impl& o = *t->impl_;
        if (o.slide != Slide::Transfer || o.down || (e.type == PointerType::Mouse && !o.mouse)) return nullptr;
        return controlsOf(*t) == home ? t : nullptr;
    }

    // Hands this press to `to`: the capture moves (its Cancel releases this button), then `to`
    // is pressed as by a fresh Down, unless the released handlers made it unable to take it.
    void handOver(TouchButton& to, const PointerEvent& e, Vec2 windowPos) {
        Window* const win = self.window();
        PointerEvent moved = e;
        moved.pos = windowPos;
        if (!detail::TouchHook::moveCapture(*win, to, moved)) return;
        if (down) finish();  // the Cancel reached this button only through its own capture
        // A handler may have hidden or disabled it (the capture is dropped then), removed it,
        // moved it away, or pressed it with another finger.
        const Context* c = to.context();
        if (!c || to.window() != win || detail::TouchHook::removalPending(*c, to) || !to.enabled() ||
            !to.holdsCapture(moved) || to.impl_->down)
            return;
        moved.pos = to.mapFromWindow(windowPos).value_or(to.bounds().center());
        to.impl_->press(moved);
    }

    void touchPoll(double now) override {
        if (owed) {
            finish();
            return;
        }
        if (!down) return;
        if (value != reported) {
            reported = value;
            queueAxis(value);
            self.valueChanged.emit(value);
            if (!down) return;  // a handler let it go
        }
        if (hold > 0 && !heldFired && now >= downAt + hold) {
            heldFired = true;
            self.held.emit();
            if (!down) return;  // a handler let it go
        }
        if (now >= nextRepeat) {
            nextRepeat += repeatInterval;
            if (nextRepeat <= now) nextRepeat = now + repeatInterval;  // at most once per update
            self.repeated.emit();
        }
    }

    void touchRelease() override {
        if (down || owed) {
            finish();
        } else if (ctx) {
            detail::TouchHook::remove(*ctx, *this);
            ctx = nullptr;
        }
    }
};

TouchButton::TouchButton(std::string text) : impl_(std::make_unique<Impl>(*this, std::move(text))) {
    gone_ = destroyed.connect([this] {
        if (detail::TouchHook::dyingSilently(*this)) impl_->forget();
        else if (impl_->owed) impl_->finish();
    });
}

TouchButton::~TouchButton() = default;

TouchButton& TouchButton::setText(std::string text) {
    impl_->text = std::move(text);
    invalidateLayout();
    invalidatePaint();
    return *this;
}
const std::string& TouchButton::text() const { return impl_->text; }

TouchButton& TouchButton::setGamepadButton(std::optional<GamepadButton> b) {
    impl_->pad = b;  // a press already down releases the button it pressed
    return *this;
}
std::optional<GamepadButton> TouchButton::gamepadButton() const { return impl_->pad; }

TouchButton& TouchButton::setHold(double seconds) {
    impl_->hold = std::isfinite(seconds) && seconds > 0 ? seconds : 0.0;
    return *this;
}
double TouchButton::hold() const { return impl_->hold; }

TouchButton& TouchButton::setRepeat(double delaySeconds, double intervalSeconds) {
    impl_->repeatDelay = std::isfinite(delaySeconds) && delaySeconds > 0 ? delaySeconds : 0.0;
    // A non-finite interval (NaN or infinite) and anything below the floor count as the floor,
    // as Context::setNavRepeat.
    impl_->repeatInterval = std::isfinite(intervalSeconds) ? std::max(intervalSeconds, kMinRepeatInterval)
                                                           : kMinRepeatInterval;
    return *this;
}

TouchButton& TouchButton::setSlide(Slide s) {
    impl_->slide = s;
    return *this;
}
TouchButton::Slide TouchButton::slide() const { return impl_->slide; }

TouchButton& TouchButton::setAnalog(std::optional<Analog> a) {
    if (a) a->deadZone = std::isnan(a->deadZone) ? 0.f : std::clamp(a->deadZone, 0.f, 0.9f);
    impl_->analog = a;
    return *this;
}
std::optional<TouchButton::Analog> TouchButton::analog() const { return impl_->analog; }

TouchButton& TouchButton::setGamepadAxis(std::optional<GamepadAxis> a) {
    impl_->axis = a;
    return *this;
}
std::optional<GamepadAxis> TouchButton::gamepadAxis() const { return impl_->axis; }

float TouchButton::value() const { return impl_->value; }

TouchButton& TouchButton::setAcceptsMouse(bool on) {
    impl_->mouse = on;
    return *this;
}
bool TouchButton::acceptsMouse() const { return impl_->mouse; }

bool TouchButton::down() const { return impl_->down; }

Size TouchButton::measure(Size /*available*/) {
    const Insets pad = style().padding;
    const Size t = context() ? detail::measureText(*this, impl_->text, {}) : Size{};
    return {t.w + pad.left + pad.right, t.h + pad.top + pad.bottom};
}

bool TouchButton::handleEvent(const Event& e) {
    const auto* pe = std::get_if<PointerEvent>(&e);
    if (!pe) return false;
    // A host may send the event itself, and the handlers may remove this control.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    Impl& b = *impl_;
    switch (pe->action) {
    case PointerAction::Down:
        if (!accepts(*pe, b.mouse)) return false;
        if (b.down) return true;  // a second pointer is ignored
        b.press(*pe);
        detail::HoldHook::continuousDrag(*this);  // a held control is never a context-menu hold
        return true;
    case PointerAction::Move:
        if (!b.owns(*pe)) return b.down || holdsCapture(*pe);
        if (b.slide == Slide::Release && !b.inside(pe->pos)) {
            // The capture goes first, so Pressed clears and the window ignores the rest of the
            // finger's gesture (no click from its Up). finish runs user code.
            dropPointerCapture(*pe);
            b.finish();
        } else if (b.slide == Slide::Transfer) {
            const Vec2 at = mapToWindow(pe->pos);
            if (TouchButton* to = b.transferTarget(*pe, at)) b.handOver(*to, *pe, at);
            else b.follow(pe->pos);
        } else {
            b.follow(pe->pos);
        }
        return true;
    case PointerAction::Up:
    case PointerAction::Cancel:
        if (!b.owns(*pe)) return b.down || holdsCapture(*pe);
        b.finish();
        return true;
    case PointerAction::Leave:
        break;
    }
    return false;
}

void TouchButton::captureDropped(PointerType type, std::uint64_t pointerId) {
    Impl& b = *impl_;
    if (!b.down || b.type != type || b.id != pointerId) return;
    // No user code here: the release follows at the next poll (or in destroyed, on removal).
    b.down = false;
    b.owed = true;
    b.value = 0;
}

void TouchButton::paintContent(Painter& p) {
    const Rect content = bounds().inset(style().padding);
    detail::paintText(p, *this, impl_->text, content, style().foreground, {}, Align::Center, bounds());
}

// ---- TouchControls ---------------------------------------------------------------------------

TouchControls::TouchControls() = default;
TouchControls::~TouchControls() = default;

TouchControls& TouchControls::setAlwaysVisible(bool on) {
    alwaysVisible_ = on;
    sync();
    return *this;
}

bool TouchControls::shouldShow() const {
    const Context* c = context();
    return alwaysVisible_ || !c || c->inputFamily() == InputFamily::Touch;
}

void TouchControls::sync() {
    if (!context()) return;
    const bool show = shouldShow();
    if (visible() != show) setVisible(show, Transition::Immediate);
}

// A widget added to a window gets no hook, so the first layout connects it (a TouchControls is
// visible until then, so it is laid out).
void TouchControls::follow() {
    Context* c = context();
    if (!c) {
        familyConn_ = {};
        followed_ = nullptr;
    } else if (followed_ != c) {
        followed_ = c;
        familyConn_ = c->inputFamilyChanged.connect([this](InputFamily) { sync(); });
    }
}

void TouchControls::arrange(Rect r) {
    Widget::arrange(r);
    Rect area = bounds();
    if (const Window* w = window()) area = area.intersect(w->safeRect());
    for (auto& c : children())
        if (c->visible()) detail::arrangeCanvasChild(*c, area, false);  // real thumbs: never mirrored
    follow();
    if (visible() != shouldShow()) requestAfterLayout();  // arrange may not hide it
}

void TouchControls::afterLayout() { sync(); }

void TouchControls::windowChanged(Window* /*old*/) {
    follow();
    sync();
}

// --- Accessibility ---------------------------------------------------------------------------

void VirtualStick::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::Group;
    if (out.name.empty()) out.name = detail::stringsOf(*this).get(StringId::StickName);
    out.actions = AccessActions{};  // unmapped: see the header
}

void TouchButton::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name.assign(impl_->text);
    if (enabled() && !impl_->down) out.actions.add(AccessAction::Activate);
}

// A tap: the press and the release a finger's Down and Up make, one after the other.
bool TouchButton::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Activate) return Widget::performAccessibilityAction(action, args);
    Impl& b = *impl_;
    if (!enabled() || b.down || !window()) return false;
    std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for the end
    if (Context* c = context()) guard.emplace(*c);
    PointerEvent tap{.action = PointerAction::Down, .type = PointerType::Touch, .pos = bounds().center()};
    tap.pointerId = kAccessibilityTapPointer;
    b.press(tap);
    if (b.down) b.finish();  // a pressed handler may have let it go already
    return true;
}

}  // namespace wb
